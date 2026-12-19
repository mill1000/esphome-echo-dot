#include "audio_ffmpeg_media_source.h"

#include "esphome/core/log.h"

#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstring>

namespace esphome::audio_ffmpeg {

static const char *const TAG = "audio_ffmpeg";

static constexpr size_t READ_BUF_SIZE = 4096;
static constexpr uint32_t WRITE_TIMEOUT_MS = 250;

void GainNumber::setup() {
  float value;
  if (this->restore_value_) {
    this->pref_ = this->make_entity_preference<float>();
    if (!this->pref_.load(&value)) {
      value = !std::isnan(this->initial_value_) ? this->initial_value_ : this->traits.get_min_value();
    }
  } else {
    value = !std::isnan(this->initial_value_) ? this->initial_value_ : this->traits.get_min_value();
  }
  this->publish_state(value);
}

void GainNumber::control(float value) {
  this->publish_state(value);
  if (this->restore_value_) {
    this->pref_.save(&value);
  }
}

void GainNumber::dump_config() { LOG_NUMBER("", "Gain", this); }

void AudioFFmpegMediaSource::setup() {
  this->stream_info_ = audio::AudioStreamInfo(16, this->num_channels_, this->sample_rate_);
  if (access(this->ffmpeg_path_.c_str(), X_OK) != 0) {
    ESP_LOGW(TAG, "ffmpeg not found or not executable at '%s'; URL playback will fail until it is provisioned",
             this->ffmpeg_path_.c_str());
  }
}

void AudioFFmpegMediaSource::dump_config() {
  ESP_LOGCONFIG(TAG, "Audio HTTP Media Source (ffmpeg):");
  ESP_LOGCONFIG(TAG, "  ffmpeg: %s", this->ffmpeg_path_.c_str());
  ESP_LOGCONFIG(TAG, "  Output: %u Hz, %u ch, s16 (pcm_s16le)", this->sample_rate_, this->num_channels_);
  ESP_LOGCONFIG(TAG, "  Gain: %.1f dB", static_cast<double>(this->get_gain_db()));
}

bool AudioFFmpegMediaSource::can_handle(const std::string &uri) const {
  // TODO https needs the BoringSSL build
  return uri.rfind("http://", 0) == 0;
}

bool AudioFFmpegMediaSource::play_uri(const std::string &uri) {
  if (this->running_.load())
    return false;
  if (!this->can_handle(uri))
    return false;

  // Safety net: a previous worker must never be left joinable (moving a
  // joinable std::thread calls std::terminate). With the poll-based worker
  // this join is bounded (~100 ms) and should in practice be instant.
  if (this->worker_.joinable())
    this->worker_.join();

  // Kill any lingering child that loop() has not gotten to yet
  if (this->ffmpeg_pid_ > 0) {
    int stale_status = 0;
    if (waitpid(this->ffmpeg_pid_, &stale_status, WNOHANG) == 0) {
      ::kill(this->ffmpeg_pid_, SIGKILL);
      waitpid(this->ffmpeg_pid_, &stale_status, 0);
    }
    this->ffmpeg_pid_ = -1;
  }

  int pipefd[2];
  if (pipe(pipefd) != 0) {
    ESP_LOGE(TAG, "pipe failed: %s", strerror(errno));
    return false;
  }
  
  // Add gain filter
  const std::string gain_filter = std::string("volume=") + std::to_string(this->get_gain_db()) + "dB";
  
  // Build the argv from stable storage (the strings must outlive the spawn).
  this->arg_storage_ = {
      this->ffmpeg_path_,
      "-hide_banner",
      "-loglevel",
      "error",
      "-i",
      uri,
      "-f",
      "s16le",
      "-acodec",
      "pcm_s16le",
      "-ar",
      std::to_string(this->sample_rate_),
      "-af",
      gain_filter,
      "-ac",
      std::to_string(this->num_channels_),
      "pipe:1",
  };
  // Bionic's execv takes char* const argv[] (non-const strings); the args are
  // never mutated, so the const_cast is safe.
  std::vector<char *> argv;
  argv.reserve(this->arg_storage_.size() + 1);
  for (auto &s : this->arg_storage_)
    argv.push_back(const_cast<char *>(s.c_str()));
  argv.push_back(nullptr);

  // The device's bionic (API 25) has no posix_spawn, so fork+exec. The child
  // path is strictly async-signal-safe (no malloc between fork and exec),
  // which keeps the classic multi-threaded-fork hazard at syscall level only.
  pid_t pid = fork();
  if (pid < 0) {
    close(pipefd[0]);
    close(pipefd[1]);
    ESP_LOGE(TAG, "fork failed: %s", strerror(errno));
    return false;
  }
  if (pid == 0) {
    dup2(pipefd[1], 1);  // stdout -> pipe
    int logfd = open("/data/local/tmp/ffmpeg_last.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (logfd >= 0) {
      dup2(logfd, 2);  // ffmpeg's stderr/diagnostics -> file (dev debugging)
      close(logfd);
    }
    close(pipefd[0]);
    close(pipefd[1]);
    execv(this->ffmpeg_path_.c_str(), argv.data());
    _exit(127);  // execv only returns on failure
  }
  close(pipefd[1]);  // parent keeps only the read end

  this->read_fd_ = pipefd[0];
  this->ffmpeg_pid_ = pid;
  this->paused_ = false;
  this->stream_over_ = false;
  this->running_ = true;
  ESP_LOGI(TAG, "playing %s (pid %d)", uri.c_str(), pid);
  this->set_state_(media_source::MediaSourceState::PLAYING);
  this->worker_ = std::thread(&AudioFFmpegMediaSource::worker_main, this);
  return true;
}

void AudioFFmpegMediaSource::handle_command(media_source::MediaSourceCommand command) {
  switch (command) {
    case media_source::MediaSourceCommand::STOP:
      // Terminate process and unconditionally change state to idle
      // Matches the upstream audio_http's decoder_->stop() behavior
      if (this->running_.exchange(false)) {
        this->signal_process_(SIGTERM);
      }
      this->paused_ = false;
      this->set_state_(media_source::MediaSourceState::IDLE);
      break;
    case media_source::MediaSourceCommand::PAUSE:
      if (this->running_.load() && !this->paused_) {
        this->signal_process_(SIGSTOP);
        this->paused_ = true;
        this->set_state_(media_source::MediaSourceState::PAUSED);
      }
      break;
    case media_source::MediaSourceCommand::PLAY:  // resume from pause
      if (this->running_.load() && this->paused_) {
        this->signal_process_(SIGCONT);
        this->paused_ = false;
        this->set_state_(media_source::MediaSourceState::PLAYING);
      }
      break;
    default:
      break;  // simple source: no internal playlist
  }
}

void AudioFFmpegMediaSource::worker_main() {
  // Flow control: ffmpeg writes to the pipe as fast as we read. Retrying a
  // partially-accepted chunk until it is fully written paces us (and thus
  // ffmpeg) to the drain's real-time consumption: pipe full -> ffmpeg blocks.
  // Total buffering headroom = ffmpeg pipe (~64 KB) + mixer input ring.
  // poll() with a timeout (instead of a bare blocking read) guarantees the
  // worker exits ~100 ms after stop even if ffmpeg stalls — a stuck worker
  // would otherwise outlive a hard stop and crash the next play_uri on the
  // still-joinable worker thread.
  uint8_t buf[READ_BUF_SIZE];
  while (this->running_.load()) {
    struct pollfd pfd;
    pfd.fd = this->read_fd_;
    pfd.events = POLLIN;
    int pr = poll(&pfd, 1, 100);
    if (pr <= 0)
      continue;  // timeout or error — re-check running_ and retry
    if (!(pfd.revents & (POLLIN | POLLHUP | POLLERR)))
      continue;
    ssize_t n = read(this->read_fd_, buf, sizeof(buf));
    if (n <= 0)
      break;  // EOF (stream ended / process exited) or error
    size_t off = 0;
    while (off < static_cast<size_t>(n) && this->running_.load()) {
      const size_t written =
          this->write_output(buf + off, static_cast<size_t>(n) - off, WRITE_TIMEOUT_MS, this->stream_info_);
      if (written == 0) {
        vTaskDelay(pdMS_TO_TICKS(1));  // backpressure (or first-chunk format handshake) — retry
        continue;
      }
      off += written;
    }
  }
  // Closing the read end unblocks ffmpeg: its write() (auto-restarted across
  // SIGTERM — BSD signal semantics) would otherwise sit in the pipe forever.
  if (this->read_fd_ >= 0) {
    close(this->read_fd_);
    this->read_fd_ = -1;
  }
  this->stream_over_ = true;  // loop() reaps the process on the main loop
}

void AudioFFmpegMediaSource::loop() {
  // Reap whenever the worker has finished
  if (!this->stream_over_.load())
    return;
  // Capture the pid we're cleaning up. If play_uri() has already started a
  // new source, ffmpeg_pid_ will have changed — skip the cleanup.
  const pid_t cleanup_pid = this->ffmpeg_pid_;
  if (this->worker_.joinable())
    this->worker_.join();
  if (this->ffmpeg_pid_ != cleanup_pid)
    return;  // New source started — don't touch it

  // Clear the flag before doing the cleanup, or every subsequent loop might try again
  this->stream_over_ = false;

  bool clean = false;
  if (cleanup_pid > 0) {
    int status = 0;
    if (waitpid(cleanup_pid, &status, WNOHANG) == 0) {
      ::kill(cleanup_pid, SIGKILL);
      waitpid(cleanup_pid, &status, 0);
    }
    if (WIFSIGNALED(status))
      ESP_LOGE(TAG, "ffmpeg killed by signal %d", WTERMSIG(status));
    else
      ESP_LOGI(TAG, "ffmpeg exit status %d", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    clean = WIFEXITED(status) && WEXITSTATUS(status) == 0;
  }
  this->ffmpeg_pid_ = -1;
  this->running_ = false;
  ESP_LOGI(TAG, "stream ended (%s)", clean ? "clean" : "error or terminated");
  // Always IDLE, even after a failed stream
  this->set_state_(media_source::MediaSourceState::IDLE);
}

void AudioFFmpegMediaSource::signal_process_(int sig) {
  if (this->ffmpeg_pid_ > 0)
    ::kill(this->ffmpeg_pid_, sig);
}

}  // namespace esphome::audio_ffmpeg

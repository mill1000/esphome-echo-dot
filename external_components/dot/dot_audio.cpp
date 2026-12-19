#include "dot_audio.h"

#include "common.h"
#include "dot.h"

#include <dlfcn.h>
#include <errno.h>
#include <grp.h>
#include <stdio.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <vector>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::dot {

// ===========================================================================
//  DotAudioComponent — mixer client + stream handles
// ===========================================================================

void DotAudioComponent::set_master_volume(float volume) {
  // The OEM master volume is a plain audiod LIPC property (shared core — see
  // common.h); no device-layer involvement.
  int v = static_cast<int>(volume * 100.0f + 0.5f);
  audiod_volume_set(clamp(v, 0, 100));
}

void DotAudioComponent::adopt_aipc_group() {
  if (getgid() == AIPC_GID)
    return;
  gid_t groups[1] = {AIPC_GID};
  if (setgroups(1, groups) != 0)
    ESP_LOGW(AUDIO_TAG, "setgroups(aipc) failed: %s", strerror(errno));
  if (setgid(AIPC_GID) != 0) {
    ESP_LOGW(AUDIO_TAG, "setgid(aipc) failed: %s — the mixer may not be able to open our stream", strerror(errno));
  }
}

bool DotAudioComponent::mixer_load() {
  this->api_.handle = dlopen(MIXER_LIB, RTLD_NOW | RTLD_GLOBAL);
  if (this->api_.handle == nullptr) {
    ESP_LOGE(AUDIO_TAG, "dlopen(%s): %s", MIXER_LIB, dlerror());
    return false;
  }
  // The symbol names are the declared names in libmixer.h; the pointer types
  // come from the members (derived from those declarations), so nothing here
  // restates a signature.
  auto S = [&](const char *n) { return dlsym(this->api_.handle, n); };
  this->api_.open_rec = reinterpret_cast<decltype(this->api_.open_rec)>(S("MixerOpenRecCh"));
  this->api_.get_buf_rec = reinterpret_cast<decltype(this->api_.get_buf_rec)>(S("MixerGetBufRecTimed"));
  this->api_.release_buf_rec = reinterpret_cast<decltype(this->api_.release_buf_rec)>(S("MixerReleaseBufRec"));
  this->api_.open_play = reinterpret_cast<decltype(this->api_.open_play)>(S("MixerOpenPlayAdv"));
  this->api_.get_buf_play = reinterpret_cast<decltype(this->api_.get_buf_play)>(S("MixerGetBufPlay"));
  this->api_.release_buf_play = reinterpret_cast<decltype(this->api_.release_buf_play)>(S("MixerReleaseBufPlay"));
  this->api_.get_num_bytes = reinterpret_cast<decltype(this->api_.get_num_bytes)>(S("MixerGetNumBytes"));
  this->api_.flush = reinterpret_cast<decltype(this->api_.flush)>(S("MixerFlush"));
  this->api_.underflow_ms = reinterpret_cast<decltype(this->api_.underflow_ms)>(S("MixerGetUnderflowMs"));
  this->api_.close = reinterpret_cast<decltype(this->api_.close)>(S("MixerClose"));
  this->api_.get_rate = reinterpret_cast<decltype(this->api_.get_rate)>(S("MixerGetRate"));
  this->api_.get_num_ch = reinterpret_cast<decltype(this->api_.get_num_ch)>(S("MixerGetNumCh"));
  this->api_.get_bits = reinterpret_cast<decltype(this->api_.get_bits)>(S("MixerGetSampleSizeBits"));
  if (!this->api_.loaded()) {
    ESP_LOGE(AUDIO_TAG, "missing mixer symbols: %s", dlerror());
    dlclose(this->api_.handle);
    this->api_.handle = nullptr;
    return false;
  }
  return true;
}

void DotAudioComponent::setup() {
  if (!this->mixer_load()) {
    this->mark_failed();
    return;
  }
  this->adopt_aipc_group();
  auto pi = this->playback_info();
  ESP_LOGI(AUDIO_TAG, "OEM audio ready (capture=%s playback=%s %uHz %uch s%d)", this->capture_stream_.c_str(),
           this->playback_stream_.c_str(), pi.get_sample_rate(), pi.get_channels(), pi.get_bits_per_sample());
  std::thread(&DotAudioComponent::capture_self_test, this).detach();
}

void DotAudioComponent::capture_self_test() {
  // Give the rest of setup a moment to settle, then verify capture end-to-end.
  std::this_thread::sleep_for(std::chrono::seconds(2));
  if (!this->capture_open()) {
    ESP_LOGE(AUDIO_TAG, "self-test: capture open failed");
    return;
  }
  auto info = this->capture_info();
  const size_t block = info.frames_to_bytes(800);
  std::vector<uint8_t> buf(block, 0);
  int64_t sum_sq = 0;
  int samples = 0;
  int frames = 0;
  for (int i = 0; i < 20; i++) {  // ~1 s of 50 ms blocks
    size_t n = this->capture_read(buf.data(), buf.size());
    if (n == 0)
      break;
    const int16_t *p = reinterpret_cast<const int16_t *>(buf.data());
    int cnt = static_cast<int>(n / 2);
    for (int j = 0; j < cnt; j++)
      sum_sq += static_cast<int64_t>(p[j]) * p[j];
    samples += cnt;
    frames++;
  }
  double rms = samples ? std::sqrt(static_cast<double>(sum_sq) / samples) : 0.0;
  ESP_LOGI(AUDIO_TAG, "self-test: capture OK — %d frames (%d ms), ambient RMS=%.1f (16-bit scale)", frames, frames * 50,
           rms);
  this->capture_close();
}

void DotAudioComponent::dump_config() {
  ESP_LOGCONFIG(AUDIO_TAG, "OEM Audio");
  ESP_LOGCONFIG(AUDIO_TAG, "  Capture stream:  %s", this->capture_stream_.c_str());
  ESP_LOGCONFIG(AUDIO_TAG, "  Playback stream: %s", this->playback_stream_.c_str());
  auto pi = this->playback_info();
  auto ci = this->capture_info();
  ESP_LOGCONFIG(AUDIO_TAG, "  Capture:  %u Hz, %u ch, s%d (AFE-fixed)", ci.get_sample_rate(), ci.get_channels(),
                ci.get_bits_per_sample());
  ESP_LOGCONFIG(AUDIO_TAG, "  Playback: %u Hz, %u ch, s%d", pi.get_sample_rate(), pi.get_channels(),
                pi.get_bits_per_sample());
  ESP_LOGCONFIG(AUDIO_TAG, "  Playback buffer cap: %u ms%s", this->buffer_duration_ms_,
                this->api_.get_num_bytes == nullptr ? " (depth query unavailable — uncapped)"
                                                    : (this->buffer_duration_ms_ == 0 ? " (disabled)" : ""));
}

bool DotAudioComponent::capture_open(bool force) {
  std::lock_guard<std::mutex> lock(this->capture_mu_);
  // Healthy stream: a consumer takes another reference; a force call is
  // a no-op (its consumer already holds one — the empty read was transient).
  if (this->rec_handle_ != nullptr && this->capture_fail_count_ < CAPTURE_FAIL_THRESHOLD) {
    if (!force)
      this->capture_refs_++;
    return true;
  }
  // Closed or failing: (re)open the underlying stream. force attempts are
  // rate-limited so a crash-looping mixer isn't hammered; a fresh consumer
  // open always tries. Every attempt pushes the next force window out, so
  // a failed open doesn't invite an immediate retry storm either.
  auto now = std::chrono::steady_clock::now();
  if (force && now < this->capture_reopen_next_)
    return false;
  this->capture_reopen_next_ = now + std::chrono::seconds(CAPTURE_REOPEN_BACKOFF_S);
  // Drop a stale handle WITHOUT MixerClose: the close path talks to the
  // mixer and can block while it is down or restarting, and a mixer restart
  // already discarded its side of the stream, so there is nothing to tear
  // down. Refcounts are untouched — consumers still "hold" the stream, they
  // just held a dead one until this succeeds.
  this->rec_handle_ = nullptr;
  if (this->api_.open_rec == nullptr)
    return false;
  const uint8_t cap_ch = this->capture_info().get_channels();
  MixerDataTrans *h = this->api_.open_rec(this->capture_stream_.c_str(), cap_ch);
  if (h == nullptr) {
    ESP_LOGW(AUDIO_TAG, "capture '%s' open failed (mixer down?) — retrying in %ds", this->capture_stream_.c_str(),
             CAPTURE_REOPEN_BACKOFF_S);
    return false;
  }
  // The mixer fills in the stream parameters asynchronously — the HAL open
  // completes ~10 ms after MixerOpenRecCh returns on the client — so poll
  // get_rate briefly. An unavailable rate is informational, not a failure:
  // handles have been seen working with rate=-1, and the read-failure
  // counter (capture_read) is the ultimate arbiter of a live stream.
  int rate = this->api_.get_rate(h);
  for (int i = 0; i < 10 && rate <= 0; i++) {
    usleep(50 * 1000);
    rate = this->api_.get_rate(h);
  }
  this->rec_handle_ = h;
  this->capture_fail_count_ = 0;
  if (!force)
    this->capture_refs_++;  // this caller now holds the stream
  char detail[64];
  snprintf(detail, sizeof(detail), "rate=%d ch=%d bits=%d%s", rate, this->api_.get_num_ch(h), this->api_.get_bits(h),
           rate > 0 ? "" : " (unverified — reads will confirm)");
  ESP_LOGI(AUDIO_TAG, "capture '%s' open (%s)", this->capture_stream_.c_str(), detail);
  return true;
}

void DotAudioComponent::capture_close() {
  std::lock_guard<std::mutex> lock(this->capture_mu_);
  if (this->rec_handle_ == nullptr)
    return;
  if (this->capture_refs_ > 0 && --this->capture_refs_ > 0) {
    ESP_LOGD(AUDIO_TAG, "capture '%s' close deferred — %u reference(s) remain", this->capture_stream_.c_str(),
             this->capture_refs_);
    return;
  }
  this->api_.close(this->rec_handle_);
  this->rec_handle_ = nullptr;
  this->capture_refs_ = 0;
  ESP_LOGI(AUDIO_TAG, "capture '%s' closed", this->capture_stream_.c_str());
}

void DotAudioComponent::capture_invalidate() {
  std::lock_guard<std::mutex> lock(this->capture_mu_);
  // See the header: force the next capture_open(true) down the reopen path.
  this->capture_fail_count_ = CAPTURE_FAIL_THRESHOLD;
}

bool DotAudioComponent::capture_is_open() {
  std::lock_guard<std::mutex> lock(this->capture_mu_);
  return this->rec_handle_ != nullptr;
}

size_t DotAudioComponent::capture_read(uint8_t *buf, size_t max_len) {
  std::lock_guard<std::mutex> lock(this->capture_mu_);
  if (this->rec_handle_ == nullptr)
    return 0;
  int status = -1;
  uint32_t size = 0;
  uint32_t ts[2] = {0, 0};
  void *p = this->api_.get_buf_rec(this->rec_handle_, &status, &size, ts);
  if (p == nullptr || status < 0 || size == 0) {
    // One zero-length read is a normal timeout; track the run so a dead
    // stream (mixer restarted / crash-looping) can be detected and replaced
    // by capture_open(true), which the mic thread calls on every empty read.
    if (++this->capture_fail_count_ == CAPTURE_FAIL_THRESHOLD)
      ESP_LOGW(AUDIO_TAG, "capture: %u consecutive read failures — stream likely dead (mixer restarted?)",
               CAPTURE_FAIL_THRESHOLD);
    return 0;
  }
  this->capture_fail_count_ = 0;
  size_t n = size < max_len ? size : max_len;
  std::memcpy(buf, p, n);
  this->api_.release_buf_rec(this->rec_handle_);
  return n;
}

bool DotAudioComponent::playback_open() {
  if (this->play_handle_ != nullptr)
    return true;
  if (this->api_.open_play == nullptr)
    return false;
  auto info = this->playback_info();
  this->play_handle_ = this->api_.open_play(info.get_sample_rate(), info.get_channels(), info.get_bits_per_sample(), 0,
                                            this->playback_stream_.c_str());
  if (this->play_handle_ == nullptr) {
    ESP_LOGE(AUDIO_TAG, "MixerOpenPlayAdv(%u,%u,s%d,0,%s) rejected by mixer", info.get_sample_rate(),
             info.get_channels(), info.get_bits_per_sample(), this->playback_stream_.c_str());
    return false;
  }
  ESP_LOGI(AUDIO_TAG, "playback '%s' open (%uHz %uch s%d)", this->playback_stream_.c_str(), info.get_sample_rate(),
           info.get_channels(), info.get_bits_per_sample());
  return true;
}

void DotAudioComponent::playback_close() {
  if (this->play_handle_ == nullptr)
    return;
  this->api_.close(this->play_handle_);
  this->play_handle_ = nullptr;
  ESP_LOGI(AUDIO_TAG, "playback '%s' closed", this->playback_stream_.c_str());
}

size_t DotAudioComponent::playback_write(const uint8_t *buf, size_t len) {
  if (this->play_handle_ == nullptr)
    return 0;
  size_t off = 0;
  while (off < len) {
    int status = -1;
    uint32_t slot = 0;
    void *p = this->api_.get_buf_play(this->play_handle_, &status, &slot);
    if (p == nullptr || status != 0)
      break;
    size_t chunk = len - off;
    if (chunk > slot)
      chunk = slot;
    std::memcpy(p, buf + off, chunk);
    this->api_.release_buf_play(this->play_handle_, chunk);
    off += chunk;
  }
  return off;
}

size_t DotAudioComponent::playback_buffered_bytes() {
  if (this->play_handle_ == nullptr || this->api_.get_num_bytes == nullptr)
    return 0;
  return static_cast<size_t>(this->api_.get_num_bytes(this->play_handle_));
}

size_t DotAudioComponent::playback_buffer_cap_bytes() const {
  if (this->buffer_duration_ms_ == 0)
    return 0;
  return this->playback_info().ms_to_bytes(this->buffer_duration_ms_);
}

void DotAudioComponent::playback_flush() {
  if (this->play_handle_ == nullptr || this->api_.flush == nullptr)
    return;
  this->api_.flush(this->play_handle_);
}

int DotAudioComponent::playback_underflow_ms() {
  if (this->play_handle_ == nullptr || this->api_.underflow_ms == nullptr)
    return -1;
  return this->api_.underflow_ms(this->play_handle_);
}

// ===========================================================================
//  DotAudioMic — AFE-processed capture published to ESPHome
// ===========================================================================

void DotAudioMic::setup() { this->audio_stream_info_ = this->parent_->capture_info(); }

void DotAudioMic::start() {
  // Always take a capture reference, even when already running: capture_open()
  // is refcounted and reuses an already-open stream, so every consumer holds
  // its own reference and one consumer's stop() can never yank the stream out
  // from under another.
  if (!this->parent_->capture_open()) {
    ESP_LOGE(AUDIO_TAG, "mic: cannot open capture stream");
    return;
  }
  if (this->running_)
    return;  // another consumer already has the capture thread publishing
  this->state_ = microphone::STATE_STARTING;
  this->stopping_ = false;
  this->running_ = true;
  this->capture_thread_ = std::thread(&DotAudioMic::capture_thread_main, this);
  this->state_ = microphone::STATE_RUNNING;
  ESP_LOGI(AUDIO_TAG, "mic running");
}

void DotAudioMic::stop() {
  if (!this->running_)
    return;
  // Release our reference first. If other consumers still hold the stream,
  // the capture thread keeps publishing for them and we stay running.
  this->parent_->capture_close();
  if (this->parent_->capture_is_open()) {
    ESP_LOGD(AUDIO_TAG, "mic stop deferred — other consumers hold the capture");
    return;
  }
  this->stopping_ = true;
  this->state_ = microphone::STATE_STOPPING;
  if (this->capture_thread_.joinable())
    this->capture_thread_.join();
  // Race guard: between the capture_is_open() check above and stopping_ the
  // thread may have raced a capture_open(true); make sure the stream is really
  // gone (capture_close() with zero refs force-closes an open handle).
  if (this->parent_->capture_is_open())
    this->parent_->capture_close();
  this->running_ = false;
  this->state_ = microphone::STATE_STOPPED;
  ESP_LOGI(AUDIO_TAG, "mic stopped");
}

void DotAudioMic::capture_thread_main() {
  auto info = this->parent_->capture_info();
  // One mixer block for micAsr is 800 samples (50 ms); size the read buffer to it.
  const size_t block = info.frames_to_bytes(800);
  std::vector<uint8_t> buf(block, 0);
  bool paused = false;
  while (this->running_ && !this->stopping_) {
    // Mic gated (privacy latch or audiod capture gate): stop reading so the
    // wake engine downstream starves and idles instead of running KWS on
    // silence at full CPU (measured ~35% of a core; see PROFILE.md). Gating
    // usually tears the stream down, so on resume invalidate the stale handle
    // and force a fresh open (rate-limited internally; failed reads after a
    // missed window are the backstop).
    if (this->controller_ != nullptr && this->controller_->mic_muted()) {
      if (!paused) {
        paused = true;
        ESP_LOGI(AUDIO_TAG, "mic gated — capture paused (wake engine idle)");
      }
      while (this->running_ && !this->stopping_ && this->controller_->mic_muted())
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
      if (!this->running_ || this->stopping_)
        break;
      this->parent_->capture_invalidate();
      this->parent_->capture_open(true);
      ESP_LOGI(AUDIO_TAG, "mic ungated — capture resumed");
      paused = false;
      continue;
    }
    size_t n = this->parent_->capture_read(buf.data(), buf.size());
    if (n == 0) {
      if (this->stopping_)
        break;
      // An empty read is either a transient timeout or a dead stream (the
      // mixer restarted and invalidated our handle). Ask the parent to
      // (re)open — force attempts are rate-limited internally — and keep
      // the thread alive either way, so capture recovers on its own when the
      // mixer returns.
      bool open = this->parent_->capture_open(true);
      std::this_thread::sleep_for(open ? std::chrono::milliseconds(2) : std::chrono::milliseconds(50));
      continue;
    }
    this->publish_audio_(std::span<uint8_t>(buf.data(), n), info);
  }
}

// ===========================================================================
//  DotSpeaker — OEM Music stream speaker (mixer output)
// ===========================================================================

void DotSpeaker::start() {
  if (this->state_ == speaker::STATE_RUNNING)
    return;
  this->start_requested_ = true;
  App.wake_loop_threadsafe();
}

void DotSpeaker::loop() {
  if (this->start_requested_.exchange(false)) {
    if (this->state_ != speaker::STATE_RUNNING)
      this->do_start_();
  }
  if (this->stop_requested_.exchange(false)) {
    if (this->state_ != speaker::STATE_STOPPED)
      this->do_stop_();
  }
}

void DotSpeaker::set_volume(float volume) {
  Speaker::set_volume(volume);
  this->parent_->set_master_volume(volume);
}

void DotSpeaker::stop() {
  if (this->state_ == speaker::STATE_STOPPED)
    return;
  this->stop_requested_ = true;
  App.wake_loop_threadsafe();
}

static inline uint64_t ring_now_us() {
  return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void DotSpeaker::do_start_() {
  this->state_ = speaker::STATE_RUNNING;
  this->parent_->playback_open();
  this->play_finish_us_ = 0;
  // Fresh underflow accounting per run (the OEM counter is per stream open).
  this->oem_underflow_ms_ = -1;
  this->oem_underflow_total_ms_ = 0;
  this->writer_running_ = true;
  this->writer_thread_ = std::thread(&DotSpeaker::writer_thread_main_, this);
  ESP_LOGI(AUDIO_TAG, "music stream running");
}

void DotSpeaker::do_stop_() {
  this->state_ = speaker::STATE_STOPPED;
  this->writer_running_ = false;
  this->ring_cv_.notify_all();
  if (this->writer_thread_.joinable())
    this->writer_thread_.join();
  {
    std::lock_guard<std::mutex> lock(this->ring_mu_);
    this->ring_head_ = this->ring_tail_ = this->ring_used_ = 0;
  }
  // Flush the buffer to stop playback ASAP
  this->parent_->playback_flush();
  this->parent_->playback_close();
  ESP_LOGI(AUDIO_TAG, "music stream stopped");
}

void DotSpeaker::finish() { this->do_stop_(); }

void DotSpeaker::ensure_ring_() {
  size_t want = 0;
  if (this->audio_stream_info_.get_sample_rate() > 0) {
    want = this->audio_stream_info_.ms_to_bytes(100);
  }
  if (want == 0)
    want = 32 * 1024;
  std::lock_guard<std::mutex> lock(this->ring_mu_);
  if (this->ring_.size() != want) {
    this->ring_.assign(want, 0);
    this->ring_head_ = this->ring_tail_ = this->ring_used_ = 0;
  }
}

void DotSpeaker::writer_thread_main_() {
  // Read 10 ms chunks (1920 bytes) from the ring and accumulate into a
  // 9600-byte OEM block (50 ms at 48 kHz stereo s16). A partial block is
  // zero-padded on starvation so the OEM stream keeps real-time pace.
  const size_t block_size = 9600;
  const size_t chunk_size = 1920;
  std::vector<uint8_t> block(block_size);
  size_t block_offset = 0;
  while (this->writer_running_) {
    size_t to_read = 0;
    {
      std::unique_lock<std::mutex> lock(this->ring_mu_);
      this->ring_cv_.wait_for(lock, std::chrono::milliseconds(10), [this, chunk_size]() {
        return this->ring_used_ >= chunk_size || !this->writer_running_;
      });
      if (!this->writer_running_)
        break;
      size_t space = block_size - block_offset;
      size_t want = chunk_size < space ? chunk_size : space;
      to_read = this->ring_used_ < want ? this->ring_used_ : want;
      for (size_t i = 0; i < to_read; i++) {
        block[block_offset + i] = this->ring_[this->ring_head_];
        this->ring_head_ = (this->ring_head_ + 1) % this->ring_.size();
      }
      this->ring_used_ -= to_read;
      block_offset += to_read;
    }
    this->ring_cv_.notify_one();

    if (block_offset < block_size) {
      if (to_read == 0) {
        // Ring starvation — zero-pad so the OEM stream keeps real-time pace.
        // Normal between utterances; not tracked. The signal we care about is
        // the OEM underflow counter (MixerGetUnderflowMs), checked below.
        memset(block.data() + block_offset, 0, block_size - block_offset);
        block_offset = block_size;
      } else {
        continue;
      }
    }
    // Limit the depth of the audio buffer
    {
      const size_t cap = this->parent_->playback_buffer_cap_bytes();
      while (this->writer_running_ && cap > 0 && this->parent_->playback_buffered_bytes() >= cap) {
        vTaskDelay(pdMS_TO_TICKS(2));
      }
    }
    // Write with poll-retry.
    size_t block_written = 0;
    while (block_written < block_size && this->writer_running_) {
      size_t written = this->parent_->playback_write(block.data() + block_written, block_size - block_written);
      if (written == 0) {
        vTaskDelay(pdMS_TO_TICKS(1));
        continue;
      }
      block_written += written;
    }

    // Check for underflow in audio buffer
    {
      const int uf = this->parent_->playback_underflow_ms();
      if (uf >= 0) {
        if (this->oem_underflow_ms_ >= 0 && uf > this->oem_underflow_ms_) {
          this->oem_underflow_total_ms_ += uf - this->oem_underflow_ms_;
          ESP_LOGW(AUDIO_TAG, "OEM underflow: +%d ms (cumulative %d ms)", uf - this->oem_underflow_ms_,
                   this->oem_underflow_total_ms_);
        }
        this->oem_underflow_ms_ = uf;
      }
    }

    // Report playback progress with COMPLETION-TIME semantics: the mixer
    // paces block consumption at real time, so on a deadline schedule block k
    // finishes playing one block-duration after block k-1. Each block is
    // reported at the time its audio actually leaves the speaker, not at
    // submit time — submit-time reporting collapses the sync task's
    // buffered-frames accounting and causes hard-sync chop.
    {
      const size_t bytes_per_frame = this->get_audio_stream_info().frames_to_bytes(1);
      if (bytes_per_frame > 0 && block_written >= bytes_per_frame) {
        const uint32_t frames = (uint32_t) (block_written / bytes_per_frame);
        const int64_t dur_us = this->get_audio_stream_info().frames_to_microseconds(frames);
        const int64_t now = ring_now_us();
        if (this->play_finish_us_ == 0) {
          // First block: playback begins now.
          this->play_finish_us_ = now + dur_us;
        } else {
          this->play_finish_us_ += dur_us;
          // Mixer stall pushed the schedule too far into the past: resnap to
          // the present rather than chase a growing backlog.
          if (this->play_finish_us_ < now - 200000)
            this->play_finish_us_ = now + dur_us;
        }
        this->notify_frames_played(frames, this->play_finish_us_);
      }
    }

    if (!this->writer_running_)
      break;
    block_offset = 0;
  }
}

size_t DotSpeaker::play(const uint8_t *data, size_t length) {
  if (this->state_ != speaker::STATE_RUNNING)
    this->start();
  this->ensure_ring_();
  size_t written = 0;
  {
    std::unique_lock<std::mutex> lock(this->ring_mu_);
    // Block until the whole write fits (backpressure); wake early if the
    // writer stops (stream ending) so the caller cannot hang.
    this->ring_cv_.wait(
        lock, [this, length]() { return (this->ring_.size() - this->ring_used_) >= length || !this->writer_running_; });
    size_t free = this->ring_.size() - this->ring_used_;
    size_t n = length < free ? length : free;
    for (size_t i = 0; i < n; i++) {
      this->ring_[(this->ring_tail_ + i) % this->ring_.size()] = data[i];
    }
    this->ring_tail_ = (this->ring_tail_ + n) % this->ring_.size();
    this->ring_used_ += n;
    written = n;
  }
  if (written > 0)
    this->ring_cv_.notify_one();
  return written;
}

bool DotSpeaker::has_buffered_data() const {
  std::lock_guard<std::mutex> lock(this->ring_mu_);
  return this->ring_used_ > 0;
}

}  // namespace esphome::dot

#include "biscuit_audio.h"

#include <dlfcn.h>
#include <errno.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <vector>

#include "esphome/core/log.h"

namespace esphome::biscuit {

// ===========================================================================
//  BiscuitAudioComponent — mixer client + stream handles
// ===========================================================================

void BiscuitAudioComponent::adopt_aipc_group() {
  if (getgid() == AIPC_GID)
    return;
  gid_t groups[1] = {AIPC_GID};
  if (setgroups(1, groups) != 0)
    ESP_LOGW(AUDIO_TAG, "setgroups(aipc) failed: %s", strerror(errno));
  if (setgid(AIPC_GID) != 0) {
    ESP_LOGW(AUDIO_TAG, "setgid(aipc) failed: %s — the mixer may not be able to open our stream", strerror(errno));
  }
}

bool BiscuitAudioComponent::mixer_load() {
  this->api_.handle = dlopen(MIXER_LIB, RTLD_NOW | RTLD_GLOBAL);
  if (this->api_.handle == nullptr) {
    ESP_LOGE(AUDIO_TAG, "dlopen(%s): %s", MIXER_LIB, dlerror());
    return false;
  }
  auto S = [&](const char *n) { return dlsym(this->api_.handle, n); };
  this->api_.open_rec = (decltype(this->api_.open_rec)) S("MixerOpenRecCh");
  this->api_.get_buf_rec = (decltype(this->api_.get_buf_rec)) S("MixerGetBufRecTimed");
  this->api_.release_buf_rec = (decltype(this->api_.release_buf_rec)) S("MixerReleaseBufRec");
  this->api_.open_play = (decltype(this->api_.open_play)) S("MixerOpenPlayAdv");
  this->api_.get_buf_play = (decltype(this->api_.get_buf_play)) S("MixerGetBufPlay");
  this->api_.release_buf_play = (decltype(this->api_.release_buf_play)) S("MixerReleaseBufPlay");
  this->api_.close = (decltype(this->api_.close)) S("MixerClose");
  this->api_.get_rate = (decltype(this->api_.get_rate)) S("MixerGetRate");
  this->api_.get_num_ch = (decltype(this->api_.get_num_ch)) S("MixerGetNumCh");
  this->api_.get_bits = (decltype(this->api_.get_bits)) S("MixerGetSampleSizeBits");
  if (!this->api_.loaded()) {
    ESP_LOGE(AUDIO_TAG, "missing mixer symbols: %s", dlerror());
    dlclose(this->api_.handle);
    this->api_.handle = nullptr;
    return false;
  }
  return true;
}

void BiscuitAudioComponent::setup() {
  if (!this->mixer_load()) {
    this->mark_failed();
    return;
  }
  this->adopt_aipc_group();
  ESP_LOGI(AUDIO_TAG, "OEM audio ready (capture=%s playback=%s %uHz %uch s%d)", this->capture_stream_.c_str(),
           this->playback_stream_.c_str(), this->sample_rate_, this->num_channels_, this->bits_);
  std::thread(&BiscuitAudioComponent::capture_self_test, this).detach();
}

void BiscuitAudioComponent::capture_self_test() {
  // Give the rest of setup a moment to settle, then verify capture end-to-end.
  std::this_thread::sleep_for(std::chrono::seconds(2));
  if (!this->capture_open()) {
    ESP_LOGE(AUDIO_TAG, "self-test: capture open failed");
    return;
  }
  auto info = this->stream_info();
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

void BiscuitAudioComponent::dump_config() {
  ESP_LOGCONFIG(AUDIO_TAG, "OEM Audio");
  ESP_LOGCONFIG(AUDIO_TAG, "  Capture stream:  %s", this->capture_stream_.c_str());
  ESP_LOGCONFIG(AUDIO_TAG, "  Playback stream: %s", this->playback_stream_.c_str());
  ESP_LOGCONFIG(AUDIO_TAG, "  Format: %u Hz, %u ch, s%d", this->sample_rate_, this->num_channels_, this->bits_);
}

bool BiscuitAudioComponent::capture_open() {
  if (this->rec_handle_ != nullptr)
    return true;
  if (this->api_.open_rec == nullptr)
    return false;
  this->rec_handle_ = this->api_.open_rec(this->capture_stream_.c_str(), this->num_channels_);
  if (this->rec_handle_ == nullptr) {
    ESP_LOGE(AUDIO_TAG, "MixerOpenRecCh(%s,%u) rejected by mixer", this->capture_stream_.c_str(), this->num_channels_);
    return false;
  }
  ESP_LOGI(AUDIO_TAG, "capture '%s' open (rate=%d ch=%d bits=%d)", this->capture_stream_.c_str(),
           this->api_.get_rate(this->rec_handle_), this->api_.get_num_ch(this->rec_handle_),
           this->api_.get_bits(this->rec_handle_));
  return true;
}

void BiscuitAudioComponent::capture_close() {
  if (this->rec_handle_ == nullptr)
    return;
  this->api_.close(this->rec_handle_);
  this->rec_handle_ = nullptr;
  ESP_LOGI(AUDIO_TAG, "capture '%s' closed", this->capture_stream_.c_str());
}

size_t BiscuitAudioComponent::capture_read(uint8_t *buf, size_t max_len) {
  if (this->rec_handle_ == nullptr)
    return 0;
  int status = -1;
  uint32_t size = 0;
  uint32_t ts[2] = {0, 0};
  void *p = this->api_.get_buf_rec(this->rec_handle_, &status, &size, ts);
  if (p == nullptr || status < 0 || size == 0)
    return 0;
  size_t n = size < max_len ? size : max_len;
  std::memcpy(buf, p, n);
  this->api_.release_buf_rec(this->rec_handle_);
  return n;
}

bool BiscuitAudioComponent::playback_open() {
  if (this->play_handle_ != nullptr)
    return true;
  if (this->api_.open_play == nullptr)
    return false;
  this->play_handle_ =
      this->api_.open_play(this->sample_rate_, this->num_channels_, this->bits_, 0, this->playback_stream_.c_str());
  if (this->play_handle_ == nullptr) {
    ESP_LOGE(AUDIO_TAG, "MixerOpenPlayAdv(%u,%u,s%d,0,%s) rejected by mixer", this->sample_rate_, this->num_channels_,
             this->bits_, this->playback_stream_.c_str());
    return false;
  }
  ESP_LOGI(AUDIO_TAG, "playback '%s' open (%uHz %uch s%d)", this->playback_stream_.c_str(), this->sample_rate_,
           this->num_channels_, this->bits_);
  return true;
}

void BiscuitAudioComponent::playback_close() {
  if (this->play_handle_ == nullptr)
    return;
  this->api_.close(this->play_handle_);
  this->play_handle_ = nullptr;
  ESP_LOGI(AUDIO_TAG, "playback '%s' closed", this->playback_stream_.c_str());
}

size_t BiscuitAudioComponent::playback_write(const uint8_t *buf, size_t len) {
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

// ===========================================================================
//  BiscuitAudioMic — AFE-processed capture published to ESPHome
// ===========================================================================

void BiscuitAudioMic::setup() { this->audio_stream_info_ = this->parent_->stream_info(); }

void BiscuitAudioMic::start() {
  if (this->running_)
    return;
  if (!this->parent_->capture_is_open() && !this->parent_->capture_open()) {
    ESP_LOGE(AUDIO_TAG, "mic: cannot open capture stream");
    return;
  }
  this->state_ = microphone::STATE_STARTING;
  this->stopping_ = false;
  this->running_ = true;
  this->capture_thread_ = std::thread(&BiscuitAudioMic::capture_thread_main, this);
  this->state_ = microphone::STATE_RUNNING;
  ESP_LOGI(AUDIO_TAG, "mic running");
}

void BiscuitAudioMic::stop() {
  if (!this->running_)
    return;
  this->stopping_ = true;
  this->state_ = microphone::STATE_STOPPING;
  if (this->capture_thread_.joinable())
    this->capture_thread_.join();
  this->running_ = false;
  this->state_ = microphone::STATE_STOPPED;
  this->parent_->capture_close();
  ESP_LOGI(AUDIO_TAG, "mic stopped");
}

void BiscuitAudioMic::capture_thread_main() {
  auto info = this->parent_->stream_info();
  // One mixer block for micAsr is 800 samples (50 ms); size the read buffer to it.
  const size_t block = info.frames_to_bytes(800);
  std::vector<uint8_t> buf(block, 0);
  while (this->running_ && !this->stopping_) {
    size_t n = this->parent_->capture_read(buf.data(), buf.size());
    if (n == 0) {
      if (!this->parent_->capture_is_open())
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      continue;
    }
    this->publish_audio_(std::span<uint8_t>(buf.data(), n), info);
  }
}

// ===========================================================================
//  BiscuitAudioSpeaker — ring buffer drained into the mixer's Music stream
// ===========================================================================

void BiscuitAudioSpeaker::setup() {
  this->audio_stream_info_ = this->parent_->stream_info();
  // ~8 s of 16 kHz mono s16 (256 KB) of headroom.
  this->ring_.resize(this->audio_stream_info_.ms_to_bytes(8000));
}

void BiscuitAudioSpeaker::start() {
  if (this->state_ == speaker::STATE_RUNNING)
    return;
  if (!this->parent_->playback_is_open() && !this->parent_->playback_open()) {
    ESP_LOGE(AUDIO_TAG, "speaker: cannot open playback stream");
    return;
  }
  this->state_ = speaker::STATE_RUNNING;
  if (!this->drain_running_) {
    this->drain_running_ = true;
    this->drain_thread_ = std::thread(&BiscuitAudioSpeaker::drain_thread_main, this);
  }
  ESP_LOGI(AUDIO_TAG, "speaker running");
}

void BiscuitAudioSpeaker::stop() {
  if (this->state_ != speaker::STATE_RUNNING)
    return;
  this->state_ = speaker::STATE_STOPPED;
  if (this->drain_running_) {
    {
      std::lock_guard<std::mutex> lock(this->ring_mu_);
      this->drain_stop_ = true;
    }
    this->ring_cv_.notify_all();
    if (this->drain_thread_.joinable())
      this->drain_thread_.join();
    this->drain_running_ = false;
    this->drain_stop_ = false;
  }
  this->parent_->playback_close();
  ESP_LOGI(AUDIO_TAG, "speaker stopped");
}

void BiscuitAudioSpeaker::finish() {
  // Drain the ring before closing: let queued audio play out.
  if (this->drain_running_) {
    this->wait_until_ring_empty_();
  }
  this->stop();
}

size_t BiscuitAudioSpeaker::play(const uint8_t *data, size_t length) {
  if (this->state_ != speaker::STATE_RUNNING)
    return 0;
  size_t written = 0;
  {
    std::lock_guard<std::mutex> lock(this->ring_mu_);
    size_t free = this->ring_.size() - this->ring_used_;
    size_t n = length < free ? length : free;
    for (size_t i = 0; i < n; i++) {
      this->ring_[(this->ring_tail_ + i) % this->ring_.size()] = data[i];
    }
    this->ring_tail_ = (this->ring_tail_ + n) % this->ring_.size();
    this->ring_used_ += n;
    written = n;
  }
  this->ring_cv_.notify_one();
  return written;
}

bool BiscuitAudioSpeaker::has_buffered_data() const {
  std::lock_guard<std::mutex> lock(this->ring_mu_);
  return this->ring_used_ > 0;
}

void BiscuitAudioSpeaker::wait_until_ring_empty_() {
  std::unique_lock<std::mutex> lock(this->ring_mu_);
  this->ring_cv_.wait(lock, [this]() { return this->ring_used_ == 0 || this->drain_stop_; });
}

void BiscuitAudioSpeaker::drain_thread_main() {
  std::vector<uint8_t> chunk(this->audio_stream_info_.ms_to_bytes(50));
  std::unique_lock<std::mutex> lock(this->ring_mu_);
  while (true) {
    this->ring_cv_.wait(lock, [this]() { return this->ring_used_ > 0 || this->drain_stop_; });
    if (this->drain_stop_ && this->ring_used_ == 0)
      break;
    size_t n = this->ring_used_;
    if (n > chunk.size())
      n = chunk.size();
    for (size_t i = 0; i < n; i++)
      chunk[i] = this->ring_[this->ring_head_];
    this->ring_head_ = (this->ring_head_ + n) % this->ring_.size();
    this->ring_used_ -= n;
    lock.unlock();
    // Blocking write paces to real time (the mixer waits for a free slot).
    (void) this->parent_->playback_write(chunk.data(), n);
    lock.lock();
  }
}

}  // namespace esphome::biscuit

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"

#include "esphome/components/audio/audio.h"
#include "esphome/components/microphone/microphone.h"
#include "esphome/components/speaker/speaker.h"

#include "libmixer.h"

namespace esphome::dot {

class DotComponent;

static const char *const AUDIO_TAG = "oem_audio";

// OEM mixer client API library
static const char *const MIXER_LIB = "/system/lib/libmixerAPI.so";

// The mixer daemon (uid audio) reads a client's control file via group aipc
// The ESPHome process must be in the same group or the mixer cannot open the stream.
static const gid_t AIPC_GID = 2901;

// AFE-processed capture stream (echo-cancelled, beamformed, VAD)
// 16 kHz mono s16
static const char *const DEFAULT_CAPTURE_STREAM = "micAsr";

// Main content playback path (TTS + media)
// 48 kHz stereo s16
static const char *const DEFAULT_PLAYBACK_STREAM = "Music";

// Capture stream resiliency
static constexpr uint32_t CAPTURE_FAIL_THRESHOLD = 4;
static constexpr int CAPTURE_REOPEN_BACKOFF_S = 3;

// libmixerAPI symbols
// The pointers are assigned via dlsym in mixer_load
struct MixerApi {
  void *handle{nullptr};

  // Capture
  decltype(&MixerOpenRecCh) open_rec{nullptr};
  decltype(&MixerGetBufRecTimed) get_buf_rec{nullptr};
  decltype(&MixerReleaseBufRec) release_buf_rec{nullptr};

  // Playback
  decltype(&MixerOpenPlayAdv) open_play{nullptr};
  decltype(&MixerGetBufPlay) get_buf_play{nullptr};
  decltype(&MixerReleaseBufPlay) release_buf_play{nullptr};

  // Playback buffer management
  decltype(&MixerGetNumBytes) get_num_bytes{nullptr};
  decltype(&MixerFlush) flush{nullptr};
  decltype(&MixerGetUnderflowMs) underflow_ms{nullptr};

  // Common
  decltype(&MixerClose) close{nullptr};
  decltype(&MixerGetRate) get_rate{nullptr};
  decltype(&MixerGetNumCh) get_num_ch{nullptr};
  decltype(&MixerGetSampleSizeBits) get_bits{nullptr};

  bool loaded() const {
    return this->handle != nullptr && this->open_rec != nullptr && this->open_play != nullptr && this->close != nullptr;
  }
};

// OEM audio pipeline
// Interface with the mixer daemon and exposes a small synchronous read/write interface
class DotAudio {
 public:
  void set_capture_stream(const std::string &s) { this->capture_stream_ = s; }
  void set_playback_stream(const std::string &s) { this->playback_stream_ = s; }

  // Set playback format
  void set_playback_sample_rate(uint32_t r) { this->playback_rate_ = r; }
  void set_playback_num_channels(uint8_t c) { this->playback_channels_ = c; }

  // Set playback buffer duration
  void set_buffer_duration(uint32_t ms) { this->buffer_duration_ms_ = ms; }

  bool audio_init();
  void audio_dump_config();

  audio::AudioStreamInfo capture_info() const { return audio::AudioStreamInfo(16, 1, 16000); }
  audio::AudioStreamInfo playback_info() const {
    return audio::AudioStreamInfo(16, this->playback_channels_, this->playback_rate_);
  }

  // Capture
  bool capture_open(bool force = false);
  void capture_close();
  void capture_invalidate();
  bool capture_is_open();
  size_t capture_read(uint8_t *buf, size_t max_len);

  // Playback
  bool playback_open();
  void playback_close();
  bool playback_is_open() const { return this->play_handle_ != nullptr; }
  size_t playback_write(const uint8_t *buf, size_t len);
  size_t playback_buffered_bytes();
  size_t playback_buffer_cap_bytes() const;
  void playback_flush();
  int playback_underflow_ms();

  int get_volume(void);
  void set_volume(float volume);

 protected:
  bool mixer_load();
  void adopt_aipc_group();
  void capture_self_test();

  MixerApi api_;

  std::string capture_stream_{DEFAULT_CAPTURE_STREAM};
  std::string playback_stream_{DEFAULT_PLAYBACK_STREAM};

  uint32_t playback_rate_{48000};
  uint8_t playback_channels_{2};
  uint32_t buffer_duration_ms_{200};

  MixerDataTrans *rec_handle_{nullptr};
  std::atomic<bool> capture_stopping_{false};
  std::mutex capture_mu_;
  uint32_t capture_refs_{0};
  uint32_t capture_fail_count_{0};
  std::chrono::steady_clock::time_point capture_reopen_next_{};

  MixerDataTrans *play_handle_{nullptr};
};

// Microphone entity using the OEM capture pipeline
class DotMicrophone final : public microphone::Microphone, public Component, public Parented<DotComponent> {
 public:
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;
  void start() override;
  void stop() override;

 protected:
  void capture_thread_main();

  std::thread capture_thread_;
  std::atomic<bool> running_{false};
  std::atomic<bool> stopping_{false};
};

// Speaker entity using the OEM playback pipeline
class DotSpeaker final : public speaker::Speaker, public Component, public Parented<DotComponent> {
 public:
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override {}
  void loop() override;
  void start() override;
  void stop() override;
  void finish() override;
  size_t play(const uint8_t *data, size_t length) override;
  bool has_buffered_data() const override;

  void notify_frames_played(uint32_t frames, int64_t timestamp) {
    this->audio_output_callback_.call(frames, timestamp);
  }

  void set_volume(float volume) override;

 protected:
  std::atomic<bool> start_requested_{false};
  std::atomic<bool> stop_requested_{false};
  void do_start_();
  void do_stop_();

  void ensure_ring_();
  void writer_thread_main_();

  std::vector<uint8_t> ring_;
  size_t ring_head_{0};
  size_t ring_tail_{0};
  size_t ring_used_{0};
  mutable std::mutex ring_mu_;
  std::condition_variable ring_cv_;
  std::thread writer_thread_;
  bool writer_running_{false};
  int64_t play_finish_us_{0};
  int oem_underflow_ms_{-1};
  int oem_underflow_total_ms_{0};
};

}  // namespace esphome::dot
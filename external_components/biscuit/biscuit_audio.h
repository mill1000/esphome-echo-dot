#pragma once

#include <atomic>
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

namespace esphome::biscuit {

static const char *const AUDIO_TAG = "oem_audio";

/// The OEM mixer client API lives in this system library (already loaded by the
/// `mixer` process and PuffinApp). We dlopen it and never touch ALSA directly.
static const char *const MIXER_LIB = "/system/lib/libmixerAPI.so";
/// The mixer (uid audio) reads a client's control file via group aipc (gid 2901);
/// the daemon must hold that group or the mixer cannot open the stream.
static const gid_t AIPC_GID = 2901;
/// AFE-processed capture (echo-cancelled, beamformed, VAD): 16 kHz mono s16.
static const char *const DEFAULT_CAPTURE_STREAM = "micAsr";
/// Main content playback path (TTS + media).
static const char *const DEFAULT_PLAYBACK_STREAM = "Music";

/// The resolved libmixerAPI symbols. Only what the capture/playback paths need.
struct MixerApi {
  void *handle{nullptr};
  // capture
  void *(*open_rec)(const char *, int) {nullptr};
  void *(*get_buf_rec)(void *, int *, uint32_t *, uint32_t *) {nullptr};
  int (*release_buf_rec)(void *){nullptr};
  // playback
  void *(*open_play)(int, int, uint32_t, uint32_t, const char *) {nullptr};
  void *(*get_buf_play)(void *, int *, uint32_t *) {nullptr};
  int (*release_buf_play)(void *, uint32_t){nullptr};
  // shared
  void (*close)(void *){nullptr};
  int (*get_rate)(void *){nullptr};
  int (*get_num_ch)(void *){nullptr};
  int (*get_bits)(void *){nullptr};
  bool loaded() const {
    return this->handle != nullptr && this->open_rec != nullptr && this->open_play != nullptr && this->close != nullptr;
  }
};

/// Central OEM audio pipeline. Owns the mixer client and the two stream
/// handles (one capture, one playback), and exposes a small synchronous
/// read/write surface to the mic and speaker entities. It owns no audio
/// behavior — the assistant layer (wake engines, voice pipeline) decides what
/// the audio means.
class BiscuitAudioComponent final : public Component {
 public:
  void set_capture_stream(const std::string &s) { this->capture_stream_ = s; }
  void set_playback_stream(const std::string &s) { this->playback_stream_ = s; }
  void set_sample_rate(uint32_t r) { this->sample_rate_ = r; }
  void set_num_channels(uint8_t c) { this->num_channels_ = c; }
  void set_bits_per_sample(uint8_t b) { this->bits_ = b; }

  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;
  void dump_config() override;

  /// Stream format (16 kHz mono s16 by default) for both directions.
  audio::AudioStreamInfo stream_info() const {
    return audio::AudioStreamInfo(this->bits_, this->num_channels_, this->sample_rate_);
  }

  // --- capture (read) surface, used by the mic ---
  bool capture_open();
  void capture_close();
  bool capture_is_open() const { return this->rec_handle_ != nullptr; }
  /// Blocking read of one filled block. Returns bytes read (0 on timeout/stop).
  size_t capture_read(uint8_t *buf, size_t max_len);

  // --- playback (write) surface, used by the speaker ---
  bool playback_open();
  void playback_close();
  bool playback_is_open() const { return this->play_handle_ != nullptr; }
  /// Blocking write of len bytes (paces to real time via the mixer slot wait).
  /// Returns bytes written.
  size_t playback_write(const uint8_t *buf, size_t len);

 protected:
  bool mixer_load();
  /// Adopt group aipc so the mixer can read our control file. Best-effort.
  void adopt_aipc_group();
  /// One-shot boot health check: open the capture, read ~1 s of ambient,
  /// log the RMS, close. Verifies the mixer client + aipc path in the daemon
  /// context without needing a voice-pipeline consumer.
  void capture_self_test();

  MixerApi api_;
  std::string capture_stream_{DEFAULT_CAPTURE_STREAM};
  std::string playback_stream_{DEFAULT_PLAYBACK_STREAM};
  uint32_t sample_rate_{16000};
  uint8_t num_channels_{1};
  uint8_t bits_{16};

  void *rec_handle_{nullptr};
  void *play_handle_{nullptr};
  std::atomic<bool> capture_stopping_{false};
};

/// The OEM microphone: reads the AFE-processed capture (micAsr) on a dedicated
/// thread and publishes it to ESPHome's mic data callbacks.
class BiscuitAudioMic final : public microphone::Microphone, public Component {
 public:
  void set_parent(BiscuitAudioComponent *parent) { this->parent_ = parent; }
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;
  void start() override;
  void stop() override;

 protected:
  void capture_thread_main();

  BiscuitAudioComponent *parent_{nullptr};
  std::thread capture_thread_;
  std::atomic<bool> running_{false};
  std::atomic<bool> stopping_{false};
};

/// The OEM speaker: writes audio into the mixer's Music stream (TTS + media).
class BiscuitAudioSpeaker final : public speaker::Speaker, public Component {
 public:
  void set_parent(BiscuitAudioComponent *parent) { this->parent_ = parent; }
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;
  void start() override;
  void stop() override;
  void finish() override;
  size_t play(const uint8_t *data, size_t length) override;
  bool has_buffered_data() const override;

 protected:
  void drain_thread_main();
  void wait_until_ring_empty_();

  BiscuitAudioComponent *parent_{nullptr};
  // Ring buffer decoupling play() callers from the mixer's real-time slot wait.
  std::vector<uint8_t> ring_;
  size_t ring_head_{0};
  size_t ring_tail_{0};
  size_t ring_used_{0};
  mutable std::mutex ring_mu_;  // mutable: has_buffered_data() is const
  std::condition_variable ring_cv_;
  std::thread drain_thread_;
  std::atomic<bool> drain_running_{false};
  bool drain_stop_{false};
};

}  // namespace esphome::biscuit

#pragma once

#include "esphome/components/audio/audio.h"
#include "esphome/components/media_source/media_source.h"
#include "esphome/components/number/number.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

namespace esphome::audio_ffmpeg {

/// @brief Number entity exposing a source's gain (in dB) to HA.
///
/// Restores its value across restarts and publishes it at setup; the media
/// source reads the state each time it spawns ffmpeg, so a restored gain
/// applies from the first stream after boot.
class GainNumber final : public number::Number, public Component {
 public:
  void setup() override;
  void dump_config() override;

  void set_initial_value(float initial_value) { this->initial_value_ = initial_value; }
  void set_restore_value(bool restore_value) { this->restore_value_ = restore_value; }

 protected:
  void control(float value) override;

  float initial_value_{NAN};
  bool restore_value_{false};
  ESPPreferenceObject pref_;
};

/// @brief Media source that plays arbitrary HTTP audio URIs via the pinned
/// static ffmpeg binary (manifest.yaml, kind build-ffmpeg).
///
/// ffmpeg does the transport (HTTP), the decode (flac/mp3/aac/vorbis/opus/
/// wav), and the resample/downmix to the configured output format:
///
///   ffmpeg -hide_banner -loglevel error -i <uri> \
///          [-af volume=<gain>dB] \
///          -f s16le -acodec pcm_s16le -ar <rate> -ac <ch> pipe:1
///
/// The optional gain rides along as ffmpeg's volume filter, either
/// as a fixed value or from a GainNumber entity
///
/// A worker thread reads the pipe (ffmpeg paces it to real time via pipe
/// backpressure) and writes decoded PCM into the media pipeline. The daemon
/// never buffers whole files — memory stays flat for live streams.
///
/// Pause is a real (cheap) pause: SIGSTOP/SIGCONT on the process. Progress
/// reporting to HA is not implemented
class AudioFFmpegMediaSource final : public Component, public media_source::MediaSource {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  void set_ffmpeg_path(const std::string &path) { this->ffmpeg_path_ = path; }
  void set_sample_rate(uint32_t rate) { this->sample_rate_ = rate; }
  void set_num_channels(uint8_t channels) { this->num_channels_ = channels; }

  /// @brief Sets the fixed output gain in dB applied by ffmpeg's volume filter (0 = off).
  /// Mutually exclusive with a gain number entity.
  void set_gain_db(float db) { this->gain_db_ = db; }
  /// @brief Links the number entity supplying the live gain (in dB); its state takes
  /// precedence over the fixed value.
  void set_gain_number(number::Number *gain_number) { this->gain_number_ = gain_number; }
  /// @brief The effective gain in dB: the number entity's live state when linked, else the fixed value.
  float get_gain_db() const { return this->gain_number_ != nullptr ? this->gain_number_->state : this->gain_db_; }

  // MediaSource interface
  bool play_uri(const std::string &uri) override;
  void handle_command(media_source::MediaSourceCommand command) override;
  bool can_handle(const std::string &uri) const override;

 protected:
  void worker_main();
  /// SIGKILL-safe signal to the ffmpeg process (no-op when not running).
  void signal_process_(int sig);

  std::string ffmpeg_path_{"ffmpeg"};
  uint32_t sample_rate_{48000};
  uint8_t num_channels_{2};
  float gain_db_{0.0f};
  number::Number *gain_number_{nullptr};
  audio::AudioStreamInfo stream_info_{16, 2, 48000};

  // Stable storage for the argv strings (they must outlive the fork/exec).
  std::vector<std::string> arg_storage_;

  std::atomic<bool> running_{false};      // play in flight (ffmpeg may be alive)
  std::atomic<bool> stream_over_{false};  // worker stopped reading
  bool paused_{false};

  int read_fd_{-1};
  int ffmpeg_pid_{-1};
  std::thread worker_;
};

}  // namespace esphome::audio_ffmpeg

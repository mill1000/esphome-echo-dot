#pragma once

#include "esphome/components/audio/audio.h"
#include "esphome/components/media_source/media_source.h"
#include "esphome/core/component.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

namespace esphome::audio_ffmpeg {

/// @brief Media source that plays arbitrary HTTP audio URIs via the pinned
/// static ffmpeg binary (manifest.yaml, kind build-ffmpeg).
///
/// ffmpeg does the transport (HTTP), the decode (flac/mp3/aac/vorbis/opus/
/// wav), and the resample/downmix to the configured output format:
///
///   ffmpeg -hide_banner -loglevel error -i <uri> \
///          -f s16le -acodec pcm_s16le -ar <rate> -ac <ch> pipe:1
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

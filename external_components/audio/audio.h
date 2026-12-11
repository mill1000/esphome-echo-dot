#pragma once

// Override of esphome/components/audio to support host platform.
// The stock component is cv.only_on_esp32 and full of IDF codec components
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"

#include <cstddef>
#include <cstdint>

namespace esphome::audio {

class AudioStreamInfo {
 public:
  AudioStreamInfo() : AudioStreamInfo(16, 1, 16000) {};
  AudioStreamInfo(uint8_t bits_per_sample, uint8_t channels, uint32_t sample_rate);

  uint8_t get_bits_per_sample() const { return this->bits_per_sample_; }
  uint8_t get_channels() const { return this->channels_; }
  uint32_t get_sample_rate() const { return this->sample_rate_; }

  uint32_t bytes_to_ms(size_t bytes) const {
    return static_cast<uint64_t>(bytes) * 1000 / (this->sample_rate_ * this->bytes_per_sample_ * this->channels_);
  }
  uint32_t bytes_to_frames(size_t bytes) const { return (bytes / (this->bytes_per_sample_ * this->channels_)); }
  uint32_t bytes_to_samples(size_t bytes) const { return (bytes / this->bytes_per_sample_); }
  size_t frames_to_bytes(uint32_t frames) const { return frames * this->bytes_per_sample_ * this->channels_; }
  size_t samples_to_bytes(uint32_t samples) const { return samples * this->bytes_per_sample_; }
  uint32_t ms_to_frames(uint32_t ms) const { return (static_cast<uint64_t>(ms) * this->sample_rate_) / 1000; }
  uint32_t ms_to_samples(uint32_t ms) const {
    return (static_cast<uint64_t>(ms) * this->channels_ * this->sample_rate_) / 1000;
  }
  size_t ms_to_bytes(uint32_t ms) const {
    return (static_cast<uint64_t>(ms) * this->bytes_per_sample_ * this->channels_ * this->sample_rate_) / 1000;
  }
  uint32_t frames_to_microseconds(uint32_t frames) const;
  uint32_t frames_to_milliseconds_with_remainder(uint32_t *frames) const;

  bool operator==(const AudioStreamInfo &rhs) const;
  bool operator!=(const AudioStreamInfo &rhs) const { return !operator==(rhs); }

 protected:
  uint8_t bits_per_sample_;
  uint8_t channels_;
  uint32_t sample_rate_;
  uint32_t ms_sample_rate_gcd_;
  size_t bytes_per_sample_;
};

}  // namespace esphome::audio

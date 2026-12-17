#pragma once

#include <algorithm>
#include <cmath>
#include <type_traits>

#include "esphome/core/helpers.h"
#include "esphome/components/light/addressable_light_effect.h"

namespace esphome::keyframe_effect {

/// Number of ring segments covered by each keyframe.
static constexpr uint8_t KEYFRAME_SEGMENTS = 12;

/// Frame payload mode. A brightness mask is tinted with the light's current
/// colour (so the animation follows the user's ring colour/brightness); a
/// colour frame carries explicit per-segment RGB and is drawn as-is.
static constexpr uint8_t KEYFRAME_MODE_BRIGHTNESS = 0;
static constexpr uint8_t KEYFRAME_MODE_COLOR = 1;

/// One keyframe: how long this frame is held (milliseconds), the payload mode,
/// and per-segment data. Codegen keeps the frames in a flash table that is read
/// back with progmem_memcpy, exactly like light::AddressableColorWipeEffect
/// keeps its colour table.
///
/// ``data`` holds three bytes per ring segment (``KEYFRAME_SEGMENTS * 3``). In
/// ``KEYFRAME_MODE_BRIGHTNESS`` only ``data[i*3]`` is used (a 0-255 brightness,
/// tinted with the current colour); in ``KEYFRAME_MODE_COLOR`` all three bytes
/// ``data[i*3 .. i*3+2]`` are R, G, B and are drawn directly.
struct KeyframeEffectFrame {
  uint32_t duration;                    ///< hold time for this frame, in milliseconds
  uint8_t mode;                         ///< KEYFRAME_MODE_BRIGHTNESS or KEYFRAME_MODE_COLOR
  uint8_t data[KEYFRAME_SEGMENTS * 3];  ///< per-segment brightness or RGB payload
};
static_assert(std::is_trivially_copyable_v<KeyframeEffectFrame>, "KeyframeEffectFrame is copied out of flash");

/// Plays a YAML-defined keyframe animation.
///
/// Every frame is either a brightness mask tinted with the light's current
/// colour -- so an animation follows the user's ring colour/brightness instead
/// of hard-coding RGB -- or an explicit per-segment RGB
/// payload for animations that need their own palette. Frames default to
/// stepped playback (the same flip-book feel as the device's OEM .animation
/// files); `interpolate` glides between consecutive frames instead, and
/// `mirror` reflects each frame's segment layout spatially.
class KeyframeLightEffect : public light::AddressableLightEffect {
 public:
  explicit KeyframeLightEffect(const char *name) : light::AddressableLightEffect(name) {}

  /// Codegen only: point at the generated flash table of frames. The table is a
  /// compile-time global, so it outlives the effect.
  void set_frames(const KeyframeEffectFrame *frames, size_t count) {
    this->frames_ = frames;
    this->num_frames_ = count;
    uint32_t total = 0;
    for (size_t i = 0; i < count; i++) {
      KeyframeEffectFrame f;
      progmem_memcpy(&f, &frames[i], sizeof(f));
      total += f.duration;
    }
    this->total_ms_ = total;
  }
  void set_loop(bool loop) { this->loop_ = loop; }

  /// Codegen only: play the frame table backward instead of forward. This
  /// reverses the *playback order* (frame N-1 -> 0), not the frame contents,
  /// so a "reverse" variant can share another effect's exact frames (e.g. a
  /// reverse comet referencing the forward comet's table via a YAML alias).
  /// Note this makes a comet's tail lead; use `mirror` for the same shape
  /// running the other way round the ring with the head still leading.
  void set_reverse(bool reverse) { this->reverse_ = reverse; }

  /// Codegen only: reflect each frame's contents spatially about the axis
  /// through segment 0 (the ring's top) and segment 6 -- segment i is drawn
  /// from segment (KEYFRAME_SEGMENTS - i) % KEYFRAME_SEGMENTS -- so the
  /// animation runs the other way round the ring with its shape preserved and
  /// segment 0 a fixed point (a mirrored comet keeps its head leading and,
  /// when the source animation starts at segment 0, still starts there).
  /// Orthogonal to `reverse` (playback order); both may be set at once.
  void set_mirror(bool mirror) { this->mirror_ = mirror; }

  /// Codegen only: glide between consecutive frames instead of stepping
  /// between them. Each frame's hold time becomes a lerp from that frame
  /// toward the next (wrapping to frame 0), evaluated on every render pass as
  /// a continuous function of millis() -- so a smooth pulse is two keyframes
  /// instead of dozens. Requires every frame to use the same payload type
  /// (enforced by the YAML schema).
  void set_interpolate(bool interpolate) { this->interpolate_ = interpolate; }

  void start() override { this->start_ms_ = millis(); }

  void apply(light::AddressableLight &it, const Color &current_color) override {
    const size_t n = it.size();
    if (n == 0 || this->frames_ == nullptr || this->num_frames_ == 0)
      return;
    uint32_t elapsed = millis() - this->start_ms_;
    if (this->loop_ && this->total_ms_ > 0)
      elapsed %= this->total_ms_;
    // Reverse playback: map elapsed time onto the mirrored position in the
    // loop so the frame sequence runs N-1 -> 0. elapsed is in [0, total_ms_),
    // so total_ms_ - 1 - elapsed stays in [0, total_ms_ - 1] (no underflow).
    if (this->reverse_ && this->total_ms_ > 0)
      elapsed = this->total_ms_ - 1 - elapsed;
    // Find the frame that owns this instant in time, and where it starts.
    uint32_t acc = 0;
    uint32_t frame_start = 0;
    size_t idx = this->num_frames_ - 1;
    for (size_t i = 0; i < this->num_frames_; i++) {
      KeyframeEffectFrame f;
      progmem_memcpy(&f, &this->frames_[i], sizeof(f));
      if (elapsed < acc + f.duration) {
        idx = i;
        frame_start = acc;
        break;
      }
      acc += f.duration;
    }
    KeyframeEffectFrame f;
    progmem_memcpy(&f, &this->frames_[idx], sizeof(f));
    // Interpolation factor toward the next frame across this frame's hold time.
    // The next frame wraps to frame 0, so a looping animation is seamless.
    KeyframeEffectFrame next{};
    float t = 0.0f;
    if (this->interpolate_ && this->num_frames_ > 1 && f.duration > 0) {
      progmem_memcpy(&next, &this->frames_[(idx + 1) % this->num_frames_], sizeof(next));
      t = std::min(1.0f, static_cast<float>(elapsed - frame_start) / static_cast<float>(f.duration));
    }
    for (size_t i = 0; i < n; i++) {
      if (i >= KEYFRAME_SEGMENTS) {
        it[i] = Color::BLACK;
        continue;
      }
      // Mirror reads segment i from segment (KEYFRAME_SEGMENTS - i) %
      // KEYFRAME_SEGMENTS: reflection about the axis through segment 0 (top)
      // and segment 6, so segment 0 is a fixed point.
      const size_t src = this->mirror_ ? ((KEYFRAME_SEGMENTS - i) % KEYFRAME_SEGMENTS) : i;
      const uint8_t *seg = &f.data[src * 3];
      Color c = (f.mode == KEYFRAME_MODE_COLOR) ? Color(seg[0], seg[1], seg[2]) : current_color * seg[0];
      if (t > 0.0f) {
        const uint8_t *seg2 = &next.data[src * 3];
        Color c2 = (f.mode == KEYFRAME_MODE_COLOR) ? Color(seg2[0], seg2[1], seg2[2]) : current_color * seg2[0];
        c = Color(static_cast<uint8_t>(std::lerp(static_cast<float>(c.red), static_cast<float>(c2.red), t)),
                  static_cast<uint8_t>(std::lerp(static_cast<float>(c.green), static_cast<float>(c2.green), t)),
                  static_cast<uint8_t>(std::lerp(static_cast<float>(c.blue), static_cast<float>(c2.blue), t)));
      }
      it[i] = c;
    }
    it.schedule_show();
  }

 protected:
  const KeyframeEffectFrame *frames_{nullptr};
  size_t num_frames_{0};
  uint32_t total_ms_{0};
  uint32_t start_ms_{0};
  bool loop_{true};
  bool reverse_{false};
  bool mirror_{false};
  bool interpolate_{false};
};

}  // namespace esphome::keyframe_effect
#pragma once

// Shared Echo Dot device base — everything that is identical across the Echo
// Dot hardware generations lives here. Per-device layers (``biscuit`` = Gen 2,
// ``donut`` = Gen 3) subclass ``DotComponent`` and supply ONLY the constants
// and overrides that differ (input-device names, key codes, privacy/mute
// paths and mechanism). This mirrors ESPHome's multi-model display families
// (ili9xxx / waveshare_epaper): the ID is declared as the base type and the
// subclass is constructed, so entity platforms hold a base pointer and
// dispatch virtually into the right device.
//
// ``DotComponent`` owns:
//   - the LED-ring frame file descriptor + ``frame_path`` (the ring light
//     writes through ``ring_write_hex()`` and never touches the fd itself),
//   - the evdev/epoll key thread (generic epoll/rebind/late-bind machinery;
//     subclasses decode keys via ``handle_key()``),
//   - the privacy-latch tracking + correction reads,
//   - the OEM master volume (audiod ``MainVolume``) and capture gate
//     (audiod ``AllowMic``), both via the shared LIPC helpers in common.h,
//   - the entity wiring (mute switch, key sensors, privacy LED).
//
// Device-specific behavior is virtual: ``input_device_names()``,
// ``handle_key()``, ``set_mute()``, and the privacy-latch controls.

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/button/button.h"
#include "esphome/components/light/addressable_light.h"
#include "esphome/components/switch/switch.h"

#include "esphome/components/dot/common.h"

namespace esphome::dot {

class DotComponent;
class DotMuteButton;
class DotMuteSwitch;
class DotPrivacyLedBrightness;

/// 3.5 mm jack detection — identical driver path on every Echo Dot.
inline constexpr const char *const ACCDET_PATH = "/sys/bus/platform/drivers/Accdet_Driver/accdet_plugged";

/// Linux input event codes (not in NDK headers; values from
/// linux/input-event-codes.h). Shared by the device layers' key decoders.
inline constexpr int INPUT_EV_KEY = 1;            // 0x01 EV_KEY (event type)
inline constexpr int INPUT_KEY_MUTE = 113;        // 0x71 KEY_MUTE mic-mute latch
inline constexpr int INPUT_KEY_VOLUMEUP = 115;    // 0x73
inline constexpr int INPUT_KEY_VOLUMEDOWN = 114;  // 0x72

/// LED ring (IS31FL3236) geometry, shared by every Echo Dot: a frame is
/// 12 segments x 6 hex chars (#RRGGBB) + newline = 73 bytes, written to the
/// kernel's sysfs ``frame`` file in one shot.
static const int RING_SEGMENTS = 12;

/// Cap on ring frames queued for the async writer (see ring_thread_). Each
/// frame is one I2C transaction; the queue is bounded so a stalled bus cannot
/// grow memory without limit — on overflow the oldest frame is dropped
/// (latest-wins: an animation only cares about the newest state).
static const int RING_QUEUE_MAX = 16;

/// Central shared device controller. Subclassed per device; see the file
/// header for the division of responsibility.
class DotComponent : public Component {
 public:
  // --- entity wiring (called from the generic `platform: dot` schemas) ---
  void set_mute_switch(DotMuteSwitch *sw) { this->mute_switch_ = sw; }
  void set_privacy_led_brightness_switch(DotPrivacyLedBrightness *s) { this->privacy_led_brightness_ = s; }
  void set_action_key(binary_sensor::BinarySensor *s) { this->action_key_ = s; }
  void set_volume_up_key(binary_sensor::BinarySensor *s) { this->volume_up_key_ = s; }
  void set_volume_down_key(binary_sensor::BinarySensor *s) { this->volume_down_key_ = s; }

  /// Ring frame file path — the one per-device fact the YAML supplies (the
  /// "I²C address" of the IS31FL3236). Set from the device component's
  /// ``frame_path`` config key.
  void set_frame_path(const std::string &p) { this->frame_path_ = p; }

  /// Human-readable device identity for logs / dump_config (subclass supplies).
  virtual const char *device_name() const { return "Echo Dot device"; }

  float get_setup_priority() const override { return setup_priority::HARDWARE; }
  void setup() override;
  void loop() override;
  void dump_config() override;

  // --- LED ring ---
  /// Queue one whole-ring frame (72 hex chars, no newline) for the async ring
  /// writer (``ring_thread_``). The write itself is a synchronous I2C
  /// transaction to the IS31FL3236 — at animation frame rates that stalled the
  /// main loop for ~43% of wall time (measured; see PROFILE.md) — so frames
  /// are handed off here and ``write_state()`` never blocks the ESPHome loop.
  /// The fd is owned here; the ring light calls this and never touches the fd
  /// or the path itself. Returns false only when the ring is unusable (bad fd
  /// / malformed frame); true means "accepted", not "written".
  bool ring_write_hex(const char *hex72);

  // --- state queries ---
  /// Mic privacy latch state (true = mic disabled). Reads the device's state
  /// file (``privacy_state_path_``); the path differs per device but the
  /// semantics (1 = muted) are identical.
  bool privacy_state_read();
  bool aux_plugged_read();
  /// OEM master volume (audiod MainVolume); -1 on failure.
  int volume_get();
  bool volume_set(int value);
  /// Cached audiod AllowMic (the daemon is the sole writer; avoids a LIPC
  /// fork+exec on every state read).
  bool allow_mic_read();
  bool allow_mic_read_raw();
  /// Queue an AllowMic write on the LIPC worker (non-blocking) and update the
  /// cache optimistically. Always returns true -- the write is async and the
  /// worker logs any failure; callers must not branch on the result.
  bool allow_mic_set(bool allowed);
  /// Effective mic mute: the hardware latch OR the audiod capture gate.
  bool mic_muted();
  /// Tracked latch state (event-toggled, correction-read corrected).
  bool latch_tracked() const { return this->latch_state_; }
  /// Handle a physical latch press: flip the tracked latch state (the privacy
  /// sysfs file lags the event, so the event's toggle direction is the
  /// trustworthy source) and follow with AllowMic + entity publish.
  void latch_toggled();

  // --- device-specific behavior (subclasses override) ---
  /// HA -> device mute write path. Biscuit drives the hardware privacy latch
  /// (software cut/release) + the audiod capture gate; donut engages the latch
  /// (engage-only) and keeps acebuttond ``muteState`` + the capture gate in
  /// step. Returns true on success.
  virtual bool set_mute(bool muted);
  /// Engage the privacy latch from software. Decides from the *hardware* state
  /// file, not the tracked ``latch_state_`` (which can lag a physical press),
  /// so a stale flag can never skip engaging an actually-released latch.
  virtual bool latch_engage();
  /// Release the privacy latch from software. Hardware-state decision, exactly
  /// as for ``latch_engage()``.
  virtual bool latch_release();
  /// Latch LED intensity while engaged: 0 = full, 1 = dim.
  virtual bool latch_set_brightness(int value);
  /// Current latch LED intensity: true = full, false = dim.
  virtual bool latch_brightness_read();

  /// Input devices to open (by name), in epoll slot order. Subclasses supply
  /// their own (biscuit: keypad + gpio-keys; donut: gpio-privacy, ...).
  virtual std::vector<std::string> input_device_names() const = 0;
  /// Decode one input event and enqueue any resulting level transition.
  /// ``which`` is the index into ``input_device_names()``. Called on the
  /// evdev thread; implementations push to ``key_events_`` (base, locked).
  virtual void handle_key(int which, uint16_t code, uint32_t value) = 0;

 protected:
  void evdev_thread_main();
  int open_input_device(const char *expected_name);

  // --- ring (fd owned here; path from YAML) ---
  std::string frame_path_;
  int ring_fd_{-1};

  // --- input device fds (one per name from input_device_names(), same order) ---
  std::vector<int> input_fds_;

  // --- privacy sysfs paths (set by the subclass constructor; null = absent) ---
  /// Read-only latch state (1 = mic disabled). Both devices have one.
  const char *privacy_state_path_{nullptr};
  /// Software latch engage (write 1, no key event). Biscuit: keypad
  /// ``enable``; donut: gpio-privacy ``enable`` (engage-only — writing 0 is
  /// rejected, so release is hardware-only via the physical button).
  const char *privacy_cut_path_{nullptr};
  /// Software latch release (write 1 then 0). Biscuit: keypad
  /// ``shutdown_dialog_state``; donut: n/a (release is not software-reachable).
  const char *privacy_release_path_{nullptr};
  /// Latch LED intensity (0 = full, 1 = dim). Biscuit: keypad
  /// ``privacy_brightness``; donut: n/a (no privacy-LED sysfs).
  const char *privacy_led_path_{nullptr};
  // --- entity wiring ---
  DotMuteSwitch *mute_switch_{nullptr};
  DotPrivacyLedBrightness *privacy_led_brightness_{nullptr};
  binary_sensor::BinarySensor *action_key_{nullptr};
  binary_sensor::BinarySensor *volume_up_key_{nullptr};
  binary_sensor::BinarySensor *volume_down_key_{nullptr};

  // --- evdev ---
  std::thread evdev_thread_;
  std::atomic<bool> evdev_stop_{false};
  std::mutex key_event_mutex_;
  enum class KeyEvent {
    ActionPress,
    ActionRelease,
    VolumeUpPress,
    VolumeUpRelease,
    VolumeDownPress,
    VolumeDownRelease,
    MutePress,
  };
  std::vector<KeyEvent> key_events_;

  // --- async LIPC worker ---
  // lipc-set-prop fork+execs a process (~0.1 s on these cores). Run on the main
  // loop, that stall delays the LED-ring / sensor polls and *is* the HA-mute ->
  // ring lag, so the mute-path LIPC writes are queued here and run off-loop by
  // lipc_thread_. One FIFO queue (not thread-per-call) keeps mute -> unmute in
  // order. Failures are logged by the worker; the hardware latch is what
  // actually cuts the mic, so these are OEM state-sync writes, not the mute.
  void lipc_worker_main();
  void lipc_set_async(const char *service, const char *prop, int value);
  std::thread lipc_thread_;
  std::atomic<bool> lipc_stop_{false};
  std::mutex lipc_mutex_;
  std::condition_variable lipc_cv_;
  std::deque<std::string> lipc_queue_;

  // --- async LED-ring writer ---
  // Each ring frame is one blocking write() to the IS31FL3236's sysfs node —
  // an I2C transaction (tens of ms under contention; the main loop was
  // measured spending ~43% of wall time inside it while an animation ran).
  // Frames are queued by ring_write_hex() and drained here off the main loop,
  // mirroring the LIPC worker above. Bounded queue, oldest dropped on overflow
  // (latest-wins); a failed write is logged once per failure episode.
  void ring_worker_main();
  std::thread ring_thread_;
  std::atomic<bool> ring_stop_{false};
  std::mutex ring_mu_;
  std::condition_variable ring_cv_;
  std::deque<std::string> ring_queue_;
  bool ring_write_error_logged_{false};

  // --- latch / volume / allow-mic state ---
  bool latch_correct_pending_{false};
  uint32_t latch_correct_at_{0};
  int volume_cache_{-1};
  /// Last known physical latch state; toggled immediately by evdev events
  /// (the privacy sysfs file lags the event), corrected by a settled re-read
  /// a few seconds after each press.
  bool latch_state_{false};
  /// Cached audiod AllowMic.
  bool allow_mic_cache_{true};
};

/// LED ring light entity — an *addressable* RGB light: a 12-segment
/// per-segment color buffer (ESPHome's ``AddressableLight``) that is latched
/// to the IS31FL3236 as one whole-ring frame on every show.
///
/// Device-agnostic: the ring never touches the kernel fd or the frame path.
/// Those live on the device controller (``DotComponent``), which opens the
/// fd from the YAML-supplied ``frame_path``; the light writes each frame
/// through ``controller->ring_write_hex()``.
class DotRingLight final : public light::AddressableLight {
 public:
  void set_controller(DotComponent *controller) { this->controller_ = controller; }

  light::LightTraits get_traits() override {
    light::LightTraits traits{};
    traits.set_supported_color_modes({light::ColorMode::RGB});
    return traits;
  }

  void setup() override;
  void dump_config() override;
  int32_t size() const override { return RING_SEGMENTS; }
  void clear_effect_data() override;
  void write_state(light::LightState *state) override;

 protected:
  DotComponent *controller_{nullptr};
  /// Segment color + per-LED effect-data buffer (allocated in setup()):
  /// 12 * 3 color bytes followed by 12 effect-data bytes.
  std::vector<uint8_t> buffer_{};
  /// Corrected accessor over the buffer: writes get the standard light
  /// correction (brightness + gamma), reads for the hardware use the raw
  /// (corrected) levels.
  light::CorrectedBufferColorAccessor internal_accessor_{nullptr, nullptr, {0, 1, 2}, &this->correction_};
};

/// Mic-mute switch. Reflects the hardware latch/mute state; an HA write calls
/// the device's ``set_mute()`` (biscuit: software latch cut/release + capture
/// gate; donut: acebuttond ``muteState``).
class DotMuteSwitch final : public switch_::Switch, public Component {
 public:
  void set_controller(DotComponent *controller) { this->controller_ = controller; }
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;

 protected:
  void write_state(bool state) override;

  DotComponent *controller_{nullptr};
};

/// Press-to-mute button (donut / Gen 3). Gen 3's privacy latch is engage-only
/// in software, so mute is a one-shot rather than a two-state switch: pressing
/// engages the latch (``set_mute(true)``); there is no software "off" because
/// latch release is hardware-only (the physical button). Only the donut device
/// fragment instantiates it — biscuit keeps the ``DotMuteSwitch``.
class DotMuteButton final : public button::Button {
 public:
  void set_controller(DotComponent *controller) { this->controller_ = controller; }

 protected:
  void press_action() override;

  DotComponent *controller_{nullptr};
};

/// Privacy latch LED intensity: ON = full, OFF = dim. Biscuit-only (donut has
/// no privacy-LED sysfs); the schema key is optional and only the biscuit
/// device fragment instantiates it. Re-synced from the driver file on a
/// configurable interval (default 2 s).
class DotPrivacyLedBrightness final : public switch_::Switch, public Component {
 public:
  void set_controller(DotComponent *controller) { this->controller_ = controller; }
  /// Re-sync cadence from the driver file (ms).
  void set_update_interval(uint32_t ms) { this->update_interval_ = ms; }
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;
  void loop() override;

 protected:
  void write_state(bool state) override;

  DotComponent *controller_{nullptr};
  uint32_t next_poll_{0};
  uint32_t update_interval_{2000};
};

/// 3.5 mm jack plug detection (polled).
class DotAuxSensor final : public binary_sensor::BinarySensor, public Component {
 public:
  void set_controller(DotComponent *controller) { this->controller_ = controller; }
  void set_update_interval(uint32_t ms) { this->update_interval_ = ms; }
  float get_setup_priority() const override { return setup_priority::DATA; }
  void loop() override;

 protected:
  DotComponent *controller_{nullptr};
  uint32_t next_poll_{0};
  uint32_t update_interval_{1000};
};

/// Privacy-latch state (hardware mute), polled from the device's state file.
class DotPrivacySensor final : public binary_sensor::BinarySensor, public Component {
 public:
  void set_controller(DotComponent *controller) { this->controller_ = controller; }
  void set_update_interval(uint32_t ms) { this->update_interval_ = ms; }
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;
  void loop() override;

 protected:
  DotComponent *controller_{nullptr};
  uint32_t next_poll_{0};
  uint32_t update_interval_{50};
};

}  // namespace esphome::dot
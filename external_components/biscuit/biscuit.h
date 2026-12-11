#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/light/addressable_light.h"
#include "esphome/components/switch/switch.h"

namespace esphome::biscuit {

static const char *const TAG = "biscuit";

/// LED ring (IS31FL3236) kernel sysfs interface, MTK i2c-0 @ 0x3f.
static const char *const RING_FRAME_PATH = "/sys/devices/soc/11007000.i2c/i2c-0/0-003f/frame";
/// Frame = 12 segments x 6 hex chars (#RRGGBB) + newline = 73 bytes.
static const int RING_SEGMENTS = 12;
/// Mic privacy latch state (1 = mic disabled). Read-only, reliable.
static const char *const PRIVACY_STATE_PATH = "/sys/devices/soc/10010000.keypad/amz_privacy/state";
/// "Cut": write 1 to ENGAGE the privacy latch from software. No key event
/// is emitted on this path (verified; echolocal uses the same write).
/// The driver reflects the engagement into privacy_state some time later.
static const char *const PRIVACY_CUT_PATH = "/sys/devices/soc/10010000.keypad/amz_privacy/enable";
/// "Release": write 1 then 0 to RELEASE the latch from software. The pair
/// stands the privacy handler down (echolocal's documented sequence).
static const char *const PRIVACY_RELEASE_PATH = "/sys/devices/soc/10010000.keypad/amz_privacy/shutdown_dialog_state";
/// Latch LED intensity, ENGAGED state only: 0 = full (the driver's own
/// value on a physical press), 1 = dim. No effect while released — the
/// LED follows the latch state itself. The kpd driver updates this file
/// itself on hardware presses (before the input event is emitted).
static const char *const PRIVACY_LED_PATH = "/sys/devices/soc/10010000.keypad/amz_privacy/privacy_brightness";
/// WARNING: reading the sibling file power_button_state reboots the device
/// (kernel hang -> SoC watchdog reset; verified, and noted in
/// echolocal's source).
/// Never read it.
/// 3.5mm jack detection (1 = plugged).
static const char *const ACCDET_PATH = "/sys/bus/platform/drivers/Accdet_Driver/accdet_plugged";

/// LIPC (local IPC) CLI tools — dev form; final form calls LIPC directly.
static const char *const LIPC_SET = "/system/bin/lipc-set-prop";
static const char *const LIPC_GET = "/system/bin/lipc-get-prop";
static const char *const AUDIOD_SERVICE = "com.doppler.audiod";

/// Linux input event codes (not in NDK headers; values from linux/input-event-codes.h).
static const int INPUT_EV_KEY = 1;            // 0x01 EV_KEY (event type)
static const int INPUT_KEY_MUTE = 113;        // 0x71 KEY_MUTE mic-mute latch (mtk-kpd)
static const int INPUT_KEY_ACTION = 100;      // 0x64 KEY_HELP action button (mtk-kpd)
static const int INPUT_KEY_ACTION_ALT = 138;  // 0x8a: mtk-kpd registers the action
                                              // button with a per-boot-varying
                                              // keymap; 100 and 138 both observed
static const int INPUT_KEY_VOLUMEUP = 115;    // 0x73 (gpio-keys)
static const int INPUT_KEY_VOLUMEDOWN = 114;  // 0x72 (gpio-keys)

/// evdev device names as exposed by the MTK kernel.
static const char *const INPUT_NAME_KEYPAD = "mtk-kpd";
static const char *const INPUT_NAME_GPIO_KEYS = "keys";

struct InputEvent {
  int32_t tv_sec;
  int32_t tv_usec;
  uint16_t type;
  uint16_t code;
  uint32_t value;
};

class BiscuitComponent;
class BiscuitRingLight;
class BiscuitMuteSwitch;
class BiscuitPrivacyLedBrightness;

/// Central device controller.
///
/// A *pure device layer*. It exposes the hardware to
/// ESPHome and glues nothing together:
///  - the three momentary keys (action, volume up/down) are level
///    binary sensors (ON while the finger is down; OS autorepeat is
///    dropped), so ESPHome's on_press/on_release/on_click/on_double_click/
///    on_multi_click all work unmodified
///  - the mic-mute latch is a switch that drives the hardware privacy
///    latch in both directions (physical press -> event; HA write ->
///    software cut/release) plus audiod AllowMic (the OEM service that
///    normally syncs them, acebuttond, is stopped)
///  - the OEM master volume (audiod MainVolume via LIPC) is driven by the
///    media player's volume through the audio component
///  - the ring is an addressable 12-segment RGB light (frame buffer)
///  - the aux jack is a binary sensor
///
/// All entity state is published from the main loop; the evdev thread
/// only enqueues level transitions.
class BiscuitComponent final : public Component {
 public:
  void set_ring_light(BiscuitRingLight *light) { this->ring_light_ = light; }
  void set_mute_switch(BiscuitMuteSwitch *sw) { this->mute_switch_ = sw; }
  void set_action_key(binary_sensor::BinarySensor *s) { this->action_key_ = s; }
  void set_volume_up_key(binary_sensor::BinarySensor *s) { this->volume_up_key_ = s; }
  void set_volume_down_key(binary_sensor::BinarySensor *s) { this->volume_down_key_ = s; }
  void set_privacy_led_brightness_switch(BiscuitPrivacyLedBrightness *s) { this->privacy_led_brightness_ = s; }

  float get_setup_priority() const override { return setup_priority::HARDWARE; }
  void setup() override;
  void loop() override;
  void dump_config() override;

  bool ring_write_hex(const char *hex72);

  bool privacy_state_read();  // true = latch on (mic muted)
  bool aux_plugged_read();
  int volume_get();  // -1 on failure
  bool volume_set(int value);
  bool allow_mic_read();      // cached value (updated by allow_mic_set / setup)
  bool allow_mic_read_raw();  // LIPC read, refreshes the cache
  bool allow_mic_set(bool allowed);
  /// Engage the privacy latch from software (write 1 to the "cut" file).
  // The driver reflects the engagement in privacy_state later.
  // No key event is emitted on this path.
  bool latch_engage();
  /// Release the privacy latch from software (shutdown_dialog_state 1 then 0).
  bool latch_release();
  /// Latch LED intensity while engaged: 0 = full, 1 = dim (the driver's
  /// own values; no effect while released).
  bool latch_set_brightness(int value);
  /// Current latch LED intensity: true = full (file 0), false = dim (file 1).
  bool latch_brightness_read();
  /// Tracked latch state (event-toggled, correction-read corrected).
  bool latch_tracked() const { return this->latch_state_; }
  /// Handle a physical latch press: flip the tracked latch state (the
  /// privacy sysfs file lags the event, so the event's toggle direction is
  /// the trustworthy source) and follow with AllowMic + entity.
  void latch_toggled();
  /// Effective mic mute: the hardware latch OR the audiod capture gate.
  bool mic_muted();

 protected:
  void evdev_thread_main();
  int open_input_device(const char *expected_name);

  BiscuitRingLight *ring_light_{nullptr};
  BiscuitMuteSwitch *mute_switch_{nullptr};
  BiscuitPrivacyLedBrightness *privacy_led_brightness_{nullptr};
  binary_sensor::BinarySensor *action_key_{nullptr};
  binary_sensor::BinarySensor *volume_up_key_{nullptr};
  binary_sensor::BinarySensor *volume_down_key_{nullptr};

  int ring_fd_{-1};
  int keypad_fd_{-1};
  int keys_fd_{-1};

  std::thread evdev_thread_;
  std::atomic<bool> evdev_stop_{false};
  std::mutex pending_mutex_;
  enum class Pending {
    ActionOn,
    ActionOff,
    VolumeUpOn,
    VolumeUpOff,
    VolumeDownOn,
    VolumeDownOff,
    LatchToggled,
  };
  std::vector<Pending> pending_;
  bool latch_correct_pending_{false};
  uint32_t latch_correct_at_{0};
  int volume_cache_{-1};
  /// Last known physical latch state; toggled immediately by evdev events
  /// (the privacy sysfs file lags the event), corrected by a settled re-read
  /// a few seconds after each press.
  bool latch_state_{false};
  /// Cached audiod AllowMic (the daemon is the sole writer; avoids a LIPC
  /// fork+exec on every state read).
  bool allow_mic_cache_{true};
};

/// LED ring light entity — an *addressable* RGB light: a 12-segment
/// per-segment color buffer (ESPHome's ``AddressableLight``) that is
/// latched to the IS31FL3236 as one whole-ring frame on every show.
class BiscuitRingLight final : public light::AddressableLight {
 public:
  void set_controller(BiscuitComponent *controller) { this->controller_ = controller; }
  light::LightTraits get_traits() override {
    light::LightTraits traits{};
    traits.set_supported_color_modes({light::ColorMode::RGB});
    return traits;
  }

  void setup() override;
  int32_t size() const override { return RING_SEGMENTS; }
  void clear_effect_data() override;
  void write_state(light::LightState *state) override;

 protected:
  BiscuitComponent *controller_{nullptr};
  /// Segment color + per-LED effect-data buffer (allocated in setup()):
  /// 12 * 3 color bytes followed by 12 effect-data bytes.
  std::vector<uint8_t> buffer_{};
  /// Corrected accessor over the buffer: writes get the standard light
  /// correction (brightness + gamma), reads for the hardware use the raw
  /// (corrected) levels.
  light::CorrectedBufferColorAccessor internal_accessor_{nullptr, nullptr, {0, 1, 2}, &this->correction_};
};

/// Mic-mute switch. Reflects the hardware latch state; turning it on from
/// HA gates capture in the OEM mixer via audiod ``AllowMic`` (the physical
/// latch itself is button-only; full consistency deferred).
class BiscuitMuteSwitch final : public switch_::Switch, public Component {
 public:
  void set_controller(BiscuitComponent *controller) { this->controller_ = controller; }
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;

 protected:
  void write_state(bool state) override;

  BiscuitComponent *controller_{nullptr};
};

/// Privacy latch LED intensity: ON = full (file 0), OFF = dim (file 1).
/// Only meaningful while the latch is engaged (the LED is dark while
/// released); the kpd driver rewrites the file on hardware presses, so the
/// state is re-synced from the file at a low rate.
class BiscuitPrivacyLedBrightness final : public switch_::Switch, public Component {
 public:
  void set_controller(BiscuitComponent *controller) { this->controller_ = controller; }
  /// Re-sync cadence from the driver file (ms).
  void set_update_interval(uint32_t ms) { this->update_interval_ = ms; }
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;
  void loop() override;

 protected:
  void write_state(bool state) override;

  BiscuitComponent *controller_{nullptr};
  uint32_t next_poll_{0};
  uint32_t update_interval_{2000};
};

/// 3.5mm jack plug detection (1 s poll of the accdet driver).
class BiscuitAuxSensor final : public binary_sensor::BinarySensor, public Component {
 public:
  void set_controller(BiscuitComponent *controller) { this->controller_ = controller; }
  void set_update_interval(uint32_t ms) { this->update_interval_ = ms; }
  float get_setup_priority() const override { return setup_priority::DATA; }
  void loop() override;

 protected:
  BiscuitComponent *controller_{nullptr};
  uint32_t next_poll_{0};
  uint32_t update_interval_{1000};
};

/// Privacy-latch state (hardware mute), polled from the amz_privacy driver.
class BiscuitPrivacySensor final : public binary_sensor::BinarySensor, public Component {
 public:
  void set_controller(BiscuitComponent *controller) { this->controller_ = controller; }
  void set_update_interval(uint32_t ms) { this->update_interval_ = ms; }
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;
  void loop() override;

 protected:
  BiscuitComponent *controller_{nullptr};
  uint32_t next_poll_{0};
  uint32_t update_interval_{50};
};

}  // namespace esphome::biscuit

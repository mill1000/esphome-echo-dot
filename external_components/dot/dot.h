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
class DotPrivacyLedBrightnessSwitch;

// Sysfs path for 3.5 mm aux jack detection
inline constexpr const char *const ACCDET_PATH = "/sys/bus/platform/drivers/Accdet_Driver/accdet_plugged";

// Linux input event codes
inline constexpr int INPUT_EV_KEY = 1;            // 0x01 EV_KEY (event type)
inline constexpr int INPUT_KEY_MUTE = 113;        // 0x71
inline constexpr int INPUT_KEY_VOLUMEDOWN = 114;  // 0x72
inline constexpr int INPUT_KEY_VOLUMEUP = 115;    // 0x73
inline constexpr int INPUT_KEY_ACTION = 138;      // 0x8A

// 12 segment RGB LED ring
// Driven by a IS31FL3236 controlled via sysfs
static const int RING_SEGMENTS = 12;
static const int RING_QUEUE_MAX = 16;

// Base Echo Dot component, device-specific behaviors are implemented in their own classes
class DotComponent : public Component {
 public:
  // --- entity wiring (called from the generic `platform: dot` schemas) ---
  void set_mute_switch(DotMuteSwitch *sw) { this->mute_switch_ = sw; }
  void set_privacy_led_brightness_switch(DotPrivacyLedBrightnessSwitch *s) { this->privacy_led_brightness_ = s; }
  void set_action_key(binary_sensor::BinarySensor *s) { this->action_key_ = s; }
  void set_volume_up_key(binary_sensor::BinarySensor *s) { this->volume_up_key_ = s; }
  void set_volume_down_key(binary_sensor::BinarySensor *s) { this->volume_down_key_ = s; }

  /// Human-readable device identity for logs / dump_config (subclass supplies).
  virtual const char *device_name() const { return "Echo Dot device"; }

  float get_setup_priority() const override { return setup_priority::HARDWARE; }
  void setup() override;
  void loop() override;
  void dump_config() override;

  // LED ring
  void set_ring_frame_path(const std::string &p) { this->ring_frame_path_ = p; }
  bool ring_write_frame(const char *hex72);

  // Aux jack
  bool aux_plugged_read();

  int volume_get();
  bool volume_set(int value);

  bool allow_mic_read();
  bool allow_mic_read_raw();

  bool allow_mic_set(bool allowed);
  bool mic_muted();
  bool latch_tracked() const { return this->mute_state_; }

  void on_mute_pressed();

  // Enable/disable privacy via sysfs
  bool get_privacy_state();
  virtual bool enable_privacy();
  virtual bool disable_privacy();

  // Set/get privacy LED brightness
  virtual bool set_privacy_led_brightness(int value);
  virtual bool get_privacy_led_brightness();

  virtual bool set_mute(bool enable) = 0;

  // Input event device names and handling
  virtual std::vector<std::string> input_device_names() const = 0;
  virtual void handle_key(int which, uint16_t code, uint32_t value) = 0;

 protected:
  void evdev_thread_main();
  int open_input_device(const char *expected_name);

  void lipc_thread_main();
  void lipc_set_async(const char *service, const char *prop, int value);

  void ring_thread_main();

  // Read-only sysfs path for privacy state
  const char *privacy_state_path_{nullptr};

  // Sysfs path to enable privacy (write 1, no key event)
  const char *privacy_enable_path_{nullptr};

  // Sysfs path to disable for privacy (write 1 then 0)
  const char *privacy_disable_path_{nullptr};

  // Sysfs path to control privacy LED intensity (0 = full, 1 = dim)
  const char *privacy_led_path_{nullptr};

  // --- entity wiring ---
  DotMuteSwitch *mute_switch_{nullptr};
  DotPrivacyLedBrightnessSwitch *privacy_led_brightness_{nullptr};
  binary_sensor::BinarySensor *action_key_{nullptr};
  binary_sensor::BinarySensor *volume_up_key_{nullptr};
  binary_sensor::BinarySensor *volume_down_key_{nullptr};

  // evdev thread, events and input file descriptors
  std::vector<int> input_fds_;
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

  // LIPC thread and queue
  std::thread lipc_thread_;
  std::atomic<bool> lipc_stop_{false};
  std::mutex lipc_mutex_;
  std::condition_variable lipc_cv_;
  std::deque<std::string> lipc_queue_;

  // LED ring thread, queue and file descriptor
  std::string ring_frame_path_;
  int ring_fd_{-1};
  std::thread ring_thread_;
  std::atomic<bool> ring_stop_{false};
  std::mutex ring_mu_;
  std::condition_variable ring_cv_;
  std::deque<std::string> ring_queue_;

  bool mute_state_correct_pending_{false};
  uint32_t mute_state_correct_at_{0};
  bool mute_state_{false};

  int volume_cache_{-1};
  bool allow_mic_cache_{true};
};

// LED ring light entity as addressable RGB light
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

  // Segment color + per-LED effect-data buffer
  // 12 * 3 color bytes followed by 12 effect-data bytes.
  std::vector<uint8_t> buffer_{};

  // Corrected accessor over the buffer
  // writes get the standard light correction (brightness + gamma)
  // reads for the hardware use the raw (corrected) levels.
  light::CorrectedBufferColorAccessor internal_accessor_{nullptr, nullptr, {0, 1, 2}, &this->correction_};
};

// Mute switch for devices with full software control of privacy state
class DotMuteSwitch final : public switch_::Switch, public Component {
 public:
  void set_controller(DotComponent *controller) { this->controller_ = controller; }
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;

 protected:
  void write_state(bool state) override;

  DotComponent *controller_{nullptr};
};

// Mute button for devices with only software enable of privacy state
class DotMuteButton final : public button::Button {
 public:
  void set_controller(DotComponent *controller) { this->controller_ = controller; }

 protected:
  void press_action() override;

  DotComponent *controller_{nullptr};
};

// Privacy LED intensity switch
class DotPrivacyLedBrightnessSwitch final : public switch_::Switch, public Component {
 public:
  void set_controller(DotComponent *controller) { this->controller_ = controller; }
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

// 3.5 mm  aux jack plug detect
class DotAuxBinarySensor final : public binary_sensor::BinarySensor, public Component {
 public:
  void set_controller(DotComponent *controller) { this->controller_ = controller; }
  void set_update_interval(uint32_t ms) { this->update_interval_ = ms; }
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;
  void loop() override;

 protected:
  DotComponent *controller_{nullptr};
  uint32_t next_poll_{0};
  uint32_t update_interval_{1000};
};

/// Mic privacy (hardware mute) state
class DotPrivacyBinarySensor final : public binary_sensor::BinarySensor, public Component {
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
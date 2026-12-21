#pragma once

// Shared Echo Dot device base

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

#include "dot_audio.h"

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
class DotComponent : public Component, public DotAudio {
 public:
  SUB_SWITCH(mute)
  SUB_BINARY_SENSOR(action_key)
  SUB_BINARY_SENSOR(volume_up_key)
  SUB_BINARY_SENSOR(volume_down_key)

  virtual const char *device_name() const { return "Echo Dot"; }

  float get_setup_priority() const override { return setup_priority::HARDWARE; }
  void setup() override;
  void loop() override;
  void dump_config() override;

  // LED ring
  void set_ring_frame_path(const std::string &p) { this->ring_frame_path_ = p; }
  bool ring_write_frame(const char *hex72);

  // Aux jack
  bool aux_plugged_read();

  bool allow_mic_read_raw();

  bool allow_mic_set(bool allowed);
  bool mic_muted();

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

  bool allow_mic_cache_{true};
};

// LED ring light entity as addressable RGB light
class DotRingLight final : public light::AddressableLight, public Parented<DotComponent> {
 public:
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
  // Segment color + per-LED effect-data buffer
  // 12 * 3 color bytes followed by 12 effect-data bytes.
  std::vector<uint8_t> buffer_{};

  // Corrected accessor over the buffer
  // writes get the standard light correction (brightness + gamma)
  // reads for the hardware use the raw (corrected) levels.
  light::CorrectedBufferColorAccessor internal_accessor_{nullptr, nullptr, {0, 1, 2}, &this->correction_};
};

// Mute switch for devices with full software control of privacy state
class DotMuteSwitch final : public switch_::Switch, public Component, public Parented<DotComponent> {
 public:
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;

 protected:
  void write_state(bool state) override;
};

// Mute button for devices with only software enable of privacy state
class DotMuteButton final : public button::Button, public Parented<DotComponent> {
 public:
 protected:
  void press_action() override;
};

// Privacy LED intensity switch
class DotPrivacyLedBrightnessSwitch final : public switch_::Switch, public Component, public Parented<DotComponent> {
 public:
  void set_update_interval(uint32_t ms) { this->update_interval_ = ms; }
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;
  void loop() override;

 protected:
  void write_state(bool state) override;

  uint32_t next_poll_{0};
  uint32_t update_interval_{2000};
};

// 3.5 mm  aux jack plug detect
class DotAuxBinarySensor final : public binary_sensor::BinarySensor, public Component, public Parented<DotComponent> {
 public:
  void set_update_interval(uint32_t ms) { this->update_interval_ = ms; }
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;
  void loop() override;

 protected:
  uint32_t next_poll_{0};
  uint32_t update_interval_{1000};
};

// Mic privacy (hardware mute) state
class DotPrivacyBinarySensor final : public binary_sensor::BinarySensor,
                                     public Component,
                                     public Parented<DotComponent> {
 public:
  void set_update_interval(uint32_t ms) { this->update_interval_ = ms; }
  float get_setup_priority() const override { return setup_priority::DATA; }
  void setup() override;
  void loop() override;

 protected:
  uint32_t next_poll_{0};
  uint32_t update_interval_{50};
};

class Lipc {
 public:
  // The OEM daemons use LIPC to communicate
  // LIPC (local IPC) tools
  static constexpr const char *const LIPC_SET = "/system/bin/lipc-set-prop";
  static constexpr const char *const LIPC_GET = "/system/bin/lipc-get-prop";

  // OEM audio daemon LIPC service
  static constexpr const char *const AUDIOD_SERVICE = "com.doppler.audiod";
  static constexpr const char *const AUDIOD_MAIN_VOLUME = "MainVolume";
  static constexpr const char *const AUDIOD_ALLOW_MIC = "AllowMic";

  static inline int get_int(const char *service, const char *prop) {
    std::string cmd = std::string(LIPC_GET) + " " + service + " " + prop + " 2>/dev/null";
    FILE *f = popen(cmd.c_str(), "r");
    if (f == nullptr)
      return -1;
    char buf[32] = {0};
    int ok = fgets(buf, sizeof(buf), f) != nullptr;
    pclose(f);
    if (!ok)
      return -1;
    int v = atoi(buf);
    return (v >= 0) ? v : -1;
  }

  static inline bool set(const char *service, const char *prop, int value) {
    std::string cmd =
        std::string(LIPC_SET) + " " + service + " " + prop + " " + std::to_string(value) + " >/dev/null 2>&1";
    return system(cmd.c_str()) == 0;
  }
};

class Sysfs {
 public:
  static inline int read_int(const char *path) {
    FILE *f = fopen(path, "r");
    if (f == nullptr)
      return -1;
    int v = -1;
    if (fscanf(f, "%d", &v) != 1)
      v = -1;
    fclose(f);
    return v;
  }

  static inline bool write_str(const char *path, const char *value) {
    FILE *f = fopen(path, "w");
    if (f == nullptr)
      return false;
    int ok = fprintf(f, "%s", value) >= 0;
    fclose(f);
    return ok;
  }
};

}  // namespace esphome::dot
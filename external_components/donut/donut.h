#pragma once

// Donut = Echo Dot Gen 3 (model AEODN, mt8167 / "donut_puffin").
//
// A *thin device layer* over the shared ``dot`` base (esphome/components/dot/
// dot.h), exactly parallel to ``biscuit`` (Gen 2). Everything device-agnostic
// lives in ``DotComponent``; this layer supplies only the Gen-3 facts.
//
// Confirmed against the live unit (G090U50991511EKH):
//
//   - LED ring: IS31FL3236 on i2c-0 @ 0x3f. The frame file is the one
//     per-device fact the YAML supplies on the device fragment
//     (``frame_path``), set on the base — NOT here.
//   - Input devices (from /proc/bus/input/devices + the gpio-keys DT node):
//       * ``gpio-privacy`` (event1) — the mic privacy / mute latch, which
//         reports KEY_MUTE (113).
//       * ``gpio-keys``    (event3) — volumeup (115), volumedown (114) and
//         the action button (138, 0x8a). These are device-tree gpio-keys
//         with FIXED linux,code values — unlike the Gen-2 mtk-kpd, there is
//         no per-boot-varying keymap, so the action code is a single value.
//   - 3.5 mm jack: the ACCDET detection switch, handled by the shared base
//     (ACCDET_PATH) — no device-layer involvement.
//   - Privacy latch: the gpio-privacy kernel driver. ``state`` is readable
//     (1 = mic disabled); ``enable`` is engage-only (writing 0 returns
//     -EINVAL in every polarity branch), so there is NO software latch
//     release and NO privacy-LED sysfs. See set_mute() for how HA mute is
//     driven; the physical button is the only latch release path.

#include <string>
#include <vector>

#include "esphome/components/dot/dot.h"

namespace esphome::donut {

using esphome::dot::DotComponent;

/// Privacy latch state (1 = mic disabled). gpio-privacy driver.
static const char *const PRIVACY_STATE_PATH = "/sys/bus/platform/devices/gpio-privacy/state";
/// Privacy latch engage node. Writing "1" cuts the mic -- the same write
/// acebuttond's checkPrivacyAtBoot() makes to re-assert a previous mute.
/// Writing "0" is rejected (-EINVAL in every polarity branch): release is
/// hardware-only via the physical button's kernel IRQ (privacy_interrupt).
static const char *const PRIVACY_ENABLE_PATH = "/sys/bus/platform/devices/gpio-privacy/enable";
// NOTE: Gen 3 has NO software-releasable latch and NO privacy-LED sysfs, so
// privacy_release_path_ / privacy_led_path_ stay null. privacy_cut_path_ IS
// set (to PRIVACY_ENABLE_PATH above) so the HA Mute button can engage the
// latch through the base's latch_engage(); release stays hardware-only.

/// acebuttond LIPC service + property carrying the mic-mute state.
static const char *const BUTTOND_SERVICE = "com.doppler.buttond";
static const char *const BUTTOND_MUTE_PROP = "muteState";
/// muteState values (observed on the live unit): 8 = mic enabled / unmuted,
/// 9 = mic disabled / muted.
static const int MUTE_STATE_UNMUTED = 8;
static const int MUTE_STATE_MUTED = 9;

/// Action button key code (gpio-keys button@2, device-tree linux,code 0x8a).
/// The volume codes are the shared INPUT_KEY_VOLUMEUP / INPUT_KEY_VOLUMEDOWN
/// in esphome/components/dot/dot.h; only the action code is Gen-3-local.
static const int INPUT_KEY_ACTION = 138;  // 0x8a

/// evdev device names, in epoll slot order. Slot 0 is the privacy / mute
/// latch (gpio-privacy, KEY_MUTE); slot 1 is gpio-keys (volume + action).
static const char *const INPUT_NAME_PRIVACY = "gpio-privacy";
static const char *const INPUT_NAME_GPIO_KEYS = "gpio-keys";

class DonutComponent final : public DotComponent {
 public:
  /// Points the base's privacy-latch read at the Gen-3 gpio-privacy state
  /// file. Runs before DotComponent::setup() (ESPHome constructs every
  /// component before App.setup() walks them).
  DonutComponent();

  const char *device_name() const override { return "Donut (Echo Dot Gen 3)"; }

  /// gpio-privacy (latch) then gpio-keys (volume + action).
  std::vector<std::string> input_device_names() const override;

  /// HA -> device mute. Gen 3 is engage-only: set_mute(true) engages the
  /// hardware latch (privacy_cut_path_) and syncs acebuttond `muteState` +
  /// the audiod capture gate; set_mute(false) is a no-op (latch release is
  /// hardware-only via the physical button). Driven by the HA Mute button.
  bool set_mute(bool muted) override;

  /// Decode one EV_KEY event (the base already filtered to EV_KEY) into a
  /// level transition on the shared pending queue. ``which`` indexes
  /// input_device_names(): 0 = gpio-privacy (latch), 1 = gpio-keys (volume +
  /// action). OS autorepeat (value 2) is dropped on purpose — a held key is
  /// one ON period, which is what ESPHome's press/release/click/multi-click
  /// triggers match against.
  void handle_key(int which, uint16_t code, uint32_t value) override;

 protected:
  // Momentary-key level tracking (touched only on the evdev thread, so no
  // lock is needed here; the pending queue itself is locked by the base).
  bool lvl_action_{false};
  bool lvl_volup_{false};
  bool lvl_voldown_{false};
};

}  // namespace esphome::donut
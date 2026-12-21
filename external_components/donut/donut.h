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

// Read-only privacy state (mic mute). Reads as 1 when mic disabled.
static const char *const PRIVACY_STATE_PATH = "/sys/bus/platform/devices/gpio-privacy/state";

// Write '1' to enable privacy mode
static const char *const PRIVACY_ENABLE_PATH = "/sys/bus/platform/devices/gpio-privacy/enable";

// No software path to disable privacy and no privacy LED brightness

// acebuttond LIPC service & property for the mic-mute state.
static const char *const BUTTOND_SERVICE = "com.doppler.buttond";
static const char *const BUTTOND_MUTE_PROP = "muteState";
static const int MUTE_STATE_UNMUTED = 8;
static const int MUTE_STATE_MUTED = 9;

// evdev device names
// Slot 0 has the privacy state & mute button
// Slot 1 has volume + action
static const char *const INPUT_NAME_PRIVACY = "gpio-privacy";
static const char *const INPUT_NAME_GPIO_KEYS = "gpio-keys";

class DonutComponent final : public DotComponent {
 public:
  DonutComponent();

  const char *device_name() const override { return "Donut (Echo Dot Gen 3)"; }

  std::vector<std::string> input_device_names() const override;

  bool set_mute(bool enable) override;

  void handle_key(int which, uint16_t code, uint32_t value) override;

 protected:
  bool lvl_action_{false};
  bool lvl_volup_{false};
  bool lvl_voldown_{false};
};

}  // namespace esphome::donut
#pragma once

// Biscuit = Echo Dot Gen 2 (model A05380, mt8516 / "biscuit_puffin").
//
// A *thin device layer* over the shared ``dot`` base (esphome/components/dot/
// dot.h). Everything device-agnostic — the LED-ring fd + frame write, the
// evdev/epoll key thread, the privacy-latch tracking + correction reads, the
// OEM master volume (audiod MainVolume) and capture gate (AllowMic), and all
// the entity wiring — lives in ``DotComponent``. This layer supplies ONLY the
// Gen-2 facts that differ:
//
//   - the privacy-latch sysfs paths (the amz_privacy driver),
//   - the input-device names and the momentary-key decoding (mtk-kpd carries
//     the latch + action key; the "keys" gpio-keys device carries volume),
//   - the LED-ring frame path is NOT here — it is the one per-device fact the
//     YAML supplies on the device block (``frame_path``), set on the base.
//
// The ID is declared as the base type (``cv.declare_id(DotComponent)``) and
// ``BiscuitComponent`` is constructed (the ili9xxx model-select pattern), so
// the generic ``platform: dot`` entities hold a ``DotComponent*`` and dispatch
// virtually into this class.

#include <string>
#include <vector>

#include "esphome/components/dot/dot.h"

namespace esphome::biscuit {

using esphome::dot::DotComponent;

// Read-only privacy state (mic mute). Reads as 1 when mic disabled.
static const char *const PRIVACY_STATE_PATH = "/sys/devices/soc/10010000.keypad/amz_privacy/state";

// Write '1' to enable privacy mode
static const char *const PRIVACY_ENABLE_PATH = "/sys/devices/soc/10010000.keypad/amz_privacy/enable";

// Write 1 then 0 to disable privacy mode
static const char *const PRIVACY_DISABLE_PATH = "/sys/devices/soc/10010000.keypad/amz_privacy/shutdown_dialog_state";

// Privacy LED intensity control. Write 0 for full, 1 for dim
static const char *const PRIVACY_LED_PATH = "/sys/devices/soc/10010000.keypad/amz_privacy/privacy_brightness";

// Additional input event code for action button
static const int INPUT_KEY_ACTION_ALT = 100;  // 0x64

// evdev device names
// Slot 0 (the keypad) has privacy state + action key
// Slot 1 (gpio-keys) carries volume
static const char *const INPUT_NAME_KEYPAD = "mtk-kpd";
static const char *const INPUT_NAME_GPIO_KEYS = "keys";

class BiscuitComponent final : public DotComponent {
 public:
  BiscuitComponent();

  const char *device_name() const override { return "Biscuit (Echo Dot Gen 2)"; }

  std::vector<std::string> input_device_names() const override;

  bool set_mute(bool enable) override;

  void handle_key(int which, uint16_t code, uint32_t value) override;

 protected:
  bool lvl_action_{false};
  bool lvl_volup_{false};
  bool lvl_voldown_{false};
};

}  // namespace esphome::biscuit
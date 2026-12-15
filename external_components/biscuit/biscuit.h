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

/// Mic privacy latch state (1 = mic disabled). Read-only, reliable.
static const char *const PRIVACY_STATE_PATH = "/sys/devices/soc/10010000.keypad/amz_privacy/state";
/// "Cut": write 1 to ENGAGE the privacy latch from software. No key event is
/// emitted on this path (verified; echolocal uses the same write). The driver
/// reflects the engagement into privacy_state some time later.
static const char *const PRIVACY_CUT_PATH = "/sys/devices/soc/10010000.keypad/amz_privacy/enable";
/// "Release": write 1 then 0 to RELEASE the latch from software. The pair
/// stands the privacy handler down (echolocal's documented sequence).
static const char *const PRIVACY_RELEASE_PATH = "/sys/devices/soc/10010000.keypad/amz_privacy/shutdown_dialog_state";
/// Latch LED intensity, ENGAGED state only: 0 = full (the driver's own value
/// on a physical press), 1 = dim. No effect while released — the LED follows
/// the latch state itself. The kpd driver updates this file itself on hardware
/// presses (before the input event is emitted).
static const char *const PRIVACY_LED_PATH = "/sys/devices/soc/10010000.keypad/amz_privacy/privacy_brightness";
/// WARNING: reading the sibling file power_button_state reboots the device
/// (kernel hang -> SoC watchdog reset; verified, and noted in echolocal's
/// source). Never read it.

// Gen-2 momentary-key codes not shared by the base (the latch / volume codes
// are the common INPUT_KEY_* values in esphome/components/dot/dot.h).
/// Action button: mtk-kpd reports it as KEY_HELP (100) ...
static const int INPUT_KEY_ACTION = 100;  // 0x64
/// ... but the mtk-kpd driver registers the action button with a
/// per-boot-varying keymap, so 138 (0x8a) is also observed. Accept both.
static const int INPUT_KEY_ACTION_ALT = 138;  // 0x8a

/// evdev device names as exposed by the MTK kernel. Slot 0 (the keypad)
/// carries the latch + action keys; slot 1 (gpio-keys) carries volume.
static const char *const INPUT_NAME_KEYPAD = "mtk-kpd";
static const char *const INPUT_NAME_GPIO_KEYS = "keys";

class BiscuitComponent final : public DotComponent {
 public:
  /// Points the base's privacy-latch controls at the Gen-2 amz_privacy sysfs
  /// files. Runs before DotComponent::setup() (ESPHome constructs every
  /// component before App.setup() walks them), so the base's boot latch read
  /// and ring open see the right paths.
  BiscuitComponent();

  const char *device_name() const override { return "Biscuit (Echo Dot Gen 2)"; }

  /// mtk-kpd (latch + action) then the "keys" gpio-keys device (volume).
  std::vector<std::string> input_device_names() const override;

  /// Decode one EV_KEY event (the base already filtered to EV_KEY) into a
  /// level transition on the shared pending queue. ``which`` indexes
  /// input_device_names(): 0 = keypad, 1 = gpio-keys. OS autorepeat (value 2)
  /// is dropped on purpose — a held key is one ON period, which is what
  /// ESPHome's press/release/click/multi-click triggers match against.
  void handle_key(int which, uint16_t code, uint32_t value) override;

 protected:
  // Momentary-key level tracking (touched only on the evdev thread, so no
  // lock is needed here; the pending queue itself is locked by the base).
  bool lvl_action_{false};
  bool lvl_volup_{false};
  bool lvl_voldown_{false};
};

}  // namespace esphome::biscuit
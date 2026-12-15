#include "biscuit.h"

#include <mutex>
#include <vector>

namespace esphome::biscuit {

// The latch / volume key codes and the input-event struct live in the shared
// `dot` core; pull the common ones into this namespace so the decoder below
// reads naturally. INPUT_KEY_ACTION / INPUT_KEY_ACTION_ALT are Gen-2-only and
// declared in biscuit.h.
using esphome::dot::INPUT_KEY_MUTE;
using esphome::dot::INPUT_KEY_VOLUMEDOWN;
using esphome::dot::INPUT_KEY_VOLUMEUP;
// (Pending is DotComponent's protected nested enum; it resolves through
// inheritance inside handle_key() below, so no using-declaration is needed.)

BiscuitComponent::BiscuitComponent() {
  this->privacy_state_path_ = PRIVACY_STATE_PATH;
  this->privacy_cut_path_ = PRIVACY_CUT_PATH;
  this->privacy_release_path_ = PRIVACY_RELEASE_PATH;
  this->privacy_led_path_ = PRIVACY_LED_PATH;
}

std::vector<std::string> BiscuitComponent::input_device_names() const {
  return {INPUT_NAME_KEYPAD, INPUT_NAME_GPIO_KEYS};
}

void BiscuitComponent::handle_key(int which, uint16_t code, uint32_t value) {
  const bool is_keypad = (which == 0);
  Pending p;
  bool push = false;

  if (is_keypad && code == INPUT_KEY_MUTE) {
    // Latch: finger-down edge toggles the latched position. The base's
    // latch_toggled() flips the tracked state, publishes the mute switch,
    // gates AllowMic, and schedules the settled correction read.
    if (value == 1) {
      p = Pending::LatchToggled;
      push = true;
    }
  } else if (is_keypad && (code == INPUT_KEY_ACTION || code == INPUT_KEY_ACTION_ALT)) {
    if (value == 1 && !this->lvl_action_) {
      p = Pending::ActionOn;
      push = true;
      this->lvl_action_ = true;
    } else if (value == 0 && this->lvl_action_) {
      p = Pending::ActionOff;
      push = true;
      this->lvl_action_ = false;
    }
  } else if (!is_keypad && code == INPUT_KEY_VOLUMEUP) {
    if (value == 1 && !this->lvl_volup_) {
      p = Pending::VolumeUpOn;
      push = true;
      this->lvl_volup_ = true;
    } else if (value == 0 && this->lvl_volup_) {
      p = Pending::VolumeUpOff;
      push = true;
      this->lvl_volup_ = false;
    }
  } else if (!is_keypad && code == INPUT_KEY_VOLUMEDOWN) {
    if (value == 1 && !this->lvl_voldown_) {
      p = Pending::VolumeDownOn;
      push = true;
      this->lvl_voldown_ = true;
    } else if (value == 0 && this->lvl_voldown_) {
      p = Pending::VolumeDownOff;
      push = true;
      this->lvl_voldown_ = false;
    }
  }

  if (!push)
    return;
  std::lock_guard<std::mutex> lock(this->pending_mutex_);
  this->pending_.push_back(p);
}

}  // namespace esphome::biscuit
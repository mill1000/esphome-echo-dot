#include "donut.h"

#include <mutex>
#include <vector>

#include "esphome/components/dot/common.h"

namespace esphome::donut {

using esphome::dot::INPUT_KEY_MUTE;
using esphome::dot::INPUT_KEY_VOLUMEDOWN;
using esphome::dot::INPUT_KEY_VOLUMEUP;
using esphome::dot::INPUT_KEY_ACTION;

static const char *const TAG = "donut";

DonutComponent::DonutComponent() {
  this->privacy_state_path_ = PRIVACY_STATE_PATH;
  this->privacy_enable_path_ = PRIVACY_ENABLE_PATH;
  // Donut has no software privacy disable or privacy LED brightness
}

std::vector<std::string> DonutComponent::input_device_names() const {
  return {INPUT_NAME_PRIVACY, INPUT_NAME_GPIO_KEYS};
}

bool DonutComponent::set_mute(bool enable) {
  // Donut can't disable privacy via software
  if (!enable) {
    ESP_LOGW(TAG, "Software unmute is not supported.");
    return false;
  }

  // Enable privacy mode
  bool ok = this->enable_privacy();
  if (!ok)
    ESP_LOGW(TAG, "Failed to enable privacy mode");

  // Update AllowMic in audiod service
  this->allow_mic_set(false);

  // Update OEM acebuttond muteState
  this->lipc_set_async(BUTTOND_SERVICE, BUTTOND_MUTE_PROP, MUTE_STATE_MUTED);

  return ok;
}

void DonutComponent::handle_key(int which, uint16_t code, uint32_t value) {
  const bool is_privacy = (which == 0);
  KeyEvent p;
  bool push = false;

  if (is_privacy && code == INPUT_KEY_MUTE) {
    if (value == 1) {
      p = KeyEvent::MutePress;
      push = true;
    }
  } else if (!is_privacy && code == INPUT_KEY_ACTION) {
    if (value == 1 && !this->lvl_action_) {
      p = KeyEvent::ActionPress;
      push = true;
      this->lvl_action_ = true;
    } else if (value == 0 && this->lvl_action_) {
      p = KeyEvent::ActionRelease;
      push = true;
      this->lvl_action_ = false;
    }
  } else if (!is_privacy && code == INPUT_KEY_VOLUMEUP) {
    if (value == 1 && !this->lvl_volup_) {
      p = KeyEvent::VolumeUpPress;
      push = true;
      this->lvl_volup_ = true;
    } else if (value == 0 && this->lvl_volup_) {
      p = KeyEvent::VolumeUpRelease;
      push = true;
      this->lvl_volup_ = false;
    }
  } else if (!is_privacy && code == INPUT_KEY_VOLUMEDOWN) {
    if (value == 1 && !this->lvl_voldown_) {
      p = KeyEvent::VolumeDownPress;
      push = true;
      this->lvl_voldown_ = true;
    } else if (value == 0 && this->lvl_voldown_) {
      p = KeyEvent::VolumeDownRelease;
      push = true;
      this->lvl_voldown_ = false;
    }
  }

  if (!push)
    return;

  std::lock_guard<std::mutex> lock(this->key_event_mutex_);
  this->key_events_.push_back(p);
}

}  // namespace esphome::donut
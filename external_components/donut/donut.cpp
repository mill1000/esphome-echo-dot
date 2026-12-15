#include "donut.h"

#include <mutex>
#include <vector>

#include "esphome/components/dot/common.h"

namespace esphome::donut {

using esphome::dot::INPUT_KEY_MUTE;
using esphome::dot::INPUT_KEY_VOLUMEDOWN;
using esphome::dot::INPUT_KEY_VOLUMEUP;
// (Pending is DotComponent's protected nested enum; it resolves through
// inheritance inside handle_key() below, so no using-declaration is needed.)

static const char *const TAG = "donut";

DonutComponent::DonutComponent() {
  this->privacy_state_path_ = PRIVACY_STATE_PATH;
  // Gen 3: engage-only latch + no privacy-LED sysfs. Point the base's engage
  // path at gpio-privacy/enable so the HA Mute button can latch the mic via
  // latch_engage(); release stays null (hardware-only, physical button) and
  // there is no privacy-LED sysfs to drive.
  this->privacy_cut_path_ = PRIVACY_ENABLE_PATH;
}

std::vector<std::string> DonutComponent::input_device_names() const {
  return {INPUT_NAME_PRIVACY, INPUT_NAME_GPIO_KEYS};
}

bool DonutComponent::set_mute(bool muted) {
  // Gen 3 mute is engage-only: there is no software latch release (writing 0
  // to gpio-privacy/enable returns -EINVAL), so this path only ever mutes.
  // The HA Mute button calls set_mute(true); unmute is the physical privacy
  // button (its kernel IRQ releases the latch and the base re-publishes).
  if (!muted) {
    ESP_LOGW(TAG, "set_mute(false): no software unmute on Gen 3 -- use the physical privacy button");
    return false;
  }
  // Engage the hardware latch first: that is what actually cuts the mic at the
  // AFE and lights the privacy LED (verified on the live unit). Then keep the
  // OEM-facing state in step so Fire OS / acebuttond agree: muteState (what
  // the OEM UI reads; 8 = unmuted / 9 = muted, confirmed live) and the audiod
  // capture gate.
  bool latch_ok = this->latch_engage();
  if (!latch_ok)
    ESP_LOGE(TAG, "mute: latch_engage() failed -- privacy_cut_path_ not set?");
  // Keep the OEM-facing state in step: acebuttond muteState (what the OEM UI
  // reads; 9 = muted) + the audiod capture gate. Both LIPC writes go through
  // the worker (lipc_set_async / allow_mic_set) so their fork+exec never
  // stalls the main loop -- that stall was the HA-mute -> ring lag. The worker
  // logs any failure; the hardware latch above is what actually cuts the mic.
  this->lipc_set_async(BUTTOND_SERVICE, BUTTOND_MUTE_PROP, MUTE_STATE_MUTED);
  this->allow_mic_set(false);
  return latch_ok;
}

void DonutComponent::handle_key(int which, uint16_t code, uint32_t value) {
  const bool is_privacy = (which == 0);
  Pending p;
  bool push = false;

  if (is_privacy && code == INPUT_KEY_MUTE) {
    // Latch: finger-down edge toggles the latched position. The base's
    // latch_toggled() flips the tracked state, publishes the mute switch,
    // gates AllowMic, and schedules the settled correction read.
    if (value == 1) {
      p = Pending::LatchToggled;
      push = true;
    }
  } else if (!is_privacy && code == INPUT_KEY_ACTION) {
    if (value == 1 && !this->lvl_action_) {
      p = Pending::ActionOn;
      push = true;
      this->lvl_action_ = true;
    } else if (value == 0 && this->lvl_action_) {
      p = Pending::ActionOff;
      push = true;
      this->lvl_action_ = false;
    }
  } else if (!is_privacy && code == INPUT_KEY_VOLUMEUP) {
    if (value == 1 && !this->lvl_volup_) {
      p = Pending::VolumeUpOn;
      push = true;
      this->lvl_volup_ = true;
    } else if (value == 0 && this->lvl_volup_) {
      p = Pending::VolumeUpOff;
      push = true;
      this->lvl_volup_ = false;
    }
  } else if (!is_privacy && code == INPUT_KEY_VOLUMEDOWN) {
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

}  // namespace esphome::donut
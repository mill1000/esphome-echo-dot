#include "biscuit.h"

#include <cerrno>
#include <fcntl.h>
#include <sys/epoll.h>
#include <unistd.h>

namespace esphome::biscuit {

// ---------------------------------------------------------------------------
// OEM control surfaces (LIPC + sysfs)
// ---------------------------------------------------------------------------

static int lipc_get_int(const char *service, const char *prop) {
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

static bool lipc_set(const char *service, const char *prop, int value) {
  std::string cmd =
      std::string(LIPC_SET) + " " + service + " " + prop + " " + std::to_string(value) + " >/dev/null 2>&1";
  return system(cmd.c_str()) == 0;
}

static int read_sysfs_int(const char *path) {
  FILE *f = fopen(path, "r");
  if (f == nullptr)
    return -1;
  int v = -1;
  if (fscanf(f, "%d", &v) != 1)
    v = -1;
  fclose(f);
  return v;
}

static bool sysfs_write_str(const char *path, const char *value) {
  FILE *f = fopen(path, "w");
  if (f == nullptr)
    return false;
  int ok = fprintf(f, "%s", value) >= 0;
  fclose(f);
  return ok;
}

// ---------------------------------------------------------------------------
// BiscuitComponent
// ---------------------------------------------------------------------------

void BiscuitComponent::setup() {
  this->ring_fd_ = open(RING_FRAME_PATH, O_RDWR);
  if (this->ring_fd_ < 0) {
    ESP_LOGE(TAG, "cannot open ring frame %s: %s", RING_FRAME_PATH, strerror(errno));
  }

  this->keypad_fd_ = this->open_input_device(INPUT_NAME_KEYPAD);
  this->keys_fd_ = this->open_input_device(INPUT_NAME_GPIO_KEYS);

  this->evdev_thread_ = std::thread(&BiscuitComponent::evdev_thread_main, this);

  // Track the latch from its physical state at boot; subsequent presses
  // toggle it (latch_toggled). Reconcile the audiod capture gate with the
  // latch — the daemon is the sole AllowMic writer (OEM services are
  // stopped), so boot must not leave the two disagreeing.
  this->latch_state_ = this->privacy_state_read();
  this->allow_mic_read_raw();
  this->allow_mic_set(!this->latch_state_);

  // Keys start released; publish so HA has a definitive initial state.
  if (this->action_key_ != nullptr)
    this->action_key_->publish_state(false);
  if (this->volume_up_key_ != nullptr)
    this->volume_up_key_->publish_state(false);
  if (this->volume_down_key_ != nullptr)
    this->volume_down_key_->publish_state(false);

  ESP_LOGI(TAG,
           "biscuit ready: ring fd=%d, mtk-kpd fd=%d, gpio-keys fd=%d, latch=%d, "
           "MainVolume=%d, aux_plugged=%d",
           this->ring_fd_, this->keypad_fd_, this->keys_fd_, (int) this->latch_state_, this->volume_get(),
           (int) this->aux_plugged_read());
}

void BiscuitComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "Biscuit (Echo Dot Gen 2) device layer");
  ESP_LOGCONFIG(TAG, "  Ring frame: %s (fd=%d)", RING_FRAME_PATH, this->ring_fd_);
  ESP_LOGCONFIG(TAG, "  Input devices: mtk-kpd fd=%d, gpio-keys fd=%d", this->keypad_fd_, this->keys_fd_);
  ESP_LOGCONFIG(TAG, "  Privacy latch: %s", PRIVACY_STATE_PATH);
  ESP_LOGCONFIG(TAG, "  Volume: LIPC %s MainVolume (dev form via %s)", AUDIOD_SERVICE, LIPC_SET);
}

void BiscuitComponent::loop() {
  // Latch correction read: the privacy sysfs file lags the evdev event. A few
  // seconds after a toggle, re-read once settled and adopt the file's value if
  // it disagrees with the tracked state (covers a file that was already ahead
  // at boot, or a press we missed).
  if (this->latch_correct_pending_ && millis() >= this->latch_correct_at_) {
    this->latch_correct_pending_ = false;
    bool latched = this->privacy_state_read();
    if (latched != this->latch_state_) {
      ESP_LOGI(TAG, "latch correction: file=%d tracked=%d -> adopting file", (int) latched, (int) this->latch_state_);
      this->latch_state_ = latched;
      this->allow_mic_set(!latched);
      if (this->mute_switch_ != nullptr)
        this->mute_switch_->publish_state(latched);
    }
  }

  std::vector<Pending> items;
  {
    std::lock_guard<std::mutex> lock(this->pending_mutex_);
    items.swap(this->pending_);
  }
  for (const Pending &p : items) {
    switch (p) {
      case Pending::ActionOn:
        if (this->action_key_ != nullptr)
          this->action_key_->publish_state(true);
        break;
      case Pending::ActionOff:
        if (this->action_key_ != nullptr)
          this->action_key_->publish_state(false);
        break;
      case Pending::VolumeUpOn:
        if (this->volume_up_key_ != nullptr)
          this->volume_up_key_->publish_state(true);
        break;
      case Pending::VolumeUpOff:
        if (this->volume_up_key_ != nullptr)
          this->volume_up_key_->publish_state(false);
        break;
      case Pending::VolumeDownOn:
        if (this->volume_down_key_ != nullptr)
          this->volume_down_key_->publish_state(true);
        break;
      case Pending::VolumeDownOff:
        if (this->volume_down_key_ != nullptr)
          this->volume_down_key_->publish_state(false);
        break;
      case Pending::LatchToggled:
        this->latch_toggled();
        break;
    }
  }
}

void BiscuitComponent::latch_toggled() {
  this->latch_state_ = !this->latch_state_;
  // Publish the mute switch right away
  if (this->mute_switch_ != nullptr)
    this->mute_switch_->publish_state(this->latch_state_);
  // Enable/disable the mic
  bool mic_ok = this->allow_mic_set(!this->latch_state_);
  if (!mic_ok)
    ESP_LOGE(TAG, "button mute: allow_mic_set failed -- audiod capture gate may still be open");
  // Let the privacy file settle before the correction read.
  this->latch_correct_pending_ = true;
  this->latch_correct_at_ = millis() + 3000;
}

bool BiscuitComponent::privacy_state_read() { return read_sysfs_int(PRIVACY_STATE_PATH) == 1; }

bool BiscuitComponent::aux_plugged_read() { return read_sysfs_int(ACCDET_PATH) == 1; }

int BiscuitComponent::volume_get() {
  int v = lipc_get_int(AUDIOD_SERVICE, "MainVolume");
  if (v >= 0)
    this->volume_cache_ = v;
  return v;
}

bool BiscuitComponent::volume_set(int value) {
  bool ok = lipc_set(AUDIOD_SERVICE, "MainVolume", value);
  if (ok)
    this->volume_cache_ = value;
  return ok;
}

bool BiscuitComponent::allow_mic_read() { return this->allow_mic_cache_; }

bool BiscuitComponent::allow_mic_read_raw() {
  this->allow_mic_cache_ = lipc_get_int(AUDIOD_SERVICE, "AllowMic") == 1;
  return this->allow_mic_cache_;
}

bool BiscuitComponent::allow_mic_set(bool allowed) {
  bool ok = lipc_set(AUDIOD_SERVICE, "AllowMic", allowed ? 1 : 0);
  if (ok)
    this->allow_mic_cache_ = allowed;
  return ok;
}

bool BiscuitComponent::latch_engage() {
  if (this->latch_state_)
    return true;
  // Write the mic "cut". The driver reflects the engagement in privacy_state later.
  bool ok = sysfs_write_str(PRIVACY_CUT_PATH, "1");
  this->latch_state_ = true;
  this->latch_correct_pending_ = true;
  this->latch_correct_at_ = millis() + 3000;
  return ok;
}

bool BiscuitComponent::latch_release() {
  if (!this->latch_state_)
    return true;
  // Release the mic "cut" with a 1-then-0 transition
  bool ok = sysfs_write_str(PRIVACY_RELEASE_PATH, "1");
  ok = sysfs_write_str(PRIVACY_RELEASE_PATH, "0") && ok;
  this->latch_state_ = false;
  this->latch_correct_pending_ = true;
  this->latch_correct_at_ = millis() + 3000;
  return ok;
}

bool BiscuitComponent::latch_set_brightness(int value) {
  if (value < 0)
    value = 0;
  if (value > 1)
    value = 1;
  return sysfs_write_str(PRIVACY_LED_PATH, value ? "1" : "0");
}

bool BiscuitComponent::latch_brightness_read() { return read_sysfs_int(PRIVACY_LED_PATH) == 0; }

bool BiscuitComponent::mic_muted() { return this->privacy_state_read() || !this->allow_mic_cache_; }

bool BiscuitComponent::ring_write_hex(const char *hex72) {
  if (this->ring_fd_ < 0 || strlen(hex72) != RING_SEGMENTS * 6)
    return false;
  char buf[80];
  int n = snprintf(buf, sizeof(buf), "%s\n", hex72);
  return (ssize_t) write(this->ring_fd_, buf, (size_t) n) == n;
}

int BiscuitComponent::open_input_device(const char *expected_name) {
  for (int i = 0; i < 8; i++) {
    // The class entry has no name file on this kernel; the name lives on the
    // input device node behind the "device" symlink.
    char devlink[64], resolved[512], devpath[64];
    snprintf(devlink, sizeof(devlink), "/sys/class/input/event%d/device", i);
    if (realpath(devlink, resolved) == nullptr)
      continue;
    char namepath[576];
    int n = snprintf(namepath, sizeof(namepath), "%s/name", resolved);
    if (n < 0 || (size_t) n >= sizeof(namepath))
      continue;
    FILE *f = fopen(namepath, "r");
    if (f == nullptr)
      continue;
    char name[64] = {0};
    bool match = false;
    if (fgets(name, sizeof(name), f)) {
      name[strcspn(name, "\n")] = '\0';
      match = strcmp(name, expected_name) == 0;
    }
    fclose(f);
    if (!match)
      continue;
    snprintf(devpath, sizeof(devpath), "/dev/input/event%d", i);
    int fd = open(devpath, O_RDONLY | O_NONBLOCK);
    if (fd >= 0) {
      ESP_LOGI(TAG, "bound %s -> %s (fd=%d)", expected_name, devpath, fd);
      return fd;
    }
    ESP_LOGE(TAG, "cannot open %s: %s", devpath, strerror(errno));
    return -1;
  }
  ESP_LOGW(TAG, "input device '%s' not found", expected_name);
  return -1;
}

void BiscuitComponent::evdev_thread_main() {
  const char *names[2] = {INPUT_NAME_KEYPAD, INPUT_NAME_GPIO_KEYS};
  int fds[2] = {this->keypad_fd_, this->keys_fd_};
  int epfd = epoll_create1(0);
  if (epfd < 0) {
    ESP_LOGE(TAG, "epoll_create1: %s", strerror(errno));
    return;
  }
  int bound = 0;
  for (int i = 0; i < 2; i++) {
    if (fds[i] < 0)
      continue;
    epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.u32 = (uint32_t) i;
    if (epoll_ctl(epfd, EPOLL_CTL_ADD, fds[i], &ev) == 0)
      bound++;
  }
  if (bound == 0) {
    ESP_LOGW(TAG, "no input devices bound; evdev thread idle");
    return;
  }

  static InputEvent evs[32];
  static epoll_event ready[8];
  // Level tracking per momentary key: publish transitions only. OS
  // autorepeat (value 2) is dropped on purpose — a held key is one ON
  // period from ESPHome's point of view, which is what the press/release/
  // click/multi-click triggers pattern-match against.
  bool lvl_action = false, lvl_volup = false, lvl_voldown = false;
  int idle_ticks = 0;
  while (!this->evdev_stop_) {
    int n = epoll_wait(epfd, ready, 8, 200);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      ESP_LOGE(TAG, "epoll_wait: %s", strerror(errno));
      break;
    }
    for (int i = 0; i < n; i++) {
      int which = (int) ready[i].data.u32;
      int fd = fds[which];
      if (ready[i].events & (EPOLLHUP | EPOLLERR)) {
        // The device instance this fd refers to was unregistered (the MTK
        // keypad driver re-registers late in boot) — the node we opened is
        // dead and the live one may sit at a different event index. Rebind
        // by name.
        close(fd);
        fds[which] = -1;
        int nf = this->open_input_device(names[which]);
        if (nf >= 0) {
          fds[which] = nf;
          if (which == 0)
            this->keypad_fd_ = nf;
          else
            this->keys_fd_ = nf;
          epoll_event ev{};
          ev.events = EPOLLIN;
          ev.data.u32 = (uint32_t) which;
          epoll_ctl(epfd, EPOLL_CTL_ADD, nf, &ev);
          ESP_LOGI(TAG, "rebound %s -> fd=%d", names[which], nf);
        } else {
          ESP_LOGW(TAG, "rebind of %s failed; will retry", names[which]);
        }
        continue;
      }
      ssize_t got;
      do {
        got = read(fd, evs, sizeof(evs));
      } while (got < 0 && errno == EINTR);
      if (got <= 0)
        continue;
      idle_ticks = 0;
      size_t count = (size_t) got / sizeof(InputEvent);
      for (size_t j = 0; j < count; j++) {
        const InputEvent &e = evs[j];
        if (e.type != INPUT_EV_KEY)
          continue;
        bool is_keypad = (which == 0);
        Pending p;
        bool push = false;
        if (is_keypad && e.code == INPUT_KEY_MUTE) {
          // Latch: finger-down edge toggles the latched position.
          if (e.value == 1) {
            p = Pending::LatchToggled;
            push = true;
          }
        } else if (is_keypad && (e.code == INPUT_KEY_ACTION || e.code == INPUT_KEY_ACTION_ALT)) {
          if (e.value == 1 && !lvl_action) {
            p = Pending::ActionOn;
            push = true;
            lvl_action = true;
          } else if (e.value == 0 && lvl_action) {
            p = Pending::ActionOff;
            push = true;
            lvl_action = false;
          }
        } else if (!is_keypad && e.code == INPUT_KEY_VOLUMEUP) {
          if (e.value == 1 && !lvl_volup) {
            p = Pending::VolumeUpOn;
            push = true;
            lvl_volup = true;
          } else if (e.value == 0 && lvl_volup) {
            p = Pending::VolumeUpOff;
            push = true;
            lvl_volup = false;
          }
        } else if (!is_keypad && e.code == INPUT_KEY_VOLUMEDOWN) {
          if (e.value == 1 && !lvl_voldown) {
            p = Pending::VolumeDownOn;
            push = true;
            lvl_voldown = true;
          } else if (e.value == 0 && lvl_voldown) {
            p = Pending::VolumeDownOff;
            push = true;
            lvl_voldown = false;
          }
        }
        if (!push)
          continue;
        std::lock_guard<std::mutex> lock(this->pending_mutex_);
        this->pending_.push_back(p);
      }
    }
    if (++idle_ticks >= 50) {  // 50 x 200 ms = 10 s: retry tick for failed rebinds
      idle_ticks = 0;
      for (int i = 0; i < 2; i++) {
        if (fds[i] >= 0)
          continue;
        int nf = this->open_input_device(names[i]);
        if (nf < 0)
          continue;
        fds[i] = nf;
        if (i == 0)
          this->keypad_fd_ = nf;
        else
          this->keys_fd_ = nf;
        epoll_event ev{};
        ev.events = EPOLLIN;
        ev.data.u32 = (uint32_t) i;
        epoll_ctl(epfd, EPOLL_CTL_ADD, nf, &ev);
        ESP_LOGI(TAG, "bound (late) %s -> fd=%d", names[i], nf);
      }
    }
  }
  close(epfd);
}

// ---------------------------------------------------------------------------
// BiscuitRingLight
// ---------------------------------------------------------------------------

void BiscuitRingLight::setup() {
  // One 3-byte RGB slot per segment, then one effect-data byte per segment
  // (ESPHOME's addressable-light effect bookkeeping, e.g. twinkle).
  this->buffer_.assign((size_t) RING_SEGMENTS * 4, 0);
  this->internal_accessor_.color_data = this->buffer_.data();
  this->internal_accessor_.effect_data = this->buffer_.data() + (size_t) RING_SEGMENTS * 3;
  this->accessor_ = &this->internal_accessor_;
}

void BiscuitRingLight::clear_effect_data() { this->internal_accessor_.clear_effect_data(RING_SEGMENTS); }

void BiscuitRingLight::write_state(light::LightState *state) {
  // Latch the whole ring as one frame: 12 segments x #RRGGBB + newline.
  // The raw levels are what the correction chain (brightness + gamma)
  // produced — exactly what the IS31FL3236 wants.
  char hex[RING_SEGMENTS * 6 + 1];
  char *p = hex;
  for (int i = 0; i < RING_SEGMENTS; i++) {
    const Color c = this->get(i).get_raw();
    p += snprintf(p, 7, "%02x%02x%02x", c.red, c.green, c.blue);
  }
  if (this->controller_ != nullptr)
    this->controller_->ring_write_hex(hex);
  this->mark_shown_();
}

// ---------------------------------------------------------------------------
// BiscuitMuteSwitch
// ---------------------------------------------------------------------------

void BiscuitMuteSwitch::setup() {
  bool state = this->controller_ != nullptr && this->controller_->privacy_state_read();
  this->publish_state(state);
}

void BiscuitMuteSwitch::write_state(bool state) {
  // HA -> device: drive the hardware privacy latch itself (software
  // cut/release), so the latch LED and the device's own state machine
  // agree; follow with the audiod capture gate.
  if (this->controller_ == nullptr)
    return;
  // Engage/release only: the LED intensity follows the brightness switch
  // (the driver's file), same as on a physical press — never stomped here.
  bool ok;
  if (state)
    ok = this->controller_->latch_engage();
  else
    ok = this->controller_->latch_release();
  // Publish the mute switch state immediately
  if (ok)
    this->publish_state(state);

  // Enable/disable the mic
  bool mic_ok = this->controller_->allow_mic_set(!state);
  if (!mic_ok)
    ESP_LOGE(TAG, "HA mute %d: allow_mic_set(%d) failed -- ring lit but audiod capture gate may still be open",
             (int) state, (int) !state);
}

// ---------------------------------------------------------------------------
// BiscuitPrivacyLedBrightness
// ---------------------------------------------------------------------------

void BiscuitPrivacyLedBrightness::setup() {
  bool bright = this->controller_ != nullptr && this->controller_->latch_brightness_read();
  this->publish_state(bright);
}

void BiscuitPrivacyLedBrightness::write_state(bool state) {
  // HA -> device: set the latch LED intensity (full/dim). publish_state
  // dedupes, so the resync poll below can publish unconditionally.
  if (this->controller_ == nullptr)
    return;
  if (this->controller_->latch_set_brightness(state ? 0 : 1))
    this->publish_state(state);
}

void BiscuitPrivacyLedBrightness::loop() {
  if (this->controller_ == nullptr)
    return;
  uint32_t now = millis();
  if (now < this->next_poll_)
    return;
  this->next_poll_ = now + this->update_interval_;
  // Re-sync: the kpd driver rewrites the file on hardware latch presses.
  this->publish_state(this->controller_->latch_brightness_read());
}

// ---------------------------------------------------------------------------
// BiscuitAuxSensor
// ---------------------------------------------------------------------------

void BiscuitAuxSensor::loop() {
  if (this->controller_ == nullptr)
    return;
  uint32_t now = millis();
  if (now < this->next_poll_)
    return;
  this->next_poll_ = now + this->update_interval_;
  this->publish_state(this->controller_->aux_plugged_read());
}

// ---------------------------------------------------------------------------
// BiscuitPrivacySensor
// ---------------------------------------------------------------------------

void BiscuitPrivacySensor::setup() {
  if (this->controller_ == nullptr)
    return;
  // Read the initial state
  this->publish_initial_state(this->controller_->privacy_state_read());
}

void BiscuitPrivacySensor::loop() {
  if (this->controller_ == nullptr)
    return;
  uint32_t now = millis();
  if (now < this->next_poll_)
    return;
  this->next_poll_ = now + this->update_interval_;
  this->publish_state(this->controller_->privacy_state_read());
}

}  // namespace esphome::biscuit

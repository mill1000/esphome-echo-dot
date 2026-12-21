#include "dot.h"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/epoll.h>
#include <unistd.h>

namespace esphome::dot {

static const char *const TAG = "dot";

// ---------------------------------------------------------------------------
// DotComponent
// ---------------------------------------------------------------------------

void DotComponent::setup() {
  // Open the LED-ring frame file. The path is the one per-device fact supplied
  // by YAML (``frame_path``); the fd is owned here so the ring light never
  // touches the path itself.
  if (!this->frame_path_.empty()) {
    this->ring_fd_ = open(this->frame_path_.c_str(), O_RDWR);
    if (this->ring_fd_ < 0) {
      ESP_LOGE(TAG, "cannot open ring frame '%s': %s", this->frame_path_.c_str(), strerror(errno));
    }
  } else {
    ESP_LOGE(TAG, "no ring frame_path set; LED ring disabled");
  }

  // Open the device's input devices (names supplied by the subclass).
  auto names = this->input_device_names();
  this->input_fds_.clear();
  for (const auto &n : names)
    this->input_fds_.push_back(this->open_input_device(n.c_str()));

  this->evdev_thread_ = std::thread(&DotComponent::evdev_thread_main, this);

  // LIPC worker: runs the mute-path lipc-set-prop fork+exec off the main loop
  // (see lipc_set_async). Started before the boot-time allow_mic_set below so
  // the queued write has a consumer from the first tick.
  this->lipc_thread_ = std::thread(&DotComponent::lipc_worker_main, this);

  // LED-ring writer: drains ring_queue_ into the IS31FL3236 sysfs node off
  // the main loop (see ring_write_hex). The fd is already open above; frames
  // queued before the thread starts are simply drained once it runs.
  this->ring_thread_ = std::thread(&DotComponent::ring_worker_main, this);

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

  ESP_LOGI(TAG, "%s ready: ring fd=%d, latch=%d, MainVolume=%d, aux_plugged=%d", this->device_name(), this->ring_fd_,
           (int) this->latch_state_, this->volume_get(), (int) this->aux_plugged_read());
}

void DotComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "%s", this->device_name());
  ESP_LOGCONFIG(TAG, "  Ring frame: %s (fd=%d)", this->frame_path_.c_str(), this->ring_fd_);
  ESP_LOGCONFIG(TAG, "  Input devices: %d bound", (int) this->input_fds_.size());
  if (this->privacy_state_path_ != nullptr)
    ESP_LOGCONFIG(TAG, "  Privacy latch: %s", this->privacy_state_path_);
  ESP_LOGCONFIG(TAG, "  Volume: LIPC %s MainVolume (dev form via %s)", AUDIOD_SERVICE, LIPC_SET);
}

void DotComponent::loop() {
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

  // Process each key event
  std::vector<KeyEvent> events;
  {
    std::lock_guard<std::mutex> lock(this->key_event_mutex_);
    events.swap(this->key_events_);
  }
  for (const KeyEvent &p : events) {
    switch (p) {
      case KeyEvent::ActionPress:
        if (this->action_key_ != nullptr)
          this->action_key_->publish_state(true);
        break;

      case KeyEvent::ActionRelease:
        if (this->action_key_ != nullptr)
          this->action_key_->publish_state(false);
        break;

      case KeyEvent::VolumeUpPress:
        if (this->volume_up_key_ != nullptr)
          this->volume_up_key_->publish_state(true);
        break;

      case KeyEvent::VolumeUpRelease:
        if (this->volume_up_key_ != nullptr)
          this->volume_up_key_->publish_state(false);
        break;

      case KeyEvent::VolumeDownPress:
        if (this->volume_down_key_ != nullptr)
          this->volume_down_key_->publish_state(true);
        break;

      case KeyEvent::VolumeDownRelease:
        if (this->volume_down_key_ != nullptr)
          this->volume_down_key_->publish_state(false);
        break;

      case KeyEvent::MutePress:
        this->latch_toggled();
        break;
    }
  }
}

bool DotComponent::ring_write_hex(const char *hex72) {
  if (this->ring_fd_ < 0 || strlen(hex72) != RING_SEGMENTS * 6)
    return false;
  char buf[RING_SEGMENTS * 6 + 2];
  int n = snprintf(buf, sizeof(buf), "%s\n", hex72);
  {
    std::lock_guard<std::mutex> lock(this->ring_mu_);
    if (static_cast<int>(this->ring_queue_.size()) >= RING_QUEUE_MAX)
      this->ring_queue_.pop_front();  // writer falling behind: latest wins
    this->ring_queue_.emplace_back(buf, static_cast<size_t>(n));
  }
  this->ring_cv_.notify_one();
  return true;
}

void DotComponent::ring_worker_main() {
  while (true) {
    std::string frame;
    {
      std::unique_lock<std::mutex> lock(this->ring_mu_);
      this->ring_cv_.wait(lock, [this] { return !this->ring_queue_.empty() || this->ring_stop_; });
      if (this->ring_stop_ && this->ring_queue_.empty())
        break;
      frame = std::move(this->ring_queue_.front());
      this->ring_queue_.pop_front();
    }
    const ssize_t rc = write(this->ring_fd_, frame.data(), frame.size());
    if (rc != static_cast<ssize_t>(frame.size())) {
      if (!this->ring_write_error_logged_) {
        this->ring_write_error_logged_ = true;
        ESP_LOGW(TAG, "ring frame write failed: %s", strerror(errno));
      }
    } else {
      this->ring_write_error_logged_ = false;
    }
  }
}

void DotComponent::latch_toggled() {
  this->latch_state_ = !this->latch_state_;
  // Publish the mute switch right away.
  if (this->mute_switch_ != nullptr)
    this->mute_switch_->publish_state(this->latch_state_);
  // Enable/disable the mic.
  bool mic_ok = this->allow_mic_set(!this->latch_state_);
  if (!mic_ok)
    ESP_LOGE(TAG, "button mute: allow_mic_set failed -- audiod capture gate may still be open");
  // Let the privacy file settle before the correction read.
  this->latch_correct_pending_ = true;
  this->latch_correct_at_ = millis() + 3000;
}

bool DotComponent::privacy_state_read() {
  if (this->privacy_state_path_ == nullptr)
    return false;
  return read_sysfs_int(this->privacy_state_path_) == 1;
}

bool DotComponent::aux_plugged_read() { return read_sysfs_int(ACCDET_PATH) == 1; }

int DotComponent::volume_get() {
  int v = audiod_volume_get();
  if (v >= 0)
    this->volume_cache_ = v;
  return v;
}

bool DotComponent::volume_set(int value) {
  bool ok = audiod_volume_set(value);
  if (ok)
    this->volume_cache_ = value;
  return ok;
}

bool DotComponent::allow_mic_read() { return this->allow_mic_cache_; }

bool DotComponent::allow_mic_read_raw() {
  this->allow_mic_cache_ = lipc_get_int(AUDIOD_SERVICE, "AllowMic") == 1;
  return this->allow_mic_cache_;
}

bool DotComponent::allow_mic_set(bool allowed) {
  // Optimistic cache update; the LIPC write itself is queued to the worker
  // (lipc_set_async) so its fork+exec never stalls the main loop -- that stall
  // was the HA-mute -> ring lag. Always returns true; the worker logs failures.
  // The hardware privacy latch is what actually cuts the mic at the AFE, so a
  // transient AllowMic write failure cannot leave the mic open.
  this->allow_mic_cache_ = allowed;
  this->lipc_set_async(AUDIOD_SERVICE, "AllowMic", allowed ? 1 : 0);
  return true;
}

bool DotComponent::mic_muted() { return this->privacy_state_read() || !this->allow_mic_cache_; }

// Default (biscuit-shaped) privacy-latch control: sysfs cut/release on the
// paths the subclass supplies. Devices whose latch is not software-releasable
// (donut) override these / set_mute().
bool DotComponent::set_mute(bool muted) {
  bool ok = muted ? this->latch_engage() : this->latch_release();
  bool mic_ok = this->allow_mic_set(!muted);
  if (!mic_ok)
    ESP_LOGE(TAG, "mute %d: allow_mic_set(%d) failed -- audiod capture gate may still be open", (int) muted,
             (int) !muted);
  return ok;
}

bool DotComponent::latch_engage() {
  if (this->privacy_cut_path_ == nullptr)
    return false;
  // Decide from the hardware, not the tracked flag. latch_state_ can lag the
  // physical latch (the 3 s correction read and a MutePress event race in
  // loop()), and trusting a stale "already latched" would skip the sysfs write
  // -- the HA mute would silently do nothing. privacy_state_read() is a cheap
  // sysfs read (no fork), safe on the main loop.
  if (this->privacy_state_read()) {
    this->latch_state_ = true;  // resync tracking to the hardware
    return true;
  }
  bool ok = sysfs_write_str(this->privacy_cut_path_, "1");
  this->latch_state_ = true;
  this->latch_correct_pending_ = true;
  this->latch_correct_at_ = millis() + 3000;
  return ok;
}

bool DotComponent::latch_release() {
  if (this->privacy_release_path_ == nullptr)
    return false;
  // See latch_engage(): decide from the hardware, not the tracked flag, so a
  // stale latch_state_ cannot skip releasing an actually-engaged latch.
  if (!this->privacy_state_read()) {
    this->latch_state_ = false;  // resync tracking to the hardware
    return true;
  }
  bool ok = sysfs_write_str(this->privacy_release_path_, "1");
  ok = sysfs_write_str(this->privacy_release_path_, "0") && ok;
  this->latch_state_ = false;
  this->latch_correct_pending_ = true;
  this->latch_correct_at_ = millis() + 3000;
  return ok;
}

bool DotComponent::latch_set_brightness(int value) {
  if (this->privacy_led_path_ == nullptr)
    return false;
  if (value < 0)
    value = 0;
  if (value > 1)
    value = 1;
  return sysfs_write_str(this->privacy_led_path_, value ? "1" : "0");
}

bool DotComponent::latch_brightness_read() {
  if (this->privacy_led_path_ == nullptr)
    return true;  // no LED file: report "full" so the switch reads sensibly
  return read_sysfs_int(this->privacy_led_path_) == 0;
}

int DotComponent::open_input_device(const char *expected_name) {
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

void DotComponent::evdev_thread_main() {
  auto names = this->input_device_names();
  int epfd = epoll_create1(0);
  if (epfd < 0) {
    ESP_LOGE(TAG, "epoll_create1: %s", strerror(errno));
    return;
  }
  int bound = 0;
  for (size_t i = 0; i < this->input_fds_.size(); i++) {
    int fd = this->input_fds_[i];
    if (fd < 0)
      continue;
    epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.u32 = (uint32_t) i;
    if (epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev) == 0)
      bound++;
  }
  if (bound == 0)
    ESP_LOGW(TAG, "no input devices bound yet; evdev thread will keep retrying");

  static InputEvent evs[32];
  static epoll_event ready[8];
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
      if (which < 0 || (size_t) which >= this->input_fds_.size())
        continue;
      int fd = this->input_fds_[which];
      if (ready[i].events & (EPOLLHUP | EPOLLERR)) {
        // The device instance this fd refers to was unregistered (the MTK
        // keypad driver re-registers late in boot) — the node we opened is
        // dead and the live one may sit at a different event index. Rebind
        // by name.
        close(fd);
        this->input_fds_[which] = -1;
        int nf = this->open_input_device(names[which].c_str());
        if (nf >= 0) {
          this->input_fds_[which] = nf;
          epoll_event ev{};
          ev.events = EPOLLIN;
          ev.data.u32 = (uint32_t) which;
          epoll_ctl(epfd, EPOLL_CTL_ADD, nf, &ev);
          ESP_LOGI(TAG, "rebound %s -> fd=%d", names[which].c_str(), nf);
        } else {
          ESP_LOGW(TAG, "rebind of %s failed; will retry", names[which].c_str());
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
        // Level tracking + key-code decoding live in the subclass; it pushes
        // any resulting transition onto the shared pending queue.
        this->handle_key(which, e.code, e.value);
      }
    }
    if (++idle_ticks >= 50) {  // 50 x 200 ms = 10 s: retry tick for failed opens/rebinds
      idle_ticks = 0;
      for (size_t i = 0; i < this->input_fds_.size(); i++) {
        if (this->input_fds_[i] >= 0)
          continue;
        int nf = this->open_input_device(names[i].c_str());
        if (nf < 0)
          continue;
        this->input_fds_[i] = nf;
        epoll_event ev{};
        ev.events = EPOLLIN;
        ev.data.u32 = (uint32_t) i;
        epoll_ctl(epfd, EPOLL_CTL_ADD, nf, &ev);
        ESP_LOGI(TAG, "bound (late) %s -> fd=%d", names[i].c_str(), nf);
      }
    }
  }
  close(epfd);
}

// ---------------------------------------------------------------------------
// Async LIPC worker
// ---------------------------------------------------------------------------

void DotComponent::lipc_worker_main() {
  while (!this->lipc_stop_.load()) {
    std::string cmd;
    {
      std::unique_lock<std::mutex> lock(this->lipc_mutex_);
      this->lipc_cv_.wait(lock, [this] { return this->lipc_stop_.load() || !this->lipc_queue_.empty(); });
      if (this->lipc_stop_.load() && this->lipc_queue_.empty())
        break;
      cmd = this->lipc_queue_.front();
      this->lipc_queue_.pop_front();
    }
    // system() blocks *this worker*, not the ESPHome loop -- that is the point.
    // Logging off-loop follows the evdev thread's precedent. A failed write is
    // a state-sync nit, not an open mic: the hardware latch already cut it.
    if (system(cmd.c_str()) != 0)
      ESP_LOGE(TAG, "async LIPC failed: %s", cmd.c_str());
  }
}

void DotComponent::lipc_set_async(const char *service, const char *prop, int value) {
  std::string cmd =
      std::string(LIPC_SET) + " " + service + " " + prop + " " + std::to_string(value) + " >/dev/null 2>&1";
  {
    std::lock_guard<std::mutex> lock(this->lipc_mutex_);
    this->lipc_queue_.push_back(cmd);
  }
  this->lipc_cv_.notify_one();
}

// ---------------------------------------------------------------------------
// DotRingLight
// ---------------------------------------------------------------------------

void DotRingLight::setup() {
  // One 3-byte RGB slot per segment, then one effect-data byte per segment
  // (ESPHome's addressable-light effect bookkeeping, e.g. twinkle).
  this->buffer_.assign(static_cast<size_t>(RING_SEGMENTS) * 4, 0);
  this->internal_accessor_.color_data = this->buffer_.data();
  this->internal_accessor_.effect_data = this->buffer_.data() + static_cast<size_t>(RING_SEGMENTS) * 3;
  this->accessor_ = &this->internal_accessor_;
}

void DotRingLight::dump_config() {
  ESP_LOGCONFIG(TAG, "LED Ring (IS31FL3236)");
  ESP_LOGCONFIG(TAG, "  Segments: %d", RING_SEGMENTS);
}

void DotRingLight::clear_effect_data() { this->internal_accessor_.clear_effect_data(RING_SEGMENTS); }

void DotRingLight::write_state(light::LightState *state) {
  // Latch the whole ring as one frame: 12 segments x #RRGGBB + newline.
  // The raw levels are what the correction chain (brightness + gamma)
  // produced — exactly what the IS31FL3236 wants. The device controller owns
  // the fd and appends the newline.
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
// DotMuteSwitch
// ---------------------------------------------------------------------------

void DotMuteSwitch::setup() {
  bool state = this->controller_ != nullptr && this->controller_->privacy_state_read();
  this->publish_state(state);
}

void DotMuteSwitch::write_state(bool state) {
  // HA -> device: hand the write to the device's set_mute() (biscuit drives
  // the hardware privacy latch cut/release + capture gate; donut engages the
  // latch and keeps acebuttond + the capture gate in step). publish_state
  // dedupes, so the resync poll can publish freely.
  if (this->controller_ == nullptr)
    return;
  if (this->controller_->set_mute(state))
    this->publish_state(state);
}

// ---------------------------------------------------------------------------
// DotMuteButton
// ---------------------------------------------------------------------------

void DotMuteButton::press_action() {
  if (this->controller_ == nullptr)
    return;
  // One-shot mute: engage the privacy latch. Gen 3's latch is engage-only in
  // software (release is hardware-only via the physical button), so there is
  // no press-again-to-unmute behaviour here.
  this->controller_->set_mute(true);
}

// ---------------------------------------------------------------------------
// DotPrivacyLedBrightness
// ---------------------------------------------------------------------------

void DotPrivacyLedBrightness::setup() {
  bool bright = this->controller_ != nullptr && this->controller_->latch_brightness_read();
  this->publish_state(bright);
}

void DotPrivacyLedBrightness::write_state(bool state) {
  if (this->controller_ == nullptr)
    return;
  if (this->controller_->latch_set_brightness(state ? 0 : 1))
    this->publish_state(state);
}

void DotPrivacyLedBrightness::loop() {
  if (this->controller_ == nullptr)
    return;
  uint32_t now = millis();
  if (now < this->next_poll_)
    return;
  this->next_poll_ = now + this->update_interval_;
  // Re-sync: the driver rewrites the file on hardware latch presses.
  this->publish_state(this->controller_->latch_brightness_read());
}

// ---------------------------------------------------------------------------
// DotAuxSensor
// ---------------------------------------------------------------------------

void DotAuxSensor::loop() {
  if (this->controller_ == nullptr)
    return;
  uint32_t now = millis();
  if (now < this->next_poll_)
    return;
  this->next_poll_ = now + this->update_interval_;
  this->publish_state(this->controller_->aux_plugged_read());
}

// ---------------------------------------------------------------------------
// DotPrivacySensor
// ---------------------------------------------------------------------------

void DotPrivacySensor::setup() {
  if (this->controller_ == nullptr)
    return;
  this->publish_initial_state(this->controller_->privacy_state_read());
}

void DotPrivacySensor::loop() {
  if (this->controller_ == nullptr)
    return;
  uint32_t now = millis();
  if (now < this->next_poll_)
    return;
  this->next_poll_ = now + this->update_interval_;
  this->publish_state(this->controller_->privacy_state_read());
}

}  // namespace esphome::dot
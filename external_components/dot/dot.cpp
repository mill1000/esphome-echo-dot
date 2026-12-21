#include "dot.h"
#include "dot_audio.h"

#include <cerrno>
#include <cstring>
#include <format>
#include <fcntl.h>
#include <sys/epoll.h>
#include <unistd.h>

namespace esphome::dot {

static const char *const TAG = "dot";

// ---------------------------------------------------------------------------
// DotComponent
// ---------------------------------------------------------------------------

void DotComponent::setup() {
  // Open the LED ring frame path file
  if (this->ring_frame_path_.empty()) {
    ESP_LOGE(TAG, "No LED ring frame path set. LED ring light disabled.");
  } else {
    this->ring_fd_ = open(this->ring_frame_path_.c_str(), O_RDWR);
    if (this->ring_fd_ < 0) {
      ESP_LOGE(TAG, "Failed to open LED ring frame path '%s': %s", this->ring_frame_path_.c_str(), strerror(errno));
    }
  }

  // Open the input devices
  auto names = this->input_device_names();
  this->input_fds_.clear();
  for (const auto &n : names)
    this->input_fds_.push_back(this->open_input_device(n.c_str()));

  // Create a thread to monitor input events
  this->evdev_thread_ = std::thread(&DotComponent::evdev_thread_main, this);

  // Start the async LIPC thread
  Lipc::start_thread();

  // Create a thread for async LED ring writes
  this->ring_thread_ = std::thread(&DotComponent::ring_thread_main, this);

  // Get the current privacy (hardware mute) and software mute states
  this->mute_state_ = this->get_privacy_state();
  this->allow_mic_read_raw();
  this->allow_mic_set(!this->mute_state_);

  // Publish initial values for button binary sensors
  if (this->action_key_binary_sensor_ != nullptr)
    this->action_key_binary_sensor_->publish_state(false);

  if (this->volume_up_key_binary_sensor_ != nullptr)
    this->volume_up_key_binary_sensor_->publish_state(false);

  if (this->volume_down_key_binary_sensor_ != nullptr)
    this->volume_down_key_binary_sensor_->publish_state(false);

  // Initialize the OEM audio pipeline
  if (!this->audio_init()) {
    this->mark_failed();
    return;
  }

  ESP_LOGI(TAG, "%s ready: ring fd=%d, latch=%d, MainVolume=%d, aux_plugged=%d", this->device_name(), this->ring_fd_,
           (int) this->mute_state_, this->get_volume(), (int) this->aux_plugged_read());
}

void DotComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "%s", this->device_name());
  ESP_LOGCONFIG(TAG, "  Ring frame: %s (fd=%d)", this->ring_frame_path_.c_str(), this->ring_fd_);
  ESP_LOGCONFIG(TAG, "  Input devices: %d bound", (int) this->input_fds_.size());
  if (this->privacy_state_path_ != nullptr)
    ESP_LOGCONFIG(TAG, "  Privacy latch: %s", this->privacy_state_path_);

  this->audio_dump_config();
}

void DotComponent::loop() {
  // Latch correction read: the privacy sysfs file lags the evdev event. A few
  // seconds after a toggle, re-read once settled and adopt the file's value if
  // it disagrees with the tracked state (covers a file that was already ahead
  // at boot, or a press we missed).
  if (this->mute_state_correct_pending_ && millis() >= this->mute_state_correct_at_) {
    this->mute_state_correct_pending_ = false;
    bool latched = this->get_privacy_state();
    if (latched != this->mute_state_) {
      ESP_LOGI(TAG, "latch correction: file=%d tracked=%d -> adopting file", (int) latched, (int) this->mute_state_);
      this->mute_state_ = latched;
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
        if (this->action_key_binary_sensor_ != nullptr)
          this->action_key_binary_sensor_->publish_state(true);
        break;

      case KeyEvent::ActionRelease:
        if (this->action_key_binary_sensor_ != nullptr)
          this->action_key_binary_sensor_->publish_state(false);
        break;

      case KeyEvent::VolumeUpPress:
        if (this->volume_up_key_binary_sensor_ != nullptr)
          this->volume_up_key_binary_sensor_->publish_state(true);
        break;

      case KeyEvent::VolumeUpRelease:
        if (this->volume_up_key_binary_sensor_ != nullptr)
          this->volume_up_key_binary_sensor_->publish_state(false);
        break;

      case KeyEvent::VolumeDownPress:
        if (this->volume_down_key_binary_sensor_ != nullptr)
          this->volume_down_key_binary_sensor_->publish_state(true);
        break;

      case KeyEvent::VolumeDownRelease:
        if (this->volume_down_key_binary_sensor_ != nullptr)
          this->volume_down_key_binary_sensor_->publish_state(false);
        break;

      case KeyEvent::MutePress:
        this->on_mute_pressed();
        break;
    }
  }
}

void DotComponent::on_mute_pressed() {
  // Switch mute state
  this->mute_state_ = !this->mute_state_;

  // Publish the updated mute switch
  if (this->mute_switch_ != nullptr)
    this->mute_switch_->publish_state(this->mute_state_);

  // Enable/disable the mic.
  bool mic_ok = this->allow_mic_set(!this->mute_state_);
  if (!mic_ok)
    ESP_LOGE(TAG, "button mute: allow_mic_set failed -- audiod capture gate may still be open");

  // Arm mute state resolution
  this->mute_state_correct_pending_ = true;
  this->mute_state_correct_at_ = millis() + 3000;
}

bool DotComponent::get_privacy_state() {
  if (this->privacy_state_path_ == nullptr)
    return false;

  return Sysfs::read_int(this->privacy_state_path_) == 1;
}

bool DotComponent::enable_privacy() {
  if (this->privacy_enable_path_ == nullptr)
    return false;

  // Check the current privacy state, and update local state if already enabled
  if (this->get_privacy_state()) {
    this->mute_state_ = true;
    return true;
  }

  // Enable privacy via sysfs
  bool ok = Sysfs::write_str(this->privacy_enable_path_, "1");

  // Set local state and arm state resolution
  this->mute_state_ = true;
  this->mute_state_correct_pending_ = true;
  this->mute_state_correct_at_ = millis() + 3000;

  return ok;
}

bool DotComponent::disable_privacy() {
  if (this->privacy_disable_path_ == nullptr)
    return false;

  // Check the current privacy state, and update local state if already disabled
  if (!this->get_privacy_state()) {
    this->mute_state_ = false;
    return true;
  }

  // Disable privacy via sysfs
  bool ok = Sysfs::write_str(this->privacy_disable_path_, "1");
  ok = Sysfs::write_str(this->privacy_disable_path_, "0") && ok;

  // Set local state and arm state resolution
  this->mute_state_ = false;
  this->mute_state_correct_pending_ = true;
  this->mute_state_correct_at_ = millis() + 3000;

  return ok;
}

bool DotComponent::set_privacy_led_brightness(int value) {
  if (this->privacy_led_path_ == nullptr)
    return false;

  if (value < 0)
    value = 0;
  if (value > 1)
    value = 1;

  return Sysfs::write_str(this->privacy_led_path_, value ? "1" : "0");
}

bool DotComponent::get_privacy_led_brightness() {
  if (this->privacy_led_path_ == nullptr)
    return true;

  return Sysfs::read_int(this->privacy_led_path_) == 0;
}

bool DotComponent::aux_plugged_read() { return Sysfs::read_int(ACCDET_PATH) == 1; }

bool DotComponent::allow_mic_read_raw() {
  this->allow_mic_cache_ = Lipc::get_int(Lipc::AUDIOD_SERVICE, Lipc::AUDIOD_ALLOW_MIC) == 1;
  return this->allow_mic_cache_;
}

bool DotComponent::allow_mic_set(bool allowed) {
  // Optimistic cache update; the LIPC write itself is queued to the Lipc worker
  // (Lipc::set) so its fork+exec never stalls the main loop -- that stall was
  // the HA-mute -> ring lag. Always returns true; the worker logs failures.
  // The hardware privacy latch is what actually cuts the mic at the AFE, so a
  // transient AllowMic write failure cannot leave the mic open.
  this->allow_mic_cache_ = allowed;
  Lipc::set(Lipc::AUDIOD_SERVICE, Lipc::AUDIOD_ALLOW_MIC, allowed ? 1 : 0);
  return true;
}

bool DotComponent::mic_muted() { return this->get_privacy_state() || !this->allow_mic_cache_; }

// ---------------------------------------------------------------------------
// evdev input thread
// ---------------------------------------------------------------------------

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
  struct InputEvent {
    int32_t tv_sec;
    int32_t tv_usec;
    uint16_t type;
    uint16_t code;
    uint32_t value;
  };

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
// LIPC
// ---------------------------------------------------------------------------

void Lipc::start_thread() {
  if (worker_thread_.joinable())
    return;

  // Start thread
  worker_thread_ = std::thread(&Lipc::worker_main);
}

void Lipc::worker_main() {
  while (true) {
    // Get command
    std::string cmd;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      cv_.wait(lock, [] { return !queue_.empty(); });
      cmd = std::move(queue_.front());
      queue_.pop_front();
    }

    // Issue command via system() call
    if (system(cmd.c_str()) != 0)
      ESP_LOGE(TAG, "async LIPC failed: %s", cmd.c_str());
  }
}

void Lipc::set(const char *service, const char *prop, int value) {
  // Construct LIPC set command
  std::string cmd = std::format("{} {} {} {} >/dev/null 2>&1", LIPC_SET, service, prop, value);

  // Queue for execution by LIPC thread
  {
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.push_back(std::move(cmd));
  }

  cv_.notify_one();
}

int Lipc::get_int(const char *service, const char *prop) {
  // Construct LIPC get command
  std::string cmd = std::format("{} {} {} 2>/dev/null", LIPC_GET, service, prop);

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

// ---------------------------------------------------------------------------
// LED ring thread
// ---------------------------------------------------------------------------

bool DotComponent::ring_write_frame(const char *hex72) {
  if (this->ring_fd_ < 0 || strlen(hex72) != RING_SEGMENTS * 6)
    return false;

  // Queue frame for consumption by ring thread
  char buf[RING_SEGMENTS * 6 + 2];
  int n = snprintf(buf, sizeof(buf), "%s\n", hex72);
  {
    std::lock_guard<std::mutex> lock(this->ring_mu_);

    if (static_cast<int>(this->ring_queue_.size()) >= RING_QUEUE_MAX)
      this->ring_queue_.pop_front();

    this->ring_queue_.emplace_back(buf, static_cast<size_t>(n));
  }

  this->ring_cv_.notify_one();

  return true;
}

void DotComponent::ring_thread_main() {
  static bool error_logged = false;

  while (true) {
    // Get frame from queue
    std::string frame;
    {
      std::unique_lock<std::mutex> lock(this->ring_mu_);
      this->ring_cv_.wait(lock, [this] { return !this->ring_queue_.empty() || this->ring_stop_; });

      if (this->ring_stop_ && this->ring_queue_.empty())
        break;

      frame = std::move(this->ring_queue_.front());
      this->ring_queue_.pop_front();
    }

    // Write frame to ring file
    const ssize_t rc = write(this->ring_fd_, frame.data(), frame.size());
    if (rc == static_cast<ssize_t>(frame.size())) {
      error_logged = false;
      continue;
    }

    // Log failing writes only once
    if (!error_logged) {
      ESP_LOGW(TAG, "Failed to write LED ring frame: %s", strerror(errno));
      error_logged = true;
    }
  }
}

// ---------------------------------------------------------------------------
// DotRingLight
// ---------------------------------------------------------------------------

void DotRingLight::setup() {
  // One 3-byte RGB slot per segment, then one effect-data byte per segment
  this->buffer_.assign(static_cast<size_t>(RING_SEGMENTS) * 4, 0);
  this->internal_accessor_.color_data = this->buffer_.data();
  this->internal_accessor_.effect_data = this->buffer_.data() + static_cast<size_t>(RING_SEGMENTS) * 3;
  this->accessor_ = &this->internal_accessor_;
}

void DotRingLight::dump_config() {
  ESP_LOGCONFIG(TAG, "LED Ring");
  ESP_LOGCONFIG(TAG, "  Segments: %d", RING_SEGMENTS);
}

void DotRingLight::clear_effect_data() { this->internal_accessor_.clear_effect_data(RING_SEGMENTS); }

void DotRingLight::write_state(light::LightState *state) {
  if (this->parent_ == nullptr)
    return;

  // Write the color into each of the segment as RRGGBB
  char hex[RING_SEGMENTS * 6 + 1];
  char *p = hex;
  for (int i = 0; i < RING_SEGMENTS; i++) {
    const Color c = this->get(i).get_raw();
    p += snprintf(p, 7, "%02x%02x%02x", c.red, c.green, c.blue);
  }

  this->parent_->ring_write_frame(hex);

  this->mark_shown_();
}

// ---------------------------------------------------------------------------
// DotMuteSwitch
// ---------------------------------------------------------------------------

void DotMuteSwitch::setup() {
  if (this->parent_ == nullptr)
    return;

  // Publish initial state
  this->publish_state(this->parent_->get_privacy_state());
}

void DotMuteSwitch::write_state(bool state) {
  if (this->parent_ == nullptr)
    return;

  // Set mute on device
  if (this->parent_->set_mute(state))
    this->publish_state(state);
}

// ---------------------------------------------------------------------------
// DotMuteButton
// ---------------------------------------------------------------------------

void DotMuteButton::press_action() {
  if (this->parent_ == nullptr)
    return;

  // Enable mute
  this->parent_->set_mute(true);
}

// ---------------------------------------------------------------------------
// DotPrivacyLedBrightnessSwitch
// ---------------------------------------------------------------------------

void DotPrivacyLedBrightnessSwitch::setup() {
  if (this->parent_ == nullptr)
    return;

  // Publish initial state
  this->publish_state(this->parent_->get_privacy_led_brightness());
}

void DotPrivacyLedBrightnessSwitch::write_state(bool state) {
  if (this->parent_ == nullptr)
    return;

  if (this->parent_->set_privacy_led_brightness(state ? 0 : 1))
    this->publish_state(state);
}

void DotPrivacyLedBrightnessSwitch::loop() {
  if (this->parent_ == nullptr)
    return;

  uint32_t now = millis();
  if (now < this->next_poll_)
    return;

  this->next_poll_ = now + this->update_interval_;

  this->publish_state(this->parent_->get_privacy_led_brightness());
}

// ---------------------------------------------------------------------------
// DotAuxBinarySensor
// ---------------------------------------------------------------------------

void DotAuxBinarySensor::setup() {
  if (this->parent_ == nullptr)
    return;

  // Publish initial state
  this->publish_state(this->parent_->aux_plugged_read());
}

void DotAuxBinarySensor::loop() {
  if (this->parent_ == nullptr)
    return;

  uint32_t now = millis();
  if (now < this->next_poll_)
    return;

  this->next_poll_ = now + this->update_interval_;

  this->publish_state(this->parent_->aux_plugged_read());
}

// ---------------------------------------------------------------------------
// DotPrivacyBinarySensor
// ---------------------------------------------------------------------------

void DotPrivacyBinarySensor::setup() {
  if (this->parent_ == nullptr)
    return;

  // Publish initial state
  this->publish_initial_state(this->parent_->get_privacy_state());
}

void DotPrivacyBinarySensor::loop() {
  if (this->parent_ == nullptr)
    return;

  uint32_t now = millis();
  if (now < this->next_poll_)
    return;

  this->next_poll_ = now + this->update_interval_;

  this->publish_state(this->parent_->get_privacy_state());
}

}  // namespace esphome::dot
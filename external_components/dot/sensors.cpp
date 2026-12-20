#include "sensors.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "esphome/core/log.h"

namespace esphome::dot {

static const char *const TAG = "sensors";

/// Case-insensitive substring search (the NDK does not guarantee strcasestr).
static bool contains_ci(const char *haystack, const char *needle) {
  if (*needle == '\0')
    return false;
  const size_t nlen = strlen(needle);
  for (const char *p = haystack; *p != '\0'; p++) {
    size_t i = 0;
    while (i < nlen && p[i] != '\0' &&
           tolower(static_cast<unsigned char>(p[i])) == tolower(static_cast<unsigned char>(needle[i])))
      i++;
    if (i == nlen)
      return true;
  }
  return false;
}

/// Run wpa_cli signal_poll and extract "<key>=" into *out; false if absent.
static bool wpa_signal_get_int(const std::string &iface, const char *key, int *out) {
  const std::string cmd = std::string(WPA_CLI) + " -i " + iface + " signal_poll 2>/dev/null";
  FILE *f = popen(cmd.c_str(), "r");
  if (f == nullptr)
    return false;
  const size_t klen = strlen(key);
  char line[64];
  bool found = false;
  while (fgets(line, sizeof(line), f) != nullptr) {
    if (strncmp(line, key, klen) == 0 && line[klen] == '=') {
      *out = atoi(line + klen + 1);
      found = true;
      break;
    }
  }
  pclose(f);
  return found;
}

// ---------------------------------------------------------------------------
// WifiRssiSensor
// ---------------------------------------------------------------------------

void WifiRssiSensor::dump_config() {
  ESP_LOGCONFIG(TAG, "Wi-Fi RSSI Sensor");
  ESP_LOGCONFIG(TAG, "  Interface: %s", this->interface_.c_str());
  ESP_LOGCONFIG(TAG, "  Source: %s signal_poll", WPA_CLI);
}

void WifiRssiSensor::update() {
  int rssi = 0;
  // wpa_cli reports RSSI=-9999 until associated, so exclude impossible RSSI
  if (wpa_signal_get_int(this->interface_, "RSSI", &rssi) && rssi >= -200 && rssi <= 0) {
    this->publish_state(rssi);
    this->failure_logged_ = false;
  } else if (!this->failure_logged_) {
    // Keep the last known value; log once per failure episode.
    ESP_LOGW(TAG, "wpa_cli signal_poll: no RSSI for '%s' (interface down?)", this->interface_.c_str());
    this->failure_logged_ = true;
  }
}

// ---------------------------------------------------------------------------
// WifiLinkSpeedSensor
// ---------------------------------------------------------------------------

void WifiLinkSpeedSensor::dump_config() {
  ESP_LOGCONFIG(TAG, "Wi-Fi Link Speed Sensor");
  ESP_LOGCONFIG(TAG, "  Interface: %s", this->interface_.c_str());
  ESP_LOGCONFIG(TAG, "  Source: %s signal_poll", WPA_CLI);
}

void WifiLinkSpeedSensor::update() {
  int mbps = 0;
  if (wpa_signal_get_int(this->interface_, "LINKSPEED", &mbps)) {
    this->publish_state(mbps);
    this->failure_logged_ = false;
  } else if (!this->failure_logged_) {
    ESP_LOGW(TAG, "wpa_cli signal_poll: no LINKSPEED for '%s' (interface down?)", this->interface_.c_str());
    this->failure_logged_ = true;
  }
}

// ---------------------------------------------------------------------------
// CpuFreqSensor
// ---------------------------------------------------------------------------

void CpuFreqSensor::dump_config() {
  ESP_LOGCONFIG(TAG, "CPU Frequency Sensor");
  ESP_LOGCONFIG(TAG, "  Source: /sys/devices/system/cpu/cpu0/cpufreq");
}

void CpuFreqSensor::update() {
  // kHz→MHz; cpu0 represents the shared policy; cpuinfo_cur_freq is the fallback.
  static const char *const paths[] = {
      "/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq",
      "/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_cur_freq",
  };
  for (const char *path : paths) {
    FILE *f = fopen(path, "r");
    if (f == nullptr)
      continue;
    long khz = -1;
    const bool ok = fscanf(f, "%ld", &khz) == 1;
    fclose(f);
    if (!ok || khz < 0)
      continue;
    this->publish_state(static_cast<float>(khz) / 1000.0f);
    this->failure_logged_ = false;
    return;
  }
  if (!this->failure_logged_) {
    ESP_LOGW(TAG, "cannot read CPU frequency from cpufreq sysfs");
    this->failure_logged_ = true;
  }
}

// ---------------------------------------------------------------------------
// CpuSensor
// ---------------------------------------------------------------------------

void CpuSensor::dump_config() { ESP_LOGCONFIG(TAG, "CPU Usage Sensor"); }

void CpuSensor::update() {
  // /proc/stat "cpu" line: jiffies since boot; usage = busy fraction of the delta.
  FILE *f = fopen("/proc/stat", "r");
  if (f == nullptr) {
    ESP_LOGW(TAG, "cannot open /proc/stat");
    return;
  }
  char line[256];
  const char *got = fgets(line, sizeof(line), f);
  fclose(f);
  if (got == nullptr || strncmp(line, "cpu ", 4) != 0) {
    ESP_LOGW(TAG, "unexpected /proc/stat format");
    return;
  }

  unsigned long long user = 0, nice = 0, system = 0, idle = 0, iowait = 0, irq = 0, softirq = 0, steal = 0;
  const int n = sscanf(line + 4, "%llu %llu %llu %llu %llu %llu %llu %llu", &user, &nice, &system, &idle, &iowait, &irq,
                       &softirq, &steal);
  if (n < 4) {
    ESP_LOGW(TAG, "cannot parse /proc/stat cpu line");
    return;
  }

  const uint64_t idle_all = idle + iowait;
  const uint64_t total = user + nice + system + idle_all + irq + softirq + steal;
  if (!this->have_baseline_) {
    // First poll: establish the baseline; the first value lands on the next.
    this->have_baseline_ = true;
    this->baseline_idle_ = idle_all;
    this->baseline_total_ = total;
    return;
  }

  const uint64_t d_idle = idle_all - this->baseline_idle_;
  const uint64_t d_total = total - this->baseline_total_;
  this->baseline_idle_ = idle_all;
  this->baseline_total_ = total;
  if (d_total == 0 || d_idle > d_total) {
    // No time accounted between samples, or a jiffies-counter wrap — skip.
    return;
  }

  const float usage = 100.0f * static_cast<float>(d_total - d_idle) / static_cast<float>(d_total);
  this->publish_state(usage);
}

// ---------------------------------------------------------------------------
// MemorySensor
// ---------------------------------------------------------------------------

void MemorySensor::dump_config() { ESP_LOGCONFIG(TAG, "Memory Usage Sensor"); }

void MemorySensor::update() {
  FILE *f = fopen("/proc/meminfo", "r");
  if (f == nullptr) {
    ESP_LOGW(TAG, "cannot open /proc/meminfo");
    return;
  }
  char line[128];
  long total = 0, available = 0, free_mem = 0, buffers = 0, cached = 0, sreclaim = 0;
  bool have_available = false;
  while (fgets(line, sizeof(line), f) != nullptr) {
    if (sscanf(line, "MemTotal: %ld", &total) == 1)
      continue;
    if (sscanf(line, "MemAvailable: %ld", &available) == 1) {
      have_available = true;
      continue;
    }
    if (sscanf(line, "MemFree: %ld", &free_mem) == 1)
      continue;
    if (sscanf(line, "Buffers: %ld", &buffers) == 1)
      continue;
    if (sscanf(line, "Cached: %ld", &cached) == 1)
      continue;
    if (sscanf(line, "SReclaimable: %ld", &sreclaim) == 1)
      continue;
  }
  fclose(f);
  if (total <= 0) {
    ESP_LOGW(TAG, "cannot parse /proc/meminfo");
    return;
  }

  // MemAvailable when present (kernel >= 3.14); fallback approximates it on older kernels.
  const long usable = have_available ? available : (free_mem + buffers + cached + sreclaim);
  const long clamped = (usable > total) ? total : usable;
  const float usage = 100.0f * static_cast<float>(total - clamped) / static_cast<float>(total);
  this->publish_state(usage);
}

// ---------------------------------------------------------------------------
// TemperatureSensor
// ---------------------------------------------------------------------------

void TemperatureSensor::dump_config() {
  ESP_LOGCONFIG(TAG, "Temperature Sensor");
  ESP_LOGCONFIG(TAG, "  Zone match: %s", this->zone_match_.c_str());
}

std::string TemperatureSensor::resolve_zone_() {
  // Match by type substring, not index — correct across renumbering and generations.
  for (int i = 0; i < 16; i++) {
    char type_path[64];
    snprintf(type_path, sizeof(type_path), "/sys/class/thermal/thermal_zone%d/type", i);
    FILE *f = fopen(type_path, "r");
    if (f == nullptr)
      continue;
    char type[64] = {0};
    const bool got = fgets(type, sizeof(type), f) != nullptr;
    fclose(f);
    if (!got)
      continue;
    type[strcspn(type, "\n")] = '\0';
    if (!contains_ci(type, this->zone_match_.c_str()))
      continue;
    char temp_path[64];
    snprintf(temp_path, sizeof(temp_path), "/sys/class/thermal/thermal_zone%d/temp", i);
    return std::string(temp_path);
  }
  return std::string();
}

void TemperatureSensor::update() {
  if (this->zone_temp_path_.empty()) {
    this->zone_temp_path_ = this->resolve_zone_();
    if (this->zone_temp_path_.empty()) {
      ESP_LOGW(TAG, "no thermal zone matching '%s' found; will retry", this->zone_match_.c_str());
      return;
    }
    ESP_LOGI(TAG, "thermal zone resolved: %s", this->zone_temp_path_.c_str());
  }

  FILE *f = fopen(this->zone_temp_path_.c_str(), "r");
  if (f == nullptr) {
    // The zone went away (renumbered / driver reload) — re-resolve next poll.
    this->zone_temp_path_.clear();
    return;
  }
  int milli = -1;
  if (fscanf(f, "%d", &milli) != 1)
    milli = -1;
  fclose(f);
  if (milli < 0) {
    ESP_LOGW(TAG, "cannot read temperature from %s", this->zone_temp_path_.c_str());
    return;
  }
  // The kernel reports millidegrees Celsius.
  this->publish_state(milli / 1000.0f);
}

// ---------------------------------------------------------------------------
// AmbientLightSensor
// ---------------------------------------------------------------------------

std::string AmbientLightSensor::resolve_path_() {
  // calibrated_lux is driver-processed; raw channel input as fallback; first hit wins.
  static const char *const attrs[] = {"calibrated_lux", "illuminance0_input"};
  for (int i = 0; i < 16; i++) {
    char dir[64];
    snprintf(dir, sizeof(dir), "/sys/bus/iio/devices/iio:device%d", i);
    for (const char *attr : attrs) {
      char path[96];
      snprintf(path, sizeof(path), "%s/%s", dir, attr);
      FILE *f = fopen(path, "r");
      if (f == nullptr)
        continue;
      fclose(f);
      return std::string(path);
    }
  }
  return std::string();
}

void AmbientLightSensor::dump_config() {
  ESP_LOGCONFIG(TAG, "Ambient Light Sensor");
  ESP_LOGCONFIG(TAG, "  Source: /sys/bus/iio/devices (illuminance, auto-discovered)");
}

void AmbientLightSensor::update() {
  if (this->lux_path_.empty()) {
    this->lux_path_ = this->resolve_path_();
    if (this->lux_path_.empty()) {
      ESP_LOGW(TAG, "no IIO illuminance device found; will retry");
      return;
    }
    ESP_LOGI(TAG, "IIO illuminance device resolved: %s", this->lux_path_.c_str());
  }

  FILE *f = fopen(this->lux_path_.c_str(), "r");
  if (f == nullptr) {
    // The device went away — re-resolve next poll.
    this->lux_path_.clear();
    return;
  }
  float lux = -1.0f;
  const bool ok = fscanf(f, "%f", &lux) == 1;
  fclose(f);
  if (!ok || lux < 0.0f) {
    // Unreadable or implausible reading — keep the last known value.
    return;
  }
  this->publish_state(lux);
}

// ---------------------------------------------------------------------------
// ThermalThrottleBinarySensor
// ---------------------------------------------------------------------------

void ThermalThrottleBinarySensor::dump_config() {
  ESP_LOGCONFIG(TAG, "Thermal Throttle Binary Sensor");
  ESP_LOGCONFIG(TAG, "  Source: /sys/class/thermal/cooling_device*/cur_state (any > 0 = problem)");
}

void ThermalThrottleBinarySensor::update() {
  // Any cooling device with cur_state > 0 is engaged; the 0..63 scan tolerates gaps.
  int found = 0;
  int active = 0;
  for (int i = 0; i < 64; i++) {
    char path[80];
    snprintf(path, sizeof(path), "/sys/class/thermal/cooling_device%d/cur_state", i);
    FILE *f = fopen(path, "r");
    if (f == nullptr)
      continue;
    int state = -1;
    if (fscanf(f, "%d", &state) == 1) {
      found++;
      if (state > 0)
        active++;
    }
    fclose(f);
  }
  if (found == 0) {
    // None found — unexpected; keep last state, log once per episode.
    if (!this->missing_logged_) {
      ESP_LOGW(TAG, "no thermal cooling devices found under /sys/class/thermal");
      this->missing_logged_ = true;
    }
    return;
  }
  this->missing_logged_ = false;

  const bool problem = active > 0;
  if (problem != this->problem_active_) {
    if (problem) {
      ESP_LOGW(TAG, "thermal throttling active: %d/%d cooling devices engaged", active, found);
    } else {
      ESP_LOGI(TAG, "thermal throttling cleared");
    }
    this->problem_active_ = problem;
  }
  this->publish_state(problem);
}

}  // namespace esphome::dot
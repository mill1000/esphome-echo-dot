#pragma once

// Host-system health sensors for the Echo Dot satellite (biscuit + donut).

#include <cstdint>
#include <string>

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"

namespace esphome::dot {

/// wpa_supplicant CLI for signal queries — same path on both generations.
inline constexpr const char *const WPA_CLI = "/system/bin/wpa_cli";

/// Wi-Fi RSSI (dBm) via wpa_cli signal_poll; failures publish nothing and log once.
class WifiRssiSensor final : public sensor::Sensor, public PollingComponent {
 public:
  void set_interface(const std::string &iface) { this->interface_ = iface; }

  void dump_config() override;
  void update() override;

 protected:
  std::string interface_{"wlan0"};
  /// Set after logging a failure; reset on success (avoids per-poll spam).
  bool failure_logged_{false};
};

/// CPU usage (%) from /proc/stat jiffies deltas between polls.
class CpuSensor final : public sensor::Sensor, public PollingComponent {
 public:
  void dump_config() override;
  void update() override;

 protected:
  bool have_baseline_{false};
  uint64_t baseline_idle_{0};
  uint64_t baseline_total_{0};
};

/// Memory usage (%) — (MemTotal - MemAvailable) / MemTotal from /proc/meminfo.
class MemorySensor final : public sensor::Sensor, public PollingComponent {
 public:
  void dump_config() override;
  void update() override;
};

/// Temperature (°C) from a /sys/class/thermal zone matched by type substring (default "cpu").
class TemperatureSensor final : public sensor::Sensor, public PollingComponent {
 public:
  void set_zone(const std::string &zone) { this->zone_match_ = zone; }

  void dump_config() override;
  void update() override;

 protected:
  /// Find a zone whose type contains zone_match_; returns its temp path or empty.
  std::string resolve_zone_();

  std::string zone_match_{"cpu"};
  std::string zone_temp_path_;
};

/// CPU frequency (MHz) from cpufreq sysfs — cpu0 represents the shared policy.
class CpuFreqSensor final : public sensor::Sensor, public PollingComponent {
 public:
  void dump_config() override;
  void update() override;

 protected:
  bool failure_logged_{false};
};

/// Wi-Fi link speed (Mbit/s) from the same wpa_cli signal_poll output.
class WifiLinkSpeedSensor final : public sensor::Sensor, public PollingComponent {
 public:
  void set_interface(const std::string &iface) { this->interface_ = iface; }

  void dump_config() override;
  void update() override;

 protected:
  std::string interface_{"wlan0"};
  bool failure_logged_{false};
};

/// Ambient light (lx) from the IIO illuminance device, auto-discovered by capability.
class AmbientLightSensor final : public sensor::Sensor, public PollingComponent {
 public:
  void dump_config() override;
  void update() override;

 protected:
  /// Scan IIO devices for an illuminance attribute; returns its path or empty.
  std::string resolve_path_();

  std::string lux_path_;
};

/// Thermal throttling: problem while any /sys/class/thermal cooling device is engaged.
class ThermalThrottleBinarySensor final : public binary_sensor::BinarySensor, public PollingComponent {
 public:
  void dump_config() override;
  void update() override;

 protected:
  /// Last published state, for edge-triggered transition logging.
  bool problem_active_{false};
  /// True once "no cooling devices found" has been logged (reset on success).
  bool missing_logged_{false};
};

}  // namespace esphome::dot
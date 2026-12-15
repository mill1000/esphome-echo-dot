#pragma once

// Shared device-access helpers for the Echo Dot device layers (biscuit,
// donut) and the OEM audio pipeline.
//
// These are small, dependency-free wrappers over the OEM control surfaces
// (LIPC + sysfs) that more than one component needs, so they live here in the
// shared `dot` core rather than being copy-pasted into each device layer.
// Everything is `inline`: these headers are pulled into the generated
// esphome.h and compiled into many translation units.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace esphome::dot {

/// LIPC (local IPC) CLI tools. The OEM daemons speak LIPC; we shell out to
/// the CLI rather than linking the LIPC client library.
inline constexpr const char *const LIPC_SET = "/system/bin/lipc-set-prop";
inline constexpr const char *const LIPC_GET = "/system/bin/lipc-get-prop";

/// The OEM audio daemon LIPC service. Present on both biscuit and donut; it
/// hosts the master volume (``MainVolume``) and the capture gate. (On donut
/// the service lives inside the ``mixer`` process rather than a standalone
/// ``audiod``, but the LIPC surface is identical.)
inline constexpr const char *const AUDIOD_SERVICE = "com.doppler.audiod";

/// Read an integer LIPC property; -1 on failure.
inline int lipc_get_int(const char *service, const char *prop) {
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

/// Write an integer LIPC property; true on success.
inline bool lipc_set(const char *service, const char *prop, int value) {
  std::string cmd =
      std::string(LIPC_SET) + " " + service + " " + prop + " " + std::to_string(value) + " >/dev/null 2>&1";
  return system(cmd.c_str()) == 0;
}

/// Read an integer sysfs file; -1 on failure.
inline int read_sysfs_int(const char *path) {
  FILE *f = fopen(path, "r");
  if (f == nullptr)
    return -1;
  int v = -1;
  if (fscanf(f, "%d", &v) != 1)
    v = -1;
  fclose(f);
  return v;
}

/// Write a string to a sysfs file; true on success.
inline bool sysfs_write_str(const char *path, const char *value) {
  FILE *f = fopen(path, "w");
  if (f == nullptr)
    return false;
  int ok = fprintf(f, "%s", value) >= 0;
  fclose(f);
  return ok;
}

/// OEM master volume (audiod ``MainVolume``, 0..100). Shared by the audio
/// pipeline (the speaker's volume drives it) and the device layers (state
/// reporting). Identical LIPC surface on biscuit and donut.
inline int audiod_volume_get() { return lipc_get_int(AUDIOD_SERVICE, "MainVolume"); }
inline bool audiod_volume_set(int value) { return lipc_set(AUDIOD_SERVICE, "MainVolume", value); }

/// A Linux input subsystem event (struct input_event). The NDK does not ship
/// linux/input-event-codes.h, so the device layers open /dev/input/eventX
/// directly and decode these. Values here mirror the kernel ABI.
struct InputEvent {
  int32_t tv_sec;
  int32_t tv_usec;
  uint16_t type;
  uint16_t code;
  uint32_t value;
};

}  // namespace esphome::dot
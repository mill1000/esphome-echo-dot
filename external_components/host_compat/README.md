# host_compat/

Host-compatibility code for ESPHome builds on the host platform: the pinned
library submodules (in `deps/`, wrapped in `lib/`) plus a FreeRTOS shim that
lets the stock `resampler`/`mixer`/`speaker_source`/`micro_wake_word`
components compile on host.
The set of libraries to compile is declared in dot.yaml; every listed library is
added to the build and available for linking.

## Layout

- **`deps/`** — git submodules of all dependencies

  | submodule | pinned ref |
  |---|---|
  | `deps/ArduinoJson` | v7.4.1 |
  | `deps/IXWebSocket` | v12.0.1 |
  | `deps/micro-flac` | v0.1.1 (nested: `lib/micro-ogg-demuxer`) |
  | `deps/noise-c` | v0.1.31 |
  | `deps/sendspin-cpp` | v0.9.3 |
  | `deps/esp-audio-libs` | v4.1.0 |
  | `deps/esp-micro-speech-features` | v1.2.3 |
  | `deps/esp-tflite-micro` | v1.3.3.1 |

- **`lib/<name>/`** — a thin wrapper per library: a `library.json`
  whose `srcDir`/`includeDir`/`flags` point back into `deps/` by relative path
  (no symlinks), plus a small inert `canary.h` (see below). `ArduinoJson` needs no
  wrapper — its own manifest works as-is, so the `file://` repo points straight at
  `deps/ArduinoJson`.

- **`freertos/` (`FreeRTOS.h`, `event_groups.h`, `queue.h`, `ringbuf.h`,
  `task.h`) + `esphome/core/static_task.h` + `esp_err.h`** — a host
  implementation of the FreeRTOS API surface the stock audio/wake components
  use (`xEventGroup*` bit ops incl. timeout waits, `xQueue*` incl. reset,
  `xRingbuffer*`, `vTaskDelay`/`vTaskSuspend`/`vTaskResume`,
  `portNUM_PROCESSORS`, `esphome::StaticTask`), backed by `std::thread` +
  condition variables, so they compile on host with only their `USE_ESP32`
  guards stripped. `FreeRTOS.h` is force-included into **C** TUs, so the shim
  headers must stay C-compatible — all the C++ lives in the `.cpp` files below.

- **`freertos_task.cpp`, `freertos_queue.cpp`, `freertos_events.cpp`,
  `freertos_ringbuf.cpp`** — the shim implementations, one translation unit per
  shim header: task API + park-on-retire + `~StaticTask`, queues, event groups,
  and the zero-copy ring buffer respectively. Each keeps its implementation
  state (`ShimQueue`, `EventGroup`, `RingbufImpl`) file-local in an anonymous
  namespace; the only cross-TU hooks are the two park functions declared in
  `esphome/core/static_task.h`. ESPHome compiles every `.cpp` in the component
  directory, so no build wiring is needed.

- **`__init__.py`** — a component driven by a YAML list. The set of libraries is
  declared once in dot.yaml:
```
      host_compat:
        libraries:
          - sendspin-cpp
          - esphome/noise-c
```

## `canary.h`

ESPHome's host library manager (`esphome/arduino/library.py: _assert_tree_has_code`)
asserts that a local `file://` library's directory holds at least one source or
header before it will build. Each library carries a small inert `canary.h` purely to satisfy the check.

## Noise-c as `esphome/noise-c`

The noise-c entry is named `esphome/noise-c` (not `noise-c`) because that is the
exact name the stock `noise` component requests — registering the submodule build
under the same name substitutes for the registry version in place.

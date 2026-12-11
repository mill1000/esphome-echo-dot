# external_components/

Device-specific components for the biscuit (Echo Dot Gen 2) satellite, loaded
via ESPHome's `external_components` mechanism. One subdirectory per component,
each with `__init__.py` and its C++ sources.

There are two kinds of entry here:

- **Device-specific components** — new components with no ESPHome counterpart.
- **Overrides** — a directory with the *same name* as a bundled ESPHome
  component. The external-components finder sits at `sys.meta_path[0]`, so it
  **replaces** the built-in of the same name — both its Python *and* its C++
  sources (a component's files are collected from the package dir the module
  loaded from). Replacing a component therefore means re-supplying the C++ the
  rest of the tree references from it.

## Overrides

These shadow bundled components that do not build on the host target (they're
ESP32/ESP-IDF-shaped). The set is the minimum needed for the standard
`microphone`/`speaker` domains to build here.

| Component | Why it's overridden |
|---|---|
| `audio/` | The stock `esphome/components/audio` is `cv.only_on_esp32`, and its `to_code()` wires the IDF codec components (flac/mp3/opus/wav), the HTTP/certificate stack, and `add_idf_component(esp-audio-libs)`. The OEM audio pipeline streams raw 16 kHz mono s16 through the device mixer, so none of that applies. This override keeps the portable pieces the mic/speaker domains import (`AudioStreamInfo`, `AUDIO_COMPONENT_SCHEMA`, `set_stream_limits`) and drops the ESP32-only `to_code`. It does **not** auto-load `ring_buffer` (the voice pipeline needs a portable SPSC, supplied separately). |
| `microphone/` | The stock component is *not* ESP32-gated, but `microphone_source.cpp` includes `<gain.h>`/`<pcm_convert.h>` from `esp-audio-libs` — an ESP-IDF component the stock `audio` adds, so it only exists in ESP32 builds. The `audio` override above drops that `add_idf_component`, leaving `microphone_source.cpp` unable to compile on host. This override re-supplies the portable `Microphone` base (`microphone.h`) + `automation.h` + `__init__.py` and **excludes** `microphone_source.{h,cpp}` (a format converter only the voice pipeline uses). |

Both overrides are load-bearing, not defensive: removing `audio/`'s
`audio.h`/`audio.cpp` → `'audio/audio.h' not found`; removing the `microphone/`
override → `microphone_source.cpp: 'gain.h' not found`.

There is deliberately **no** `speaker/` override: the stock `Speaker` base +
`speaker.h` compile clean on host (the ESP32 paths are behind
`#ifdef USE_ESP32`), so the built-in is used as-is.

## Device-specific components

| Component | What it is |
|---|---|
| `biscuit/` | The device layer: LED ring, mic-mute latch, action/volume keys, OEM volume, 3.5 mm jack, and the OEM audio pipeline (`biscuit.audio`) — a `microphone`/`speaker` pair that owns the device mixer client (AFE-processed capture + `Music`-stream playback). |
| `bionic_compat/` | A no-config shim providing `pthread_getname_np` (absent from the unit's bionic; ESPHome's host logger calls it). The bare `bionic_compat:` key in dot.yaml is what puts it in the build. |

# external_components/

Device-specific components for the Echo Dot satellites (Gen 2 `biscuit` and
Gen 3 `donut`), loaded via ESPHome's `external_components` mechanism. One subdirectory per component,
each with `__init__.py` and its C++ sources.

| Component | Kind | What it is & why |
|---|---|---|
| `audio/` | override | Host port of stock `audio`: the ESP32-only reader/codec stack is stripped, and `audio_resampler`/`audio_transfer_buffer` (I2S/FreeRTOS-bound in stock) are ported to host for `mixer`/`resampler`. |
| `mixer/` | override | Stock `mixer.speaker` is `cv.only_on_esp32`. |
| `resampler/` | override | Stock `resampler.speaker` is `cv.only_on_esp32`. |
| `ring_buffer/` | override | Stock `ring_buffer` is `cv.only_on_esp32`. |
| `sendspin/` | override | Stock `sendspin` platforms are `cv.only_on_esp32`. |
| `speaker_source/` | override | Stock `speaker_source` drives the speaker through a FreeRTOS command queue + `vTaskDelay`. |
| `micro_wake_word/` | override | Stock `micro_wake_word` is ESP-IDF-bound (TFLM inference, FreeRTOS task, esp-nn). Host port runs on-device wake-word detection against the pinned `host_compat` libraries. |
| `pryon/` | new | OEM Pryon wake engine: `dlopen`s the device's `libpryon.so` (never bundled) to run the OEM "Alexa" keyword spotter as an HA-selectable second wake engine alongside `micro_wake_word`. The Pryon C ABI was recovered by reverse engineering. |
| `dot/` | new | The shared device core: `DotComponent`, the OEM audio pipeline (`dot_audio`), the addressable LED ring and its `keyframe` light effect, and the `light` / `switch` / `binary_sensor` / `sensor` / `microphone` / `speaker` / `button` platforms shared by both models. |
| `biscuit/` | new | The Gen 2 device layer over the shared core: privacy latch, mic-mute switch, privacy-LED brightness, action/volume keys, HW volume and the 3.5 mm jack. |
| `donut/` | new | The Gen 3 device layer over the shared core: engage-only privacy latch, software mute via LIPC (`muteState` / `AllowMic`) exposed as a `Mute` button + `Muted` sensor, and the OEM audio pipeline. |
| `bionic_compat/` | new | Bionic compatibility shim providing `pthread_getname_np`. |
| `audio_ffmpeg/` | new | A `media_source` platform that uses `ffmpeg` to decode arbitrary HTTP audio URLs. |
| `host_compat/` | new | Centralizes host-only third-party libraries and provides a FreeRTOS shim so stock components compile unchanged. See `host_compat/README.md`. |

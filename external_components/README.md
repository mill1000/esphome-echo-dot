# external_components/

Device-specific components for the biscuit (Echo Dot Gen 2) satellite, loaded
via ESPHome's `external_components` mechanism. One subdirectory per component,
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
| `pryon/` | new | OEM Pryon wake engine: `dlopen`s the device's `libpryon.so` (never bundled) to run the OEM "Alexa" keyword spotter as an HA-selectable second wake engine alongside `micro_wake_word`. The Pryon C ABI was recovered by reverse engineering — see `docs/M6.md`. |
| `biscuit/` | new | The device layer: addressable LED ring and its `keyframe` light-effect component, mic-mute latch, privacy-latch sensor and privacy-LED brightness, action/volume keys, HW volume, 3.5 mm jack, OEM audio pipeline, and the music stream speaker. |
| `bionic_compat/` | new | Bionic compatibility shim providing `pthread_getname_np`. |
| `audio_ffmpeg/` | new | A `media_source` platform that uses `ffmpeg` to decode arbitrary HTTP audio URLs. |
| `host_compat/` | new | Centralizes host-only third-party libraries and provides a FreeRTOS shim so stock components compile unchanged. See `host_compat/README.md`. |

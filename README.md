# esphome-echo-dot — Run ESPHome on a rooted Echo Dot Gen 2

Turn a rooted Amazon Echo Dot Gen 2 (`biscuit`, MT8163, Fire OS 7.1.2) 
into an ESPHome device and a Home Assistant voice satellite.

Cross-compiles the ESPHome `host` platform with the Android NDK targeting (armeabi-v7a / bionic API 25).

### Features
* Genuine ESPHome device running on the `host` platform. Customize your Echo Dot with all the familiar automation, scripts and more.
* Utilizes the OEM audio pipeline.
* Supports on-device wake word via microWakeWord ("Okay Nabu"), or OEM wake engine ("Alexa").
* Addressable RGB LED Ring. Use existing ESPHome animations or write your own in YAML.
* Sendspin media player
* Device controls exposed as native ESPHome entities — buttons as `binary_sensor`, mute as a `switch`, volume on the `media_player`.

## Install on your device

Project assumes a freshly rooted Echo Dot running firmware `update-kindle-biscuit_puffin-NS65751_user_8888_0013759592580`.

Prerequisites:
* A freshly rooted Echo Dot Gen 2 (biscuit)
* Linux
* Python 3.12+
* `unzip` and `openssl` packages

0. Rooting

Root your Echo Dot according to the XDA thread:
* biscuit - https://xdaforums.com/t/unlock-root-twrp-unbrick-amazon-echo-dot-2nd-gen-2016-biscuit.4761416/


1. Set up the toolchain

Run the bootstrap script to install ESPHome venv, Android NDK and other dependencies
```sh
./scripts/bootstrap.py
```

2. Setup environment

Setup the environment before building or running any tools. 
This activates the venv and configures ESPHome to cross-compile with the NDK.
```sh
source scripts/env.sh
```

3. Create `secrets.yaml` with your Home Assistant API key

Use your existing key or create a new one:
```sh
printf 'api_key: "%s"\n' "$(openssl rand -base64 32)" > secrets.yaml
```

4. Build the project

Builds the ESPHome configuration `dot.yaml`
```sh
bash scripts/build.sh
```

5. Install on the device

Run the install script to push the ESPHome daemon, ffmpeg and service scripts to
`/system/bin/dot/`, and configure the Wi-Fi.

```sh
./biscuit/install.sh <ssid> <psk> [--hidden] [--no-verify]
```

`--hidden` is for a hidden SSID
`--no-verify` skips verifying that the ESPHome daemon started

6. Add it to Home Assistant

Manually add the ESPHome device to Home Assistant.


## Updating
Re-run `install.sh` to update the device in place. There is no OTA support.


## Repository layout

```
dot.yaml                        the ESPHome config (grows over milestones)
manifest.yaml                   integrity pins for binary artifacts
tools-requirements.txt          venv tool pins (esphome + formatters)
scripts/                        bootstrap.py / env.sh / artifacts.py / build.sh / format.sh
external_components/            device-specific components (incl. overrides
                                of ESPHome internals — map in
                                external_components/README.md)
biscuit/                        device layer 
external_components/host_compat/deps/
                                third-party source as pinned git submodules
docs/                           one file per milestone (M0.md … M9.md)
build/  models/  references/    local state / artifacts — gitignored
```

## Status

M0 (project structure, build system & tooling) complete — `docs/M0.md`.
M1 (Wi-Fi on the device + the minimal node running) complete, gate passed —
`docs/M1.md`.
M2 (device controls: ring, keys, latch, volume) implementation complete
(pivoted design), gate passed — `docs/M2.md`.
M2.5 (control handoff: OEM services off, daemon in control) complete —
true stock-boot acceptance passed; Wi-Fi provisioning and HA entity check
done; gate passed — `docs/M2.5.md`.
M3 (OEM audio pipeline: capture + playback, daemon as the sole AFE consumer)
complete — `docs/M3.md`.
M4 (Sendspin media player: sendspin + ffmpeg sources, 48 kHz stereo playback)
complete, gate passed (user-side acceptance: MA end-to-end, HA
play/pause/volume/stop) — `docs/M4.md`.
M5 (microWakeWord: on-device wake word, VPE-equivalent) complete — wake
word detection verified on the unit; acceptance tests done; the M4-carried
AEC residual was resolved at M7 (`docs/M7.md` §5); gate passed —
`docs/M5.md`.
M6 (OEM Pryon wake engine: HA-selectable second engine) implemented — the OEM
"Alexa" wake word fires on-device and the engine select verified live in HA;
acceptance met — `docs/M6.md`.
M6.5 (house-keeping: OEM ABI headers + FreeRTOS shim split) complete —
`docs/M6.5.md`.
M7 (HA voice turn: voice assistant, announcement pipeline, ducking, OEM
playback-buffer depth cap + flush) implemented — the full voice path runs
on-device (wake → HA → TTS heard on the speaker) with ~300 ms playback
latency; acceptance met on user testing (the mute-coherence test was skipped
at user discretion) — `docs/M7.md`.
M7.5 (polish: ring animations, volume & mute indication) implemented — the
ring is addressable, the state animations are data-driven `keyframe` effects
defined in YAML, and the volume / mute / boot indication plus the boot
watchdog are in; verified on the unit; gate pending on user approval —
`docs/M7.5.md`.
M8 (provisioning CLI + the boot story) implemented — the install CLI is the
only update path; the on-device payload lives in one folder
(`/system/bin/dot/`); a cold boot brings the full satellite up with zero
manual steps (Wi-Fi, HA connection, ring), and the firewall is
satellite-only (the OEM's inbound allowlist revoked); verified on the unit;
gate pending on user approval — `docs/M8.md`.

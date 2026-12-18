# esphome-echo-dot

Turn a rooted Amazon Echo Dot (Gen 2 `biscuit` or Gen 3 `donut`) into an ESPHome device and 
Home Assistant voice satellite by cross-compiling the ESPHome `host` 
platform with the Android NDK.

The ESPHome device configuration mimics a Home Assistant Voice Preview Edition (VPE). 
It does not attempt feature parity to the OEM firmware.

### Features
* Genuine ESPHome device running on the `host` platform. Customize your Echo Dot with all the familiar automation, scripts and more.
* Utilizes the OEM audio pipeline.
* Supports on-device wake word via microWakeWord ("Okay Nabu"), or OEM wake engine ("Alexa").
* Addressable RGB LED Ring. Use existing ESPHome animations or write your own in YAML.
* Sendspin media player
* Device controls exposed as native ESPHome entities. Buttons as `binary_sensor`, mute as a `switch` or `button`, volume on the `media_player`.
* System sensors entities: Wi-Fi RSSI and link speed, CPU usage and frequency, memory, temperature, ambient light and thermal-throttle indication.
* Discoverable on the LAN by name via mDNS.

## Install on your device

These steps assume a freshly rooted Echo Dot (Gen 2 `biscuit` or Gen 3 `donut`) running firmware `NS65751`.

**Prerequisites:**
* A freshly rooted Echo Dot (Gen 2 `biscuit` or Gen 3 `donut`)
* Linux
* Python 3.12+
* `unzip` and `openssl` packages

### 0. Rooting

Root your Echo Dot according to the XDA thread:
* biscuit (Gen 2) - https://xdaforums.com/t/unlock-root-twrp-unbrick-amazon-echo-dot-2nd-gen-2016-biscuit.4761416/
* donut (Gen 3) - https://xdaforums.com/t/unlock-root-twrp-unbrick-amazon-echo-dot-3rd-gen-2018-donut.4801400/


### 1. Set up the toolchain

Run the bootstrap script to install ESPHome venv, Android NDK and build other dependencies
```sh
./scripts/bootstrap.py
```

### 2. Setup environment

Setup the environment before building or running any tools. 
This activates the venv and configures ESPHome to cross-compile with the NDK.
```sh
source scripts/env.sh
```

### 3. Create `secrets.yaml`

Create a `secrets.yaml` with a Home Assistant API key. Use an existing key or create a new one with:
```sh
printf 'api_key: "%s"\n' "$(openssl rand -base64 32)" > secrets.yaml
```

### 4. Build the project

Run the build script to build the ESPHome configuration `dot.yaml`.
```sh
./scripts/build.sh
```

### 5. Install on the device

Run the install script to install and configure the Wi-Fi.

* The ESPHome binary, ffmpeg dependency and service scripts are installed to `/system/bin/dot/`.
* System rc files are removed and/or modified to stop OEM services and start ESPHome on boot.
* Firewall rules are added to drop all inbound and outbound traffic except ESPHome, Sendspin, ADB and basic net protocols.

```sh
./devices/install.py [config] [--ssid SSID] [--psk PSK] [--hidden] [--name NAME] [--no-verify] [--device SERIAL]
```
* `config` - ESPHome YAML config (default: `dot.yaml`).
* `--ssid SSID` - Wi-Fi SSID to connect the device to. Omit to skip Wi-Fi configuration.
* `--psk PSK` - Wi-Fi password.
* `--hidden` - Set if Wi-Fi SSID is hidden.
* `--name NAME` - Customize the hostname and device name. Defaults to `echo-dot-<mac_suffix>`.
* `--no-verify` - Skip verifying that ESPHome started after install.
* `--device SERIAL` - ADB serial to target when more than one device is attached.

### 6. Add to Home Assistant

Add the device to Home Assistant just like any other ESPHome device. The device 
should be discoverable via mDNS but can also be manually added to HA by IP.


## Updating
Re-run `install.py` to update the device in place. There is no OTA support.


## Repository layout

```
dot.yaml                        the ESPHome config (grows over milestones)
manifest.yaml                   integrity pins for binary artifacts
tools-requirements.txt          venv tool pins (esphome + formatters)
scripts/                        bootstrap.py / env.sh / artifacts.py / build.sh / format.sh
external_components/            device-specific components (incl. overrides
                                of ESPHome internals — map in
                                external_components/README.md)
devices/                        provisioning resources: install.py, per-device
                                rc/ (manifests + init patches), common/ (service
                                scripts + firewall rules)
external_components/host_compat/deps/
                                third-party source as pinned git submodules
docs/                           one file per milestone (M0.md … M14.md)
build/  models/  references/    local state / artifacts — gitignored
```

## Status
- M0 (project structure, build system & tooling) complete — `docs/M0.md`.
- M1 (Wi-Fi on the device + the minimal node running) complete, gate passed —
`docs/M1.md`.
- M2 (device controls: ring, keys, latch, volume) implementation complete
(pivoted design), gate passed — `docs/M2.md`.
- M2.5 (control handoff: OEM services off, daemon in control) complete —
true stock-boot acceptance passed; Wi-Fi provisioning and HA entity check
done; gate passed — `docs/M2.5.md`.
- M3 (OEM audio pipeline: capture + playback, daemon as the sole AFE consumer)
complete — `docs/M3.md`.
- M4 (Sendspin media player: sendspin + ffmpeg sources, 48 kHz stereo playback)
complete, gate passed (user-side acceptance: MA end-to-end, HA
play/pause/volume/stop) — `docs/M4.md`.
- M5 (microWakeWord: on-device wake word, VPE-equivalent) complete — wake
word detection verified on the unit; acceptance tests done; the M4-carried
AEC residual was resolved at M7 (`docs/M7.md` §5); gate passed —
`docs/M5.md`.
- M6 (OEM Pryon wake engine: HA-selectable second engine) implemented — the OEM
"Alexa" wake word fires on-device and the engine select verified live in HA;
acceptance met — `docs/M6.md`.
- M6.5 (house-keeping: OEM ABI headers + FreeRTOS shim split) complete —
`docs/M6.5.md`.
- M7 (HA voice turn: voice assistant, announcement pipeline, ducking, OEM
playback-buffer depth cap + flush) implemented — the full voice path runs
on-device (wake → HA → TTS heard on the speaker) with ~300 ms playback
latency; acceptance met on user testing (the mute-coherence test was skipped
at user discretion) — `docs/M7.md`.
- M7.5 (polish: ring animations, volume & mute indication) implemented — the
ring is addressable, the state animations are data-driven `keyframe` effects
defined in YAML, and the volume / mute / boot indication plus the boot
watchdog are in; verified on the unit; gate pending on user approval —
`docs/M7.5.md`.
- M8 (provisioning CLI + the boot story) implemented — the install CLI is the
only update path; the on-device payload lives in one folder
(`/system/bin/dot/`); a cold boot brings the full satellite up with zero
manual steps (Wi-Fi, HA connection, ring), and the firewall is
satellite-only (the OEM's inbound allowlist revoked); verified on the unit;
gate pending on user approval — `docs/M8.md`.
- M9 (mDNS discovery) implemented — the unit's own avahi-daemon is run with a
static service-group file (`devices/common/esphome.service`), so the node is
discoverable by name (`echo-dot-<mac>._esphomelib._tcp`, `echo-dot-<mac>.local`) in addition to
add-by-IP; the device hostname (kernel + DHCP option 12) carries the same
name from a single source (`/system/bin/dot/hostname`); verified on the
unit (LAN-side browsing); gate pending on user approval — `docs/M9.md`.
- M12 (system health sensors) implemented — eight host-system diagnostic entities
under the `dot` component (Wi-Fi RSSI + link speed, CPU usage + frequency,
memory, SoC temperature, ambient light, thermal-throttle binary sensor); an
optional board-temperature entity is commented out in `device-biscuit.yaml`
(donut has no tmp103 zone); every source verified live on both units, build
deployed and verified on donut; gate passed — `docs/M12.md`.
- M14 (multi-device support: shared `dot` base + Echo Dot Gen 3 `donut`)
complete — both devices build from one `dot.yaml` (device fragment via
`packages:`), the shared ESPHome core lives in `external_components/dot/`,
and both daemons are verified on hardware (API + Sendspin + inputs + ring +
OEM audio + voice turn with audio); provisioning reworked around the shared
`devices/utils.py` module — `docs/M14.md`.

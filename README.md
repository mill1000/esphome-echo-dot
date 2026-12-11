# dot — Echo Dot Gen 2 as an ESPHome voice satellite

This repository turns a rooted Amazon Echo Dot Gen 2 (`biscuit`, MT8163,
Fire OS 7.1.2) into a Home Assistant voice satellite: one ESPHome device on
the `host` target, cross-compiled to the unit's Android ABI
(armeabi-v7a / bionic API 25), running on the unit with the OEM audio
pipeline intact.

- `PLAN.md` — the plan: milestones M0–M9, each a user-approval gate.
- `docs/` — one file per milestone: status + verified findings.
- **Start at `docs/M0.md`** for how the build works and what was found on
  the unit.

## Quickstart (build)

Prerequisites: **Linux x86_64, Python 3.12+** (3.13 in the working
environment; ESPHome requires `<3.16`), **`unzip`** (Info-ZIP; packaged as
`unzip` in most distributions), and network access (pip + the ~700 MB NDK
download + the ffmpeg source tarball).
The toolchain, ninja, and formatters all come from the pinned venv.

```sh
./scripts/bootstrap.py   # venv + pinned tools + hash-verified NDK (~10 min first run)
source scripts/env.sh          # activates the venv + points CC/CXX/... at the NDK toolchain
esphome compile dot.yaml
```

On a fresh checkout the first build takes about ten minutes (the NDK
download dominates). Every step is safe to re-run — a second run is a fast
no-op. `esphome compile` writes the ELF to
`.esphome/build/dot/.pioenvs/dot/program`; **`bash scripts/build`** runs the
same compile and copies the artifact to **`build/dot/dot`** — the canonical
location used elsewhere in this repo. It verifies the environment is set up
and fails otherwise; it bootstraps and sources nothing itself.

The artifact is a 32-bit ARM ELF (PIE, static libc++) that runs on the unit
against its own bionic; no runtime libraries to ship.

The pieces, if you want to call them individually:

| Script | Does |
|---|---|
| `scripts/bootstrap.py` | Set up the project's build dependencies (safe to re-run, stdlib-only): `.venv` with the pinned tools (`tools-requirements.txt`: ESPHome + formatters), then `scripts/artifacts.py` (NDK download + verification, static ffmpeg build). |
| `scripts/env.sh` | **Source it** (`. scripts/env.sh`): activates the venv and exports `CC`/`CXX`/`AR`/`OBJDUMP`/`READELF` (+`NDK_TOOLCHAIN`) at the NDK toolchain — what makes `esphome compile` cross-compile for the unit. Refuses to run before `scripts/bootstrap.py` has completed. |
| `scripts/artifacts.py` | Downloads/verifies the binary artifacts pinned in `manifest.yaml` (the NDK; plus builds the minimal static ffmpeg from a pinned source tarball; wake models at M5) into `build/`. Verifies size + sha256 before use. |
| `scripts/build` | Compile `dot.yaml` (toolchain mechanism: `docs/M0.md` §2) and copy the ELF to `build/dot/dot`. Requires the set up environment (bootstrap run, `scripts/env.sh` sourced); fails if not. |
| `scripts/format` | Enforces ESPHome's formatting rules: ruff (lint + format), clang-format (the repo's `.clang-format`), yamllint. Tools come from PATH — `source scripts/env.sh` first. Run before committing. |

Everything under `build/`, `.venv/`, `.esphome/`, `references/` is local
state, never committed (see `.gitignore` and PLAN.md §5).

## Running the node on the unit (development)

Requires the rooted unit attached over USB with adb working (device facts:
PLAN.md §2). Build (`bash scripts/build`, the canonical artifact is
`build/dot/dot`), provision Wi-Fi (user-supplied credentials — hidden
SSIDs work), then start the node:

```sh
biscuit/provision.sh <ssid> <psk> [--hidden]
adb push build/dot/dot /data/local/tmp/dot
adb push build/ffmpeg-pkg/bin/ffmpeg /data/local/tmp/ffmpeg   # for audio_ffmpeg URL playback
adb push biscuit/start_node.sh /data/local/tmp/ && adb shell sh /data/local/tmp/start_node.sh
```

The last line is the whole start procedure: it stops the ten OEM
user-space services that own the satellite's control surfaces (ring,
keys, volume, mute), verifies they are down, and launches the daemon
(`docs/M2.5.md`). Launching the daemon alone leaves the OEM services
running and they contest the ring/keys/volume — the stop phase is part
of the dev procedure, not an extra. Re-run it after any reboot: the
unit boots into stock state (OEM services auto-start, no daemon), and
the dev-form Wi-Fi provisioning reverts to the OEM Wi-Fi state as well
(mechanism and reboot behavior: `docs/M1.md`). For debugging, pass
`--foreground` to the start script: the daemon runs attached to the adb
session with logs on the terminal, and dies with the session.

The start script points the daemon's prefs at `/data/local/dot` (the
unit's rootfs is read-only; ESPHome's default prefs dir fails without a
writable one). Expect one benign linker warning line (`DT_FLAGS_1`) at
start — the unit *requires* PIE (non-PIE builds are rejected at load)
and its 2016 linker does not know the flag. Logs go to stdout (the
ESPHome `logger` component): on the terminal in `--foreground` mode, in
`/data/local/dot/dot.log` detached, and viewable in HA over the API.
Nothing is installed on the unit during development (install/boot story
is M8).

## Repository layout

```
dot.yaml                        the ESPHome config (grows over milestones)
manifest.yaml                   integrity pins for binary artifacts
tools-requirements.txt          venv tool pins (esphome + formatters)
scripts/                        bootstrap.py / env.sh / artifacts.py / build / format
external_components/            device-specific components (incl. overrides
                                of ESPHome internals — map in
                                external_components/README.md)
biscuit/                        device layer (provisioning + node start,
                                docs/M2.5.md; install/config at M8)
external_components/host_compat/deps/
                                third-party source as pinned git submodules
docs/                           one file per milestone (M0.md … M9.md)
build/  models/  references/    local state / artifacts — gitignored
secrets.yaml                    ESPHome secrets (api key, M1) — gitignored
```

## Status

M0 (project structure, build system & tooling) complete — `docs/M0.md`.
M1 (Wi-Fi on the device + the minimal node running) complete, gate passed —
`docs/M1.md`.
M2 (device controls: ring, keys, latch, volume) implementation complete,
gate pending — `docs/M2.md`.
M2.5 (control handoff: OEM services off, daemon in control) complete —
true stock-boot acceptance passed; the user's Wi-Fi + HA entity check is
the remaining gate item — `docs/M2.5.md`.
M3 (OEM audio pipeline: capture + playback, daemon as the sole AFE consumer)
complete — `docs/M3.md`.
M4 (Sendspin media player: sendspin + ffmpeg sources, 48 kHz stereo playback)
complete, gate pending on the user-side acceptance tests (MA end-to-end,
HA play/pause/volume/stop) — `docs/M4.md`.
M5 (microWakeWord: on-device wake word, VPE-equivalent) implemented — wake
word detection verified on the unit; gate pending on the acceptance tests;
the M4-carried AEC residual was resolved at M7 (`docs/M7.md` §5) —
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

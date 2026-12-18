# PLAN — Echo Dot Gen 2 (`biscuit`) as an ESPHome Home Assistant Voice satellite

**DO NOT MODIFY THIS PLANE WITHOUT PRIOR CONSENT. NEVER COMMIT CHANGES TO THIS PLAN.**

---

## 0. Goal

An ESPHome voice satellite on the Amazon Echo Dot Gen 2 (`biscuit`)
that behaves like the **Home Assistant Voice Preview Edition (VPE)**: on-device
wake word, ESPHome API, Sendspin media player, **one ESPHome device** in HA.

**Keep the OEM audio pipeline as intact as possible.** Amazon's mixer and AFE
(echo cancellation, beamforming, VAD, gain) do all capture processing — the
whole reason the unit hears across the room and over music. We never replace,
modify, or bypass them.  The satellite gets the OEM pipeline's
room-quality audio processing for the free.

**Two layers, cleanly split** (settled during M2): the daemon is a *pure
device layer* — it exposes the hardware to ESPHome (buttons, latch, ring,
volume, jack) and owns no behavior. What a press *means*, what the ring
*shows*, and how volume *steps* are the *assistant layer*: ESPHome
automations and the voice pipeline built on top of the exposed entities
(M3–M7). The device layer exposes; the assistant layer decides.

Rooting the device is out of scope and already accomplished.
There will be post-root device setup — disabling the Amazon services,
provisioning Wi-Fi, launching the daemon process — is in scope (§4).

---

## 1. Confirmed feature set

- **Two wake engines, runtime-selectable via an HA `select` entity** (no reboot):
  - `microWakeWord` — on-device inference like the VPE via Tflite. This engine
    is **feature-equivalent to the VPE**: wake word **and** stop wake word.
  - OEM wake engine — Amazon's Pryon engine. The device's confirmed keyword
    model set (`/system/local/models/keyword/en-US/ALEXA`) provides **"Alexa"**;
    the "Echo"/"Computer" keywords are not in it. We get whatever the OEM engine
    gives us — as-is, no guaranteed stop-wake-word parity.
  - The engine and its wake word are paired in **one consolidated `select`**
    (`"pryon - Alexa"` / `"mww - Okay Nabu"`), not an engine-scoped word select:
    HA learns a select's option list only at connection (it is the client's
    `ListEntitiesRequest` that triggers it; there is no device-initiated
    republish), so the option list must be static — runtime-swapped options
    render "unknown" (docs/M6.md §4).
  - The stop wake word is tied to the active engine: mww engine → the mww `stop`
    model (a standalone word, gated on playback so it only cancels a reply);
    Pryon engine → the OEM STOP keyword, which is **not** a standalone stop word
    but a post-wake session-cancel — the model's state machine arms it only in
    the `awake` window (right after "Alexa"), so playback gating is a no-op for
    pryon and the assistant acts on it in that window (docs/M6.md §6). Only the
    active engine runs.
- **Entities**: `light` (the LED ring), `mute` switch, a level
  `binary_sensor` for the action button (ON while held; ESPHome's
  on_press/on_release/on_click/on_double_click triggers work on it
  unmodified), media player, and the voice-assistant-related entities
  (assistant, the wake engine `select`).
- **Sendspin / Music Assistant** — in scope (the media player entity uses
  Sendspin).
- **Hardware mic-mute + OEM mute sync** — in scope: the hardware latch and the
  audio path mute stay coherent.
- **Proper provisioning** — a command-line path that installs the satellite and
  configures Wi-Fi. That is all provisioning consists of; **adding the device to
  HA (add-by-IP) is always a separate, user-driven task**, never part of the CLI.
  No BLE/improv in this plan.
- **No kill switch** — the device always boots into the satellite. The path
  back to stock is reflashing the OEM firmware — nothing else.
- **mDNS** — a late-term feature: the satellite becomes discoverable by name
  on the LAN (alongside add-by-IP). Not required for M0–M8; it is its own late
  milestone (§6, M9).

Everything else — Drop In, SIP, AirPlay, sub-devices, OTA/updates, web
settings, motion, sound detection — is **out of scope and undesired**. There is
no in-place update or OTA at this time; the CLI install is the only update
path.

---

## 2. Known device information via ADB

| Fact | Value |
|---|---|
| Device | `biscuit` (AEOBC / RS03QR) — Echo Dot Gen 2 |
| SoC | MediaTek MT8163, quad Cortex-A53 |
| CPU ABI | `armeabi-v7a` |
| OS | Fire OS 6575.1 (NS65751/8888N), `ro.build.version.sdk=25`, `ro.build.version.release=7.1.2`, security patch 2026-03-01 |
| Root | `adb root` works; permissive `u:r:su:s0`; TWRP-unlocked (magiskpolicy32 + sepolicy rules + init flags) |
| Kernel | 3.18.19-gaa94dd5a548-dirty |
| Current state | **Stock**: Amazon's Alexa services running, no Wi-Fi lease (wlan0 up but unconnected; OEM netmgrd/wifisvc up; wpa_supplicant running with no lease) |

Confirm all above information. Additional exploration of the device will be
necessary to determine button inputs, LED ring control, mute control, volume
control, etc. — findings are recorded in `docs/` (one file per milestone).

**Working context:** the device is attached over USB (adb) throughout
development and debug — USB in hand is always assumed. The user operates the
Home Assistant instance the node connects to, and performs the node addition
and gate approvals.

---

## 3. Dependencies & references

**Third-party dependencies are added as git submodules, pinned by tag or commit.**
No vendored copies, no in-repo downloads of source. The exception is binary
artifacts (the NDK, the wake models, the OEM libraries, the ffmpeg runtime
binary): they are downloaded — or built from hash-pinned source (ffmpeg, M4) —
at build time, never committed, never delivered. The hashes, versions, and
source revisions live in `manifest.yaml` (repo root), verified by
`scripts/artifacts.py` at the milestone that consumes them (§6, M5; the ffmpeg
artifact landed at M4).

**Rules of use for references:** they answer questions about the unit and the
product — what the OEM pipeline does, what the VPE looks like in HA — not
how to build it. The agent derives its own implementation and records its
findings.

- ESPHome host target — https://esphome.io/components/host/ (the build framework;
  installed in a venv at M0, pinned to the latest available version at that
  time, recorded in the repo — **not** a submodule)
- microWakeWord / esp-micro-speech-features — https://github.com/esphome-libs/esp-micro-speech-features
- microWakeWord models — https://github.com/esphome/micro-wake-word-models (binary artifacts, integrity-pinned; see §6, M5). The `stop` model is not in the collection — it lives in the upstream https://github.com/kahrendt/microWakeWord releases (the VPE's own source), pinned from there
- tflite-micro — https://github.com/tensorflow/tflite-micro (vendored as the synced espressif mirror https://github.com/espressif/esp-tflite-micro — the tree stock ESPHome pins against)
- Reference project — https://github.com/Gamer92000/echo-dot-assist (hardware evidence: it documents how this unit's mixer/AFE/mute/button/ring behave — read it to understand, not to copy)
- HA Voice PE reference — https://github.com/esphome/home-assistant-voice-pe (target behavior — user has the actual PE device)
- Rooting reference — https://xdaforums.com/t/unlock-root-twrp-unbrick-amazon-echo-dot-2nd-gen-2016-biscuit.4761416/ (root is done; reference-only)
- ESPHome external components — https://esphome.io/components/external_components/

---

## 4. Post-root device setup — outcomes, not steps

The unit is rooted (done, out of scope) but still runs stock Fire OS as an
Alexa device: Amazon's user-space voice services own the mic, Amazon's Wi-Fi
stack owns the radio, and nothing launches the satellite. This section defines
the **end state** on the unit — concrete, verifiable outcomes — not the steps.
How to get there (which init mechanism, which install packaging, which Amazon
processes to stop, which Wi-Fi stack owns the radio) is the agent's to derive
(§8) — do not copy a recipe from a reference project; derive this unit's own
solution.

**Known options for getting the satellite onto the unit**

- **Remount `/system`** — write the satellite in place at install time (daemon,
  hook, and config onto a live-mounted `/system`); no recovery image needed.
- **TWRP-installable (boot-root style)** — package the satellite as a
  TWRP-flashable artifact (like the rooting patch) that installs it from the
  recovery image; cleaner, reproducible, survives reboots as a proper install.

Either way, outcomes 1–8 are identical, and both leave the path to stock as the
OEM firmware reflash.

1. **Amazon voice client disabled** — the user-space Amazon/Alexa voice
   services (the processes that consume capture and own wake/utterance state)
   are stopped and prevented from auto-restarting at boot. The low-level audio
   pipeline (AFE: echo cancellation, beamforming, VAD, gain) and the mixer
   keep running exactly as before — never stopped, no firmware or DSP changes,
   no config changes. Verified: no Amazon voice processes in `ps`, and the AFE
   still produces processed capture (exercised in M3).
2. **Daemon launched at boot** — the satellite daemon starts automatically on
   every boot with zero manual adb steps, and is restarted if it exits (a
   restart mechanism of the agent's choosing). It runs as the user, group, and
   SELinux context the audio stack requires (the agent discovers this, §8).
   The launch mechanism (init-level hook or equivalent) is the agent's choice;
   verified across reboots in M8.
3. **AFE state correct and healthy** — with the Amazon voice client gone, the
   AFE must not sit in a stale utterance/listening state that would mute or
   degrade capture: at idle it runs in a clean full-gain listening state. The
   daemon actively drives the utterance/listening state from voice activity
   (M7).
4. **Wi-Fi provisioned** — the device holds a LAN lease and stays connected
   across reboots. Wi-Fi credentials are user-supplied at setup time — never
   in the repo, never in the build, never in the ESPHome config; they live on
   the device (wpa_supplicant or another present network manager — agent's
   exploration). The OEM Wi-Fi management stack is not left fighting the
   radio; which side — OEM or satellite — owns the supplicant is the agent's
   exploration.
5. **Daemon reachable in HA** — the daemon exposes the ESPHome API on the LAN
   (port 6053), protected by an API key (M1); the user adds the device by IP.
6. **Verified** — at the gate: daemon up (correct uid), API port listening,
   HA sees the device with working entities; **user approval**.
7. **Persists across reboot** — a power cycle / reboot brings the full
   satellite up with zero manual steps (verified at the M8 gate).
8. **Path to stock** — a full reflash of the OEM firmware returns the device
   to stock. This is the whole revert story: no separate uninstall mechanism,
   no file-level restoration. The satellite is installed as a separate
   artifact (remounted-`/system` writes or a TWRP-installable package), so a
   stock reflash is a complete revert.

**Milestone ownership.** M1 exercises outcomes 4–6 only, in minimal form
(Wi-Fi + minimal node; it does **not** touch the Amazon voice services, the
AFE, or the mic). M2.5 establishes the dev-stage handoff M3's audio work
presupposes: the OEM user-space services stopped in-session and the daemon in
control (the "stop" half of outcome 1 — boot-time prevention and daemon
auto-launch remain M8's). M3 owns outcomes 1–3 (the audio pipeline needs the
daemon to be the single user-space consumer of capture and to drive AFE
state). M8 completes the boot story: outcome 2 (boot launch with restart), 7
(reboot persistence), and 8 (revert path), packaged as the installable
artifact and verified on a fresh root.

---

## 5. Project structure (fresh — created by the agent)

```
./
  dot.yaml                        # the ESPhome config (grows over milestones)
  secrets.yaml                    # ESPHome secrets (api key) — local, gitignored, never committed
  manifest.yaml                   # pinned artifact versions/hashes (§3) — verified by scripts/artifacts.py
  external_components/            # device-specific components (host overrides + OEM glue)
  external_components/host_compat/deps/  # git submodules, pinned by tag or commit (§3; M4)
  build/                          # local artifacts (NDK, libs, models, binaries) — never committed
  models/                         # wake word .tflite files — never committed (integrity-pinned, §6 M5)
  biscuit/                        # device layer (dev provisioning from M1; install/config at M8)
  scripts/                        # bootstrap / build / device tooling (§6)
  docs/                           # one file per milestone (M0.md … M13.md): status + findings
  references/                     # gitignored references, toolchains, device libs for analysis, etc
```

`deps/`, `build/`, `models/`, and `secrets.yaml` are local — never committed.
Everything else is source. Third-party source lives in `deps/` as submodules; ESPHome is
not one of them (installed in a venv, pinned to the latest version at M0 — §3).

---

## 6. Milestones

Each milestone is gated: **the user approves before the agent proceeds to the
next milestone.** Acceptance criteria are guidance — the final judgment at
every gate is the user's, who decides and allows continuation.

### M0 — — project structure, build system & tooling

**Goal:** the repository builds the minimal node for this device from a fresh workspace.

**Exploration — the agent finds this out (not in the plan):**
- How to build an ESPHome `host` target for this Android ABI: the toolchain,
  how the host platform consumes it, whether static libs are prebuilt, how the
  unit's bionic/libc++ requirements are satisfied, how to handle anything this
  SDK level lacks. Record the mechanism and the compiler evidence.
- How code formatting is enforced. All Python and C code must be formatted
  per ESPHome's rules (the agent records the formatter and how it is enforced).
- How the build invokes the compiler and the device-side pieces, and the exact
  device-side layout (where the binary and the runtime libraries go) — recorded
  in `docs/`.
- Known from prior work: the voice-assistant path on this host build should be
  possible, but a number of ESPHome internal components need to be overridden
  via `external_components` (a supported mechanism for overriding internal
  components). The agent identifies which components must be overridden on this
  build and records them.
- How the daemon's log is exposed for steady-state inspection (ESPHome log
  output preferred — viewable over the API / in HA). Development and debug
  always assume USB (adb) is available.

**Acceptance (the gate):** from a fresh workspace created the build completes and produces a 32-bit ARM ELF binary; the build is
idempotent; the device layout and the recorded findings are in `docs/`;
**user approval required before M1**.

### M1 — Wi-Fi on the device + the minimal node running

**Goal:** the minimal node is reachable from Home Assistant over the LAN; the
user verifies it.

**Wi-Fi is provisioned at the OS level by the satellite — ESPHome's `wifi:`
component is not used (the host target assumes the device already has
network).** This groundwork is for the real post-root setup (§4).

**Exploration — the agent finds this out:**
- How this device comes onto the LAN: the OEM Wi-Fi services must not fight the
  radio; the agent finds the mechanism.
- How the ESPHome API port becomes reachable from the LAN (the unit ships with
  a restrictive firewall — the agent finds the fix).
- How the minimal node is configured (api + one switch) and started.

**Credentials:** Wi-Fi credentials are user-supplied at setup time. Never
committed, never baked into the build, never in the ESPHome config — stored on
the device (wpa_supplicant or another present network manager). The ESPHome
API key uses the standard `secrets.yaml` setup: `dot.yaml` references it via
the `!secret api_key` tag, and `secrets.yaml` is a local file — gitignored,
never committed.

**Acceptance (the gate):** the user adds the node (ESPHome integration,
add-by-IP on the Dot's LAN IP, port 6053, with the API key) and the switch
toggles live. **That is the gate — do not proceed to M2 until the user
approves.**

### M2 — Device controls & hardware enumeration

**Goal:** every device control is enumerated, recorded, and exposed to
ESPHome as plain entities before the audio pipeline is built. The daemon
stays a pure device layer (§0): it exposes; it does not decide what the
controls mean.

**Exploration / build — the agent finds this out:**
- Enumerate and record the hardware facts: the LED ring driver, the volume
  control path, the mic-mute latch (button + audio path), the button
  inputs (mute, vol up, vol down, action, 3.5mm input detect).
- Expose the controls as plain entities: the LED ring as a `light`; volume as
  a `number` (LIPC get/set); the mic-mute latch as a `switch` with two-way
  drive (a physical press and an HA write both settle the physical latch);
  the keys as level `binary_sensor`s. The state→lighting map (including the
  error indication, e.g. HA unreachable) and the key semantics (step size,
  repeat) are assistant-layer behavior — M7 — not the device layer's.

**Acceptance (the gate):** the LED ring lights from HA; volume changes at the
hardware level; the mute latch flips in both directions (press and HA write,
LED and audio-path mute coherent); the keys and the jack read as sensors —
and every finding is recorded in `docs/`. **User approval**.

### M2.5 — Control handoff: OEM services off, daemon in control

**Goal:** a repeatable script (or other means) that stops the OEM user-space
services and launches the daemon, so a single command hands control of the
device to the satellite — the M2 dev state (services stopped by hand) made
reproducible by the user after any reboot.

**Exploration / build — the agent finds this out:**
- The full set of OEM services that own the satellite's control surfaces —
  M2 identified ten (`acebuttond`, `ledcontroller`, `puffin`, `puffinmrmd`,
  `aceinputmanager`, `ace_eventmgr`, `aceusagestatd`, `usagestat_protod`,
  `smarthomed`, `neo-coordinator`) — and the stop mechanism that keeps them
down in-session, including `ledcontroller`, which auto-restarts
  (docs/M2.md §8).
- The script's shape and home (the device layer, `biscuit/`), how it is
  invoked (USB/adb is in hand for dev; on-device execution is preferable if
  it works), how it stops the services and launches the daemon (prefs
  directory, dev launch), and how it verifies the handoff.
- What "daemon controls the device" is verifiably: the stopped services stay
down (no resurrection while the daemon runs), and the daemon owns the ring,
  latch, volume, and inputs with no competing writer (no OEM service
  rewriting the ring fd, the LIPC props, or the latch state).

**Not in scope here:** preventing the services from auto-restarting at boot,
launching the daemon at boot, and the installable artifact — those are M8's
boot story (§4, outcomes 2/7/8). M2.5's findings (which services, the stop
mechanism, the daemon's launch context) feed it directly.

**Acceptance (the gate):** from a stock boot (OEM services running), one
command stops the services and starts the daemon, and the device is
satellite-controlled (the entities work; no OEM service resurrection or
dual-writer on the control surfaces) — and the findings are recorded in
`docs/`. **User approval**.

### M3 — OEM audio pipeline

- External component: capture (16 kHz mono s16) + TTS playback via the OEM
  mixer; the daemon is the single user-space consumer of AFE output. The AFE's
  echo cancellation (playback cancelled from capture) is verified here. The AFE
  utterance/listening state and the coherent hardware mic-mute are deferred to
  M7 (voice-pipeline-adjacent — inert without a wake→record→TTS consumer).
  (As built in M7: the mic-mute was delivered and verified; the AFE
  utterance/listening state turned out not to exist on this OEM surface — no
  writable state, and HA Assist does VAD server-side — so it was dropped.)
  Software ducking on the music write path moves with the media player (M4).
- The reference project (echo-dot-assist, §3) demonstrates the mixer/AFE
  bindings on this unit; the agent confirms them against the unit before
  adopting (§8).
- Acceptance: loopback (record → play back); the daemon is the single user-space
  consumer of AFE output (the disabled Amazon voice client consumes no capture);
  playback cancelled from capture (echo cancellation — the mechanism behind
  no-false-wake). The behavioral items (silence/non-wake quiet,
  TTS-playing-no-false-wake) are exercised with the wake engine in M5/M7.
  **user approval**.

### M4 — Sendspin media player (host)

- External component: the Sendspin media player, ported to the host target.
  The stock `sendspin` component targets ESP32 I2S; the host port writes the
  OEM **Music stream** (48 kHz stereo s16, the stream's native format) through
  the stock `mixer`/`resampler`/`speaker_source` components (host ports) and a
  poll-retry `MixerGetBufPlay`/`release` writer. Music Assistant is the music
  source.
- URL media source (as built, VPE-style): `audio_ffmpeg` — a host port driving
  a hash-pinned static ffmpeg child (§3) for http stream URLs; https deferred
  (needs a TLS artifact).
- Single HA-facing media player (VPE layout): the `speaker_source` player; its
  volume **is** the device master volume (audiod `MainVolume`) — the M2
  `number: volume` entity is removed.
- Ducking: provided by the stock `mixer_speaker.apply_ducking` automation
  action but not wired in `dot.yaml` — there is no TTS engine until M7, so
  audible ducking folds into M7 (as built: the duck applies to the
  `mix_input_media` music input — ducking music means attenuating the music
  input, VPE-style).
- Exploration: how `sendspin` is overridden/ported for host via
  `external_components` (see the M0 note); how Music Assistant discovers and
  configures the device — mDNS is out of scope, so expect manual configuration
  by IP.
- Acceptance: Music Assistant streams music to the speaker end-to-end via
  Sendspin; play/pause/volume/stop work from the HA media player — **user
  approval** (ducking verified in M7).

### M5 — microWakeWord in the daemon

- Host-ported mww (on-device TFLM inference + mww frontend). Verify the
  on-device inference path on the unit until it fires decisively.
- **Model pins:** the wake models this milestone pulls carry a recorded
  source revision and an integrity hash (md5 or sha256) in a manifest
  `scripts/artifacts.py` verifies at setup — nothing is downloaded unchecked.
- Add the mww `stop` model; gate it on playback. **mww must be
  feature-equivalent to the VPE** — wake word **and** stop wake word.
  (As built: the `stop` model is not in the esphome model collection —
  verified — and is pinned from the kahrendt/microWakeWord `stop` release the
  VPE itself references. There is no TTS until M7, so the gate rides the media
  player — enable on play, disable on idle/pause (as built at M7 it stayed
  media-player-tied: armed while music plays, so "stop" can cancel a
  reply/announcement over it). A VPE-style wake-word sensitivity select ships
  with the milestone.)
- Carried from M4 (docs/M4.md §6): the OEM AFE only *partially* cancels the
  48 kHz stereo Music stream (~38% residual). Resolve before the
  no-false-wake gates — candidates: the `LASP_CMD_NOTIFY_MUSIC_STATUS` LIPC
  notification (never sent by us), reference-bus processing, AEC convergence.
  (Unresolved at M5 — carried into M7.)
- Acceptance: silence → quiet; non-wake speech → quiet; wake word → fires;
  "stop" mid-reply cancels; stable across minutes — **user approval**.

### M6 — OEM Pryon engine (HA-selectable)

- External component: binding to the OEM wake library (process-wide — the agent
  finds the ABI and loading mechanism); load the selected word; the OEM stop
  keyword (whatever the OEM engine gives us); emit the same wake signal mww
  uses. Mutually exclusive at runtime — the engine `select` entity is
  introduced in this milestone; the wake word `select` is engine-scoped (§1).
- Acceptance: with `wake_engine: pryon`, the OEM words fire on-device; the
  engine/word `select`s work live in HA — **user approval**.
- As built (docs/M6.md): the engine and its wake word ship as one consolidated
  `select` (HA learns a select's options only at connection — §1), the Pryon
  keyword is "Alexa" (the confirmed model set provides no others), and the OEM
  STOP keyword is a post-wake session-cancel, not a standalone stop word. The
  component binds `libpryon.so` by reverse engineering (dlopen at runtime, never
  bundled); wake sensitivity is wired but inert on this model (docs/M6.md §5).
  Acceptance met: "Alexa" fires on-device and the select works live in HA.

### M6.5 — House-keeping: OEM ABI headers and the FreeRTOS shim split

**Goal:** the two hand-rolled ABI boundaries and the FreeRTOS shim are put in
the shape the rest of the tree already uses — a real, documented header per OEM
library, and one translation unit per shim API. Pure refactoring: **no
behaviour change, no new features, no device-visible difference.** Lands after
M6's gate.

1. **ABI headers named after the library (`lib<name>.h`), one per OEM `.so`.**
   The convention for these headers is the soname of the library they describe, so
   both boundaries read the same: `libpryon.h` (renamed from the current
   `external_components/pryon/pryon_api.h`) and the new `libmixer.h`.

2. **A header for the OEM mixer ABI (`biscuit_audio`).** `libpryon.so` has
   `external_components/pryon/libpryon.h` — the reverse-engineered C ABI of the
   library, declared once and commented with its evidence. The mixer client
   (`/system/lib/libmixerAPI.so`) has no such header: its entry points exist only
   as function-pointer members of `biscuit::MixerApi` plus `dlsym` casts to
   hand-written `decltype`s inside `biscuit_audio.cpp`. Extract
   `external_components/biscuit/libmixer.h` in the `libpryon.h` mould (the file is
   named for the library, not the component — the soname is `libmixerAPI.so`;
   `libmixer.h` is the short form, matching `libpryon.h`):
   - `extern "C"` prototypes for exactly the entry points the daemon uses
     (`MixerOpenRecCh`, `MixerGetBufRecTimed`, `MixerReleaseBufRec`,
     `MixerOpenPlayAdv`, `MixerGetBufPlay`, `MixerReleaseBufPlay`, `MixerClose`,
     `MixerGetRate`, `MixerGetNumCh`, `MixerGetSampleSizeBits`), the opaque
     stream-handle type, and the status codes/semantics recovered at M3
     (docs/M3.md §"mixer API") — the block/wait behaviour, the valid stream
     names, the aipc gid requirement — carried in comments, not just signatures.
   - `MixerApi`'s members become pointers **derived from the header**
     (`decltype(&MixerOpenRecCh)`, …) so the cast and the prototype cannot drift;
     the `dlsym` symbol-name table lives beside the declarations it resolves.
   - **Declarations only — never linked.** No `libmixerAPI.so` at build time, no
     stub, no weak-symbol shim; the prototypes exist so the calls are type-checked
     and the ABI is documented. The runtime `dlopen`-from-`/system/lib`, never
     bundle rule (§3) is unchanged, and `dlsym` remains the only resolution path.
   - The header's signatures are re-verified against the unit's library
     (symbol presence, argument/return shapes) rather than copied from the
     current pointer types — the pointer types are themselves reverse-engineered
     (§8), so they are input to check, not authority.

3. **Rename `pryon_api.h` → `libpryon.h`** (the existing header, so both OEM ABI
   headers follow one rule): file rename plus its single includer
   (`pryon/pryon.h`) and the as-built references in `docs/M6.md`. Content is
   unchanged — it is a name-only change and must not touch the ABI declarations.
   (`host_compat`'s `freertos/` headers are *not* renamed: they stand in for the
   real FreeRTOS sonames and keep the stock names the upstream components include.)

4. **Split `freertos_shim.cpp` per API, mirroring `freertos/`'s headers.** The
   shim is one ~330-line TU holding four unrelated APIs; the headers it
   implements are already separate (`FreeRTOS.h`, `task.h`, `queue.h`,
   `event_groups.h`, `ringbuf.h`). Split it so each implementation file answers
   to one header:
   - `freertos_task.cpp` — `vTaskDelay`/`vTaskSuspend`/`vTaskResume`/
     `xTaskGetTickCount`, the park-on-retire coordination
     (`freertos_shim_set_current_retired`, `freertos_shim_signal_all_parked`),
     and the `esphome::StaticTask` destructor.
   - `freertos_queue.cpp` — `xQueueCreate`/`Send`/`Peek`/`Receive`/`Reset`/`Delete`.
   - `freertos_events.cpp` — the `xEventGroup*` bit ops.
   - `freertos_ringbuf.cpp` — the `xRingbuffer*` static ring buffer.
   - `freertos_shim.cpp` keeps (or becomes) the one-line-per-API umbrella / the
     remaining shared bits, so the README and `docs/` references stay meaningful.
   Constraints: each `freertos/*.h` is untouched (the public surface is the
   contract); per-API file-local state (`EventGroup`, `RingbufImpl`, `ShimQueue`,
   the `*_impl()` accessors) moves into its own TU's anonymous namespace — no
   shared internals, so no new private header. `FreeRTOS.h` stays force-included
   into C TUs only; the split TUs are C++. ESPHome compiles every `.cpp` in a
   component directory, so the split needs no `__init__.py` change — confirm it
   in the build rather than assuming it.

**Acceptance (the gate):** the tree builds clean and produces the same 32-bit
ARM ELF; the daemon runs identically on the unit (M3 loopback + M5/M6 wake still
fire — no regression from the refactor); `libmixer.h` documents the ABI and the
component no longer hand-writes mixer signatures; `libpryon.h` is in place with no
stale `pryon_api.h` reference anywhere; the shim is one file per FreeRTOS header,
`freertos/` unchanged. Findings recorded in `docs/` (the M6.5 delta from
M3/M4/M5/M6 as-built descriptions). **User approval** before M7.

### M7 — HA voice turn (the product)

- `dot.yaml`: the M3 audio component + mww (+ pryon) + `voice_assistant`
  (`use_wake_word: true`) + `api`. Entities: `light` (ring), `mute` switch,
  action-button `binary_sensor` (level, §1), media player (Sendspin, M4); the
  wake engine `select` carried from M6.
- Carried from M3 (inert without a wake→record→TTS consumer): the AFE
  utterance/listening state (gated on voice state) + the coherent hardware
  mic-mute (button + audio path).
- Carried from M4: audible ducking verification (duck music while TTS plays —
  the stock `mixer_speaker.apply_ducking` action on `mix_input_announce`) and
  the music AEC residual (M5's carry-over item).
- Carried from M6: the wake-engine `select` is the consolidated engine+word
  control (§1); cancel semantics are per-engine — mww's `stop` model is
  standalone (gated on TTS/playback), while pryon's STOP keyword fires only in
  the post-wake `awake` window (a session-cancel, docs/M6.md §6). The wake-word
  sensitivity select affects mww only — pryon's model has no sensitivity model
  (docs/M6.md §5).
- The ring shows the error state while HA is unreachable.
- Acceptance: one ESPHome device row; wake → STT → intent → TTS → speaker;
  ring/mute/button/media all work; stop cancels mid-reply — **user approval**.
- As built (docs/M7.md): `voice_assistant` runs in `media_player` mode with
  `use_wake_word: false` — HA's server-side wake fails `wake-engine-missing`
  on this install, and VPE itself uses `false`; the wake engine stays
  on-device. The M3 carry-over AFE utterance/listening state is dropped (no
  such state exists on the OEM surface; HA Assist does VAD/segmentation
  server-side; the AFE runs clean autonomously). Ducking applies to the
  `mix_input_media` music input (VPE parity), fired at the local wake event.
  The stop word (mww `stop` / OEM STOP) finalised semantics: it cancels the
  assistant or an in-flight announcement only — **never music playback**.
  New device-layer work in the biscuit audio component: the OEM Music queue
  was measured absorbing an ~800 ms burst; it is now depth-capped
  (`buffer_duration`, via `MixerGetNumBytes`), flushed on stop (`MixerFlush`),
  and `MixerGetUnderflowMs` is reported as an underflow trip-wire — wake→duck
  and stop latency ~1–2 s → ~300 ms worst case. Acceptance met on user
  testing (the mute-coherence test was skipped at user discretion).

### M7.5 — Polish (ring animations, volume & mute indication)

The voice assistant works end-to-end (M7) but the indication layer is basic:
static ring colors for every state, no volume feedback, no at-a-glance mute.
Other assistants (even the VPE, which is sparse) animate. M7.5 closes that gap.

**LED ring animations** for the assistant states — static color is wrong for
"working" states and can't distinguish *the user* turning the ring on from
*the assistant* taking it over:

1. **Listening** (after wake, recording): spinning animation.
2. **Processing** (thinking / waiting on HA): breathing animation.
3. **Responding** (TTS playing): reverse-spinning animation.
4. **Error** (HA unreachable etc.): breathing **red** animation.
5. **Startup** (optional): a boot animation (rainbow? thrill me, be creative.) while connecting.

Constraints:

- The user's ring configuration is the *basis*: a light configured yellow at
  50% brightness animates yellow at 50% (color/brightness scaled, hue kept)
  — unless a state mandates otherwise (error is red).
- Not exposed to HA as entities — the preference is that speeds, patterns,
  and colors stay **easily editable in the YAML** (configuration, not
  hard-coded in C++). **Exploration topic:** whether the animations can be
  driven from ESPHome YAML at all (automations/intervals/lambdas vs. C++
  light effects vs. device-layer support) is not known yet — the agent finds
  out in M7.5; whichever mechanism lands, keep the tunables in the config.
- Hardware reality (docs/M2.md): 12 segments × RGB behind a single
  whole-ring frame latch; the current `biscuit` light platform is uniform
  color only. Per-segment output and the animation driver are M7.5's
  exploration — the device layer stays *pure* (it exposes frame writes and
  owns no animation logic); the animation behavior belongs to the assistant
  layer / YAML (§0).
- The animations **take over** the ring while they run and **restore the
  user's light setting when done** — the user's setting is the basis (the
  animation scales from its color/brightness), but the animation replaces
  it while active rather than adding to it. The take-over is visible; that's
  the point of the animations.

**Deliverable — effects on the light entity**: pre-canned effects (rainbow,
breathe, spin, …) selectable on the `light` entity, and — *if* the
animations-in-YAML exploration works out — user-defined effects from the
config.

**Fallback if animations-in-YAML is a no-go**: the animations (both the
assistant-state ones above and the light effects) must still be reasonably
easy to edit — as data-driven C/C++ structures in a header file (pattern
tables: per-segment color/brightness over time), not tangled in effect
internals.

**Bonus**: a small terminal simulator that renders ring frames (the 12×RGB
output) so animation tweaks can be visualized without the device.

**Volume indication**: a volume up/down press briefly shows the current
volume on the ring as a bar of N of 12 segments, then returns to whatever
the ring was showing. Pressing beyond an edge flashes instead of stepping
(whole ring at MAX; two segments at the MIN edge — the bar's origin sits one
segment left of top); volume 0 draws nothing at rest; holding a key repeats
the step.

**Mute indication**: the ring shows the mic-mute state at a glance — e.g.
4 segments around the ring held constant red (exact design is the
agent's to propose and the user's to approve).

**Entity / HA polish**:

- **Wake engine vs. wake word selects**: today the consolidated engine+word
  `select` (M6, §1) coexists with the voice assistant's own wake word
  `select` — redundant surfaces. Rework so the engine `select` chooses mww
  vs. pryon, and the wake *word* options show per engine (via the VA's
  `select` if that integration works out; how the two surface cleanly is
  the agent's to derive).
- **Sensitivity masking**: the wake-word sensitivity `select` is a no-op on
  the pryon model (docs/M6.md §5) — mask/hide it when pryon is the active
  engine instead of offering a control that does nothing.
- Acceptance: each voice state is recognizably animated and distinct; a
  user-set color/brightness carries through the animations; volume presses
  flash the level and revert; mute is visible from across the room; the
  engine/word selects are non-redundant and per-engine-honest — **user
  approval**.

**M7.5 as-built — acceptance met (user-tested).** The exploration answered
yes: animations are YAML-driven through a generic `keyframe` light-effect
component (biscuit subcomponent) — per-segment brightness (`mask:`) or RGB
(`colors:`) frame tables with `loop`/`reverse`/`mirror`/`interpolate`
modifiers, compiled to PROGMEM; every tunable stays in the config and the
daemon remains a pure device layer (the ring light is now addressable;
frame writes only, no animation logic). A three-light partition (ring_hw →
led_ring → va_leds) scales the animations from the user's colour/brightness
and lets them play while the ring is off. States: listening = Spin,
thinking = Breathe Fast, responding = Spin Reverse (mirrored), error =
Breathe (red); boot = Rainbow with a 60 s watchdog into the error ring.
Mute = 4 red segments tracking the confirmed hardware latch (uniform
behaviour, per user). Dropped by user decision: the announcement-gain
requirement and the bonus terminal simulator (unneeded). "Selectable on the
`light` entity" landed as state-driven effects on the internal overlay light
(the VPE model); a HA-visible effect list is not critical. Sensitivity
masking uses a static pseudo-option ("n/a (pryon)") — ESPHome has no
runtime entity hiding.

### M8 — Provisioning (CLI) and the boot story

- CLI tool: installs the satellite on the device (per §4's install options)
  and configures Wi-Fi (user-supplied credentials). That is all provisioning
  consists of — adding the device to HA (add-by-IP) is always a separate,
  user-driven task, never part of the CLI. There is no in-place update or OTA
  at this time — the CLI install is the only update path.
- The install layout includes a writable state directory for the daemon's
  prefs (`ESPHOME_PREFDIR` — the unit's rootfs is read-only; M0 §2).
- Runtime artifacts and ports carried from M4: install the static ffmpeg
  binary (built per §3 / `manifest.yaml`) on the device, and persist the
  firewall allowlist for the sendspin WS port **8928** alongside 6053 (M4
  added it to the in-memory iptables only).
- Completes the §4 boot story: the daemon launches at boot (outcome 2, with a
  restart mechanism), survives reboots (outcome 7), and the path to stock
  works (outcome 8) — packaged as the installable artifact and verified on a
  fresh root. Wi-Fi handoff, the firewall, and the OEM voice-service stop are
  driven by M8's own init service (`dot.rc` → `dot-start.sh`, installed under
  `/system/etc/init/`); the M1-era `debug_firewall.sh` hook was dropped
  (user-directed — docs/M8.md §1, §6).
- Acceptance: from a fresh root, the CLI installs the satellite and configures
  Wi-Fi; a fresh boot brings the full satellite up with zero manual steps;
  separately, the user adds the device in HA by IP and the full entity set
  works — **user approval**.

### M9 — mDNS (late-term)

- The satellite becomes discoverable by name on the LAN (mDNS), in addition to
  add-by-IP. M0 verified the ESPHome `mdns` component is a no-op stub on the
  host target; the potential path is an external component that interfaces
  with the host OS. Not required for the product; does not gate M0–M8.
- Acceptance: mDNS discovery works (or the feasible path is defined and
  recorded) — **user approval**.

### M10 — Speaker DSP switch

**Goal:** expose the OEM speaker DSP as an HA `switch`, driven automatically by
jack insertion and manually overridable.

- **Exploration:** is the speaker DSP state controllable from user space at
  all, and through what surface — the user suspects a sysfs exposure like the
  mic privacy state; candidates to check are sysfs, LIPC props, and the mixer
  API. Confirm how the OEM firmware disables the DSP when the 3.5mm jack is
  inserted (jack detect itself already exists from M2) — find the evidence of
  the OEM's own DSP-off behavior and replicate or drive it.
- **Build:** a `switch` exposing the DSP state two-way (HA writes drive the
  DSP; state reflects actual DSP state, including changes made by jack
  insertion). Behavior: DSP auto-disables on jack insert, re-enables on
  removal; the HA switch provides manual override. The exact precedence of
  manual override vs. jack automation (sticky until jack removal, or re-synced
  on every jack event) is settled at implementation and recorded in `docs/`.
- **Acceptance:** the DSP state toggles from HA and the unit's behavior
  measurably/audibly changes (verification method defined in exploration and
  recorded); jack insert/removal drives the DSP automatically — **user
  approval**.

### M11 — HTTPS media streams (ffmpeg TLS)

**Goal:** `audio_ffmpeg` streams over https — committed, not deferred (M4).

- **Exploration/derivation:** two candidate paths, the agent's choice on
  evidence: **(a)** dynamically link the ffmpeg build against the device's
  on-device `libssl`/`libcrypto` (Fire OS 7.1-era — the agent verifies the
  version and ABI compatibility), or **(b)** statically link a hash-pinned
  OpenSSL/BoringSSL into the ffmpeg build (new entries in `manifest.yaml`,
  verified by `scripts/artifacts.py` per §3).
- **Acceptance:** an https stream URL plays end-to-end through the media
  player; http streams keep working (no regression); the chosen path and
  evidence recorded in `docs/` — **user approval**.

### M12 — Sensor telemetry

**Goal:** expose device health sensors to HA. **Wi-Fi RSSI is the priority
item**; the rest is an explore-and-expose sweep.

- **Exploration:** the agent enumerates what telemetry this unit actually
  offers — Wi-Fi RSSI (driver/wpa_supplicant), CPU load, memory, SoC
  temperature, and anything else discoverable — and records what is and isn't
  available (~~known: the Dot Gen 2 has **no ambient light sensor**~~ —
  disproved at M12: biscuit carries a TSL2584 ALS exposed via IIO
  (`calibrated_lux`), donut a TSL2572; it is one of the eight delivered
  entities, docs/M12.md §3).
- **Build:** RSSI as a live `sensor` entity; the agent exposes the sensible
  subset of the discovered sensors (CPU load / memory / temperature are wanted
  at low priority).
- **Acceptance:** RSSI updates live in HA and reflects real signal change; the
  additional sensors report sane values; findings recorded in `docs/` — **user
  approval**.

### M13 — Pryon sensitivity (exploration, conditional deliverable)

**Goal:** dig deeper for a working Pryon sensitivity knob; wire it into HA if
one exists.

- **Exploration:** reverse-engineer `libpryon.so`, its configuration, and the
  keyword model files for a hidden sensitivity/trigger-threshold parameter
  (M6 wired sensitivity but found it inert on this model — docs/M6.md §5).
  Determine definitively whether the model/library honors any sensitivity
  control.
- **Build (conditional):** if a working knob is found, expose it in HA —
  replacing M7.5's static "n/a (pryon)" pseudo-option with a real per-engine
  sensitivity control — and verify it changes pryon's firing behavior across
  levels. If none exists, the deliverable is the documented evidence of the
  dead end; no control ships.
- **Acceptance:** either the sensitivity select works live and demonstrably
  changes pryon behavior (**user verification**), or the exploration findings
  are recorded conclusively — **user approval**.

### M14 — Multi-device support: shared `dot` base + Echo Dot Gen 3 (`donut`)

**Goal:** the same daemon and `dot.yaml` assistant layer run on the Echo Dot
Gen 3 (`donut`, model `AEODN`) as on the Gen 2 (`biscuit`), from a shared
device-agnostic core with a minimal per-device config — no duplication of the
app layer, and one `dot.yaml` that is identical across devices.

**Design (approved):** a C++ base class
`DotComponent` (plus `DotAudioComponent` and the generic `platform: dot` entity
platforms), with `BiscuitComponent` / `DonutComponent` as thin subclasses that
supply only the hardware constants which differ. The device ID is declared as
the base type and the subclass constructed (ESPHome's `ili9xxx` /
`waveshare_epaper` model-select pattern), so every `platform: dot` entity
resolves the device via `use_id(DotComponent)` and dispatches virtually into the
right subclass. There is **no `dot:` device block** — `dot` is a library/base,
not a controller. Device selection is a `packages:` / `!include` fragment holding
only the `biscuit:` / `donut:` block.

**Exploration — the agent finds this out:**
- Explore the donut's hardware control surfaces — privacy/mute latch, volume,
  action/aux buttons, LED ring, audio capture/playback paths — and its init /
  service layout; record the findings in `docs/`.
- Identify which OEM services to stop and which to keep, and any hardware
  constraints the donut imposes.

**Build:**
- Generalize the shared core: move the device-agnostic logic (LED ring,
  OEM-audio bridge, privacy/volume LIPC, key thread, entity wiring) into `dot/`;
  reduce `biscuit/` to a thin device layer; add `donut/`.
- Device-aware installer: pick the device by product name; per-device config +
  service manifest.
- Apply and verify the donut's init/service changes on the unit.

**Acceptance (the gate):** `dot.yaml` + a one-line device fragment build for
**both** devices; the donut enumerates its controls (ring, mute, privacy,
volume, action, aux) and completes a voice turn end-to-end; the biscuit shows no
regression; findings recorded in `docs/`. **User approval.**

---

## 7. Rules

### Commits

- The agent commits only after the user has confirmed the milestone (the user
  approves). No commit before approval — no WIP commits, no auto-commits.
- One commit per milestone, carrying the milestone in the subject
  (e.g. `M3: audio pipeline + loopback`).
- The agent commits as the project's own identity:
  `qwen3.8-pi <qwen3.8-pi@users.noreply.github.com>`.
- No build artifacts, models, or credentials in commits (§5).

### Formatting

- All Python and C code is formatted per ESPHome's rules — the formatter and
  its enforcement are recorded in the repo (§6, M0).

---

## 8. Assumptions to verify (do not inherit)

- The device responds to adb root and this plan's facts on the unit the day it
  is executed — re-verify before building.
- The host build works for this Android ABI (the toolchain, static libs, PCH or
  equivalent are **not** fully proven — §6, M0 is the exploration).
- The voice-assistant path requires overriding a number of ESPHome internal
  components via `external_components`; prior work showed this to be possible
  — the agent confirms which components on this build (§6, M0).
- On-device mww inference works on this host build, stably — §6, M5 is the
  gate; nothing is inherited from any prior attempt.
- The OEM wake library and the audio pipeline behave as the reference
  documents — the reference demonstrates the mixer/AFE/mute/button/ring
  bindings on this unit; **the agent confirms every binding against the unit
  before adopting it** (§3).
- The mww stop model exists in the model collection (§6, M5).
- ~~Sendspin/Music Assistant behave as expected on this audio path~~ —
  confirmed at M4 (server timeline well-behaved, docs/M4.md §15a); the
  remaining M4 items are the user-side acceptance tests (§6, M4).
- The Wi-Fi credentials delivery mechanism (§6, M1).
- Hardware facts from the unit: input devices, latch files, LED driver,
  button, speaker path, and the daemon's required uid/gid/SELinux context —
  all exploration, recorded in `docs/`.

---

## 9. Validation matrix

| Milestone | Gate |
|---|---|
| M0 | fresh workspace builds the minimal node; findings recorded |
| M1 | user adds the node; switch toggles live |
| M2 | controls enumerated + exposed as plain entities; findings recorded |
| M2.5 | one command: OEM services stopped and stay down; daemon in control |
| M3 | loopback; daemon single user-space consumer of AFE output; playback cancelled from capture (echo cancellation) |
| M4 | Sendspin music end-to-end from Music Assistant; HA play/pause/volume/stop (ducking verified in M7) |
| M5 | wake fires; stop cancels; TTS playing → no false wake |
| M6 | OEM words fire; engine/word selects live |
| M6.5 | refactor only: builds clean, daemon behaviour unchanged; `libmixer.h` + `libpryon.h` in place; shim split per header |
| M7 | voice turn end-to-end; all entities work |
| M8 | CLI install + Wi-Fi config; fresh boot, zero manual steps; user adds by IP |
| M9 | mDNS discovery works (or feasible path defined) |
| M10 | DSP switch toggles from HA with audible/measurable effect; jack insert/removal drives DSP automatically |
| M11 | https stream plays end-to-end; http streams unaffected |
| M12 | RSSI live in HA and reflects signal change; additional sensors sane |
| M13 | pryon sensitivity select works live (or conclusive dead-end findings) |
| M14 | both devices build from one `dot.yaml` + device fragment; donut enumerates controls + voice turn end-to-end; biscuit no regression |

**Every row above is a user-approval gate before the next milestone proceeds.**

---

## 10. What this plan does not assume

- Nothing from prior work is inherited as truth: the feasibility notes marked
  "prior work" (§6, M0 and M3) are starting points to confirm on the unit, not
  inherited conclusions. Every other technical claim is verified on the unit,
  or marked as an assumption (§8).
- No hardware map beyond §2 — the device is explored at each milestone, and
  the findings are recorded in the project's `docs/` (one file per milestone).
- No secrets, credentials, or binaries in the repo. Third-party source is
  tracked in `deps/` as submodules (ESPHome itself is not a submodule — it is
  installed in a venv, pinned to the latest version at M0); binaries (the NDK,
  the wake models, the OEM libraries) are pulled at build time, never
  committed, never delivered, and integrity-checked. The ESPHome API key uses
  the standard `secrets.yaml` mechanism — referenced from `dot.yaml`, held in
  a local, never-committed `secrets.yaml` (§6, M1).

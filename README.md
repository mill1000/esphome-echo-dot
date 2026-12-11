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
download).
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
| `scripts/bootstrap.py` | Set up the project's build dependencies (safe to re-run, stdlib-only): `.venv` with the pinned tools (`tools-requirements.txt`: ESPHome + formatters), then `scripts/artifacts.py` (NDK download + verification). |
| `scripts/env.sh` | **Source it** (`. scripts/env.sh`): activates the venv and exports `CC`/`CXX`/`AR`/`OBJDUMP`/`READELF` (+`NDK_TOOLCHAIN`) at the NDK toolchain — what makes `esphome compile` cross-compile for the unit. Refuses to run before `scripts/bootstrap.py` has completed. |
| `scripts/artifacts.py` | Downloads/verifies the binary artifacts pinned in `manifest.yaml` (the NDK today; wake models at M5) into `build/`. Verifies size + sha256 before use. |
| `scripts/build` | Compile `dot.yaml` (toolchain mechanism: `docs/M0.md` §2) and copy the ELF to `build/dot/dot`. Requires the set up environment (bootstrap run, `scripts/env.sh` sourced); fails if not. |
| `scripts/format` | Enforces ESPHome's formatting rules: ruff (lint + format), clang-format (the repo's `.clang-format`), yamllint. Tools come from PATH — `source scripts/env.sh` first. Run before committing. |

Everything under `build/`, `.venv/`, `.esphome/`, `references/` is local
state, never committed (see `.gitignore` and PLAN.md §5).

## Running the node on the unit (development)

Requires the rooted unit attached over USB with adb working (device facts:
PLAN.md §2). Build, then provision Wi-Fi (user-supplied credentials — hidden
SSIDs work), then run the daemon:

```sh
biscuit/provision.sh <ssid> <psk> [--hidden]
adb push build/dot/dot /data/local/tmp/dot
```

Run the daemon in the foreground (logs on this terminal), or detached (logs
on the device):

```sh
adb shell "ESPHOME_PREFDIR=/data/local/dot /data/local/tmp/dot"
```

```sh
adb shell "ESPHOME_PREFDIR=/data/local/dot nohup /data/local/tmp/dot >/data/local/dot/dot.log 2>&1 &"
```

`ESPHOME_PREFDIR` must point at a writable directory — the unit's rootfs is
read-only and ESPHome's default (`~/.esphome/prefs`) fails without it.
Expect one benign linker warning line (`DT_FLAGS_1`) at start — the unit
*requires* PIE (non-PIE builds are rejected at load) and its 2016 linker
does not know the flag. Logs go to stdout (the ESPHome `logger` component);
viewable in HA over the API, or in the redirected file when detached. The
provisioning is dev-form: a reboot restores the OEM Wi-Fi state and the
in-memory firewall rules — re-run provisioning and launch (mechanism and
reboot behavior: `docs/M1.md`). Nothing is installed on the unit during development
(install/boot story is M8).

## Repository layout

```
dot.yaml                        the ESPHome config (grows over milestones)
manifest.yaml                   integrity pins for binary artifacts
tools-requirements.txt          venv tool pins (esphome + formatters)
scripts/                        bootstrap.py / env.sh / artifacts.py / build / format
external_components/            device-specific components (incl. overrides
                                of ESPHome internals — map in docs/M0.md §6)
biscuit/                        device layer (dev provisioning from M1; install/config at M8)
deps/                           third-party source as pinned git submodules
docs/                           one file per milestone (M0.md … M9.md)
build/  models/  references/    local state / artifacts — gitignored
secrets.yaml                    ESPHome secrets (api key, M1) — gitignored
```

## Status

M0 (project structure, build system & tooling) complete — `docs/M0.md`.
M1 (Wi-Fi on the device + the minimal node running) complete, gate passed —
`docs/M1.md`.

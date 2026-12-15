# devices/

Provisioning resources for the supported Echo Dot models. `install.py`
installs either device: it identifies the attached unit by `ro.product.name`,
takes that device's service manifest and init patches from its folder, and
pushes the shared service scripts from `common/`. Both devices build from the
single `dot.yaml` at the repo root — the device fragment is selected by the
`device` substitution — and the shared ESPHome core lives in
`external_components/dot/`.

**Install:**

```
./devices/install.py [config] [--ssid SSID] [--psk PSK] [--hidden] [--name NAME] [--no-verify] [--device SERIAL]
```

Pushes the build artifacts (daemon + ffmpeg), removes and patches the OEM
service definitions, applies the custom firewall rules, sets up Wi-Fi,
reboots, and verifies the ESPHome daemon starts. Re-running it updates the
device in place; there is no OTA.

## Layout

```
devices/
├── install.py         install CLI (host side) — the only update path
├── utils.py           shared module: the AdbDevice class — adb access, the model
│                      registry (DeviceModel), device identity and the ESPHome
│                      build wrapper (ESPHomeBuild) — imported by the other three CLIs
├── start_dev.py       dev launcher CLI (host side): builds (or --no-build to
│                      redeploy the last build), pushes the daemon and ffmpeg
│                      to /data/local/tmp, stops the OEM services (manifest-
│                      driven — donut keeps acebuttond, biscuit stops it), sets
│                      the hostname, applies the firewall + mDNS setup, kills
│                      any existing daemon and launches the dev daemon, so the
│                      two daemons never run at once. --foreground runs the
│                      daemon attached to the adb session (live logs). It never
│                      writes to /system, so a reboot returns the device to the
│                      installed daemon.
├── setup_wifi.py      Wi-Fi setup CLI: run by install.py, also usable
│                      standalone (user-supplied credentials)
├── common/            files shared by both devices; installed to /system/bin/dot/
│   ├── dot-start.sh     device-side boot handoff + daemon launch; sets the
│   │                    kernel hostname, does the Wi-Fi handoff, installs the
│   │                    mDNS service file and restarts avahi
│   ├── dot-firewall.sh  oneshot: applies the on-disk firewall ruleset at boot
│   │                    (iptables-restore)
│   ├── firewall.rules   the satellite firewall ruleset (default-deny;
│   │                    6053/8928/5555 in, mDNS + IGMP, DHCP/DNS/NTP out)
│   └── esphome.service  avahi service-group file. The boot scripts copy it
│                        into the static-service directory, filling __MAC__
│                        from the live wlan0 MAC; the instance name is the %h
│                        wildcard (the kernel hostname), so the node
│                        advertises as echo-dot-<mac>
├── biscuit/           Echo Dot Gen 2 (biscuit_puffin)
│   ├── services.yaml  service manifest for the Gen-2 device
│   └── rc/            init patches for the Gen-2 init tree
└── donut/             Echo Dot Gen 3 (donut_puffin)
    ├── services.yaml  service manifest for the Gen-3 device
    └── rc/            init patches for the Gen-3 init tree
```

`common/dot.rc` is the one shared file the manifests install: our init
service definitions (`dot` + `dot_firewall`) → `/system/etc/init/dot.rc`
(pinned: init scans only that directory for `.rc` files). Both manifests
reference it as `../common/dot.rc`.

## Per-device manifest and `rc/`

- `services.yaml` — the single source of truth for that device: `remove` (rc
  files deleted outright), `patch` (mixed OEM files patched in place — each
  entry pairs a patch with its device target), `add` (our own rc files),
  `services.disallowed` and `services.expected` (the service names the
  install enforces). Consumed by `install.py`.
- `rc/*.patch` — unified diffs applied on the host to the device's mixed OEM init
  files: the installer pulls each target, applies the patch, and pushes it
  back in place. Hand-maintained — re-cut by hand after a firmware bump or a
  change to the suppressed list. The installer appends a canary comment
  stamped with the repo's git hash to each patched file, so a re-run skips a
  target that has already been patched. The patches are derived from a specific
  firmware (`ro.build.display.id`); each device's expected build is declared
  per model in `utils.py` (`DeviceModel.firmware`) and the installer verifies
  the attached unit against it, so the two models can drift apart with an OTA
  to one and not the other.

Donut patches (`init.project.rc.patch` → removes `puffin` + the perfhald/
perfrecoveryd imports; `init.ace.rc.patch` → removes `btmanagerd`;
`init.mt8516.rc.patch` → removes the Amazon services (`BTSinkPlayer`,
`assetmgrd`, `ace_messaging`, `otad`, `healthcheck`, `puffinmrmd`, `cmbd`)
and the `ledcontroller`/`whad_cc`/`avahi-daemon` imports; `init.mt8167.rc.patch`
→ removes `avahi-daemon`, whose mDNS conflicts with ESPHome). Biscuit patches
the mt8163 init tree (`init.project.rc.patch`, `init.ace.rc.patch`,
`init.mt8163_amazon.rc.patch`).

## How donut differs from biscuit

The init tree differs (donut is mt8516/mt8167; biscuit is mt8163) and the
mute architecture is different. Verified donut facts:

- **`acebuttond` is kept.** donut leaves `acebuttond` running: it owns the
  `com.doppler.buttond` `muteState` LIPC property (`8` = mic live, `9` = mic
  muted) that the ESPHome mute switch drives. So it is absent from the
  manifest's `disallowed` list and present in `expected` — and
  `start_dev.py` does not stop it on donut (biscuit stops it).
- **`ace_eventmgr` + `mixer` are load-bearing** for the OEM audio pipeline and
  stay (donut's `mixer` aborts unless `ace_eventmgr` is running).
- **The privacy latch is engage-only in software.** Writing
  `/sys/bus/platform/devices/gpio-privacy/enable` only ever engages the latch
  (other values return `-EINVAL`); the physical button releases it. The donut
  controller must never write `enable`, and must never unbind/rebind the
  `gpio-privacy` driver — rebinding NULL-derefs and panics the kernel.
- **Software mute is the controllable path.** The mute switch writes
  `muteState` via LIPC; the physical button raises `KEY_MUTE` on
  `/dev/input/event1` (`gpio-privacy`) and drives `gpio-privacy/state`, which
  the controller observes to mirror hardware mutes into HA.
- `securetime` is not defined on this firmware, so it is absent from donut's
  `expected` list.

## Status

Both devices build from `dot.yaml` and are verified on hardware (API +
Sendspin + inputs + ring + OEM audio + voice turn with audio).
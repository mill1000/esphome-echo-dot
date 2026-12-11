# biscuit/

Device layer for the Echo Dot Gen 2 (`biscuit` / AEOBC / RS03QR):
install artifacts, device-side layout, and setup material.

**Install (M8):** `./install.sh <ssid> <psk> [--hidden] [--name NAME] [--no-verify]` —
pushes the artifacts, sets up Wi-Fi, reboots into the boot story, and
reports the unit's IP. This is the only update path (no OTA); re-running
it updates. On-device layout and the removal story: docs/M8.md §2. The
install also gives the unit its name — derived from its MAC, or `--name` —
and installs the mDNS service file, so the node is discoverable by name on
the LAN (docs/M9.md).

Contents:

- `install.sh` — the install CLI (host side).
- `setup-wifi.sh` — Wi-Fi setup: run by `install.sh`, also usable standalone
  (user-supplied credentials).
- `start-node.sh` — dev launcher: stops the ten OEM user-space services and
  launches a dev daemon from `/data/local/tmp`. With the M8 install present
  it stops the production `dot` service first, so the two daemons never run
  at once (docs/M8.md §9.1). `--foreground` runs the daemon attached to the
  adb session (live logs, dies with the session) — for debugging.
- `dot.rc` — init service definition → `/system/etc/init/dot.rc`
  (pinned: init scans only that directory for `.rc` files).
- `dot-start.sh` — device-side boot handoff + daemon launch; sets the kernel
  hostname, owns the firewall INPUT chain (satellite ports in, OEM rules
  out), + installs the mDNS service file and restarts avahi (docs/M9.md) →
  `/system/bin/dot/dot-start.sh`.
- `led-stop.sh` — early LED stop: started by `dot.rc`'s trigger the moment
  the OEM boot animation starts (docs/M8.md §5) →
  `/system/bin/dot/led-stop.sh`.
- `esphome.service` — avahi service-group file →
  `/system/bin/dot/esphome.service`. The boot scripts copy it into the
  static-service directory, filling `__MAC__` from the live wlan0 MAC; the
  instance name is the `%h` wildcard (the kernel hostname), so the node
  advertises as `echo-dot-<mac>` (docs/M9.md §4).
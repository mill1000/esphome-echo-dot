# biscuit/

Device layer for the Echo Dot Gen 2 (`biscuit` / AEOBC / RS03QR):
install artifacts, device-side layout, and setup material.

**Install:** 
```
./install.py <ssid> <psk> [--hidden] [--name NAME] [--no-verify] [--device SERIAL]
```

Pushes the build artifacts, removes the OEM service definitions and firewall, 
applies the custom firewall rules, sets up Wi-Fi, verifies the ESPHome daemon starts.

Contents:

- `install.py` — the install CLI (host side): pushes the artifacts, hardens the
  init, configures Wi-Fi, reboots, verifies.
- `setup-wifi.sh` — Wi-Fi setup: run by `install.py`, also usable standalone
  (user-supplied credentials).
- `start-node.sh` — dev launcher: stops the OEM services and the production
  `dot` service, then launches a dev daemon from `/data/local/tmp`, so the two
  daemons never run at once (docs/M8.md §9.1). `--foreground` runs the daemon
  attached to the adb session (live logs, dies with the session) — for debugging.
- `rc/` — the init inputs: the manifest, our init service definitions, and the
  patches applied to the three mixed OEM files:
  - `services.yaml` — the single source of truth: `remove` (rc files deleted
    outright), `patch` (mixed files patched in place — each entry pairs a
    patch with its device target), `add` (our own rc files),
    `services.disallowed` and `services.expected` (the service names the
    install enforces). Consumed by `install.py`.
  - `dot.rc` — our init service definitions (`dot` + `dot_firewall`) →
    `/system/etc/init/dot.rc` (pinned: init scans only that directory for
    `.rc` files).
  - `init.project.rc.patch`, `init.mt8163_amazon.rc.patch`, `init.ace.rc.patch`
    — unified diffs applied on the host to the three mixed OEM files: the
    installer pulls each target, applies the patch, and pushes it back in place.
    Hand-maintained — re-cut by hand after a firmware bump or a change to the
    suppressed list. The installer appends a canary comment stamped with the
    repo's git hash to each patched file, so a re-run skips a target that has
    already been patched.
- `device/` — the non-`.rc` files installed to `/system/bin/dot/`:
  - `dot-start.sh` — device-side boot handoff + daemon launch; sets the kernel
    hostname, does the Wi-Fi handoff, installs the mDNS service file and
    restarts avahi (docs/M9.md). The OEM-service stop and the firewall moved
    out.
  - `dot-firewall.sh` — oneshot: applies the on-disk firewall ruleset at boot
    (`iptables-restore`).
  - `firewall.rules` — the satellite firewall ruleset (default-deny; 6053/8928/
    5555 in, mDNS + IGMP, DHCP/DNS/NTP out).
  - `esphome.service` — avahi service-group file. The boot scripts copy it into
    the static-service directory, filling `__MAC__` from the live wlan0 MAC; the
    instance name is the `%h` wildcard (the kernel hostname), so the node
    advertises as `echo-dot-<mac>` (docs/M9.md §4).
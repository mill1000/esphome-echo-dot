# biscuit/

Device layer for the Echo Dot Gen 2 (`biscuit` / AEOBC / RS03QR):
install artifacts, device-side layout, and setup material (PLAN.md §4, §5).

Contents:

- `provision.sh` — dev Wi-Fi provisioning + API firewall port (M1,
  user-operated; M2 §9).
- `start_node.sh` — the M2.5 control handoff: stops the ten OEM
  user-space services, verifies they are down, and launches the daemon,
  handing the device to the satellite after any reboot (docs/M2.5.md).
  Invoked after the boot completes:
  `adb push biscuit/start_node.sh /data/local/tmp/ && adb shell sh /data/local/tmp/start_node.sh`
  `--foreground` runs the daemon attached to the adb session (live logs,
  dies with the session) — for debugging.

Populated as the milestones progress — the daemon install path, the boot
hook, and the installable artifact live here (M8 packages them).

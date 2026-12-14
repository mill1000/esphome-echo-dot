#!/usr/bin/env python3
"""ESPHome Echo Dot provisioning CLI.

Installs the ESPHome daemon on a rooted unit over adb, disables the OEM
services, configures Wi-Fi, and applies the firewall from an on-disk ruleset.

usage: biscuit/install.py <ssid> <psk> [--hidden] [--name NAME] [--no-verify]
                          [--device SERIAL]
"""

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

import yaml

REPO = Path(__file__).resolve().parent.parent
APP_ROOT = "/system/bin/dot"
FFMPEG = "build/ffmpeg-pkg/bin/ffmpeg"
FIRMWARE = "NS65751"
MANIFEST = Path(f"{REPO}/biscuit/rc/services.yaml")
CANARY_PREFIX = "# esphome-echo-dot:"


def die(msg, code=1):
    print(f"Error. {msg}", file=sys.stderr)
    sys.exit(code)


class Device:
    def __init__(self, serial):
        self.serial = serial

    def adb(self, *args, check=True):
        """Run adb against this device; return stdout."""
        r = subprocess.run(
            ["adb", "-s", self.serial, *args],
            check=False,
            capture_output=True,
            text=True,
        )
        if check and r.returncode != 0:
            die(f"Adb {' '.join(args)} failed: {r.stderr.strip()}")
        return r.stdout

    def shell(self, cmd, *, check=True, ok=False):
        """Run a shell command on the device; returns stdout, or with ok=True
        whether it exited 0."""
        r = subprocess.run(
            ["adb", "-s", self.serial, "shell", cmd],
            check=False,
            capture_output=True,
            text=True,
        )
        if ok:
            return r.returncode == 0
        if check and r.returncode != 0:
            die(f"Device command failed ({r.returncode}): {cmd}")
        return r.stdout.replace("\r", "")

    def root(self):
        """Try to make the adb connection root; return whether it is."""
        if self.shell("id -u").strip() != "0":
            print("Device is not root. Trying adb root")
            self.adb("root", check=False)
            self.adb("wait-for-device")
        return self.shell("id -u").strip() == "0"

    def push(self, local, remote, mode=None, *, inplace=False):
        """Push a file to the device; with inplace=True write over the target
        through a temp file so it keeps its mode/owner/SELinux context."""
        if inplace:
            self.adb("push", str(local), "/data/local/tmp/.dot_patch_tmp")
            self.shell(
                f"cat /data/local/tmp/.dot_patch_tmp > {remote} "
                "&& rm /data/local/tmp/.dot_patch_tmp"
            )
            print(f"  patched: {remote}")
        else:
            self.adb("push", str(local), remote)
            self.shell(
                f"chmod {mode} {remote} && chcon u:object_r:system_file:s0 {remote}"
            )
            print(f"  installed: {remote}")


def list_devices():
    """Serials of fully-attached (state 'device') ADB devices."""
    r = subprocess.run(["adb", "devices"], check=False, capture_output=True, text=True)
    if r.returncode != 0:
        die(f"Command 'adb devices' failed: {r.stderr.strip()}")
    return [
        parts[0]
        for line in r.stdout.splitlines()[1:]
        if len(parts := line.split()) >= 2 and parts[1] == "device"
    ]


def select_device(arg):
    """Return a Device for the target: the only attached device if there is
    one, else require --device."""
    devs = list_devices()
    if not devs:
        die("No ADB device. Is it connected and authorized?")
    if arg:
        if arg not in devs:
            die(
                f"Device '{arg}' is not connected. Connected devices:\n  "
                + "\n  ".join(devs)
            )
        return Device(arg)
    if len(devs) > 1:
        die(
            f"{len(devs)} ADB devices connected. Select device with '--device' argument.\n  "
            + "\n  ".join(devs)
        )
    return Device(devs[0])


def validate_name(name):
    # Lowercase letters, digits and hyphens; must not start or end with a hyphen.
    if re.search(r"[^a-z0-9-]", name):
        die(f"--name '{name}': lowercase letters, digits and hyphens only", 2)
    if name.startswith("-"):
        die(f"--name '{name}': must not start with a hyphen", 2)
    if name.endswith("-"):
        die(f"--name '{name}': must not end with a hyphen", 2)
    if len(name) > 63:
        die(f"--name '{name}': longer than 63 characters", 2)


def build(base, friendly, suffix, mac):
    """Compile ESPHome with the device identity substituted in and return the
    validated ARM ELF32 binary path."""

    cmd = (
        "source scripts/env.sh && esphome"
        f" -s device_name {base} -s device_friendly_name '{friendly}'"
        f" -s mac_suffix {suffix} -s device_mac {mac} compile dot.yaml"
    )
    if subprocess.run(["bash", "-c", cmd], check=False).returncode != 0:
        die("ESPHome build failed.")

    # Find built binary
    found = subprocess.run(
        ["find", ".esphome/build", "-path", f"*/.pioenvs/{base}/program", "-type", "f"],
        check=False,
        capture_output=True,
        text=True,
    )
    progs = [ln for ln in found.stdout.splitlines() if ln.strip()]
    if not progs:
        die(f"Build failed. No artifact named '{base}' found.")

    # Validate binary
    prog = Path(progs[0])
    elf = prog.read_bytes()
    if elf[4] != 1:
        die(f"{prog} is not ELF32")
    if int.from_bytes(elf[18:20], "little") != 40:
        die(f"{prog} is not ARM (e_machine != 0x28)")
    return prog


def setup_services(dev, manifest):
    """Setup system services according the the manifest."""

    # Get git hash for patch canary
    def git_hash():
        """The repo's HEAD git hash, stamped into the patch canary."""
        r = subprocess.run(
            ["git", "rev-parse", "HEAD"], check=False, capture_output=True, text=True
        )
        if r.returncode != 0:
            die("Could not read the repo git hash.")
        return r.stdout.strip()

    canary = f"{CANARY_PREFIX} {git_hash()}"

    # Remove service files
    for f in manifest["remove"]:
        dev.shell(f"rm -f {f}")
        print(f"  deleted: {f}")

    # Patch service files
    for entry in manifest["patch"]:
        target = entry["target"]
        patch_path = Path(f"{MANIFEST.parent}/{entry['src']}")
        if not patch_path.is_file():
            die(f"Missing patch file {patch_path}")

        patch_text = patch_path.read_text(encoding="utf-8")
        with tempfile.TemporaryDirectory() as td:
            local = Path(f"{td}/{Path(target).name}")

            # Pull original file
            dev.adb("pull", target, str(local))

            # Skip targets that already carry our canary; patch is not idempotent.
            if CANARY_PREFIX in local.read_text(encoding="utf-8"):
                print(f"  already been patched: {target}")
                continue
            r = subprocess.run(
                ["patch", str(local)],
                check=False,
                input=patch_text.encode(),
                capture_output=True,
            )
            if r.returncode != 0:
                die(
                    f"Patch failed for {target}:\n"
                    + r.stderr.decode(errors="replace").strip()
                )

            # Mark file as patched
            with local.open("a", encoding="utf-8") as fh:
                fh.write(f"{canary}\n")

            # Push patched file back to device
            dev.push(local, target, inplace=True)

    # Add additional services
    for entry in manifest["add"]:
        dev.push(Path(f"{MANIFEST.parent}/{entry['src']}"), entry["dst"], 644)


def verify_services(dev, manifest):
    """Validate expected services on device."""

    def service_defined(defs, name):
        return re.search(rf":service {re.escape(name)}[ \t]", defs) is not None

    defs = dev.shell(
        'grep -H "^service " /*.rc /system/etc/init/*.rc /vendor/etc/init/*.rc '
        "2>/dev/null || true"
    )
    vfail = False
    for s in manifest["services"]["disallowed"]:
        if service_defined(defs, s):
            print(f"Error. Disallowed service still defined: {s}", file=sys.stderr)
            vfail = True
    for s in manifest["services"]["expected"]:
        if not service_defined(defs, s):
            print(f"Error. Expected service no longer defined: {s}", file=sys.stderr)
            vfail = True
    for f in manifest["remove"]:
        if dev.shell(f"test -e {f} && echo yes", check=False).strip() == "yes":
            print(f"Error. Rc file still present: {f}", file=sys.stderr)
            vfail = True
    if vfail:
        die("Service verification failed.")
    print("Services verified.")


def main():
    os.chdir(REPO)
    p = argparse.ArgumentParser(
        description="Install the ESPHome daemon on a rooted Echo Dot Gen 2 over adb."
    )
    p.add_argument("ssid")
    p.add_argument("psk")
    p.add_argument("--hidden", action="store_true", help="SSID is hidden (scan_ssid)")
    p.add_argument(
        "--name", default="", help="device name (lowercase letters, digits, hyphens)"
    )
    p.add_argument(
        "--no-verify", action="store_true", help="skip post-reboot waits and checks"
    )
    p.add_argument("--device", default=None, help="ADB serial (required if >1 device)")
    args = p.parse_args()

    if args.name:
        validate_name(args.name)

    if not Path(FFMPEG).is_file():
        die(f"Missing {FFMPEG}. Run ./scripts/bootstrap.py")

    if not MANIFEST.is_file():
        die(f"Missing service manifest {MANIFEST}")

    # Validate device root
    dev = select_device(args.device)
    if not dev.root():
        die("Adb root failed. Is the device rooted?")

    # Validate device is running expected FW
    fw = dev.shell("getprop ro.build.display.id").strip()
    if fw != FIRMWARE:
        die(
            f"Expected firmware {FIRMWARE} (ro.build.display.id), found '{fw}'.\n"
            f"The init files in biscuit/rc/ are derived from {FIRMWARE}."
        )

    # Setup device identity
    print("Reading wlan0 MAC address")
    mac = re.sub(
        r"\s", "", dev.shell("cat /sys/class/net/wlan0/address", check=False)
    ).lower()
    if not mac:
        die("Could not read the wlan0 MAC from device.")
    if not re.match(r"^([0-9a-f]{2}:){5}[0-9a-f]{2}$", mac):
        die(f"Unexpected wlan0 MAC '{mac}'. Expected xx:xx:xx:xx:xx:xx")

    if args.name:
        base = friendly = hostname = args.name
        suffix = "false"
    else:
        suffix = "true"
        base = "echo-dot"
        friendly = "Echo Dot"
        hostname = f"echo-dot-{mac.replace(':', '')[-6:]}"
    print(f"Hostname: {hostname}")
    print(f"Friendly Name: {friendly}")
    print(f"MAC: {mac}")

    # Build ESPHome
    print("Building ESPHome...")
    prog = build(base, friendly, suffix, mac)

    # Set hostname
    print(f"Writing hostname file for {hostname}")
    Path("build").mkdir(exist_ok=True)
    Path("build/hostname").write_text(hostname + "\n", encoding="utf-8")

    # Install to device by remounting root as rw
    print("Installing files to device.")
    dev.shell("mount -o rw,remount /")
    if not dev.shell(
        "touch /system/etc/init/.dot_install_probe && rm /system/etc/init/.dot_install_probe",
        ok=True,
    ):
        die("Could not remount / rw")

    # Setup system services
    print("Setting up services")
    manifest = yaml.safe_load(MANIFEST.read_text(encoding="utf-8"))
    setup_services(dev, manifest)

    # Stop any existing daemon
    dev.shell("setprop ctl.stop dot")
    for _ in range(15):
        if not dev.shell("pidof dot 2>/dev/null || true").strip():
            break
        time.sleep(1)

    # Ensure directories exist
    dev.shell(f"mkdir -p {APP_ROOT} && chcon u:object_r:system_file:s0 {APP_ROOT}")

    # Push the binaries and device files
    dev.push(prog, f"{APP_ROOT}/dot", 755)
    dev.push(FFMPEG, f"{APP_ROOT}/ffmpeg", 755)
    dev.push("biscuit/device/dot-start.sh", f"{APP_ROOT}/dot-start.sh", 755)
    dev.push("biscuit/device/dot-firewall.sh", f"{APP_ROOT}/dot-firewall.sh", 755)
    dev.push("biscuit/device/firewall.rules", f"{APP_ROOT}/firewall.rules", 644)
    dev.push("biscuit/device/esphome.service", f"{APP_ROOT}/esphome.service", 644)
    dev.push("build/hostname", f"{APP_ROOT}/hostname", 644)

    # Configure dhcpcd to send hostname
    if not dev.shell("grep -qx hostname /system/etc/dhcpcd/dhcpcd.conf", ok=True):
        dev.shell(
            'sed "/^interface wlan0$/a hostname" /system/etc/dhcpcd/dhcpcd.conf'
            " > /data/local/tmp/dhcpcd.conf.new"
            " && cat /data/local/tmp/dhcpcd.conf.new > /system/etc/dhcpcd/dhcpcd.conf"
            " && rm /data/local/tmp/dhcpcd.conf.new"
        )
        if not dev.shell("grep -qx hostname /system/etc/dhcpcd/dhcpcd.conf", ok=True):
            die("Failed to patch /system/etc/dhcpcd/dhcpcd.conf")

    # Attempt to remount root as ro, but allow it to fail
    if not dev.shell("mount -o ro,remount /", ok=True):
        print("Warning: Failed to remount / as ro. Reboot to restore ro partition.")

    # Configure Wi-Fi
    print(f"Setting up Wi-Fi for '{args.ssid}'")
    wifi_cmd = ["./biscuit/setup-wifi.sh", args.ssid, args.psk]
    if args.hidden:
        wifi_cmd.append("--hidden")
    wifi_cmd += ["--device", dev.serial]
    if subprocess.run(wifi_cmd, check=False).returncode != 0:
        die("Wi-Fi setup failed.")

    # Reboot
    print("Done. Rebooting device.")
    dev.adb("reboot")

    if args.no_verify:
        sys.exit(0)

    # Wait for boot
    print("Waiting for device to boot.")
    dev.adb("wait-for-device")
    booted = False
    for _ in range(60):
        if (
            dev.shell("getprop sys.boot_completed 2>/dev/null", check=False).strip()
            == "1"
        ):
            booted = True
            break
        time.sleep(5)
    if not booted:
        die("Device did not report boot_completed")

    # Verify services
    print("Verifying services")
    verify_services(dev, manifest)

    # Wait for ESPHome to start
    print("Waiting for ESPHome to start.")
    ready = False
    for _ in range(36):
        if dev.shell("pidof dot", check=False).strip() and "inet addr:" in dev.shell(
            "ifconfig wlan0", check=False
        ):
            ready = True
            break
        time.sleep(5)
    if not ready:
        die(
            "ESPHome did not start or Wi-Fi did not connect. "
            "Check /data/local/dot/dot.log on the device."
        )

    wlan_ip = re.search(r"inet addr:([0-9.]+)", dev.shell("ifconfig wlan0"))
    print(f"\nInstall complete. wlan0 IP: {wlan_ip.group(1) if wlan_ip else '?'}")


if __name__ == "__main__":
    main()

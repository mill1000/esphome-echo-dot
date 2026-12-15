#!/usr/bin/env python3
"""ESPHome Echo Dot install CLI.

Install the ESPHome daemon on a rooted unit over adb, disable the OEM
services, install firewall rules and optionally configure Wi-Fi.

usage: devices/install.py [<config.yaml>] [--name NAME] [--device SERIAL]
                          [--ssid SSID] [--psk PSK] [--hidden]
                          [--no-verify]
"""

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

from utils import AdbDevice, ESPHomeBuild, Identity
import yaml

# Root directory for app install
APP_ROOT = "/system/bin/dot"

# FFMPEG binary artifact from build
FFMPEG_BIN = "build/ffmpeg-pkg/bin/ffmpeg"

# Common device scripts
COMMON = "devices/common"


def _setup_services(dev, manifest, device_root):
    """Setup system services according to the manifest."""

    # Prefix for service patch
    CANARY_PREFIX = "# esphome-echo-dot:"

    # Get git hash for patch canary
    def git_hash():
        """The repo's HEAD git hash, stamped into the patch canary."""
        r = subprocess.run(
            ["git", "rev-parse", "HEAD"], check=False, capture_output=True, text=True
        )
        if r.returncode != 0:
            print("Error. Could not read the repo git hash.", file=sys.stderr)
            sys.exit(1)
        return r.stdout.strip()

    canary = f"{CANARY_PREFIX} {git_hash()}"

    # Remove service files
    for f in manifest["remove"]:
        dev.shell(f"rm -f {f}")
        print(f"  deleted: {f}")

    # Patch service files
    for entry in manifest["patch"]:
        target = entry["target"]
        patch_path = Path(f"{device_root}/{entry['src']}")
        if not patch_path.is_file():
            print(f"Error. Missing patch file {patch_path}", file=sys.stderr)
            sys.exit(1)

        patch_text = patch_path.read_text(encoding="utf-8")
        with tempfile.TemporaryDirectory() as td:
            local = Path(f"{td}/{Path(target).name}")

            # Pull original file
            dev.pull(target, local)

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
                print(
                    f"Error. Patch failed for {target}:\n"
                    + r.stderr.decode(errors="replace").strip(),
                    file=sys.stderr,
                )
                sys.exit(1)

            # Mark file as patched
            with local.open("a", encoding="utf-8") as fh:
                fh.write(f"{canary}\n")

            # Push patched file back to device
            dev.push(local, target, inplace=True)

    # Add additional services
    for entry in manifest["add"]:
        dev.push(Path(f"{device_root}/{entry['src']}").resolve(), entry["dst"], 644)


def _verify_services(dev, manifest):
    """Validate expected services on device."""

    def service_defined(defs, name):
        return re.search(rf":service {re.escape(name)}[ \t]", defs) is not None

    defs = dev.shell(
        'grep -H "^service " /*.rc /system/etc/init/*.rc /vendor/etc/init/*.rc '
        "2>/dev/null || true"
    )

    fail = False

    # Ensure disallowed services aren't defined
    for s in manifest["services"]["disallowed"]:
        if service_defined(defs, s):
            print(f"Error. Disallowed service still defined: {s}", file=sys.stderr)
            fail = True

    # Ensure expected services are defined
    for s in manifest["services"]["expected"]:
        if not service_defined(defs, s):
            print(f"Error. Expected service no longer defined: {s}", file=sys.stderr)
            fail = True

    # Ensure service removal took
    for f in manifest["remove"]:
        if dev.shell(f"test -e {f} && echo yes", check=False).strip() == "yes":
            print(f"Error. Service file still present: {f}", file=sys.stderr)
            fail = True

    # Fail if services dont match manifest
    if fail:
        sys.exit(1)

    print("Services verified.")


def main():
    p = argparse.ArgumentParser(
        description=(
            "Install the ESPHome daemon on a rooted Echo Dot (Gen 2 or Gen 3) over adb."
        )
    )
    p.add_argument(
        "config",
        nargs="?",
        default="dot.yaml",
        help="ESPHome YAML config (default: %(default)s).",
    )
    p.add_argument("--name", default="", help="Override the device name in ESPHome.")
    p.add_argument(
        "--device",
        default=None,
        help="Device serial number when ADB detects multiple devices.",
    )
    p.add_argument(
        "--ssid", default=None, help="Wi-Fi SSID. Omit to skip Wi-Fi configuration."
    )
    p.add_argument("--psk", default="", help="Wi-Fi password")
    p.add_argument("--hidden", action="store_true", help="Set when SSID is hidden.")
    p.add_argument(
        "--no-verify", action="store_true", help="Skip post-install verification."
    )
    args = p.parse_args()

    # Change to repo root dirs
    os.chdir(Path(__file__).resolve().parent.parent)

    # Validate name is a valid node name for ESPHome
    if args.name:
        ESPHomeBuild.validate_name(args.name)

    # Validate FFMPEG was built
    if not Path(FFMPEG_BIN).is_file():
        print(
            f"Error. Missing {FFMPEG_BIN}. Run ./scripts/bootstrap.py", file=sys.stderr
        )
        sys.exit(1)

    # Validate YAML config is present
    if not Path(args.config).is_file():
        print(f"Error. ESPHome config '{args.config}' not found.", file=sys.stderr)
        sys.exit(1)

    # Get device and verify root access
    dev = AdbDevice.select(args.device)
    if not dev.root():
        print("Error. Adb root failed. Is the device rooted?", file=sys.stderr)
        sys.exit(1)

    # Print device model and product info
    model = dev.model
    print(f"Device: {model.label} ({model.product})")

    # Validate this device's manifest is present
    if not model.manifest.is_file():
        print(f"Error. Missing service manifest {model.manifest}", file=sys.stderr)
        sys.exit(1)

    # Validate device is running supported FW
    fw = dev.firmware
    if fw != model.firmware:
        print(
            f"Error. Expected firmware {model.firmware}, found '{fw}'.\n",
            file=sys.stderr,
        )
        sys.exit(1)

    # Build device identity
    ident = Identity(dev.mac, args.name)
    print(f"Hostname: {ident.hostname}")
    print(f"Friendly Name: {ident.friendly}")
    print(f"MAC: {ident.mac}")

    # Build ESPHome
    print("Building ESPHome...")
    prog = ESPHomeBuild.build(args.config, model.name, ident)

    # Set hostname
    print(f"Writing hostname file for {ident.hostname}")
    Path("build").mkdir(exist_ok=True)
    Path("build/hostname").write_text(ident.hostname + "\n", encoding="utf-8")

    # Install to device by remounting root as rw
    print("Installing files to device.")
    dev.shell("mount -o rw,remount /")
    if not dev.shell(
        "touch /system/etc/init/.dot_install_probe && rm /system/etc/init/.dot_install_probe",
        ok=True,
    ):
        print("Error. Could not remount / rw", file=sys.stderr)
        sys.exit(1)

    # Setup system services
    print("Setting up services")
    manifest = yaml.safe_load(model.manifest.read_text(encoding="utf-8"))
    _setup_services(dev, manifest, model.manifest.parent)

    # Stop any existing daemon
    dev.shell("setprop ctl.stop dot")
    for _ in range(15):
        if not dev.shell("pidof dot 2>/dev/null || true").strip():
            break
        time.sleep(1)

    print("Installing files to device...")

    # Ensure directories exist
    dev.shell(f"mkdir -p {APP_ROOT} && chcon u:object_r:system_file:s0 {APP_ROOT}")

    # Push the binaries and device files
    dev.push(prog, f"{APP_ROOT}/dot", 755)
    dev.push(FFMPEG_BIN, f"{APP_ROOT}/ffmpeg", 755)
    dev.push(f"{COMMON}/dot-start.sh", f"{APP_ROOT}/dot-start.sh", 755)
    dev.push(f"{COMMON}/dot-firewall.sh", f"{APP_ROOT}/dot-firewall.sh", 755)
    dev.push(f"{COMMON}/firewall.rules", f"{APP_ROOT}/firewall.rules", 644)
    dev.push(f"{COMMON}/esphome.service", f"{APP_ROOT}/esphome.service", 644)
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
            print(
                "Error. Failed to patch /system/etc/dhcpcd/dhcpcd.conf", file=sys.stderr
            )
            sys.exit(1)

    # Attempt to remount root as ro, but allow it to fail
    if not dev.shell("mount -o ro,remount /", ok=True):
        print("Warning: Failed to remount / as ro. Reboot to restore ro partition.")

    # Configure Wi-Fi (skipped when no --ssid is supplied)
    if args.ssid:
        print(f"Setting up Wi-Fi for '{args.ssid}'")
        dev.setup_wifi(args.ssid, args.psk, args.hidden)
    else:
        print("No --ssid supplied; skipping Wi-Fi setup.")

    # Reboot
    print("Done. Rebooting device.")
    dev.command("reboot")

    if args.no_verify:
        sys.exit(0)

    # Wait for boot
    print("Waiting for device to boot.")
    dev.command("wait-for-device")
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
        print("Error. Device did not report boot_completed", file=sys.stderr)
        sys.exit(1)

    # Verify services
    print("Verifying services")
    _verify_services(dev, manifest)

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
        print(
            "Error. ESPHome did not start or Wi-Fi did not connect. "
            "Check /data/local/dot/dot.log on the device.",
            file=sys.stderr,
        )
        sys.exit(1)

    print(f"\nInstall complete. IP: {dev.ipv4() or '?'}")


if __name__ == "__main__":
    main()

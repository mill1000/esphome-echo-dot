#!/usr/bin/env python3
"""Dev launcher for ESPHome on a rooted Echo Dot.

usage: devices/start_dev.py [<config.yaml>] [--no-build] [--foreground] [--name NAME]
                            [--device SERIAL]
"""

import argparse
import os
from pathlib import Path
import subprocess
import sys
import time

from utils import AdbDevice, ESPHomeBuild, Identity
import yaml

# Root directory for dev install
DEV_ROOT = "/data/local/tmp"
DAEMON = f"{DEV_ROOT}/dot"
FFMPEG = f"{DEV_ROOT}/ffmpeg"
DAEMON_NAME = "dot"
PREFSDIR = f"{DEV_ROOT}/prefs"
LOG = f"{DEV_ROOT}/dot.log"
DEV_ESPHOME_SERVICE = f"{DEV_ROOT}/esphome.service"
AVAHI_SERVICE_DIR = "/data/misc/avahi/services"
AVAHI_CONF = "/system/etc/avahi-daemon.conf"
ESPHOME_SERVICE_TEMPLATE = Path(
    f"{Path(__file__).resolve().parent.parent}/devices/common/esphome.service"
)

# FFMPEG binary artifact from build
FFMPEG_BIN = "build/ffmpeg-pkg/bin/ffmpeg"


def _stop_oem_services(dev, services):
    """Stop the provided OEM services."""

    print(f"Stopping OEM services: {' '.join(services)}")
    for s in services:
        dev.shell(f"setprop ctl.stop {s}")

    def svc_is_down(name):
        st = dev.getprop(f"init.svc.{name}")
        return st in {"stopped", ""}

    # Wait for services to stop
    ok = False
    for _ in range(5):
        if all(svc_is_down(s) for s in services):
            ok = True
            break
        time.sleep(1)

    if ok:
        print("OEM services stopped.")
        return

    # List services that failed to stop
    for s in services:
        if not svc_is_down(s):
            print(f"Warning. Failed to stop process: {s}", file=sys.stderr)

    print("Warning. Failed to stop all OEM services.", file=sys.stderr)


def _apply_firewall(dev) -> None:
    """Open the ports on the device to allow ESPHome, Sendspin and mDNS."""
    rules = [
        "INPUT -i wlan0 -p tcp --dport 6053 -j ACCEPT",
        "INPUT -i wlan0 -p tcp --dport 8928 -j ACCEPT",
        "INPUT -i wlan0 -p udp --dport 5353 -j ACCEPT",
        "INPUT -p 2 -j ACCEPT",
    ]
    for rule in rules:
        dev.shell(f"iptables -C {rule} 2>/dev/null || iptables -A {rule}", check=False)


def _setup_mdns(dev, mac):
    """Configure and start avahi to enable mDNS discovery."""
    # Fail if no service template available
    if not ESPHOME_SERVICE_TEMPLATE.is_file():
        print(
            f"Warning: no mDNS service file: {ESPHOME_SERVICE_TEMPLATE}. "
            "mDNS discovery inactive.",
            file=sys.stderr,
        )
        return
    if not dev.shell(f"test -f {AVAHI_CONF}", ok=True):
        print(
            f"Warning: {AVAHI_CONF} not present. mDNS discovery inactive.",
            file=sys.stderr,
        )
        return
    dev.shell(f"mkdir -p {AVAHI_SERVICE_DIR}")
    dev.command("push", str(ESPHOME_SERVICE_TEMPLATE), DEV_ESPHOME_SERVICE)
    if mac:
        dev.shell(
            f'sed "s/__MAC__/{mac}/" {DEV_ESPHOME_SERVICE} '
            f">{AVAHI_SERVICE_DIR}/esphome.service"
        )
    else:
        print("Warning: failed to install the mDNS service file.", file=sys.stderr)
        return
    # Restart avahi (same invocation the production dot-start.sh uses).
    dev.shell(
        f"/system/bin/avahi-daemon -D -f {AVAHI_CONF} --no-drop-root --no-proc-title",
        check=False,
    )
    time.sleep(1)
    if not dev.shell("pidof avahi-daemon 2>/dev/null || true").strip():
        print(
            "Warning: avahi-daemon did not start. mDNS discovery inactive.",
            file=sys.stderr,
        )


def _kill_existing(dev):
    """Stop or kill any existing ESPHome daemon or ffmpeg processes."""
    # Stop existing service
    dev.shell("setprop ctl.stop dot", check=False)

    # Kill existing daemons
    dev.shell(f"pkill -l KILL {DAEMON_NAME} 2>/dev/null || true", check=False)

    # Kill ffmpeg processes
    dev.shell("pkill -l KILL ffmpeg 2>/dev/null || true", check=False)

    # Check for running ESPHome daemon
    for _ in range(15):
        if not dev.shell(f"pidof {DAEMON_NAME} 2>/dev/null || true").strip():
            return
        time.sleep(1)

    pid = dev.shell(f"pidof {DAEMON_NAME} 2>/dev/null || true").strip()
    if pid:
        print(f"Error. Existing daemon did not exit: {pid}", file=sys.stderr)
        sys.exit(1)


def _launch(dev, foreground):
    """Launch the ESPHome daemon."""
    # Environment setup on device
    env = f"mkdir -p {PREFSDIR}; cd /; export ESPHOME_PREFDIR={PREFSDIR}; export HOME={PREFSDIR};"

    # Run in forground
    if foreground:
        print("Running daemon in the foreground (Ctrl-C to stop).")
        # Inherit stdio so logs stream here and Ctrl-C reaches the daemon.
        r = subprocess.run(
            ["adb", "-s", dev.serial, "shell", f"{env} exec {DAEMON}"], check=False
        )
        sys.exit(r.returncode)

    # Run in background
    print(f"Launching daemon: {DAEMON}")
    dev.shell(f"{env} nohup {DAEMON} >{LOG} 2>&1 </dev/null &", check=False)

    time.sleep(3)

    # Check if daemon is running
    pids = dev.shell(f"pidof {DAEMON_NAME} 2>/dev/null || true").split()
    if len(pids) != 1:
        print(
            f"Error. Expected one daemon process, found: {' '.join(pids) or 'none'}",
            file=sys.stderr,
        )
        sys.exit(1)

    print(f"Daemon running (pid {pids[0]})")


def main():
    p = argparse.ArgumentParser(
        description="Build, deploy and launch the dev ESPHome daemon on a rooted Echo Dot."
    )
    p.add_argument(
        "config",
        nargs="?",
        default="dot.yaml",
        help="ESPHome YAML config (default: %(default)s).",
    )
    p.add_argument(
        "--no-build",
        action="store_true",
        help="redeploy the last build without recompiling",
    )
    p.add_argument(
        "--foreground",
        action="store_true",
        help="run the daemon attached (live logs); Ctrl-C stops it",
    )
    p.add_argument("--name", default="", help="Override the device name in ESPHome.")
    p.add_argument(
        "--device",
        default=None,
        help="Device serial number when ADB detects multiple devices.",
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

    if dev.getprop("sys.boot_completed") != "1":
        print("Error. Device not booted.", file=sys.stderr)
        sys.exit(1)

    # Build device identity
    ident = Identity(dev.mac, args.name)
    print(f"Hostname: {ident.hostname}")
    print(f"Friendly Name: {ident.friendly}")
    print(f"MAC: {ident.mac}")

    # Build ESPHome
    if args.no_build:
        print("Using existing build.")
        prog = ESPHomeBuild.locate_program(ident)
    else:
        print("Building ESPHome...")
        prog = ESPHomeBuild.build(args.config, model.name, ident, ffmpeg_path=FFMPEG)

    # Set hostname
    dev.set_hostname(ident.hostname)

    # Disable OEM services according to manifest
    manifest = yaml.safe_load(model.manifest.read_text(encoding="utf-8"))
    services = manifest["services"]["disallowed"]
    _stop_oem_services(dev, services)

    # Stop any existing daemon
    _kill_existing(dev)

    # Push binaries to device
    dev.push(prog, DAEMON, 755)
    dev.push(FFMPEG_BIN, FFMPEG, 755)

    # Configure firewall and mdns
    _apply_firewall(dev)
    _setup_mdns(dev, ident.mac.replace(":", ""))

    print(f"IP: {dev.ipv4() or 'unknown'}")
    _launch(dev, args.foreground)


if __name__ == "__main__":
    main()

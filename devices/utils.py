"""Device provisioning and build utilities."""

import dataclasses
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time


@dataclasses.dataclass(frozen=True)
class DeviceModel:
    """Dataclass describing a supported Echo Dot model."""

    product: str  # Device product name: ro.product.name
    name: str  # Device name
    label: str  # Human-friendly name
    firmware: str  # Expected device version: ro.build.display.id

    @property
    def folder(self) -> Path:
        """This device's resource folder."""
        return Path(f"{Path(__file__).resolve().parent.parent}/devices/{self.name}")

    @property
    def manifest(self) -> Path:
        """Path to this device's service manifest."""
        return Path(f"{self.folder}/services.yaml")


# Support device models
MODELS = [
    DeviceModel("biscuit_puffin", "biscuit", "Echo Dot Gen 2", "NS65751"),
    DeviceModel("donut_puffin", "donut", "Echo Dot Gen 3", "NS65751"),
]


class AdbDevice:
    """An Echo Dot device connected via ADB."""

    def __init__(self, serial):
        self.serial = serial
        self._model = None

    @classmethod
    def attached(cls):
        """List attached ADB devices as (serial, device) pairs."""
        r = subprocess.run(
            ["adb", "devices", "-l"], check=False, capture_output=True, text=True
        )
        if r.returncode != 0:
            print(
                f"Error. Command 'adb devices -l' failed: {r.stderr.strip()}",
                file=sys.stderr,
            )
            sys.exit(1)

        # Build list of device
        devs = []
        for line in r.stdout.splitlines()[1:]:
            parts = line.split()
            if len(parts) >= 2 and parts[1] == "device":
                model = next(
                    (p.split(":", 1)[1] for p in parts if p.startswith("device:")), "?"
                )
                devs.append((parts[0], model))

        return devs

    @classmethod
    def select(cls, serial=None):
        """Return an AdbDevice for the matching serial number, or the only attached device."""
        devs = cls.attached()
        if not devs:
            print("Error. No ADB devices connected.", file=sys.stderr)
            sys.exit(1)

        listing = "\n  ".join(f"{serial} ({model})" for serial, model in devs)

        # Select device by serial
        if serial:
            if serial not in [serial for serial, _ in devs]:
                print(
                    f"Error. Device '{serial}' is not connected. Attached devices:\n  "
                    + listing,
                    file=sys.stderr,
                )
                sys.exit(1)
            return cls(serial)

        # Print available device
        if len(devs) > 1:
            print(
                f"Error. {len(devs)} ADB devices connected. Specify a device with --device.\n  "
                + listing,
                file=sys.stderr,
            )
            sys.exit(1)

        return cls(devs[0][0])

    def command(self, *args, check=True):
        """Run an adb command."""
        r = subprocess.run(
            ["adb", "-s", self.serial, *args],
            check=False,
            capture_output=True,
            text=True,
        )
        if check and r.returncode != 0:
            print(
                f"Error. Adb {' '.join(args)} failed: {r.stderr.strip()}",
                file=sys.stderr,
            )
            sys.exit(1)

        return r.stdout

    def shell(self, cmd, *, check=True, ok=False):
        """Run a shell command on the device."""
        r = subprocess.run(
            ["adb", "-s", self.serial, "shell", cmd],
            check=False,
            capture_output=True,
            text=True,
        )

        if ok:
            return r.returncode == 0

        if check and r.returncode != 0:
            print(
                f"Error. Device command failed ({r.returncode}): {cmd}", file=sys.stderr
            )
            sys.exit(1)

        return r.stdout.replace("\r", "")

    def getprop(self, prop):
        """Read a system property."""
        return self.shell(f"getprop {prop}").strip()

    def root(self):
        """Attempt to make the adb connection root."""
        if self.shell("id -u").strip() != "0":
            print("Device is not root. Trying adb root")
            self.command("root", check=False)
            self.command("wait-for-device")

        return self.shell("id -u").strip() == "0"

    def push(self, local, remote, mode=None, *, inplace=False):
        """Push a file to the device and set the mode. Use inplace to overwrite the file in place."""
        if inplace:
            self.command("push", str(local), "/data/local/tmp/.dot_patch_tmp")
            self.shell(
                f"cat /data/local/tmp/.dot_patch_tmp > {remote}"
                " && rm /data/local/tmp/.dot_patch_tmp"
            )
        else:
            self.command("push", str(local), remote)
            self.shell(
                f"chmod {mode} {remote} && chcon u:object_r:system_file:s0 {remote}"
            )

    def pull(self, remote, local):
        """Pull a file from the device."""
        self.command("pull", remote, str(local))

    @property
    def product(self):
        """Product name according to 'ro.product.name'."""
        return self.getprop("ro.product.name")

    @property
    def firmware(self):
        """Firmware version according to 'ro.build.display.id'."""
        return self.getprop("ro.build.display.id")

    @property
    def mac(self):
        """wlan0 MAC address"""
        mac = re.sub(
            r"\s", "", self.shell("cat /sys/class/net/wlan0/address", check=False)
        ).lower()
        if not mac:
            print("Error. Failed to read the wlan0 MAC from device.", file=sys.stderr)
            sys.exit(1)

        if not re.match(r"^([0-9a-f]{2}:){5}[0-9a-f]{2}$", mac):
            print(
                f"Error. Unexpected wlan0 MAC '{mac}'. Expected xx:xx:xx:xx:xx:xx",
                file=sys.stderr,
            )
            sys.exit(1)

        return mac

    def ipv4(self):
        """wlan0 IPv4 address"""
        m = re.search(r"inet addr:([0-9.]+)", self.shell("ifconfig wlan0", check=False))

        return m.group(1) if m else None

    @property
    def model(self):
        """The DeviceModel for this device resolved from 'ro.product.name'."""
        if self._model is None:
            product = self.product
            self._model = next((m for m in MODELS if m.product == product), None)
            if self._model is None:
                supported = ", ".join(f"{m.product} ({m.label})" for m in MODELS)
                print(
                    f"Error. Unsupported device '{product}'. Supported devices: {supported}",
                    file=sys.stderr,
                )
                sys.exit(1)

        return self._model

    def set_hostname(self, hostname: str):
        """Set the kernel hostname."""
        if hostname and hostname != "localhost":
            self.shell(f"echo {hostname} > /proc/sys/kernel/hostname")

    @staticmethod
    def _build_wpa_conf(ssid, psk, hidden):
        """Create a wpa_supplicant.conf for the provided SSID and PSK."""

        # WPA supplicant template
        WPA_CONF_TEMPLATE = """
        ctrl_interface=/data/misc/wifi/sockets
        disable_scan_offload=1
        update_config=1
        p2p_no_group_iface=1
        wowlan_triggers=any
        network={{
        {scan}  ssid="{ssid}"
        psk="{psk}"
        }}
        """

        # Set scan_ssid=1 for a hidden SSID
        scan = "  scan_ssid=1\n" if hidden else ""

        return WPA_CONF_TEMPLATE.format(ssid=ssid, psk=psk, scan=scan)

    def setup_wifi(self, ssid, psk, hidden=False):
        """Configure + connect Wi-Fi on the device."""

        # Service to stop before configuring Wi-Fi
        STOP_SERVICES = ["netmgrd", "wifisvc", "p2p_supplicant", "wpa_supplicant"]

        # File to write
        WPA_CONF = "/data/misc/wifi/wpa_supplicant.conf"

        print("Stopping OEM Wi-Fi management services: " + ", ".join(STOP_SERVICES))
        for s in STOP_SERVICES:
            self.shell(f"setprop ctl.stop {s}")

        print(f"Creating network config for '{ssid}'")
        conf = self._build_wpa_conf(ssid, psk, hidden)
        with tempfile.NamedTemporaryFile(
            "w", encoding="utf-8", suffix=".conf", delete=False
        ) as fh:
            fh.write(conf)
            local_tmp = fh.name

        try:
            print(f"Writing network config to {WPA_CONF}")
            self.push(local_tmp, WPA_CONF, inplace=True)
        finally:
            Path(local_tmp).unlink(missing_ok=True)

        # Ensure proper owner and permissions
        self.shell(f"chown wifi:wifi {WPA_CONF}")
        self.shell(f"chmod 660 {WPA_CONF}")

        print("Restarting wpa_supplicant")
        self.shell("setprop ctl.start wpa_supplicant")

        print("Waiting for wpa_supplicant to run")
        state = ""
        for _ in range(90):
            out = self.shell("wpa_cli -i wlan0 status || true", check=False)
            m = re.search(r"^wpa_state=(\S+)", out, re.MULTILINE)
            state = m.group(1) if m else ""
            if state == "COMPLETED":
                break
            time.sleep(1)
        if state != "COMPLETED":
            print(
                f"Error. wpa_supplicant did not reach COMPLETED "
                f"(last state: {state or 'unknown'})",
                file=sys.stderr,
            )
            sys.exit(1)

        print("Restarting dhcpcd-wlan0 and waiting for a lease")
        self.shell("setprop ctl.start dhcpcd-wlan0")

        print("Waiting for IP")
        ip = ""
        for _ in range(45):
            ip = self.ipv4() or ""
            if ip:
                break
            time.sleep(1)
        if not ip:
            print("Error. No lease on wlan0 after 45s", file=sys.stderr)
            sys.exit(1)

        print(f"Wi-Fi connected. wlan0 IP: {ip}")
        return ip


class Identity:
    """An ESPHome identity."""

    def __init__(self, mac: str, name=""):
        self.mac = mac
        if name:
            self.base = name
            self.friendly = name
            self.hostname = name
            self.suffix = "false"
        else:
            self.base = "echo-dot"
            self.friendly = "Echo Dot"
            self.hostname = f"echo-dot-{self.mac.replace(':', '')[-6:]}"
            self.suffix = "true"


class ESPHomeBuild:
    """Host-side ESPHome build operations."""

    @staticmethod
    def validate_name(name: str):
        """Validate the provided name is a valid ESPHome node name."""
        if re.search(r"[^a-z0-9-]", name):
            print(
                f"Error. --name '{name}': lowercase letters, digits and hyphens only",
                file=sys.stderr,
            )
            sys.exit(1)
        if name.startswith("-"):
            print(
                f"Error. --name '{name}': must not start with a hyphen", file=sys.stderr
            )
            sys.exit(1)
        if name.endswith("-"):
            print(
                f"Error. --name '{name}': must not end with a hyphen", file=sys.stderr
            )
            sys.exit(1)
        if len(name) > 63:
            print(f"Error. --name '{name}': longer than 63 characters", file=sys.stderr)
            sys.exit(1)

    @staticmethod
    def locate_program(identity):
        """Find & validate the built."""
        base = identity.base
        found = subprocess.run(
            [
                "find",
                ".esphome/build",
                "-path",
                f"*/.pioenvs/{base}/program",
                "-type",
                "f",
            ],
            check=False,
            capture_output=True,
            text=True,
        )
        progs = [ln for ln in found.stdout.splitlines() if ln.strip()]
        if not progs:
            print(
                f"Error. No build artifact named '{base}' found under .esphome/build.",
                file=sys.stderr,
            )
            sys.exit(1)
        prog = Path(progs[0])
        elf = prog.read_bytes()
        if elf[4] != 1:
            print(f"Error. {prog} is not ELF32", file=sys.stderr)
            sys.exit(1)
        if int.from_bytes(elf[18:20], "little") != 40:
            print(f"Error. {prog} is not ARM (e_machine != 0x28)", file=sys.stderr)
            sys.exit(1)
        return prog

    @staticmethod
    def build(config, device_name, identity, ffmpeg_path=None):
        """Compile ESPHome `config` for `device_name` with `identity`"""

        cmd = (
            "source scripts/env.sh && esphome"
            f" -s device {device_name} -s device_name {identity.base}"
            f" -s device_friendly_name '{identity.friendly}'"
            f" -s mac_suffix {identity.suffix} -s device_mac {identity.mac}"
            + (f" -s ffmpeg_path {ffmpeg_path}" if ffmpeg_path else "")
            + f" compile {config}"
        )
        if subprocess.run(["bash", "-c", cmd], check=False).returncode != 0:
            print("Error. ESPHome build failed.", file=sys.stderr)
            sys.exit(1)
        return ESPHomeBuild.locate_program(identity)

#!/usr/bin/env python3
"""Wi-Fi setup CLI for a rooted Echo Dot over adb."""

import argparse

from utils import AdbDevice


def main():
    p = argparse.ArgumentParser(description="Configure Wi-Fi on a rooted Echo Dot.")
    p.add_argument("ssid", help="Wi-Fi SSID.")
    p.add_argument("psk", help="Wi-Fi password")
    p.add_argument("--hidden", action="store_true", help="Set when SSID is hidden.")
    p.add_argument(
        "--device",
        default=None,
        help="Device serial number when ADB detects multiple devices.",
    )
    args = p.parse_args()

    dev = AdbDevice.select(args.device)
    dev.setup_wifi(args.ssid, args.psk, args.hidden)
    print("Done")


if __name__ == "__main__":
    main()

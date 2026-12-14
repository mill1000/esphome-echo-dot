#!/usr/bin/env bash
# Wi-Fi setup: configure Wi-Fi on the device

set -euo pipefail

# Function to print usage
usage() {
  echo "usage: setup-wifi.sh <ssid> <psk> [--hidden] [--device SERIAL]" >&2
  exit 2
}

# Parse arguments
SSID=""
PSK=""
HIDDEN=0
DEVICE=""
while [ $# -gt 0 ]; do
  case "$1" in
    --hidden)
      HIDDEN=1
      shift
      ;;
    --device)
      DEVICE="${2:-}"
      [ -n "$DEVICE" ] || usage
      shift 2
      ;;
    *)
      if [ -z "$SSID" ]; then
        SSID="$1"
      elif [ -z "$PSK" ]; then
        PSK="$1"
      else
        usage
      fi
      shift
      ;;
  esac
done
[ -n "$SSID" ] && [ -n "$PSK" ] || usage

# adb invocation, targeting a specific device when --device is given
ADB=(adb)
if [ -n "$DEVICE" ]; then
  ADB+=(-s "$DEVICE")
fi

# Function to execute one command on the device's shell
dev() { "${ADB[@]}" shell "$@"; }

# Stop OEM wifi management
echo "Stopping OEM Wi-Fi management services: netmgrd, wifisvc, p2p_supplicant, wpa_supplicant"
dev "setprop ctl.stop netmgrd"
dev "setprop ctl.stop wifisvc"
dev "setprop ctl.stop p2p_supplicant"
dev "setprop ctl.stop wpa_supplicant"

# Write the full config (OEM globals verbatim + the network block) to a temp file
echo "Creating network config for '$SSID'"
tmp_conf=$(mktemp)
{
  echo 'ctrl_interface=/data/misc/wifi/sockets'
  echo 'disable_scan_offload=1'
  echo 'update_config=1'
  echo 'p2p_no_group_iface=1'
  echo 'wowlan_triggers=any'
  if [ "$HIDDEN" -eq 1 ]; then
    # scan_ssid=1: probe for the SSID instead of waiting for a broadcast
    printf 'network={\n  scan_ssid=1\n  ssid="%s"\n  psk="%s"\n}\n' "$SSID" "$PSK"
  else
    printf 'network={\n  ssid="%s"\n  psk="%s"\n}\n' "$SSID" "$PSK"
  fi
} >"$tmp_conf"

# Push config to device
echo "Writing network config to /data/misc/wifi/wpa_supplicant.conf"
"${ADB[@]}" push "$tmp_conf" /data/local/tmp/dot_wifi_conf >/dev/null
rm -f "$tmp_conf"

# Copy config to destination and adjust permissions
dev "cat /data/local/tmp/dot_wifi_conf > /data/misc/wifi/wpa_supplicant.conf"
dev "chown wifi:wifi /data/misc/wifi/wpa_supplicant.conf"
dev "chmod 660 /data/misc/wifi/wpa_supplicant.conf"

# Restart wpa_supplicant
echo "Restarting wpa_supplicant"
dev "setprop ctl.start wpa_supplicant"

# Poll for WLAN up
echo "Waiting for wpa_supplicant to run"
state=""
for _ in $(seq 1 90); do
  state=$({ dev "wpa_cli -i wlan0 status" || true; } 2>/dev/null | sed -n 's/^wpa_state=//p')
  [ "$state" = "COMPLETED" ] && break
  sleep 1
done
[ "$state" = "COMPLETED" ] || {
  echo "Error. wpa_supplicant did not reach COMPLETED (last state: ${state:-unknown})" >&2
  exit 1
}

# Restart DHCP for wlan0
echo "Restarting dhcpcd-wlan0 and waiting for a lease"
dev "setprop ctl.start dhcpcd-wlan0"

# Wait for lease
echo "Waiting for IP"
ip=""
for _ in $(seq 1 45); do
  ip=$({ dev "ifconfig wlan0" || true; } 2>/dev/null | sed -n 's/^[[:space:]]*inet addr:\([0-9.]*\).*/\1/p')
  [ -n "$ip" ] && break
  sleep 1
done
[ -n "$ip" ] || {
  echo "Error. No lease on wlan0 after 45s" >&2
  exit 1
}

# Report IP
echo "Wi-fi connected. wlan0 IP: $ip"

echo "Done"

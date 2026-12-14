#!/usr/bin/env bash
# ESPHome Echo Dot provisioning CLI
# Install the ESPHome daemon on the rooted unit over adb and configures Wi-Fi.
#
# usage: biscuit/install.sh <ssid> <psk> [--hidden] [--name NAME] [--no-verify]

readonly APP_ROOT=/system/bin/dot
readonly FFMPEG="build/ffmpeg-pkg/bin/ffmpeg"

set -euo pipefail

# Switch to project root
cd "$(dirname "$0")/.."

# Function to print usage
usage() {
  echo "usage: install.sh <ssid> <psk> [--hidden] [--name NAME] [--no-verify]" >&2
  exit 2
}

# Parse arguments
SSID=""
PSK=""
NAME=""
HIDDEN=0
NOVERIFY=0
while [ $# -gt 0 ]; do
  case "$1" in
    --name)
      NAME="${2:-}"
      [ -n "$NAME" ] || usage
      shift 2
      ;;
    --hidden)
      HIDDEN=1
      shift
      ;;
    --no-verify)
      NOVERIFY=1
      shift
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

# Validate name argument
if [ -n "$NAME" ]; then
  case "$NAME" in
    *[!a-z0-9-]*)
      echo "Invalid --name '$NAME': lowercase letters, digits and hyphens only" >&2
      exit 2
      ;;
    -*)
      echo "Invalid --name '$NAME': must not start with a hyphen" >&2
      exit 2
      ;;
    *-*)
      echo "Invalid --name '$NAME': must not end with a hyphen" >&2
      exit 2
      ;;
  esac
  if [ "${#NAME}" -gt 63 ]; then
    echo "Invalid --name '$NAME': longer than 63 characters" >&2
    exit 2
  fi
fi

# Check for required build artifacts
[ -f "$FFMPEG" ] || {
  echo "Error. Missing build/ffmpeg-pkg/bin/ffmpeg. Run ./scripts/bootstrap.py" >&2
  exit 1
}

# Function to run command on device
dev() { adb shell "$@"; }

# Check for device, and ADB root
adb get-state >/dev/null 2>&1 || {
  echo "Error. No device attached over adb." >&2
  exit 1
}
if [ "$(dev "id -u" | tr -d '\r')" != "0" ]; then
  echo "Device is not root. Trying adb root"
  adb root >/dev/null 2>&1 || true
  adb wait-for-device
fi
[ "$(dev "id -u" | tr -d '\r')" = "0" ] || {
  echo "Error. adb root failed. Is the device rooted?" >&2
  exit 1
}

# Get device MAC address
echo "Reading wlan0 MAC address"
MAC=$(dev "cat /sys/class/net/wlan0/address" 2>/dev/null | tr -d ' \t\r\n')
[ -n "$MAC" ] || {
  echo "Error. Could not read the wlan0 MAC from device." >&2
  exit 1
}

MAC=$(printf '%s' "$MAC" | tr 'A-F' 'a-f')
if ! [[ "$MAC" =~ ^([0-9a-f]{2}:){5}[0-9a-f]{2}$ ]]; then
  echo "Error. Unexpected wlan0 MAC '$MAC'. Expected xx:xx:xx:xx:xx:xx" >&2
  exit 1
fi

# Use name if provided, otherwise derive from MAC
if [ -n "$NAME" ]; then
  BASE="$NAME"
  FRIENDLY="$NAME"
  HOSTNAME="$NAME"
  SUFFIX=false
else
  # Get MAC address suffix
  SUF=${MAC//:/}
  SUF=${SUF: -6}

  BASE="echo-dot"
  FRIENDLY="Echo Dot"
  HOSTNAME="echo-dot-$SUF"
  SUFFIX=true
fi
echo "Hostname: $HOSTNAME"
echo "Friendly Name: $FRIENDLY"
echo "MAC: $MAC"

# Build ESPHome using with device identity substitutes
echo "Building ESPHome..."
source scripts/env.sh
esphome -s device_name "$BASE" -s device_friendly_name "$FRIENDLY" -s mac_suffix "$SUFFIX" -s device_mac "$MAC" compile dot.yaml

# Find compiled binary
PROG=$(find .esphome/build -path "*/.pioenvs/$BASE/program" -type f 2>/dev/null | head -1)
[ -n "$PROG" ] || {
  echo "Error. Build failed. No artifact named '$BASE' found." >&2
  exit 1
}

# Validate binary cross-compiled for proper target
[ "$(od -An -j4 -N1 -t u1 "$PROG" | tr -d ' ')" = "1" ] || {
  echo "Error. $PROG is not ELF32" >&2
  exit 1
}
[ "$(od -An -j18 -N2 -t u2 "$PROG" | tr -d ' ')" = "40" ] || {
  echo "Error. $PROG is not ARM (e_machine != 0x28)" >&2
  exit 1
}

# Write hostname file
echo "Writing hostname file for $HOSTNAME"
mkdir -p build/
printf '%s\n' "$HOSTNAME" >build/hostname

# Install to device by remounting root as rw
echo "Installing files to device."
dev "mount -o rw,remount /"
if ! dev "touch /system/etc/init/.dot_install_probe && rm /system/etc/init/.dot_install_probe"; then
  echo "Error. Could not remount / rw" >&2
  exit 1
fi

# Stop any existing daemon
dev "setprop ctl.stop dot"
for _ in $(seq 1 15); do
  [ -z "$(dev 'pidof dot 2>/dev/null || true' | tr -d '\r')" ] && break
  sleep 1
done

# Ensure directories exist
dev "mkdir -p $APP_ROOT && chcon u:object_r:system_file:s0 $APP_ROOT"

# Push a file to the device: <local> <remote> <mode>.
# chcon labels the file with the system_file SELinux context
# otherwise an enforcing kernel denies init and the daemon read/execute access.
push() {
  adb push "$1" "$2" >/dev/null
  dev "chmod $3 $2 && chcon u:object_r:system_file:s0 $2"
  echo "  installed: $2"
}

# Push binaries and service script to device
push "$PROG" $APP_ROOT/dot 755
push "$FFMPEG" $APP_ROOT/ffmpeg 755
push biscuit/dot-start.sh $APP_ROOT/dot-start.sh 755
push biscuit/led-stop.sh $APP_ROOT/led-stop.sh 755
push biscuit/esphome.service $APP_ROOT/esphome.service 644
push build/hostname $APP_ROOT/hostname 644
push biscuit/dot.rc /system/etc/init/dot.rc 644

# Configure dhcpd to send hostname
if ! dev "grep -qx hostname /system/etc/dhcpcd/dhcpcd.conf"; then
  dev 'sed "/^interface wlan0$/a hostname" /system/etc/dhcpcd/dhcpcd.conf > /data/local/tmp/dhcpcd.conf.new && cat /data/local/tmp/dhcpcd.conf.new > /system/etc/dhcpcd/dhcpcd.conf && rm /data/local/tmp/dhcpcd.conf.new'
  dev "grep -qx hostname /system/etc/dhcpcd/dhcpcd.conf" || {
    echo "Error. Failed to patch /system/etc/dhcpcd/dhcpcd.conf" >&2
    exit 1
  }
fi

# Attempt to remount root as ro, but allow it to fail
dev "mount -o ro,remount /" || echo "Warning: Failed to remount / as ro. Reboot to restore ro partition." >&2

# Configure Wi Fi using script
echo "==> Setting up Wi-Fi for '$SSID'"
if [ "$HIDDEN" = 1 ]; then
  ./biscuit/setup-wifi.sh "$SSID" "$PSK" --hidden
else
  ./biscuit/setup-wifi.sh "$SSID" "$PSK"
fi

# Reboot device
echo "Done. Rebooting device."
adb reboot

# Exit immediately if --no-verify specified
if [ "$NOVERIFY" = 1 ]; then
  exit 0
fi

# Wait for boot
echo "Waiting for device to boot."
adb wait-for-device
booted=0
for _ in $(seq 1 60); do
  [ "$(dev "getprop sys.boot_completed" 2>/dev/null | tr -d '\r')" = "1" ] && {
    booted=1
    break
  }
  sleep 5
done
[ "$booted" = 1 ] || {
  echo "Error. Device did not report boot_completed" >&2
  exit 1
}

# Wait for ESPHome to start
echo "Waiting for ESPHome to start."
ready=0
for _ in $(seq 1 36); do
  if dev "pidof dot" 2>/dev/null | grep -q . &&
    dev "ifconfig wlan0" 2>/dev/null | grep -q "inet addr:"; then
    ready=1
    break
  fi
  sleep 5
done
if [ "$ready" != 1 ]; then
  echo "Error. ESPHome did not start or Wi-Fi did not connect. Check /data/local/dot/dot.log on the device." >&2
  exit 1
fi

WLAN_IP=$(dev "ifconfig wlan0" | sed -n 's/^[[:space:]]*inet addr:\([0-9.]*\).*/\1/p' | head -1)
echo
echo "Install complete. wlan0 IP: $WLAN_IP"

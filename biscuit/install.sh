#!/usr/bin/env bash
# ESPHome Echo Dot provisioning CLI
# Install the ESPHome daemon on the rooted unit over adb and configures Wi-Fi.
#
# usage: biscuit/install.sh <ssid> <psk> [--hidden] [--no-verify]

set -euo pipefail

# Switch to project root
cd "$(dirname "$0")/.."

# Function to print usage
usage() { echo "usage: install.sh <ssid> <psk> [--hidden] [--no-verify]" >&2; exit 2; }

# Parse arguments
SSID=""
PSK=""
HIDDEN=0
NOVERIFY=0
while [ $# -gt 0 ]; do
  case "$1" in
    --hidden) HIDDEN=1; shift ;;
    --no-verify) NOVERIFY=1; shift ;;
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

dev() { adb shell "$@"; }

# Check for required build artifacts
DOT="build/dot/dot"
FFMPEG="build/ffmpeg-pkg/bin/ffmpeg"
[ -f "$DOT" ] || { echo "Missing build/dot/dot — run: bash scripts/build.sh" >&2; exit 1; }
[ -f "$FFMPEG" ] || { echo "Missing build/ffmpeg-pkg/bin/ffmpeg — run: ./scripts/bootstrap.py" >&2; exit 1; }

# Validate binary cross-compiled for proper target
[ "$(od -An -j4 -N1 -t u1 "$DOT" | tr -d ' ')" = "1" ] || { echo "$DOT is not ELF32" >&2; exit 1; }
[ "$(od -An -j18 -N2 -t u2 "$DOT" | tr -d ' ')" = "40" ] || { echo "$DOT is not ARM (e_machine != 0x28)" >&2; exit 1; }

# Check for device root and ADB
adb get-state >/dev/null 2>&1 || { echo "No device attached over adb." >&2; exit 1; }
if [ "$(adb shell id -u | tr -d '\r')" != "0" ]; then
  echo "Device is not root — trying adb root"
  adb root >/dev/null 2>&1 || true
  adb wait-for-device
fi
[ "$(adb shell id -u | tr -d '\r')" = "0" ] || { echo "adb root failed — the unit must be rooted." >&2; exit 1; }

# Install to device by remounting root as rw
echo "Installing files to device."
dev "mount -o rw,remount /"
# The remount is verified by a write probe (it has been observed to not take)
if ! dev "touch /system/etc/init/.dot_install_probe && rm /system/etc/init/.dot_install_probe"; then
  echo "ERROR: Could not remount / rw" >&2; 
  exit 1
fi

# Stop any existing daemon
dev "setprop ctl.stop dot"
for _ in $(seq 1 15); do
  [ -z "$(dev 'pidof dot 2>/dev/null || true' | tr -d '\r')" ] && break
  sleep 1
done

# Ensure directories exist
dev "mkdir -p /system/bin/dot && chcon u:object_r:system_file:s0 /system/bin/dot"

# Push a file to the device: <local> <remote> <mode>.
# chcon labels the file with the system_file SELinux context 
# otherwise an enforcing kernel denies init and the daemon read/execute access.
push() {
  adb push "$1" "$2" >/dev/null
  dev "chmod $3 $2 && chcon u:object_r:system_file:s0 $2"
  echo "  installed: $2"
}

# Push binaries and service script to device
push "$DOT" /system/bin/dot/dot 755
push "$FFMPEG" /system/bin/dot/ffmpeg 755
push biscuit/dot-start.sh /system/bin/dot/dot-start.sh 755
push biscuit/led-stop.sh /system/bin/dot/led-stop.sh 755
push biscuit/dot.rc /system/etc/init/dot.rc 644

# Attempt to remount root as ro, but allow it to fail
dev "mount -o ro,remount /" || echo "Warning: / is still rw — any reboot restores ro" >&2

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
  [ "$(adb shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = "1" ] && { booted=1; break; }
  sleep 5
done
[ "$booted" = 1 ] || { echo "Device did not report boot_completed" >&2; exit 1; }

# Wait for ESPHome to start
echo "Waiting for ESPHome to start."
ready=0
for _ in $(seq 1 36); do
  if dev "pidof dot" 2>/dev/null | grep -q . &&
     dev "ifconfig wlan0" 2>/dev/null | grep -q "inet addr:"; then
    ready=1; break
  fi
  sleep 5
done
if [ "$ready" != 1 ]; then
  echo "Error: ESPHome=e did not start or Wi-Fi did not connect. Check /data/local/dot/dot.log on the device." >&2
  exit 1
fi

WLAN_IP=$(dev "ifconfig wlan0" | sed -n 's/^[[:space:]]*inet addr:\([0-9.]*\).*/\1/p' | head -1)
echo
echo "Install complete. wlan0 IP: $WLAN_IP"
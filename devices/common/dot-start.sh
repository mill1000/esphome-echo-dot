#!/system/bin/sh
# ESPHome Echo Dot startup - init runs this at boot_completed

readonly APP_ROOT=/system/bin/dot
readonly DAEMON_NAME=dot
readonly DAEMON=$APP_ROOT/$DAEMON_NAME
readonly PREFSDIR=/data/local/dot
readonly LOG=$PREFSDIR/dot.log
readonly AVAHI_SERVICE=$APP_ROOT/esphome.service
readonly AVAHI_CONF=/system/etc/avahi-daemon.conf

# OEM network services to stop once the wlan interface is available
readonly NET_SERVICES="netmgrd wifisvc p2p_supplicant"

# Check if device has booted
[ "$(getprop sys.boot_completed)" = "1" ] || {
  echo "Error. Device not booted." >&2
  exit 1
}

# Check if binary is present
[ -x "$DAEMON" ] || {
  echo "Error. Daemon binary not present at $DAEMON." >&2
  exit 1
}

# Init can only start services in the adbd domain, re-execute as root if needed
if [ "$(cat /proc/self/attr/current)" != "u:r:su:s0" ]; then
  exec runcon u:r:su:s0 /system/bin/sh "$0" "$@"
fi

# Clear the LED boot animation
echo 0 >/sys/bus/i2c/devices/0-003f/boot_animation 2>/dev/null || true

# Wait for wlan0 to come up
radio=0
for _ in $(seq 1 90); do
  [ -d /sys/class/net/wlan0 ] && {
    radio=1
    break
  }
  sleep 1
done
[ "$radio" = 1 ] || echo "Warning: No wlan0 interface available." >&2

# Stop OEM network services
for s in $NET_SERVICES; do
  setprop ctl.stop "$s"
done

# Wait for p2p_supplicant to release wlan0
for _ in $(seq 1 10); do
  [ "$(getprop init.svc.p2p_supplicant)" = "running" ] || break
  sleep 1
done

# Set hostname
if [ -f $APP_ROOT/hostname ]; then
  DEV_HOSTNAME=$(cat $APP_ROOT/hostname | tr -d ' \t\r\n')
  [ -n "$DEV_HOSTNAME" ] && [ "$DEV_HOSTNAME" != localhost ] &&
    echo "$DEV_HOSTNAME" >/proc/sys/kernel/hostname
fi

# Start wpa_supplicant and dhcpd
[ "$(getprop init.svc.wpa_supplicant)" = "running" ] || setprop ctl.start wpa_supplicant
[ "$(getprop init.svc.dhcpcd-wlan0)" = "running" ] || setprop ctl.start dhcpcd-wlan0

# Print hostname, MAC and IP
WLAN_MAC=$(cat /sys/class/net/wlan0/address 2>/dev/null | tr -d ' \t\r\n' | tr 'A-F' 'a-f' | tr -d ':')
WLAN_IP=$(ip addr show wlan0 2>/dev/null | awk '/inet /{print $2; exit}' | cut -d/ -f1)
echo "Hostname: $(cat /proc/sys/kernel/hostname)"
echo "MAC: ${WLAN_MAC:-unknown}"
echo "IP: ${WLAN_IP:-unknown}"

# Configure mDNS if files are present
if [ -f "$AVAHI_SERVICE" ] && [ -f "$AVAHI_CONF" ]; then
  # Replace MAC address filler in service file with actual MAC
  mkdir -p /data/misc/avahi/services
  if [ -n "$WLAN_MAC" ]; then
    sed "s/__MAC__/$WLAN_MAC/" "$AVAHI_SERVICE" >/data/misc/avahi/services/esphome.service
  else
    echo "Warning: failed to install the mDNS service file." >&2
  fi

  # Restart avahi
  if [ -f /data/misc/avahi/services/esphome.service ]; then
    /system/bin/avahi-daemon -D -f "$AVAHI_CONF" --no-drop-root --no-proc-title
    sleep 1
    if [ -z "$(pidof avahi-daemon 2>/dev/null)" ]; then
      echo "Warning: avahi-daemon did not start. mDNS discovery inactive." >&2
    fi
  else
    echo "Warning: no mDNS service file. mDNS inactive." >&2
  fi
else
  echo "Warning: no mDNS service file: $AVAHI_SERVICE. mDNS discovery inactive." >&2
fi

# Kill any existing daemon and stray ffmpeg children, and wait for them to exit
pkill -l KILL "$DAEMON_NAME" 2>/dev/null || true
pkill -l KILL ffmpeg 2>/dev/null || true
for _ in $(seq 1 15); do
  [ -z "$(pidof "$DAEMON_NAME" 2>/dev/null)" ] && break
  sleep 1
done
if [ -n "$(pidof "$DAEMON_NAME" 2>/dev/null)" ]; then
  echo "Error. Existing daemon did not exit: $(pidof "$DAEMON_NAME")" >&2
  exit 1
fi

# Ensure preference directory exists
mkdir -p "$PREFSDIR"

# Start the ESPHome node
cd / || exit 1
export ESPHOME_PREFDIR=$PREFSDIR
export HOME=$PREFSDIR

echo "Launching daemon: $DAEMON"
exec "$DAEMON" >"$LOG" 2>&1 </dev/null

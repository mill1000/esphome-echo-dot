#!/system/bin/sh
# Dev launcher: stops the OEM services and relaunches a dev daemon

readonly DEV_ROOT=/data/local/tmp
readonly DAEMON_NAME=dot
readonly DAEMON=$DEV_ROOT/$DAEMON_NAME
readonly PREFSDIR=$DEV_ROOT/prefs
readonly LOG=$DEV_ROOT/dot.log
readonly AVAHI_SERVICE=$DEV_ROOT/esphome.service
readonly AVAHI_CONF=/system/etc/avahi-daemon.conf

# OEM services to stop
readonly SERVICES="puffin puffinmrmd smarthomed acebuttond aceinputmanager \
aceusagestatd usagestat_protod neo-coordinator ledcontroller avahi-daemon \
otad ace_otad trackerd ace_metricd ace_coex_metric acedropboxd logmgr \
halo-hub-broker halo-bssid-scan ahe shs LocalAutoSvc UdssCampSvc amakit_server commsd assetmgrd"

# Parse options
FOREGROUND=0
for arg in "$@"; do
  case "$arg" in
    --foreground) FOREGROUND=1 ;;
  esac
done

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

# Stop the OEM services
echo "Stopping OEM services: $SERVICES"
for s in $SERVICES; do
  setprop ctl.stop "$s"
done

# Verify they are down
ok=0
for _ in $(seq 1 15); do
  all=1
  for s in $SERVICES; do
    [ "$(getprop init.svc.$s)" = "stopped" ] || all=0
  done
  [ "$all" = 1 ] && {
    ok=1
    break
  }
  sleep 1
done
if [ "$ok" != 1 ]; then
  for s in $SERVICES; do
    [ "$(getprop init.svc.$s)" = "stopped" ] || echo "Error. Failed to stop process: $s" >&2
  done
  exit 1
fi
echo "OEM services stopped."

# Set hostname
if [ -f $DEV_ROOT/hostname ]; then
  DEV_HOSTNAME=$(cat $DEV_ROOT/hostname | tr -d ' \t\r\n')
  [ -n "$DEV_HOSTNAME" ] && [ "$DEV_HOSTNAME" != localhost ] &&
    echo "$DEV_HOSTNAME" >/proc/sys/kernel/hostname
fi

# Print hostname, MAC and IP
WLAN_MAC=$(cat /sys/class/net/wlan0/address 2>/dev/null | tr -d ' \t\r\n' | tr 'A-F' 'a-f' | tr -d ':')
WLAN_IP=$(ip addr show wlan0 2>/dev/null | awk '/inet /{print $2; exit}' | cut -d/ -f1)
echo "Hostname: $(cat /proc/sys/kernel/hostname)"
echo "MAC: ${WLAN_MAC:-unknown}"
echo "IP: ${WLAN_IP:-unknown}"

# Add an iptables rule if not already present (check-then-add, idempotent)
add_firewall_rule() {
  iptables -C $1 2>/dev/null || iptables -A $1
}

# Open the dot's ports:
#   6053: ESPHome API
#   8928: Sendspin WS server
for port in 6053 8928; do
  add_firewall_rule "INPUT -i wlan0 -p tcp --dport $port -j ACCEPT"
done

# Allow mDNS port 5353 & IGMP membership
add_firewall_rule "INPUT -i wlan0 -p udp --dport 5353 -j ACCEPT"
add_firewall_rule "INPUT -p 2 -j ACCEPT"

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

# Stop the production boot service if installed
setprop ctl.stop dot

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

cd / || exit 1
export ESPHOME_PREFDIR=$PREFSDIR
export HOME=$PREFSDIR

if [ "$FOREGROUND" = 1 ]; then
  # Foreground: run attached so the logs stream to this session and Ctrl-C
  # stops the daemon. Not detached, nothing written to the log file.
  echo "Running daemon in the foreground (Ctrl-C to stop)."
  exec "$DAEMON"
fi

# Start the process in the background
echo "Launching daemon: $DAEMON"
nohup "$DAEMON" >"$LOG" 2>&1 </dev/null &

sleep 3

# Get process ID
# shellcheck disable=SC2046  # intentional word splitting: pidof prints one pid per word
set -- $(pidof $DAEMON_NAME)
[ $# -eq 1 ] || {
  echo "Error. More than one daemon process found: ${*:-none}" >&2
  exit 1
}

echo "Daemon running (pid $1)"

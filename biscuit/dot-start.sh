#!/system/bin/sh
# ESPHome Echo Dot startup — init runs this at boot_completed

readonly DAEMON=/system/bin/dot/dot
readonly DAEMON_NAME=dot
readonly PREFSDIR=/data/local/dot
readonly LOG=$PREFSDIR/dot.log

# List of OEM services to stop. Puffin is stopped first as it can restart the ledcontroller
readonly SERVICES="puffin puffinmrmd smarthomed acebuttond aceinputmanager \
ace_eventmgr aceusagestatd usagestat_protod neo-coordinator ledcontroller"

# Network services to stop
readonly NET_SERVICES="netmgrd wifisvc p2p_supplicant"

# Check if device has booted
[ "$(getprop sys.boot_completed)" = "1" ] || { echo "Device not booted." >&2; exit 1; }

# Check if binary is present
[ -x "$DAEMON" ] || { echo "Daemon binary not present at $DAEMON." >&2; exit 1; }

# init can only start services in the adbd domain
if [ "$(cat /proc/self/attr/current)" != "u:r:su:s0" ]; then
  exec runcon u:r:su:s0 /system/bin/sh "$0" "$@"
fi

# Wait for wla0 up
radio=0
for _ in $(seq 1 90); do
  [ -d /sys/class/net/wlan0 ] && { radio=1; break; }
  sleep 1
done
[ "$radio" = 1 ] || echo "Warning: wlan0 still absent after 90 s; Wi-Fi handoff may fail." >&2

# Stop OEM network services
for s in $NET_SERVICES; do
  setprop ctl.stop "$s"
done

# Wait for p2p_supplicant to release wlan0
for _ in $(seq 1 10); do
  [ "$(getprop init.svc.p2p_supplicant)" = "running" ] || break
  sleep 1
done

# Start wpa_supplicant and dhcpd
[ "$(getprop init.svc.wpa_supplicant)" = "running" ] || setprop ctl.start wpa_supplicant
[ "$(getprop init.svc.dhcpcd-wlan0)" = "running" ] || setprop ctl.start dhcpcd-wlan0

# Wait for OEM firewall service to stop
for _ in $(seq 1 15); do
  [ "$(getprop init.svc.def_firewall)" = "stopped" ] && break
  sleep 1
done

# Flush existing rules 
iptables -F INPUT

# Allow loopback and established connections
iptables -A INPUT -i lo -j ACCEPT
iptables -A INPUT -p tcp -m state --state RELATED,ESTABLISHED -j ACCEPT
iptables -A INPUT -p udp -m state --state RELATED,ESTABLISHED -j ACCEPT

# Open the dot's ports:
#   6053: ESPHome API
#   8928: Sendspin WS server
for port in 6053 8928; do
  iptables -A INPUT -i wlan0 -p tcp --dport "$port" -j ACCEPT
done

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
  [ "$all" = 1 ] && { ok=1; break; }
  sleep 1
done
if [ "$ok" != 1 ]; then
  for s in $SERVICES; do
    [ "$(getprop init.svc.$s)" = "stopped" ] || echo "Error. Failed to stop process: $s" >&2
  done
  exit 1
fi
echo "OEM services down."

# Stop OEM boot animation
setprop ctl.stop boot2_anim_start
echo 0 > /sys/bus/i2c/devices/0-003f/boot_animation 2>/dev/null || true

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
exec "$DAEMON" >>"$LOG" 2>&1 </dev/null
#!/system/bin/sh
# ESPHome Echo Dot startup - init runs this at boot_completed

readonly APP_ROOT=/system/bin/dot
readonly DAEMON_NAME=dot
readonly DAEMON=$APP_ROOT/$DAEMON_NAME
readonly PREFSDIR=/data/local/dot
readonly LOG=$PREFSDIR/dot.log
readonly AVAHI_SERVICE=$APP_ROOT/esphome.service
readonly AVAHI_CONF=/system/etc/avahi-daemon.conf

# OEM services to stop: voice/UI stack, software update, telemetry/metrics/log collection, Alexa runtime
# ace_eventmgr must be left running to keep mixer alive (AIPC power server /dev/aipc/6)
# Puffin is stopped first as it can restart the ledcontroller
readonly SERVICES="puffin puffinmrmd smarthomed acebuttond aceinputmanager \
aceusagestatd usagestat_protod neo-coordinator ledcontroller avahi-daemon \
otad ace_otad trackerd ace_metricd ace_coex_metric acedropboxd logmgr \
halo-hub-broker halo-bssid-scan ahe shs LocalAutoSvc UdssCampSvc amakit_server commsd assetmgrd"

# Network services to stop
readonly NET_SERVICES="netmgrd wifisvc p2p_supplicant"

# Check if device has booted
[ "$(getprop sys.boot_completed)" = "1" ] || { echo "Error. Device not booted." >&2; exit 1; }

# Check if binary is present
[ -x "$DAEMON" ] || { echo "Error. Daemon binary not present at $DAEMON." >&2; exit 1; }

# init can only start services in the adbd domain
if [ "$(cat /proc/self/attr/current)" != "u:r:su:s0" ]; then
  exec runcon u:r:su:s0 /system/bin/sh "$0" "$@"
fi

# Stop OEM boot animation
setprop ctl.stop boot2_anim_start
echo 0 > /sys/bus/i2c/devices/0-003f/boot_animation 2>/dev/null || true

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
echo "OEM services stopped."

# Wait for wlan0 to come up
radio=0
for _ in $(seq 1 90); do
  [ -d /sys/class/net/wlan0 ] && { radio=1; break; }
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
    echo "$DEV_HOSTNAME" > /proc/sys/kernel/hostname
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

# Wait for OEM firewall service to stop
for _ in $(seq 1 15); do
  [ "$(getprop init.svc.def_firewall)" = "stopped" ] && break
  sleep 1
done

# Add an iptables rule
add_firewall_rule() {
  chain=$1; shift
  iptables -A "$chain" "$@" || echo "Warning: iptables -A $chain $* failed" >&2
}

# Flush all existing rules
for t in filter nat mangle raw; do
  iptables -t "$t" -F 2>/dev/null
  iptables -t "$t" -X 2>/dev/null
done
for c in INPUT OUTPUT FORWARD; do
  iptables -P "$c" DROP || echo "Warning: iptables -P $c DROP failed" >&2
done

# Allow loopback and established connections
add_firewall_rule INPUT -i lo -j ACCEPT
add_firewall_rule INPUT -m state --state RELATED,ESTABLISHED -j ACCEPT

# Allow ESPHome API & Sendspin
for port in 6053 8928; do
  add_firewall_rule INPUT -i wlan0 -p tcp --dport $port -j ACCEPT
done

# Allow mDNS port 5353 & IGMP membership
add_firewall_rule INPUT -i wlan0 -p udp --dport 5353 -j ACCEPT
add_firewall_rule INPUT -p 2 -j ACCEPT

# Allow loopback and established connections
add_firewall_rule OUTPUT -o lo -j ACCEPT
add_firewall_rule OUTPUT -o wlan0 -m state --state RELATED,ESTABLISHED -j ACCEPT

# Allow DHCP
add_firewall_rule OUTPUT -o wlan0 -p udp --sport 68 --dport 67 -j ACCEPT  # DHCP

# Allow DNS, NTP, mDNS
for port in 53 123 5353; do
  add_firewall_rule OUTPUT -o wlan0 -p udp --dport $port -j ACCEPT
done

# Allow TCP DNS
add_firewall_rule OUTPUT -o wlan0 -p tcp --dport 53 -j ACCEPT             # DNS (TCP)

# Allow IGMP membership
add_firewall_rule OUTPUT -p 2 -j ACCEPT                                   # IGMP

# Allow connections to private networks (RFC1918)
for net in 10.0.0.0/8 172.16.0.0/12 192.168.0.0/16; do
  add_firewall_rule OUTPUT -o wlan0 -d $net -j ACCEPT
done

# Configure mDNS if files are present
if [ -f "$AVAHI_SERVICE" ] && [ -f "$AVAHI_CONF" ]; then
  # Replace MAC address filler in service file with actual MAC
  mkdir -p /data/misc/avahi/services
  if [ -n "$WLAN_MAC" ]; then
    sed "s/__MAC__/$WLAN_MAC/" "$AVAHI_SERVICE" > /data/misc/avahi/services/esphome.service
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
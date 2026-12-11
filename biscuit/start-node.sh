#!/system/bin/sh
# Dev launcher: stops the OEM services and relaunches a dev daemon from /data/local/tmp

readonly DAEMON=/data/local/tmp/dot
readonly DAEMON_NAME=dot
readonly PREFSDIR=/data/local/dot
readonly LOG=$PREFSDIR/dot.log

# List of OEM services to stop. Puffin is stopped first as it can restart the ledcontroller
readonly SERVICES="puffin puffinmrmd smarthomed acebuttond aceinputmanager \
ace_eventmgr aceusagestatd usagestat_protod neo-coordinator ledcontroller"

# Parse options
FOREGROUND=0
for arg in "$@"; do
  case "$arg" in
    --foreground) FOREGROUND=1 ;;
  esac
done

# Check if device has booted
[ "$(getprop sys.boot_completed)" = "1" ] || { echo "Device not booted." >&2; exit 1; }

# Check if binary is present
[ -x "$DAEMON" ] || { echo "Daemon binary not present at $DAEMON." >&2; exit 1; }

# Open the dot's ports:
#   6053: ESPHome API
#   8928: Sendspin WS server
for port in 6053 8928; do
  rule="INPUT -i wlan0 -p tcp --dport $port -j ACCEPT"
  iptables -C $rule 2>/dev/null || iptables -A $rule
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
set -- $(pidof $DAEMON_NAME)
[ $# -eq 1 ] || { echo "Error. More than one daemon process found: ${*:-none}" >&2; exit 1; }

echo "Daemon running (pid $1)"
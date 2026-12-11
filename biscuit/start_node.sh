#!/system/bin/sh
# Device side service start: stops the OEM services, and relaunches the daemon.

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
[ "$(getprop sys.boot_completed)" = "1" ] || { echo "Device not booted. Retry later." >&2; exit 1; }

# Check if binary is present
[ -x "$DAEMON" ] || { echo "ESPHome binary not present at $DAEMON. Copy binary to device first." >&2; exit 1; }

# Open the node's ports
# 6053: ESPHome API   
# 8928: Sendspin WS server
for port in 6053 8928; do
  rule="INPUT -i wlan0 -p tcp --dport $port -j ACCEPT"
  iptables -C $rule 2>/dev/null || iptables -A $rule
done

# Stop the services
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
echo "OEM services shutdown."

# Kill any existing daemon process
pkill -l KILL "$DAEMON_NAME" 2>/dev/null || true

# Kill any stray ffmpeg children
pkill -l KILL ffmpeg 2>/dev/null || true

# Wait for process to terminate
for _ in $(seq 1 15); do
  [ -z "$(pidof "$DAEMON_NAME" 2>/dev/null)" ] && break
  sleep 1
done
if [ -n "$(pidof "$DAEMON_NAME" 2>/dev/null)" ]; then
  echo "Error. Existing daemon did not exit: $(pidof "$DAEMON_NAME")" >&2
  exit 1
fi

cd / || exit 1
if [ "$FOREGROUND" = 1 ]; then
  # Foreground: run attached so the logs stream to this session and Ctrl-C
  # stops the daemon. Not detached, nothing written to the log file.
  echo "Running daemon in the foreground (Ctrl-C to stop)."
  HOME=$PREFSDIR
  exec "$DAEMON"
fi

# Start the process in the background
echo "Launching daemon: $DAEMON"
HOME=$PREFSDIR nohup "$DAEMON" >>"$LOG" 2>&1 </dev/null &

sleep 3

# Get process ID
set -- $(pidof $DAEMON_NAME)
[ $# -eq 1 ] || { echo "Error. More than one daemon process found: ${*:-none}" >&2; exit 1; }

echo "Daemon running (pid $1)"

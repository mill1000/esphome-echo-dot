#!/system/bin/sh
# ESPHome Echo Dot firewall setup

readonly APP_ROOT=/system/bin/dot
readonly RULES=$APP_ROOT/firewall.rules
readonly PREFSDIR=/data/local/dot
readonly LOG=$PREFSDIR/dot-firewall.log

# Init can only start services in the adbd domain, re-execute as root if needed
if [ "$(cat /proc/self/attr/current)" != "u:r:su:s0" ]; then
  exec runcon u:r:su:s0 /system/bin/sh "$0" "$@"
fi

# Create directory for log
mkdir -p "$PREFSDIR" 2>/dev/null

# Apply rules
if iptables-restore <"$RULES" 2>>"$LOG"; then
  echo "applied $RULES" >>"$LOG"
else
  echo "iptables-restore $RULES failed" >>"$LOG"
  exit 1
fi

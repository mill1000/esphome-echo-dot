#!/system/bin/sh
# Early LED stop: stops OEM boot animations early in the boot process

# init can only start services in the adbd domain
if [ "$(cat /proc/self/attr/current)" != "u:r:su:s0" ]; then
  exec runcon u:r:su:s0 /system/bin/sh "$0" "$@"
fi

# Halt boot animation 
setprop ctl.stop boot2_anim_start
echo 0 > /sys/bus/i2c/devices/0-003f/boot_animation 2>/dev/null || true
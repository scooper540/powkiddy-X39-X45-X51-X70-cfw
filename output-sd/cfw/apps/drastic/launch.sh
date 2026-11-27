#!/bin/sh
# DraStic (steward-fu NDS layer) for Powkiddy X39 / X39 Pro - framebuffer build
#
# Optional environment overrides (export before calling or edit here):
#   X39_ROTATE=0|90|180|270   force the screen rotation (default: from
#                             SDL_VIDEO_FBCON_ROTATION / panel geometry)
#   X39_STRETCH=1             stretch 640x480 to the whole screen
#   X39_UPSCALE=1             scale up 640x480 to fit (keeps 4:3)
#   X39_VSYNC=1               wait for vsync on each frame
#   X39_DEBUG_KEYS=1          log every input event in debug_drastic.log
#   X39_STICK_DPAD=1          use the analog stick as d-pad
#   X39_DE=0                  do not use the display engine hardware scaler
#                             (default: DE scales the image to the panel)
#   X39_DE_FILTER=0|1|2       DE filter: 0 nearest, 1 bilinear, 2 sharp bilinear
#                             (default: nearest for integer scale, else 2)
#   X39_INTEGER=1             DE: integer scaling only
#   X39_PRESENT=1|2           force present mode: 1 direct to fb, 2 through a buffer (default: auto)
#   X39_PROFILE=1             log display timings every 5 s (X39_PROFILE=10: every 10 s)
#   DSFAST=0                  do not load libdsfast (limiter, thread placement, NEON 3D)
#   DSFAST_AFFINITY=1         libdsfast: pin threads to cores as on the Miyoo (slower on X39)
#   DSFAST_NO_NICE=1          libdsfast: do not change thread priorities
#   DSFAST_SAMPLE=1           libdsfast: CPU profile in samples.bin (see dsfast/samples_report.py)
#   DSFAST_ALSA_PERIOD=768    libdsfast: ALSA period / buffer in frames (default 768 / 7680,
#   DSFAST_ALSA_BUFFER=7680              0 = DraStic's own 2048 / 8192)
# Button codes can be changed in x39_keys.cfg (same folder).

MYDIR=$(cd "$(dirname "$0")" && pwd)

export HOME="$MYDIR"
export SDL_VIDEODRIVER=NDS
export NDS_DEBUG_LEVEL=ERROR
export LD_LIBRARY_PATH="$MYDIR/lib:$LD_LIBRARY_PATH"
# sound: plug to the 32-bit codec (the CFW's file, else the copy shipped here)
if [ -f /mnt/card/cfw/alsa.conf ]; then
    export ALSA_CONFIG_PATH=/mnt/card/cfw/alsa.conf
else
    export ALSA_CONFIG_PATH="$MYDIR/alsa.conf"
fi

CPU=/sys/devices/system/cpu
OLD_MAX0=$(cat $CPU/cpu0/cpufreq/scaling_max_freq 2>/dev/null)
OLD_MAX1=$(cat $CPU/cpu1/cpufreq/scaling_max_freq 2>/dev/null)
MAXF=$(cat $CPU/cpu0/cpufreq/cpuinfo_max_freq 2>/dev/null)

# both cores at full speed while playing
echo 1 > $CPU/cpu1/online 2>/dev/null
for c in 0 1; do
    echo performance > $CPU/cpu$c/cpufreq/scaling_governor 2>/dev/null
    [ -n "$MAXF" ] && echo $MAXF > $CPU/cpu$c/cpufreq/scaling_max_freq 2>/dev/null
done

cd "$MYDIR"
DSFAST_LIB="$MYDIR/lib/libdsfast.so"
if [ "$DSFAST" != "0" ] && [ -f "$DSFAST_LIB" ]; then
    # libdsfast places each thread on a core and sets its priority itself
    DSFAST_FAST3D="${DSFAST_FAST3D:-3}" LD_PRELOAD="$DSFAST_LIB${LD_PRELOAD:+:$LD_PRELOAD}" \
        ./drastic "$1" > "$MYDIR/debug_drastic.log" 2>&1
else
    nice -n -20 ./drastic "$1" > "$MYDIR/debug_drastic.log" 2>&1
fi
sync

[ -n "$OLD_MAX0" ] && echo $OLD_MAX0 > $CPU/cpu0/cpufreq/scaling_max_freq 2>/dev/null
[ -n "$OLD_MAX1" ] && echo $OLD_MAX1 > $CPU/cpu1/cpufreq/scaling_max_freq 2>/dev/null

# reset fb like the other CFW launchers
echo "0,1" > /sys/class/graphics/fb0/pan
echo "0,0" > /sys/class/graphics/fb0/pan

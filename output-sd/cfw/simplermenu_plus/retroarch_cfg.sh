#!/bin/sh
# Writes the RetroArch settings chosen in SimplerMenu+ to a temporary config,
# loaded by the launchers with: retroarch ... --appendconfig=/tmp/custom_retroarch.cfg
#   SIMPLERMENU_SCALING = fullscreen | core | integer | fullheight
#   SIMPLERMENU_FILTER  = bicubic | bilinear | nearest | software_nearest | catmull | sharp_bilinear | lanczos
# Missing or unknown value: the setting from retroarch.cfg is kept.

CFG="${1:-/tmp/custom_retroarch.cfg}"
: > "$CFG"

# sdl_powkiddy video driver (video_scale_integer / video_dingux_ipu_keep_aspect):
#   fullscreen = stretch to the whole screen
#   core       = core output, 1:1 pixels, centered
#   integer    = biggest integer scale (x2, x3...)
#   fullheight = full screen height, aspect ratio kept
case "$SIMPLERMENU_SCALING" in
    fullscreen) INTEGER=false; KEEP_ASPECT=false ;;
    core)       INTEGER=false; KEEP_ASPECT=true ;;
    integer)    INTEGER=true;  KEEP_ASPECT=true ;;
    fullheight) INTEGER=true;  KEEP_ASPECT=false ;;
    *)          INTEGER= ;;
esac
if [ -n "$INTEGER" ]; then
    echo "video_scale_integer = \"$INTEGER\"" >> "$CFG"
    echo "video_dingux_ipu_keep_aspect = \"$KEEP_ASPECT\"" >> "$CFG"
fi

# video_dingux_ipu_filter_type, enum dingux_ipu_filter_type (config.def.h)
case "$SIMPLERMENU_FILTER" in
    bicubic)          FILTER=0 ;;
    bilinear)         FILTER=1 ;;
    nearest)          FILTER=2 ;;
    software_nearest) FILTER=3 ;;
    catmull)          FILTER=4 ;;
    sharp_bilinear)   FILTER=5 ;;
    lanczos)          FILTER=6 ;;
    *)                FILTER= ;;
esac
[ -n "$FILTER" ] && echo "video_dingux_ipu_filter_type = \"$FILTER\"" >> "$CFG"

echo "SimplerMenu+ RetroArch settings ($CFG):"
cat "$CFG"

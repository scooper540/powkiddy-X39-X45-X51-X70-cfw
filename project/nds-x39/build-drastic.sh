#!/bin/bash
# Build DraStic (steward-fu/nds tag final-china-devices, powkiddy_x39 target)
# and install it in output-sd/cfw/apps/drastic.
set -e
set -o pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
TOP="$(cd "$HERE/../.." && pwd)"
NDS="$TOP/project/nds"
DST="$TOP/output-sd/cfw/apps/drastic"

"$HERE/build-deps.sh"

cd "$NDS"
make -f Makefile.powkiddy_x39

rm -rf "$DST"
mkdir -p "$DST"
# drastic16/drastic64 are for other devices, shaders are GLES only
rsync -a \
    --exclude drastic16 --exclude drastic64 --exclude res/shader \
    --exclude 'debug_*.log' --exclude backup --exclude savestates \
    "$NDS/drastic/" "$DST/"
chmod +x "$DST/drastic" "$DST/launch.sh"

echo "=== DraStic installed in $DST ==="

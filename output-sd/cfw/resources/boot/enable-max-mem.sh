#!/bin/sh
# enable-max-mem.sh - build a DTB without the fb_logo / ION (PVR) memory reservations
# and install the uenv that loads cfw/resources/boot/kernel.dtb from the SD card.
# Fallback: if cfw/resources/boot/kernel.dtb is missing, boots with the stock NAND DTB.

B=/mnt/card/cfw/resources/boot
N=/tmp/nandp1
DTS=$B/kernel-updated.dts

# 0x02000000 -> regex "0x0*2000000" (memreserve is zero-padded to 16 digits, other values are not)
hexre() { printf '0x0*%x' $(($1)); }

patch_dts() {
    FBLOGO=$(sed -n -r 's/.*fb_logo_reserve=(0x[0-9a-fA-F]+),(0x[0-9a-fA-F]+).*/\1 \2/p' "$DTS" | head -n1)
    ION=$(sed -n -r 's/.*actions,ion_heap_pmem[[:space:]]*=[[:space:]]*<[[:space:]]*(0x[0-9a-fA-F]+)[[:space:]]+(0x[0-9a-fA-F]+)[[:space:]]*>.*/\1 \2/p' "$DTS" | head -n1)

    [ -n "$ION" ] || { echo "ion_heap_pmem not found in DTS"; return 1; }

    if [ -n "$FBLOGO" ]; then
        set -- $FBLOGO
        # 1. remove the fb_logo memreserve (same address + size as fb_logo_reserve)
        sed -i -r "/^\/memreserve\/[[:space:]]+$(hexre $1)[[:space:]]+$(hexre $2)[[:space:]]*;/d" "$DTS"
        # 2. remove fb_logo_reserve=... from bootargs
        sed -i -r '/bootargs[[:space:]]*=/s/fb_logo_reserve=[^ "]* ?//' "$DTS"
    fi

    set -- $ION
    # 3. shrink the ION memreserve (same base as ion_heap_pmem) to 0x1000
    sed -i -r "s#^(/memreserve/[[:space:]]+$(hexre $1)[[:space:]]+)0x[0-9a-fA-F]+[[:space:]]*;#\10x0000000000001000;#" "$DTS"
    # 4. shrink ion_heap_pmem to 0x1000
    sed -i -r "s#(actions,ion_heap_pmem[[:space:]]*=[[:space:]]*<[[:space:]]*$1)[[:space:]]+0x[0-9a-fA-F]+[[:space:]]*>#\1 0x1000>#" "$DTS"

    # sanity checks
    grep -q 'fb_logo_reserve' "$DTS" && { echo "fb_logo_reserve still present"; return 1; }
    grep -q -E 'ion_heap_pmem[[:space:]]*=[[:space:]]*<[^>]*[[:space:]]0x1000>' "$DTS" || { echo "ion_heap_pmem not patched"; return 1; }
    return 0
}

command -v dtc >/dev/null 2>&1 || { echo "dtc not found"; exit 1; }
[ -f $B/uenv-patched.txt ] || { echo "$B/uenv-patched.txt not found"; exit 1; }

mkdir -p $N && mount /dev/nand0p1 $N || { echo "Cannot mount nand0p1"; rmdir $N 2>/dev/null; exit 1; }
trap 'sync; umount $N; rmdir $N' EXIT

[ -f $N/kernel.dtb ] || { echo "kernel.dtb not found on nand0p1"; exit 1; }

# back up the stock uenv (only once, never overwritten)
[ -f $N/uenv-orig.txt ] || cp $N/uenv.txt $N/uenv-orig.txt || { echo "Cannot backup uenv.txt"; exit 1; }

# 1. build the DTB (the NAND uenv is only touched at the end if everything succeeded)
echo "Generating DTB..."
cp $N/kernel.dtb $B/kernel-stock.dtb \
 && dtc -I dtb -O dts -o $DTS $B/kernel-stock.dtb 2>/dev/null \
 && patch_dts \
 && dtc -I dts -O dtb -o $B/kernel.dtb.tmp $DTS 2>/dev/null \
 && [ -s $B/kernel.dtb.tmp ] \
 && mv $B/kernel.dtb.tmp $B/kernel.dtb \
 || { echo "DTB generation failed, nothing changed"; rm -f $B/kernel.dtb.tmp; exit 1; }
sync

# 2. install the uenv
cp $B/uenv-patched.txt $N/uenv.txt || { echo "Cannot write uenv.txt"; exit 1; }

echo "Boot DTB updated, please restart the console."
echo "In case of issue, delete cfw/resources/boot/kernel.dtb"
exit 0
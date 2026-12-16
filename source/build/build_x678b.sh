#!/bin/bash
# Morpheus release for the Infinix Note 30 Pro (X678B). Same features as the X6833B release; the chain order differs
# because this lk has less free space (docs/X678B_PORT.md):
#   base -> v6 -> v8 (fastboot boot) -> v11 (fetch) -> noblow (2 fuse paths) -> freespace (7 OEM cmds + dead fuse code)
#   -> Morpheus (rel15, chunk B split) -> SD layer + storage code (relsd) -> vendor_boot from RAM = morpheus-<rel>-x678b.bin
# --pin: write the checksums of the in-between images into the device file (after a change).
REL=2.1
set -euo pipefail
cd "$(dirname "$0")/.."
export MORPHEUS_DEVICE=x678b MORPHEUS_BASE=base/x678b-fenrir.bin
PY=".venv/bin/python -I"; O=out/x678b; DF=build/devices/x678b/device.py; mkdir -p $O
PIN=0; [ "${1:-}" = "--pin" ] && PIN=1
h8() { sha256sum "$1" | cut -c1-8; }
pinv() { [ $PIN = 1 ] || return 0; sed -i -E "s/^$1 = .*/$1 = \"$(h8 "$2")\"/" $DF; rm -rf build/devices/x678b/__pycache__; }
pind() { [ $PIN = 1 ] || return 0; sed -i -E "s/^$1 = .*/$1 = {\"$(h8 "$2")\": \"$3\"}/" $DF; rm -rf build/devices/x678b/__pycache__; }

$PY build/build_bootmenu_v6.py $MORPHEUS_BASE $O/v6.bin | tail -1;           pinv IN_V8 $O/v6.bin
$PY build/add_fastboot_boot.py $O/v6.bin $O/v8.bin | tail -1;               pinv IN_V11 $O/v8.bin
$PY build/add_fastboot_fetch.py $O/v8.bin $O/v11.bin | tail -1;             pind IN_NOBLOW $O/v11.bin v11
$PY build/add_noblow.py $O/v11.bin $O/nb.bin | tail -1;                     pind IN_FREESPACE $O/nb.bin nb
$PY build/add_freespace.py $O/nb.bin $O/fs.bin | tail -1;                   pinv IN_MORPHEUS $O/fs.bin
export MORPHEUS_STORAGE=1 MORPHEUS_MULTI=1 MORPHEUS_REL=$REL
$PY build/build_morpheus.py $O/fs.bin $O/rel15.bin | grep -v "^sha" | cut -c1-200; pind IN_SDCARD_STORAGE $O/rel15.bin rel15
$PY build/add_sdcard.py $O/rel15.bin $O/relsd.bin $O/rel15.bin.syms.json | tail -4; pind IN_VENDORBOOT $O/relsd.bin relsd
$PY build/add_vendorboot.py $O/relsd.bin $O/morpheus-$REL-x678b.bin | tail -2

#!/bin/bash
# Builds the Morpheus lk from a Fenrir lk.
#   ./build.sh <fenrir lk> [out dir] [--test]
# Device: MORPHEUS_DEVICE=<name> picks build/devices/<name>/ (default x6833b). Porting: docs/PORTING.md.
# Needs: python3 with requirements.txt; Android clang r416183b for the SD code (CLANG_DIR=<its bin/>).
# X6833B = Morpheus 2.2 (build/sd/ovl/), the other devices = 2.1 (build/sd/ovl_rel/). MORPHEUS_REL=2.1 builds 2.1 for the X6833B too.
# --test also runs the unit tests and the screen emulator (a few minutes; needs dosfstools).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
BASE="$(realpath "${1:?usage: ./build.sh <fenrir lk> [out dir] [--test]}")"; export MORPHEUS_BASE="$BASE"
OUT="$HERE/out"; TEST=0
for a in "${@:2}"; do if [ "$a" = "--test" ]; then TEST=1; else OUT="$a"; fi; done
mkdir -p "$OUT"
PY="${PYTHON:-python3} -I"
B="$HERE/build"
DEV="${MORPHEUS_DEVICE:-x6833b}"
step() { echo "== $*"; }
echo "device: $DEV, base: $BASE"

step "v6: boot menu";               $PY "$B/build_bootmenu_v6.py" "$BASE" "$OUT/v6.bin" | tail -1
step "v8: fastboot boot";           $PY "$B/add_fastboot_boot.py" "$OUT/v6.bin" "$OUT/v8.bin" | tail -1
step "v11: fastboot fetch";         $PY "$B/add_fastboot_fetch.py" "$OUT/v8.bin" "$OUT/v11.bin" | tail -1
REL="${MORPHEUS_REL:-}"; [ -n "$REL" ] || { [ "$DEV" = "x6833b" ] && REL=2.2 || REL=2.1; }
[ "$REL" = "2.1" ] || { [ "$REL" = "2.2" ] && [ "$DEV" = "x6833b" ]; } || { echo "no $REL for $DEV"; exit 1; }
export MORPHEUS_STORAGE=1 MORPHEUS_MULTI=1 MORPHEUS_REL=$REL
[ "$REL" = "2.1" ] || export MORPHEUS_DEV=1 MORPHEUS_PUB=1 MORPHEUS_TOUCH=1       # DEV: the new source, PUB: without the research commands
IMG="$OUT/morpheus-$MORPHEUS_REL-$DEV.bin"
if [ "$DEV" = "x678b" ] || [ "$DEV" = "lh7n" ]; then   # 2 fuse paths; fuse blocks + command removal first (docs/X678B_PORT.md)
step "no eFuse blow (2 paths)";     $PY "$B/add_noblow.py" "$OUT/v11.bin" "$OUT/nb.bin" | tail -1
step "free space";                  $PY "$B/add_freespace.py" "$OUT/nb.bin" "$OUT/fs.bin" | tail -1
step "menu";                        $PY "$B/build_morpheus.py" "$OUT/fs.bin" "$OUT/rel15.bin" | tail -1
step "SD card, multi-boot";         $PY "$B/add_sdcard.py" "$OUT/rel15.bin" "$OUT/relsd.bin" "$OUT/rel15.bin.syms.json" | tail -1
else
step "menu";                        $PY "$B/build_morpheus.py" "$OUT/v11.bin" "$OUT/rel15.bin" | tail -1
step "no eFuse blow";               $PY "$B/add_noblow.py" "$OUT/rel15.bin" "$OUT/rel16.bin" | tail -1
step "free space";                  $PY "$B/add_freespace.py" "$OUT/rel16.bin" "$OUT/rel17.bin" | tail -1
step "SD card, multi-boot";         $PY "$B/add_sdcard.py" "$OUT/rel17.bin" "$OUT/relsd.bin" "$OUT/rel15.bin.syms.json" | tail -1
fi
step "vendor_boot from RAM";        $PY "$B/add_vendorboot.py" "$OUT/relsd.bin" "$IMG" | tail -1

WANT=""
[ "$DEV-$REL" = "x6833b-2.2" ] && WANT=c8ca365f62d41e61b2b571149eab0bb6681ff4070fc8e8dbfa7bb5ad7a126380
[ "$DEV-$REL" = "x6833b-2.1" ] && WANT=43d24ec60f10b8797391f1ba78d4f2601b7d25c099572922ff87e0c38fc69a8c
[ "$DEV" = "x678b" ] && WANT=d493d987515657eba8a189ada37989e822046602f7c535fc84f7e5ea33496bf5
[ "$DEV" = "lh7n" ] && WANT=aa187d155dbb69766f1ad0fb17fc1707e9df3e53943fd6d4d50beda33e0904c2
if [ -n "$WANT" ]; then
    GOT=$(sha256sum "$IMG" | cut -d' ' -f1)
    [ "$GOT" = "$WANT" ] && echo "OK: $IMG is the released morpheus-$REL-$DEV.bin" || { echo "DIFFERENT: $GOT"; exit 1; }
fi
if [ "$TEST" = 1 ]; then
    step "unit tests"
    for t in fastboot_boot fastboot_fetch backup vendorboot; do $PY "$HERE/test/test_$t.py" "$IMG" | tail -1; done
    $PY "$HERE/test/test_multiboot.py" "$IMG" "$OUT/relsd.bin.ovl.json" | tail -1
    $PY "$HERE/test/test_install.py" | tail -1; $PY "$HERE/test/test_installer_lang.py" | tail -1; $PY "$HERE/test/test_menu.py" | tail -1
    if [ "$REL" = "2.2" ]; then
        for t in clock lang; do $PY "$HERE/test/test_$t.py" | tail -1; done
        for t in sysver exfat decoders; do $PY "$HERE/test/test_$t.py" "$IMG" | tail -1; done
    else
        step "screen emulator (menu, fastboot screen, External storage, multi-boot)"
        $PY "$HERE/test/emu.py" "$IMG" | tail -1
    fi
fi

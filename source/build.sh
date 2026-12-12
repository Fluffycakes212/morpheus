#!/bin/bash
# Builds the Morpheus lk from a Fenrir lk.
#   ./build.sh <fenrir lk> [out dir] [--test]
# Device: MORPHEUS_DEVICE=<name> picks build/devices/<name>/ (default x6833b). Porting: docs/PORTING.md.
# Needs: python3 with requirements.txt; Android clang r416183b for the SD code (CLANG_DIR=<its bin/>).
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
step "v15s: Morpheus menu";         MORPHEUS_STORAGE=1 $PY "$B/build_morpheus.py" "$OUT/v11.bin" "$OUT/v15s.bin" | tail -1
step "v16s: no eFuse blow";         $PY "$B/add_noblow.py" "$OUT/v15s.bin" "$OUT/v16s.bin" | tail -1
step "v17s: free space";            $PY "$B/add_freespace.py" "$OUT/v16s.bin" "$OUT/v17s.bin" | tail -1
step "v19: SD card + storage code"; $PY "$B/add_sdcard.py" "$OUT/v17s.bin" "$OUT/v19-font8.bin" "$OUT/v15s.bin.syms.json" | tail -1
step "v20: vendor_boot from RAM";   $PY "$B/add_vendorboot.py" "$OUT/v19-font8.bin" "$OUT/v20-font8.bin" | tail -1

if [ "$DEV" = "x6833b" ]; then
    WANT=7c14c344ea978764f62cf8fb3442ea4c30ec0fd09ff17057820589776543edea
    GOT=$(sha256sum "$OUT/v20-font8.bin" | cut -d' ' -f1)
    [ "$GOT" = "$WANT" ] && echo "OK: $OUT/v20-font8.bin == x6833b-fenrir-morpheus-v20-font8.bin" \
                         || { echo "DIFFERENT: $GOT"; exit 1; }
fi
if [ "$TEST" = 1 ]; then
    step "unit tests"
    $PY "$HERE/test/test_fastboot_boot.py"  "$OUT/v20-font8.bin" | tail -1
    $PY "$HERE/test/test_fastboot_fetch.py" "$OUT/v20-font8.bin" | tail -1
    $PY "$HERE/test/test_backup.py"         "$OUT/v20-font8.bin" | tail -1
    $PY "$HERE/test/test_vendorboot.py"     "$OUT/v20-font8.bin" | tail -1
    step "screen emulator (menu, fastboot screen, External storage)"
    MORPHEUS_STORAGE=1 $PY "$HERE/test/emu.py" "$OUT/v20-font8.bin" | tail -1
fi

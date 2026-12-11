#!/bin/bash
# Builds the Morpheus lk from the Fenrir lk. Usage: ./build.sh <x6833b-fenrir.bin> [out dir]
# Needs: python3 with keystone-engine, capstone; Android clang r416183b (set CLANG_DIR to its bin/).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
BASE="$(realpath "${1:?usage: ./build.sh <x6833b-fenrir.bin> [out dir]}")"; export MORPHEUS_BASE="$BASE"
OUT="${2:-$HERE/out}"; mkdir -p "$OUT"
PY="${PYTHON:-python3} -I"
B="$HERE/build"
step() { echo "== $*"; }

step "v6: boot menu";               $PY "$B/build_bootmenu_v6.py" "$BASE" "$OUT/v6.bin" | tail -1
step "v8: fastboot boot";           $PY "$B/add_fastboot_boot.py" "$OUT/v6.bin" "$OUT/v8.bin" | tail -1
step "v11: fastboot fetch";         $PY "$B/add_fastboot_fetch.py" "$OUT/v8.bin" "$OUT/v11.bin" | tail -1
step "v15s: Morpheus menu";         MORPHEUS_STORAGE=1 $PY "$B/build_morpheus.py" "$OUT/v11.bin" "$OUT/v15s.bin" | tail -1
step "v16s: no eFuse blow";         $PY "$B/add_noblow.py" "$OUT/v15s.bin" "$OUT/v16s.bin" | tail -1
step "v17s: free space";            $PY "$B/add_freespace.py" "$OUT/v16s.bin" "$OUT/v17s.bin" | tail -1
step "v19: SD card + storage code"; $PY "$B/add_sdcard.py" "$OUT/v17s.bin" "$OUT/v19-font8.bin" "$OUT/v15s.bin.syms.json" | tail -1

WANT=c473eb4340aa2f6fdfa850065723abb352da67c106cf64c1a714d86eb15ecba2
GOT=$(sha256sum "$OUT/v19-font8.bin" | cut -d' ' -f1)
[ "$GOT" = "$WANT" ] && echo "OK: $OUT/v19-font8.bin == x6833b-fenrir-morpheus-v19-font8.bin" \
                     || { echo "DIFFERENT: $GOT"; exit 1; }

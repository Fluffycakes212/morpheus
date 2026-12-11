# Morpheus source

Patches the Fenrir lk of the Infinix Note 30 (X6833B, MT6789). Each step takes the previous image,
checks its SHA-256, patches it and recomputes the lk hash in cert2.

## Build
    ./build.sh <x6833b-fenrir.bin> [out dir]

- `x6833b-fenrir.bin`: the Fenrir lk (sha256 b36e49a8...), not included: get it from the Fenrir post.
- Python 3 with `keystone-engine` and `capstone`.
- Android clang r416183b (`CLANG_DIR=/path/to/clang-r416183b/bin`).
- The result must equal `x6833b-fenrir-morpheus-v19-font8.bin`; build.sh checks it.

## Files
| Path | What |
|---|---|
| `build/build_bootmenu_v6.py` | v6: hook in lk's boot-mode check, first boot menu |
| `build/add_fastboot_boot.py` | v8: `fastboot boot`, fix for `fastboot continue` |
| `build/add_fastboot_fetch.py` | v11: `fastboot fetch` (read partitions to the PC) |
| `build/build_morpheus.py`, `morpheus_layout.py` | Morpheus menu, timer, fastboot screen (ARM64 asm) |
| `build/add_noblow.py` | never burn the Disable_BROM_CMD eFuse |
| `build/add_freespace.py` | drop 6 unused OEM commands for code space |
| `build/add_sdcard.py` | compile the C code, link it into lk, append the storage code |
| `build/sd/sd.c` | in lk: loader for the storage code, `fastboot oem sd`, menu hooks |
| `build/sd/ovl/` | storage code (runs from the lk partition tail): SD driver setup, FAT32, SHA-256, backup/restore, screens |
| `fonts/font_10x18.h` | AOSP font used by the v6 menu |

## How it works
- The menu is assembly placed in free gaps of lk's code; it draws with lk's 8x16 font.
- lk has no room for FAT32 and backups, so that code (~37 KB) sits at offset 0x300000 of the lk partition.
  lk reads it, checks it and maps it read-only + executable (`vmm_alloc_physical`).
- The SD card uses lk's own MediaTek MMC driver with two small fixes (a second CMD2, a FlashID cmdline line).
- Backups: `MORPHEUS/BACKUPnn/` on a FAT32 card, files `<partition>.img` (2 GiB pieces), `BACKUP.TXT` with
  sizes and SHA-256. Restore checks first, writes, then reads back.
- Fastboot: `fastboot oem sd help`.

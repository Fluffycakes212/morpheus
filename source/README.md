# Morpheus source

Patches the Fenrir lk of the Infinix Note 30 (X6833B, MT6789). Each step takes the previous image,
checks its SHA-256, patches it and recomputes the lk hash in cert2.

## Build
    pip install -r requirements.txt
    ./build.sh <x6833b-fenrir.bin> [out dir] [--test]

- `x6833b-fenrir.bin`: the Fenrir lk (sha256 b36e49a8...), not included: get it from the Fenrir post.
- Android clang r416183b for the SD card code (`CLANG_DIR=/path/to/clang-r416183b/bin`).
- The result must equal `morpheus-2.1-x6833b.bin`; build.sh checks it.
- `--test` also runs the unit tests and the screen emulator (needs `dosfstools`, `gcc`, `zstd`).

## Porting to another phone
Every lk address, hook site and free-space range is in one folder, `build/devices/<name>/`
(`device.py` + `board.h` for the SD card hardware). Build with `MORPHEUS_DEVICE=<name>`.
Step-by-step guide: [`docs/PORTING.md`](docs/PORTING.md).

## Files
| Path | What |
|---|---|
| `build/devices/x6833b/` | `device.py`: all lk addresses, hooks, caves, expected checksums; `board.h`: SD pins, PMIC, clocks |
| `build/device.py` | loads the device folder (`MORPHEUS_DEVICE`) |
| `build/build_bootmenu_v6.py` | v6: hook in lk's boot-mode check, first boot menu |
| `build/add_fastboot_boot.py` | v8: `fastboot boot`, fix for `fastboot continue` |
| `build/add_fastboot_fetch.py` | v11: `fastboot fetch` (read partitions to the PC) |
| `build/build_morpheus.py`, `morpheus_layout.py` | Morpheus menu, timer, fastboot screen (ARM64 asm) |
| `build/add_noblow.py` | never burn the Disable_BROM_CMD eFuse |
| `build/add_freespace.py` | drop 6 unused OEM commands for code space |
| `build/add_sdcard.py` | compile the C code, link it into lk, append the storage code |
| `build/sd/sd.c` | in lk: loader for the storage code, `fastboot oem sd`, menu hooks |
| `build/sd/ovl/` | storage code (runs from the lk partition tail): SD setup, FAT32, SHA-256, backup/restore, screens |
| `build/sd/ovl/gpt.c`, `rom.c` | multi-boot: partition table engine, its screens and `fastboot oem rom` |
| `tools/morpheus_install.py` | PC tool: installs a ROM zip into an extra ROM |
| `tools/morpheus_menu.py`, `morpheus.sh`, `Morpheus.bat` | menu for it, tests and sets up the PC |
| `test/emu.py` | runs the real patched code in an emulator and compares every screen with the preview, pixel for pixel |
| `test/test_*.py` | unit tests: fastboot boot/fetch, free space, SD card, backup/restore on FAT32 card images, multi-boot tables (every power-cut state), ROM installer. The partition table in `test/fixtures/` has made-up GUIDs; the preloader check is skipped (its code is not ours to share) |
| `design/*_preview.py` | draw the screens on the PC (1080x2460 PNGs) |
| `tools/` | lk analysis: `lkdis.py`, `ann.py`, `xref.py`, `deadscan.py`; `fbfetch.py`; `msdcdump/` (reads SD registers in Android) |
| `docs/` | `PORTING.md`, `MULTIBOOT.md`, `DESIGN.md` (screens, features), `LK_INTERNALS.md` (addresses and every patch), `SD_BACKUP_CHECKLIST.md` |
| `fonts/font_10x18.h` | AOSP font used by the v6 menu |

## How it works
- The menu is assembly placed in free gaps of lk's code; it draws with lk's 8x16 font.
- lk has no room for FAT32 and backups, so that code (~63 KB) sits at offset 0x300000 of the lk partition.
  lk reads it, checks it and maps it read-only + executable (`vmm_alloc_physical`).
- The SD card uses lk's own MediaTek MMC driver with two small fixes (a second CMD2, a FlashID cmdline line).
- Backups: `MORPHEUS/BACKUPnn/` on a FAT32 card, files `<partition>.img` (2 GiB pieces), `BACKUP.TXT` with
  sizes and SHA-256. Restore checks first, writes, then reads back.
- Fastboot: `fastboot oem sd help`.

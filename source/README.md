# Morpheus source

Patches the Fenrir lk of the Infinix Note 30 (X6833B, MT6789). Each step takes the previous image,
checks its SHA-256, patches it and recomputes the lk hash in cert2.

## Build
    pip install -r requirements.txt
    ./build.sh <x6833b-fenrir.bin> [out dir] [--test]

- `x6833b-fenrir.bin`: the Fenrir lk (sha256 b36e49a8...), not included: get it from the Fenrir post.
- Android clang r416183b for the SD card code (`CLANG_DIR=/path/to/clang-r416183b/bin`).
- The result must equal the released file: 2.2 for the X6833B, 2.1 for the others (`MORPHEUS_REL=2.1` for the old X6833B one); build.sh checks it.
- `--test` also runs the unit tests and the screen emulator (needs `dosfstools`, `gcc`, `zstd`).

## Porting to another phone
Every lk address, hook site and free-space range is in one folder, `build/devices/<name>/`
(`device.py` + `board.h` for the SD card hardware). Build with `MORPHEUS_DEVICE=<name>`.
Step-by-step guide: [`docs/PORTING.md`](docs/PORTING.md). `tools/portmap.py` writes the first draft; the build stops when a way to burn an eFuse is left open.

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
| `build/fusecheck.py` | is there any other way left to burn an eFuse? Stops the build if so |
| `build/add_freespace.py` | drop 6 unused OEM commands for code space |
| `build/add_sdcard.py` | compile the C code, link it into lk, append the storage code |
| `build/sd/sd.c` | in lk: loader for the storage code, `fastboot oem sd`, menu hooks |
| `build/sd/ovl/` | **2.2** storage code (runs from the lk partition tail), see the list below |
| `build/sd/ovl_rel/` | **2.1** storage code, used for the X678B and LH7n |
| `build/sd/klog/` | the kernel log saver that is put into the kernel in RAM |
| `build/sd/dec/` | zlib, xz, zstd and bzip2 decoders from other projects, each with its own license in the file |
| `build/lang/menu.txt`, `lang.py` | every menu text in 5 languages |
| `tools/morpheus_install.py` | PC tool: installs a ROM zip into an extra ROM |
| `tools/morpheus_lang.txt`, `morpheus_lang.py` | the installer's texts in 5 languages; a new language = one more line per text |
| `tools/morpheus_send.py`, `morpheus_get.py`, `klog.py` | send a file to the SD card, get logs and screenshots, read kernel logs |
| `tools/morpheus_menu.py`, `morpheus.sh`, `Morpheus.bat` | menu for it, tests and sets up the PC |
| `test/emu.py` | runs the real patched code in an emulator and compares every screen with the preview, pixel for pixel |
| | The emulator runs 2.1 as it is. For 2.2 it also needs files from your own phone (a boot image as `MORPHEUS_TEST_BOOT`, the touch firmware), so `--test` runs the unit tests only |
| `test/test_*.py` | unit tests: fastboot boot/fetch, free space, SD card, backup/restore on FAT32 card images, multi-boot tables (every power-cut state), ROM installer. The partition table in `test/fixtures/` has made-up GUIDs; the preloader check is skipped (its code is not ours to share) |
| `design/*_preview.py` | draw the screens on the PC (1080x2460 PNGs) |
| `tools/` | lk analysis: `lkdis.py`, `ann.py`, `xref.py`, `deadscan.py`; `fbfetch.py`; `msdcdump/` (reads SD registers in Android) |
| `docs/` | `PORTING.md`, `MULTIBOOT.md`, `DESIGN.md` (screens, features), `LK_INTERNALS.md` (addresses and every patch), `SD_BACKUP_CHECKLIST.md` |
| `fonts/font_10x18.h` | AOSP font used by the v6 menu |

## The 2.2 storage code (`build/sd/ovl/`)
| File | What |
|---|---|
| `ovl.c`, `sdhw.c`, `card.c` | entry and `fastboot oem sd`, SD card power and clock, card facts |
| `fat.c`, `exfat.c`, `fm.c`, `put.c` | FAT32, exFAT, the Files page, files sent from the PC |
| `gpt.c`, `heal.c` | partition table: ROMs, switching, checks, repair and its questions |
| `backup.c`, `rombk.c`, `sha256.c` | backup and restore |
| `rom.c`, `roms.c`, `sysver.c` | ROM pages, Android version of a ROM |
| `upd.c`, `dec.c`, `prog.c` | update from a ROM zip, decoders, progress bars |
| `dev.c`, `fbx.c`, `shot.c` | main menu and fastboot screen, target ROM, session log, questions, screenshots |
| `start.c`, `splash.c`, `nostart.c` | start screen, failed starts, start problem pages |
| `klog.c`, `logview.c`, `blog.c` | kernel log, log viewer, bootloader log |
| `guard.c` | Protection: a write check put into the kernel in RAM |
| `bootfrom.c`, `card2.c`, `tools2.c`, `storage.c` | boot from a file, Card page, Tools pages, device list |
| `cfg.c`, `settings.c`, `look.c`, `theme.c`, `pics.c` | settings, clock, language, colours, the moving pictures |
| `ui2.c`, `tpui.c`, `anim.c`, `touch.c`, `ui.h` | drawing, touch areas, animation, the touch chip |

`dev.c` includes most of the others, so they build as one program. "Developer build" in a comment means the same source as 2.2.

## How it works
- The menu is assembly placed in free gaps of lk's code; it draws with lk's 8x16 font.
- lk has no room for FAT32 and backups, so that code sits at offset 0x300000 of the lk partition.
  lk reads it, checks it and maps it read-only + executable (`vmm_alloc_physical`).
- The SD card uses lk's own MediaTek MMC driver with two small fixes (a second CMD2, a FlashID cmdline line).
- Backups: `MORPHEUS/BACKUPnn/` on a FAT32 card, files `<partition>.img` (2 GiB pieces), `BACKUP.TXT` with
  sizes and SHA-256. Restore checks first, writes, then reads back.
- Fastboot: `fastboot oem sd help`.

# SD card backup: checklist

Goal: back up partitions to the microSD card from the Morpheus menu, without a PC.
**Status 2026-12-11: DONE.** v19-font8 (sha c473eb43…) on lk_a and lk_b: External storage in the boot manager,
several backups per card, restore, delete; phone-tested (backup == fetch hashes, real restore test passed).
Open: the optional items in section 1 and SD 50 MHz.

## 1. Free space (decisions)
- [x] Keep the unlock commands: oem get_socid, oem get_key, oem set_enckey, oem tran_skip_confirm_key,
      oem tran_unlock, flashing unlock / lock / get_unlock_ability
- [x] Deprecate 6 commands: oem p2u, printk-ratelimit, usb2jtag, off-mode-charge, cdms, dump_pllk_log
      (done in v17-font8: they answer "FAIL command removed"; with the eFuse leftovers 1,584 B freed)
- [x] Reuse the dead eFuse burn routine 0x311a8 + 1 helper (228 B; the other helper 0x65938 is shared with
      the battery reading, so it stays: caught by the builder's reference check)
- [ ] Confirm the vibrator calibration (aw8622x) size with a proper entry-point cut (~8.5 KB, rough)
- [ ] Check that the Trinity kernel's vibrator driver works without lk's `aw8622x_lk_f0_cali=`
- [ ] Decide: remove the vibrator calibration?
- [ ] Confirm the crash dump (mrdump/AEE) size (~3.5 KB, rough); decide (useful for kernel work)
- [ ] mt6375 driver (not on this phone, ~150-850 B): confirm and remove
- [x] Keep the NT36672E panel driver (other Note 30 units need it)
- [x] Keep META mode, RPMB, charging/KPOC, AVB, display, fastboot

| Source | Bytes | Status |
|---|---|---|
| font8 free space | 2,683 | measured |
| 6 commands + eFuse leftovers (v17-font8) | 1,584 | freed |
| SD layer (v18-font8) | -1,160 code, -225 rodata | used |
| vibrator calibration | ~8,500 | rough |
| crash dumps | ~3,500 | rough |
| mt6375 | ~150 | rough |
| **Free code left after v18-font8** | **1,920** (+ ~960 B rodata) | measured |

## 2. Feasibility test (before any backup code)
- [x] Find the SD slot's PMIC power rail and card-detect pin (VMCH/VMC, GPIO 7; LK_INTERNALS "SD card / msdc1")
- [x] Map lk's MMC/MSDC functions (lk's own stack sets up SD cards; we add power, pins, clocks)
- [x] Test build v18-font8: `fastboot oem sdinit`, then `fastboot fetch sdmmc1:0:0x200 mbr.bin` (no screen change)
- [x] Phone test of v18-font8 (2026-12-11, after 8 debug rounds): `oem sdinit` -> "sdmmc1: 29832 MB, block 512";
  MBR + FAT32 boot sector read correctly; 16 MB via lk == Android's read (sha 15ef2c76…); ~9.6 MB/s.
  Read with `tools/fbfetch.py sdmmc1 <off> <size> <file>` (stock fastboot wants a partition-size lk doesn't publish)
- [x] Emulator run, `build/build.sh` (test_sdcard.py 22 checks, emu 21/21)
- [x] Flashed to lk_a only (lk_a backup `lk_a_before_v18_20261211.img` = v16-font8; lk_b = v16)
- [x] Diagnostics + send hook stripped (only the 0x26ae0 CMD2 fix kept); one command `oem sd`; re-tested on the phone
- [x] Storage-code loader (lk partition tail 0x300000, RO+X map at 0xffff00004e000000): `oem sd hello` works twice on the phone (sha 6afe9c21)

## 3. Choose the format
- [ ] Raw sectors (~3-4 KB; copy off with `dd` on the PC), or
- [ ] FAT32 file (~5-8 KB; needs the vibrator and/or crash dump space), or
- [x] Loader + code in the empty tail of the lk partition: CHOSEN, built and phone-tested (2026-12-11)
- [x] ~~Pre-made files MORPH000.BIN on the PC~~ replaced by our own FAT32 writer (`ovl/fat.c`): lk creates the files itself
- [x] Layout: MORPHEUS/BACKUPnn folders, 2 GiB pieces, BACKUP.TXT written last (LK_INTERNALS "Storage code")

## 4. Build
- [x] Preview PNGs `design/storage_*.png` (per-partition pick), OK from the user
- [x] Builder: `build/add_sdcard.py` (storage chain, step in `build.sh`; the storage code is C in `build/sd/ovl/`)
- [x] Unit tests + emulator cases (`test/test_backup.py` 50 checks; `emu.py ... storage`: backup, restore, delete)
- [ ] Add test_backup.py to `build/build.sh`
- [x] Partition list: boot, init_boot, vendor_boot, dtbo, vbmeta*, logo (both slots), super, metadata, radio (nvram, nvdata, nvcfg, protect1/2). Not lk, not proinfo

## 5. Test on the phone
- [x] Back up the live lk_a + sha256, ask, flash (lk_a, then lk_b)
- [x] Back up small partitions, compare with `fastboot fetch` (equal)
- [x] Full backup run from the menu (22 partitions, 592 MB); Android still boots
- [x] Real restore test (boot/vendor_boot a+b overwritten, restored from the menu, sha256 == originals)
- [x] LK_INTERNALS.md, DESIGN.md updated; [ ] CHANGELOG.md "On the phone now" + images/ + SHA256SUMS still to refresh

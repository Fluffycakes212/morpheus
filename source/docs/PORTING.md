# Porting Morpheus to another phone

Morpheus is a set of binary patches on top of one phone's **Fenrir lk**. The code is generic, but every
address, hook site and free-space range belongs to one lk build. All of those live in **one device folder**:

    build/devices/<name>/device.py   every lk address, hook site, free-space range and expected checksum
    build/devices/<name>/board.h     SoC / board registers for the SD card code (pins, PMIC, clocks, lk MMC structs)

Builders, the C code, the emulator and the unit tests read them (`MORPHEUS_DEVICE=<name>`, default `x6833b`).
The X6833B folder is the reference: every value in it is explained there and in `LK_INTERNALS.md`.

**Risk:** a wrong address in lk means the phone does not boot. The only fix is MediaTek BootROM mode with a DA
(mtkclient / antumbra). Do not flash a port before you have tested that rollback path on that phone.

## 0. What you need
- The phone's **Fenrir lk** (patched lk that reports locked/green) as a file, plus a backup of the lk the phone runs.
- A/B phone with fastboot in lk. Same SoC family as MT6789 makes it much easier (similar lk code).
- Python 3 with `requirements.txt`, dosfstools, Android clang (only for the SD card part), fastboot/adb.
- A working BootROM rollback: Vol Up + Vol Down + USB, DA for the phone, a tool that can `write-flash lk_a`.

## 1. Make the device folder
    cp -r build/devices/x6833b build/devices/<name>
Edit `device.py`: `NAME`, `MODEL`, `SOC`, `SCREEN_W/H`, `BASE_SHA` (first 8 hex of sha256 of your Fenrir lk).

## 2. Image format
Read the 512 B MediaTek header of your lk file: `LK_OFF` (usually 0x200), `LK_SIZE` (header +0x4).
`CERT2_MIN/MAX`: the file range where sha256(lk body padded to 16 B) is stored (search the file for that hash).
`VA`: lk's load address (from the lk header / log); `TEXT_END`: end of the executable part.

## 3. Find the lk functions and data
Work with `tools/` on your file: `LK_IMAGE=<your lk> .venv/bin/python -I tools/ann.py ADDR N` (disassembly with
string references), `tools/xref.py ADDR...` (who references an address), `tools/lkdis.py`, `tools/deadscan.py`.
Find each name in `device.py` again. Practical anchors (strings lk prints or uses near each function):

| Item | How to find it |
|---|---|
| fastboot_register, publish_variable | xrefs of command strings ("getvar:", "flash:") and variable names ("max-download-size") in fastboot init |
| fastboot okay / fail / info / ack | the "OKAY" / "FAIL" / "INFO" strings; the command loop that calls handlers (`blr x8`) |
| FB_STATE, FB_VARLIST, FB_DL_* | globals used by the command loop, publish_variable and the `download:` handler |
| OEM_TABLE | data table whose entries point at "oem ..." / "flashing ..." name strings |
| HOOK_MENU, RET_SETMODE | boot_mode_check: the factory-key check (`mov w0,#1` then `bl detect_key`) and the store of the boot mode |
| detect_key, video, mt_disp_update, set_color | callers of the key / logo / "video" code; `fastboot logo` drawing (FB_LOGO) |
| snprintf, strlen, strcmp, memcpy, memset, malloc, free | small leaf functions with many callers; confirm in the emulator |
| boot reason, wdt status, exp type, name tables | strings of boot reasons ("wdt", "kernel_panic", ...) in rodata tables |
| bio_open / by_label / read / write / close | callers that open partitions by name ("boot", "lk") |
| eFuse burn (NOBLOW / EFUSE_BLOW) | "TRAN Blowing" strings (Transsion only; skip v16 if your lk has none) |
| MMC stack (msdc_init, stage1/2, mmc_cmd, bio_register) | "SDCard", "[SD1]", "Fail in SEND_CID" strings in msdc.c / mmc_core.c |
| S_LK_* strings | find the exact text in rodata |

Also check the **struct offsets** written inside the assembly (not in device.py): boot mode byte `[x20,#0x1f0]`,
AVB partition entry (+0x8 data, +0x10 size, +0x18 preloaded), USB endpoint (+0x1c number, +0x2d ZLP flag), video
ctx (+0x10 Bpp, +0x14 W, +0x18 H). `LK_INTERNALS.md` says where each was found on the X6833B.

## 4. Free space
Find zero-filled ranges that nothing references (`tools/deadscan.py`, and the reference check that
`build/add_freespace.py` runs) and set the cave entries: `V6_CAVE`, `FBB_CODE`, `FETCH_CODE`, `MORPHEUS_A..E`,
`SD_CODE`, `SD_RODATA`. The builders assert that every cave is empty before writing. v17 (`FREESPACE`) removes
lk commands to make room: pick your own, and keep anything the phone needs (unlock commands, Fenrir's spoof).

## 5. Screen
The layout (`build/morpheus_layout.py`) is drawn for 1080x2460 with the camera cutout at the top. For another
size, change the positions there and check `design/morpheus_preview.py` output before building.

## 6. SD card (optional, v18-v19)
`board.h`: card-detect GPIO, pin mux/pads (`SD_PINS_ON`), PMIC regulators and voltages, clock gates/mux, lk's pad
registers to restore, lk MMC struct layout. Sources: Android's device tree (`/sys/firmware/fdt`), pinctrl debugfs,
the vendor_boot `pinctrl-*.ko` / regulator modules, and `tools/msdcdump` (reads the live msdc registers in Android).
Also find `SD_CMD2_SITE` / `SD_FLASHID_SITE` (lk's SD stage 2) and `OVL_OFF` (free tail of the lk partition).
Without an SD slot: stop the chain at v16/v17.

## 7. Build
The `IN_*` checksums guard the chain. For a new device they are unknown: build once, then fill each one with the
first 8 hex of the previous step's output.

    MORPHEUS_DEVICE=<name> MORPHEUS_BASE=<your fenrir lk> build/build.sh

(`build.sh` also compares with the X6833B `images/`; for a port, run the steps it lists by hand or drop those checks.)

## 8. Test before flashing
    MORPHEUS_DEVICE=<name> .venv/bin/python -I test/emu.py out/v18-font8.bin
    MORPHEUS_DEVICE=<name> MORPHEUS_STORAGE=1 .venv/bin/python -I test/emu.py out/v19-font8.bin
    test/test_fastboot_boot.py, test_fastboot_fetch.py, test_freespace.py, test_sdcard.py, test_backup.py
The emulator runs the real patched code with lk's functions faked at the device file's addresses and compares the
screen pixel for pixel with the preview. `test_sdcard.py` also checks the exact register writes of the X6833B
board: update its expected values to your `board.h`.

## 9. Flash
1. Back up the live lk (`fastboot fetch` needs v11; otherwise BootROM read or root `dd` read).
2. Flash **one** slot (`fastboot flash lk_a ...`), reboot, check menu, fastboot, `fastboot fetch` of lk == your build.
3. Keep the other slot on the old lk until everything works.
4. Never flash a stock lk/OTA over a phone that relies on Fenrir.

## Not portable as is
- Transsion-specific parts: the eFuse burn routine (v16) only exists in Transsion lk builds.
- USB drives: lk has no USB host.
- Unit tests still contain this board's expected register values (`test_sdcard.py`) and some fixed fake
  addresses; lk addresses come from the device file.

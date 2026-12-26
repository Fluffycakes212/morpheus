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

## 1. Let `portmap.py` write a draft
    python3 -I tools/portmap.py <X6833B Fenrir lk> <your Fenrir lk> <name>
    cp build/devices/x6833b/board.h build/devices/<name>/board.h

It compares your lk with the X6833B's and writes `build/devices/<name>/device.py`. Size, load address, end of the code and the place of
the lk hash are read from your file. Every other line says how sure the tool is:

| Mark | Meaning |
|---|---|
| `ok` | Found for sure. Still look at every **hook site** with `tools/ann.py`: that instruction gets replaced |
| `CHECK` | Best guess. It can be wrong: on the X678B and LH7n the guess for `NOBLOW_SITE` (the eFuse call) was 4 bytes off |
| `NOT FOUND` | Find it by hand (section 3) |
| `BY HAND` | Free space, screen, name: only you can decide (sections 4 and 5) |

**The draft does not build.** Take the `DRAFT = ...` line out only when every line is checked. The tool works best with a lk built from the same source
(same `commit` text in the lk log). Tried on two phones (X678B, LH7n): about 100 addresses each for sure, none of those wrong. Another chip will give far fewer.

## 2. eFuses: read this before anything else
**A blown fuse can never be undone.** Transsion's lk has up to two routines that burn one at a start ("TRAN Blowing" and "OFFLINE LOCK"). `add_noblow.py`
blocks the ones in your device file (`NOBLOW_SITE`, `NOBLOW_EXTRA`). After that `build/fusecheck.py` looks for the burner itself and follows everything that can
still run. **The build stops, and writes nothing, when it finds a way that is neither blocked nor named.** You can run it alone on any lk:

    python3 -I build/fusecheck.py <lk file>

For each line it prints: read the code there (`tools/ann.py`). Then either block it, or name it in `FUSE_CHECKED` with the reason why it may stay. On all phones so far
two stay: the rollback counters of `lk` and `bl2_ext` (part of the original firmware). Never add a line just to make the build go on.
Another chip: set `EFUSE_IO` (eFuse registers) and `EFUSE_KEY` (the value written before a burn); "no burner found" also stops the build.

It can not see: burns asked for from other firmware (SMC calls), calls through an address that is only known while running, and the `aee` part.

## 3. Find the lk functions and data
Work with `tools/` on your file: `LK_IMAGE=<your lk> .venv/bin/python -I tools/ann.py ADDR N` (disassembly with
string references), `tools/xref.py ADDR...` (who references an address), `tools/lkdis.py`, `tools/deadscan.py`.
Check the `CHECK` lines of the draft and find what is missing. Practical anchors (strings lk prints or uses near each function):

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
| eFuse burn (NOBLOW / EFUSE_BLOW) | `build/fusecheck.py` (section 2); "TRAN Blowing" strings (Transsion only) |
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

## 6. SD card: off until you checked it
A wrong pin or voltage can damage the phone or the card. So SD support is **off** on a new port (`SD_ON = None`): the menu shows no card, `fastboot oem sd` says why, and no SD register is touched.
Without it these do not work: backups, files, ROM zips from the card, and splitting the storage.

To turn it on, check every value in `board.h` on **your** phone: card-detect GPIO, pin mux/pads (`SD_PINS_ON`), PMIC regulators and voltages, clock gates/mux, lk's pad
registers to restore, lk MMC struct layout. Sources: Android's device tree (`/sys/firmware/fdt`), pinctrl debugfs, the vendor_boot `pinctrl-*.ko` / regulator modules, and
`tools/msdcdump` (reads the live msdc registers in Android). Also check `SD_CMD2_SITE` / `SD_FLASHID_SITE` (lk's SD stage 2) and `OVL_OFF` (free tail of the lk partition).
Then write in `device.py` how you checked it: `SD_ON = "live registers in Android, backup + restore tested"`.

The X678B and LH7n files still use the X6833B's values **unchecked** (same chip). They stay on because 2.1 was released that way.

## 7. Build
A new phone builds **2.1**. `build.sh` makes 2.2 only for the X6833B: 2.2 needs more addresses (the last group in `device.py`) and more tests.

The `IN_*` checksums make sure that each step gets the file it expects. For a new device they are filled by `--pin`:

    cp build/build_x678b.sh build/build_<name>.sh        # change the name and the base file in it
    build/build_<name>.sh --pin                          # builds and writes each checksum into device.py
    build/build_<name>.sh                                # must give the same file again

The scripts expect the Fenrir lk in `base/<name>-fenrir.bin` and Python in `.venv/`. They block the fuses and free space **before** the menu is added (needed when the lk has little free space).
`build.sh` is the X6833B's order (menu first). Use `--pin` again after every change in `device.py`.

## 8. Test before flashing
    export MORPHEUS_DEVICE=<name> MORPHEUS_STORAGE=1 MORPHEUS_MULTI=1 MORPHEUS_REL=2.1
    python3 -I test/emu.py out/<name>/morpheus-2.1-<name>.bin
    python3 -I test/test_port.py <X6833B lk> <name>=<your lk>      (your checked device file against the tool's draft)
    test/test_fastboot_boot.py, test_fastboot_fetch.py, test_vendorboot.py, test_multiboot.py, test_backup.py

The emulator runs the real patched code with lk's functions faked at the device file's addresses and compares the screen pixel for pixel with the preview.
While SD is off, three emulator cases must fail because they use a card: "storage: card", "storage: backup flow" and "multiboot: switch, add, delete".
**It can not tell you that an address is right**: it puts its own functions there. `test_sdcard.py` knows only the X6833B's registers.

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

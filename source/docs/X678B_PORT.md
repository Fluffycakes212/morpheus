# Morpheus 2.1 for the Infinix Note 30 Pro (X678B)

Port of the X6833B release 2.1 to the X678B. Built and emulator-tested here; **tested on an X678B by hadzz_ext (Telegram), 2026-12-16.**

| | |
|---|---|
| Base | `base/x678b-fenrir.bin` (sha c76787c8), the X678B Fenrir lk (= an lk_b dump of an X678B on Fenrir, minus the zero tail) |
| Result | `out/x678b/morpheus-2.1-x678b.bin` (sha d493d987), 3,209,344 B, storage code at 0x300000 |
| Build | `build/build_x678b.sh` (`--pin` after a change); device file `build/devices/x678b/device.py` |
| Panel | nt37703 AMOLED **1080x2400** (lk LCM params +0x1bc), Note 30: 2460 |

## How the addresses were found
Both lks are built from the same source commit (fe25b4c1c, Feb 2025). `tools/portmap.py` matches every X6833B
code address by a masked instruction window (branch/adrp/literal immediates ignored): all functions and hook sites
scored 1.00 with a unique hit, the video helpers 0.88-0.97 (only their data offsets differ, checked by hand). Data
globals: the same adrp refs decoded in both lks, all votes agree. Font, lk strings, boot-reason tables: byte-equal.

## What is different on this lk
1. **Second eFuse burner, "OFFLINE LOCK"** (0x64c8c, called at 0xd0b8 every boot, not in the X6833B lk): if proinfo's
   tran_devctrl flag bit 2 is set and vbat > 3749 mV it blows eFuse index 6 bit 0 (via 0x3a268 -> writer 0x39e7c).
   Blocked: 0x64cb0 `tbz w8,#2` -> `b 0x64ce4` (the "not supported" path). The fuse is still read, and
   `offline_lock_state` / `offline_lock_version` still go on the cmdline. The unreachable blow code is zeroed.
   The TRAN Blowing call (0xd0b0 -> 0x2ffe0) is nopped as on the X6833B. **Stock Fenrir for the X678B has both paths live.**
2. **Less free space.** Text ends at 0x8b000 (tail cave 1092 B vs 2631), rodata padding 64 B (vs 1200). So:
   - chain order: v6 -> v8 -> v11 -> **noblow -> freespace -> Morpheus** -> SD -> vendor_boot
   - removed commands: the X6833B six + **oem get_socid, flashing lock, flashing get_unlock_ability** (answer
     "FAIL command removed"). Kept: flashing unlock, oem get_key, set_enckey, tran_skip_confirm_key.
   - chunk B is split (build_morpheus.py: list of ranges, cut at functions that cannot fall through):
     0x5f80 (1124 B) + 0x64d84 (604 B). v20 code = the freed flashing lock block 0x6c18 (696 B, exact fit).
   - SD rodata in the text tail after fetch + rodata padding (add_sdcard.py: list of ranges); three 56 B zero
     tails of exception vectors used for SD code. 756 B of lk code space left.
3. **Screen 2400 px**: footer rule/text at 2236/2266 (`FOOT_RULE_Y`, `FOOT_Y`; C via -D), chip "X678B",
   subtitle "Fenrir-X678B-H894". Previews: `design/x678b/` (overview.png).

## Tests (all pass)
Unit: fastboot_boot, fastboot_fetch, freespace, sdcard, vendorboot, backup, multiboot.
Emulator: `MORPHEUS_DEVICE=x678b MORPHEUS_BASE=base/x678b-fenrir.bin MORPHEUS_STORAGE=1 MORPHEUS_MULTI=1
MORPHEUS_REL=2.1 .venv/bin/python -I test/emu.py out/x678b/morpheus-2.1-x678b.bin`: 28/28 (menu, timer, crash,
charger, fastboot screen + LOG, storage backup/restore/delete, multiboot split/switch/refusals/repair).
The X6833B release still rebuilds byte-identical (43d24ec6) after the builder changes.

## Not verified by us (tester reports welcome)
- Anything the emulator can't see: preloader -> lk hand-off, real keys, panel, USB.
- SD card: `board.h` is the X6833B's (msdc1 pins 71-76, PMIC VMCH/VMC, card detect GPIO 7). Same SoC, but the
  card-detect pin and regulators on the X678B were not checked (needs its device tree: `/sys/firmware/fdt`).
- Multi-boot partition split on this phone's storage size.

## Flash / rollback (for whoever has the phone)
1. Back up both lk slots first (BootROM read with the MT6789 Transsion DA, or `fastboot fetch` once Morpheus runs).
2. Test the BootROM rollback path **before** flashing (Vol Up + Vol Down + USB, `DA_BR_MT6789_transsion.bin`).
3. `fastboot flash lk_a morpheus-2.1-x678b.bin`, reboot, check menu / fastboot / `fastboot fetch lk_a`; keep lk_b on Fenrir.
4. Never flash a stock lk/OTA afterwards (it restores both fuse paths).

## Fenrir check (2026-12-16)
Note 30 stock lk (sha 83351cc7) vs Fenrir: 13 patches = lk 6 (0x547c fastboot lock check nop,
0x4d574 store 0, 0x679b8 ret 0, 0x735f8 state = 0x22, 0x77194 state = 4 "SEC_UNLOCK", 0x7753c ret 0 = stock
secure/unlocked publisher), bl2_ext 3, aee 4; cert2 of lk/bl2_ext/aee grows 0x3d6 -> 0x430. All 13 found identical
in the X678B file (mapped with the masked matcher, scores 0.92-1.00), same cert2 sizes. Morpheus X678B leaves all six lk
sites and bl2_ext/aee/lk_main_dtb untouched (only lk body + its cert2 hash change).

# Morpheus — design spec (what it should look like and do)

**Morpheus** is the name and look of the on-screen boot manager patched into the
Fenrir lk (lk_a) of the user's Infinix Note 30 (X6833B, MT6789, 1080x2460).
Name chosen by the user on 2026-12-10. **Status (2026-12-11): lk_a AND lk_b = v19-font8** (sha c473eb43…): v15 look drawn with lk's 8x16 font, eFuse blow
blocked (v16), 6 OEM commands removed (v17), microSD card + External storage: backup / restore / delete (v18-v19).
Public: github.com/Fluffycakes212/morpheus (source + screens; release v19). History: `../CHANGELOG.md`.

Project naming:
- **Trinity**: the kernel (Chihiro + KernelSU-Next + SUSFS + NoMount).
- **Morpheus**: the lk boot manager (this spec): boot menu, fastboot screen, External storage (SD backup/restore).
- **Fenrir**: the patched lk it lives in.

Current state, rules and workflow: `../CLAUDE.md`. lk addresses and the existing patches: `LK_INTERNALS.md`.
This file only defines what Morpheus should look like and do.

## Rules
See `../CLAUDE.md` (preview + OK before building, emulator before flashing, ask before every flash,
modify only lk, keep every working v11 feature).
- **No Matrix references** (user, 2026-12-11): no film themes, quotes or wording in labels, strings,
  graphics (no "digital rain", no red/blue "pills", no "wake up" / "rabbit hole") or in these docs.
  Plain, descriptive labels only.

## Rendering constraints (decide the design around these)
- Two font builds (2026-12-11): **10x18** (AOSP `font_10x18`, v15/v16, lk_b) and **font8** (lk's own CP437
  8x16 at 0xa533c, the builder default; `MORPHEUS_FONT=10x18` for the old font; v16-font8, lk_a; same layout, frees the 2,208 B font). **font8 is the
  main branch** (user, 2026-12-11); new features build on it. Both are drawn with the same rules below.
- The menu font is AOSP KitKat `font_10x18` (`fonts/font_10x18.h`). It holds **ASCII 32-127 only**:
  no box-drawing, no blocks, no arrows. Draw lines, boxes, bars, dots and the title with **fills**
  (filled rectangles), not glyphs. The lk 8x16 CP437 font at 0xa533c has those glyphs, but don't
  rely on it for the main look.
- Text scales: x2 (20x36) for normal text, about 54 columns across 1080 px. x3 for menu items.
  Integer scales only.
- Safe area: content from y=150 (camera cutout x 502-578, y 38-113). Keep about 60 px clear at
  the left, right and bottom for the rounded corners.
- Space: lk text has ~800 B left after v19. Big features go in the **storage code** (C, `build/sd/ovl/`, stored
  at lk partition offset 0x300000, loaded at run time; LK_INTERNALS "Storage code"). v15/v16 (10x18): ~100 B.
- Colours via set_color(r,g,b) 0x3970c (32 bpp; force alpha 0xff). Restore fg/bg before leaving.
- **Layout data lives in `build/morpheus_layout.py`**, shared by the builder and the preview, so the
  preview is exactly what lk draws (the emulator compares them pixel for pixel).

## Palette
Indices as in `morpheus_layout.PAL` (the lk code passes the index; fill converts it).
| # | Role | RGB |
|---|---|---|
| 0 | Background | (0, 0, 0) |
| 1 | Title face | (0, 255, 65) green |
| 2 | Title depth (3D offset) | (0, 90, 30) |
| 3 | Frame lines / chip outlines | (0, 140, 40) |
| 4 | Subtitle | (150, 255, 170) |
| 5 | Menu items / log text | (220, 230, 220) |
| 6 | Section labels, key help | (90, 160, 100) |
| 7 | BOOT OPTIONS group (bar / dot) | (30, 90, 255) blue, white text on the bar |
| 8 | EXPERIMENTAL group (bar; was MAINTENANCE) | (220, 30, 40) red, white text on the bar |
| 9 | Greyed "SOON" | (70, 80, 70) |
| 10 | `[ OK ]` | (0, 200, 230) cyan |
| 11 | `[WARN]`, battery <= 30 % | (255, 179, 0) |
| 12 | `[FAIL]` / crash text, battery <= 15 % | (255, 82, 82) |
| 13 | `[INFO]` | (158, 158, 158) |
| 14 | Selected text / dot | (255, 255, 255) |
| 15 | Battery level > 30 % | (60, 200, 90) |

## Main screen (every non-charger boot)
Preview (Phase 1, what v12 draws): `design/morpheus_main.png`, crash variant `design/morpheus_main_crash.png`.
ASCII sketch (the phone draws the frames, bars and title with fills):

```
╔══════════════════════════════════════════════════════════╗
║    ███ ███  ███  ████  ████  █  █ ████ █  █  ████        ║
║    █ ███ █ █   █ █   █ █   █ █  █ █    █  █ █            ║  MORPHEUS, block letters,
║    █  █  █ █   █ ████  ████  ████ ███  █  █  ███         ║  green face + dark-green
║    █     █ █   █ █  █  █     █  █ █    █  █     █        ║  depth offset (3D)
║    █     █  ███  █   █ █     █  █ ████  ██  ████         ║
║                                                          ║
║          -----  B O O T   M A N A G E R  -----           ║
║            Vanguard-v1.2-Fenrir-X6833B-H894              ║
║  +----------+ +----------+ +--------------------------+  ║
║  | X6833B   | | slot  a  | | [########--] 3.92V  58%  |  ║  chips
║  +----------+ +----------+ +--------------------------+  ║
╠══════════════════════════════════════════════════════════╣
║  BOOT OPTIONS                                            ║
║ [##   o  Normal boot                               ##]   ║  selected: BLUE bar
║       o  Recovery                                        ║  o = blue dot
║       o  Fastboot                                        ║
║       o  Reboot                                          ║
║       o  Power off                                       ║
║  MAINTENANCE                                             ║
║       o  Fastboot variables                    SOON      ║  o = red dot (grey while SOON)
║       o  View last kernel log                  SOON      ║
║       o  Safe boot                             SOON      ║
║       o  Download mode                         SOON      ║
╟──────────────────────────────────────────────────────────╢
║   Booting in 10s . Normal boot                           ║  timer (v14)
║   [##############################------------------]     ║  shrinking bar
╠══════════════════════════════════════════════════════════╣
║  LOG                                                     ║
║   [ OK ] Boot reason: reboot                             ║
║   [ OK ] Last crash: none found                          ║
║   [INFO] Active slot: a                                  ║
║   [ OK ] Battery 3.92V 58%                               ║
╟──────────────────────────────────────────────────────────╢
║   VOL: navigate   POWER: select             Morpheus v1  ║
╚══════════════════════════════════════════════════════════╝
```

### Elements
1. **Title "MORPHEUS"** (the only 3D element on screen): 5x7 block-letter bitmaps (7 bytes per letter), 16 px blocks, 16 px gap,
   752 px wide, centred, y=205. Depth copy in (0,90,30) offset +8,+8 px first, then the face.
2. **Subtitle**: "BOOT MANAGER" (x2, +10 px letter spacing, subtitle colour) with fill rules either
   side; below it "Vanguard-v1.2-Fenrir-X6833B-H894" in the label colour (v15; was "Trinity kernel . Fenrir lk").
3. **Chips**: three 2 px outlined boxes: model; "slot a" (from 0x16f90); battery = outline + nub +
   level fill (green > 30 %, amber <= 30 %, red <= 15 %) + "3.92V 58%" (vbat 0x16cc0; % is linear
   between the 10 % points of `BATT_MV`, a rough Li-ion curve; it reads a little low under load).
   "?V" and no fill when the reading fails. A "+" when charging is not built yet.
4. **Menu** (v15: same style as the fastboot screen: x2 text, 48 px rows, item name at x 72 + grey
   description at x 560, sections = rule + spaced label, **no dots**), two groups:
   - **BOOT OPTIONS** (blue): Normal boot, Recovery, Fastboot, Reboot, Power off (user, 2026-12-11).
   - **EXPERIMENTAL** (red; was MAINTENANCE until v14): Fastboot variables, View last kernel log, Safe boot, Download mode
     (all SOON in v12: greyed, the cursor skips them; they light up as each one is built).
   - **v19 (storage build, `MORPHEUS_STORAGE=1`)**: "External storage" is the first EXPERIMENTAL item. Its
     description is the card's name + size ("SD32G  29.1 GB"), or it is greyed with "none" when no card answers.
   - Labels are plain technical wording (user, 2026-12-11). "Boot image from PC" was dropped:
     use Fastboot + `fastboot boot <img>`.
   - Descriptions: start Android / start recovery / flash over USB / restart the phone / shut down; "soon".
   - **Selected item = full-width bar in its group colour** with white text. Cursor wraps and skips
     SOON items. Only the old and new rows are repainted on a move.
   - SOON items: name and "soon" greyed.
   - Fastboot variables is SOON until its screen exists (Phase 3).
5. **Timer** (v14): "Booting in Ns . Normal boot" + outlined blue bar shrinking over 10 s, between the menu
   and LOG. Real time from lk's ms clock 0xd794 (not loop counting). At 0 it boots Normal.
   - Any key stops it for good (the key still does its normal job); the line becomes "Auto boot stopped".
   - **Never started** after a crash boot reason: "Auto boot off: last boot crashed" (amber); the menu waits.
     (Failed-boot counter: not built yet.)
   - The menu loop already kicks the WDT (0x39bd0) every pass.
   - Previews: `design/morpheus_main.png` (running), `morpheus_main_stopped.png`, `morpheus_main_crash.png`.
6. **LOG**: x2 text, colour-coded tags. v15: only what the chips don't already show (user: no redundancy):
   1. `[ OK ] Boot reason: <name>`, or `[FAIL]` in red for a crash reason (wdt/exception/panic, same
      rule as v6).
   2. `[ OK ] Last crash: none found` / `[WARN] Last crash: previous boot`.
   3. Boot log (v15), written when an item is chosen, held 0.8 s before lk acts: `[ .. ] Booting Android` /
      `Booting recovery` / `Entering fastboot mode` / `Rebooting` / `Powering off`; when the timer chose,
      `[INFO] No key pressed: auto boot` comes first.
7. **Footer**: "VOL: navigate   POWER: select" + "Morpheus v1" (version string).

## Other screens
### Fastboot screen (built in v12; replaces lk's plain fastboot logo picture)
Shown whenever lk enters fastboot (`fastboot reboot bootloader`, `adb reboot bootloader`, the menu's
Fastboot item). Preview: `design/morpheus_fastboot.png`.
- Same header as the main screen (3D MORPHEUS title, chips: model, slot, battery), subtitle "FASTBOOT MODE".
- **DEVICE**: product, current-slot, secure, unlocked (v15 hides max-download-size / max-fetch-size), read live from
  lk's variable list ("-" if missing). **No serialno on screen** (user, 2026-12-11; v13): use `fastboot devices`. `secure: yes / unlocked: no` are Fenrir's spoofed values.
- **FASTBOOT COMMANDS**: flash, fetch, boot, getvar all, reboot, reboot recovery, continue, each with a
  short description.
- **LOG** (v14, live; was a static STATUS line): starts with "[INFO] Waiting for commands over USB". Every
  command lk receives adds a line with the raw command text (max 40 chars) tagged `[ .. ]` (white) while it
  runs; lk's reply retags it `[ OK ]` or `[FAIL]`, and a FAIL adds a red line with lk's reason. Unknown
  commands: `[FAIL] <cmd>` + "unknown command"; a handler that never replies: "unknown reason". 15 lines,
  then it scrolls up. Preview: `design/morpheus_fastboot_log.png`. Footer: "Exit: fastboot reboot" + "Morpheus v1".
- Later: live progress bar for download / flash / fetch; key menu (Back to Morpheus, Reboot, Power off) if
  lk's fastboot loop can poll keys without breaking USB.

### Fastboot variables (Tools)
- Scrollable list "name ....... value", about 30 rows per page, page counter "1 / N".
  VOL scroll, POWER back.
- The variable list is only built in fastboot mode. Either run lk's publish routine early (check
  that it's safe; it must NOT call app_load_modem: see the v8 continue fix in LK_INTERNALS.md) or collect
  the values directly.

### External storage (v19; previews `design/storage_*.png`, user OK'd; code `build/sd/ovl/storage.c`)
Drawn by the storage code with the menu's own primitives (same header, colours and font). VOL moves, POWER
selects / ticks.
- **Device list**: SD card (name, size, free space + % available, usage bar). USB drive greyed "not supported"
  (lk has no USB host).
- **SD card screen**: Name / Size / Free / Backups, then **Back up**, **Restore**, **Delete a backup**.
- **Back up**: makes a new folder `MORPHEUS/BACKUPnn` (01..99). Per-partition ticks (boot, init_boot, vendor_boot,
  dtbo, vbmeta*, logo on both slots; super + metadata; radio/IMEI: nvram, nvdata, nvcfg, protect1/2). super is off
  by default; a partition that doesn't fit is greyed "not enough space"; needs battery >= 30 %. Each partition is
  read, hashed (SHA-256), written (2 GiB pieces, FAT32 limit), read back and compared; `BACKUP.TXT` (sizes, hashes,
  phone serial) is written last, so a backup without it counts as incomplete.
- **Restore**: list of backups -> pick partitions -> confirm (default No) -> 1. check every piece against its hash
  and the partition size, 2. write, 3. read back and compare. super always comes with metadata + all vbmeta;
  radio/IMEI partitions only onto the phone whose serial is in the backup. A damaged backup writes nothing.
- **Delete a backup**: list -> confirm.
- Old cards (files right in `MORPHEUS/`, the first single-backup v19) show as backup 01 and move into BACKUP01 on
  the next write.
- Fastboot: `oem sd init|off|info|wtest|backup <p,..|all>|list [n]|restore [n:]<p,..>|delete <n>|hello`.
- Speed: ~4 MB/s of partition data (card at 26 MHz; every byte written, then read back). SD high-speed 50 MHz:
  optional, not built.

### Confirm pop-up
- Small centred box over the menu for Power off (and any future risky action):
  "Power off?  [ No ]  [ Yes ]". Default = No.

## Features and status (keep this table current)
| Item | Status | Notes |
|---|---|---|
| Normal / Recovery / Fastboot / Reboot / Power off | works (v6+), Morpheus v12 | modes via w8 -> 0xa60c, halt 0x183d4 |
| `fastboot boot` | works (v8) | |
| `fastboot fetch` | works (v11) | shows in the fastboot LOG (v14) |
| Boot reason log line | v12 | tables 0xc13a8/0xc14b0/0xc15e4 |
| Battery chip | v12: voltage + % estimate + level bar | charging "+" to add |
| 10 s timer | v14; v15 100 ms steps | ms clock 0xd794; any key stops; off after a crash |
| Fastboot screen | v12; v13 hides serialno; v14 live LOG; v15 hides max sizes | progress bar later |
| Fastboot variables screen | SOON (Phase 3) | see above |
| Last crash log line | v12: from the boot reason | wdt status 0x12c68 / exp type 0x12c98; expdb later |
| boot_a / boot_b health line | needs the boot_a check + boot_b fallback | v12 shows "Active slot" instead |
| Failed boots line | needs a boot counter (misc partition?) | v14 dropped the "Fastboot extras" filler line |
| View last kernel log | SOON | ramoops 0x48090000 (size 0xe0000, console 0x40000) |
| Safe boot | SOON | needs a Trinity kernel patch (KSU safe mode from a cmdline flag) |
| Download mode | SOON; plan found 2026-12-11 | lk has no BROM reboot. Plan: screen "Start antumbra on the PC, then press POWER" + reboot: the preloader listens ~2.6 s on every boot (~100 B). See LK_INTERNALS "Download mode" |
| eFuse blow blocked | v16 (both slots) | 0xd0b8 nop; never flash stock lk/OTA |
| font8 | main branch since v15-font8; both slots run it (v19) | lk's 8x16 font, frees ~2.6 KB |
| 6 unused OEM commands removed | v17 | answer "FAIL command removed"; 1,584 B freed; unlock commands kept |
| microSD card in lk | v18 (fastboot), v19 (menu) | CMD2 fix 0x26ae0, FlashID line skipped 0x26a24; `oem sd ...` |
| Storage code loader | v18 | C code at lk partition +0x300000, mapped RO+X at 0xffff00004e000000 |
| External storage screens | v19 | device list, SD card screen |
| SD backup (several per card) | v19, phone-tested | 22-partition backup made from the menu (592 MB); == `fastboot fetch` hashes |
| SD restore | v19, phone-tested | boot/vendor_boot a+b overwritten with random data, restored from the menu, Android booted, sha256 == originals |
| Delete a backup | v19 | |
| USB drives | not possible | lk has no USB host |
| SD 50 MHz high speed | optional, not built | would roughly double backup speed |
| vendor_boot from RAM | v20, phone-tested | `fastboot stage vb.img; oem vendor_boot; oem recovery` (or `continue` / `boot boot.img`); nothing written |
| Multi-boot (Select ROM, ROM storage) | 2.0 / 2.1, experimental | see MULTIBOOT.md |
| Fenrir lock spoof | kept unchanged in every build | v19 on the phone: verifiedbootstate green, device_state locked, flash.locked 1, data encrypted |

## Installing (for other users)
- Morpheus is the Fenrir lk plus additions: an lk (bootloader) file, not a ROM. Android and userdata stay the same.
- **Phone already on Fenrir:** flash lk_a, no format needed (tested).
- **Not on Fenrir yet:** follow the Fenrir post first. It lists a data format, because the reported boot state
  changes (unlocked/orange -> locked/green) and the encryption may stop opening. Back up first; format only if it
  bootloops or asks for a password.
- Get Fenrir from its own channel (its post asks people not to share the file privately); this repo has the source only.

## Phases (suggested build order)
1. **Look** — DONE (v12, 2026-12-11): title, subtitle, chips, grouped menu with dots and group-
   coloured selection bar (labels BOOT OPTIONS / MAINTENANCE), LOG lines with what exists today, footer. Same behaviour as v6/v11.
2. **Timer** (10 s, crash-aware) — built in v14; confirm pop-up still to do.
3. **Fastboot screen** restyle — DONE (v12); live LOG built in v14; still to do: progress bar + Fastboot variables screen.
4. **External storage** (SD backup / restore / delete) — DONE (v18-v19, phone-tested 2026-12-11).
5. **Later**: power-off confirm, Fastboot variables screen, boot_a/boot_b health, boot counter, log viewer,
   safe boot, Download mode screen, SD 50 MHz.

## Preview workflow
- Renderer: `design/morpheus_preview.py` (run `.venv/bin/python -I design/morpheus_preview.py`). It reads
  `build/morpheus_layout.py` and mirrors the lk drawing code, at 1080x2460. `render(...)` is also used by
  `test/emu.py` as the expected frame.
- Storage screens: `design/storage_preview.py` (single screens) and `design/storage_multi_preview.py` (several
  backups, delete); emulator frames of whole flows: `design/storage_flow_*_emu.png`.
- Still to render for later phases: power-off confirm, fastboot variables page.
- Show the PNGs to the user and wait for an OK before building a new look.
- First-draft previews (superseded 2026-12-11): `design/archive/morpheus_*_draft1.png`.

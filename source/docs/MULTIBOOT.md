# Multi-boot (2.0 = v21, 2.1; experimental)

Several ROMs on one phone. Main stays in slot a; slot b is not used. Every extra ROM (2..7) has ten partitions of its own,
cut from the end of `userdata`. Only the running ROM's partitions carry the normal names, so ROMs run unmodified.

## Names in the partition table
| State | Names |
|---|---|
| running ROM | boot_a init_boot_a vendor_boot_a dtbo_a vbmeta_a vbmeta_system_a vbmeta_vendor_a metadata super userdata |
| ROM N, not running | rN_boot rN_init_boot ... rN_super rN_userdata |
| Main while ROM N runs | mN_boot ... mN_userdata (N says who has the normal names) |

Shared by all ROMs: lk, preloader, modem, tee, nvram/nvdata, logo, misc, persist, everything else, and all `_b` partitions.
**No OTA inside an extra ROM**: an A/B OTA writes the `_b` partitions. Use `tools/morpheus_install.py` instead.

## Code
- `build/sd/ovl/gpt.c`: engine (read, check, repair, write, ROM list, select, split, add, delete, copy to SD).
- `build/sd/ovl/rom.c`: screens (includes storage.c for its drawing helpers), `oem rom list | select <n>`.
- `build/sd/sd.c`: menu_early / menu_probe / menu_open / cmd_rom under `MORPHEUS_MULTI`. Older builds stay byte-identical.
- Menu: `MORPHEUS_MULTI=1` in build_morpheus.py / morpheus_layout.py: item 1 "Select ROM"; one description pointer per item at
  state block +264, name of the active ROM after them.
- Build: `build/build_v21.sh` (`--pin` after a source change: new checksums of the in-between images go into device.py).

## Fastboot commands
`oem rom list`, `select <n>` (restarts). From 2.1: `help`, `info [n]` (partitions, size, has content / empty), `check` (tables, slot,
battery, SD card, can it be split), `savetable` (MORPHEUS/GPTnn.BIN on the card), `wipe <n> yes` (clears metadata + the first 64 MB of
userdata: factory reset), `erase <n> yes` (clears the start of every partition: the ROM is "empty", its space stays). wipe / erase refuse Main,
the active ROM, an incomplete ROM and slot b; neither touches the partition table. Split, add and delete are only on the phone's screen.

## Writing the table
- LUN "bootdevice", 4096 B blocks, header LBA 1, entries LBA 2..5, backup entries NB-8.., backup header NB-1. Main copy never
  passes LBA 5 (boot_para starts at 8). The preloader accepts 128 entries at most and stops at an empty one, so entries stay packed.
- Order: backup entries, backup header, read back, main entries, main header, read back, restart. lk reads the table once
  at start, so every change ends with a restart.
- `rom_early` (first thing in the menu hook, also on a charger boot): main copy valid -> made equal in the backup (undo);
  main copy broken -> rewritten from the backup (finish), message for 10 s, restart. Both broken -> message, boot goes on.
- New tables are checked in RAM (overlaps, ranges, names, complete sets) before anything is erased or written.
- Split order: old table to the SD card (`MORPHEUS/GPTnn.BIN`: blocks 0..33 + the last 9), check, clear (metadata + first 64 MB
  of userdata, for Main and the new ROMs), tables. Android formats both when their start is all zero (fstab `formattable`).
- Limits: Main >= 50 GB, each extra ROM >= 20 GB of data + 10.4 GB system, battery >= 30 %, slot a.
- "Extra ROMs: 0" (after deleting all) gives everything back to Main: the table is then byte-identical to the original.
- A ROM counts as installed when boot, vendor_boot and super start with their magic; else "empty" (not selectable).

## SD backups
`BACKUP.TXT` has a line `rom N`. Boot/system partitions are only restored into the ROM they came from; radio ones are shared.
Older backups without the line count as Main's.

## Installing a ROM
`tools/morpheus_install.py ROM.zip --rom 2` (phone in fastboot, ROM 2 not active). Full payload.bin OTAs or image packages with
super.img, or recovery zips with system.img.zst ... (their script is never run; a missing dtbo / vbmeta is copied from the running
ROM). lk publishes sizes for few partitions, so the other ones are read with `tools/fbfetch.py` (pyusb). Writes only r<N>_ names from a fixed list, boot last
(`--rom 1 --keep-data` = update of the active Main: super + the slot a boot partitions, never metadata / userdata; not run on a phone yet). Compares the zip's firmware with the phone's and warns.

## Tests
- `test/test_multiboot.py IMAGE out/v21sd-font8.bin.ovl.json`: engine on a copy of the phone's real table (`test/fixtures/`); results
  read by Python, the phone's real preloader code and the kernel's GPT parser; all cut states of switch / split / delete.
- `test/emu.py` with `MORPHEUS_STORAGE=1 MORPHEUS_MULTI=1`: "multiboot:" flows through the real screens.
- `test/test_install.py`: the PC tool with made-up zips and a fake fastboot.

## Status on the phone (2026-12-12)
Done: split 150 GB + 2 extra ROMs from the menu (both table copies read back and valid), a recovery-style ROM zip installed into
ROM 2 with `tools/morpheus_install.py` (every image read back); the owner reports multi-boot working.
Still to be checked one by one:
1. Long-term use; no cache flush is sent after a table write, only a 0.5 s wait before the restart (like `fastboot flash` + `reboot`).
2. Android formatting a cleared, smaller userdata by itself.
3. Two ROMs sharing one TEE / keystore: lock screen, fingerprint and encryption of both must survive switching.
   A factory reset inside a ROM's own Settings may clear keys in the shared security area: use `oem rom wipe <n> yes` instead.
4. No ROM with a payload.bin was tried with the installer on a phone yet.

# Changelog
| Version | What |
|---|---|
| v6 | Boot menu in lk |
| v8 | `fastboot boot`, `fastboot continue` fix |
| v11 | `fastboot fetch` |
| v12-v15 | Morpheus look, 10 s auto boot, boot log, live fastboot log |
| v15-font8 | Drawn with lk's own font (frees ~2.6 KB) |
| v16 | eFuse burn (Disable_BROM_CMD) blocked |
| v17 | 6 unused OEM commands removed for space |
| v18 | microSD card in lk, storage-code loader |
| v19 (single backup) | External storage: device list, SD card screen, backup, restore |
| 1.0 = v19 | Several backups on the card, choose one to restore, delete old ones |
| v19 source (2026-12-11) | Same image; phone-specific addresses moved into one device folder for porting, tests, emulator, docs, AGPL-3.0 license |
| 1.1 = v20 (2026-12-12) | vendor_boot from RAM: `fastboot stage` + `fastboot oem vendor_boot`, then `fastboot oem recovery` (recovery from RAM), `fastboot continue` or `fastboot boot boot.img`. Nothing is written to the phone. Tested: a ROM recovery and Android both started with a vendor_boot from RAM |
| 2.0 = v21 (2026-12-12, not released) | Multi-boot: Select ROM, ROM storage (split, add, delete), partition table repair at start, `oem rom list` / `select`; backups remember their ROM |
| **2.1** (current, 2026-12-12) | New version names, shown on the screen and by `oem morpheus version`. `oem rom help`, `info`, `check`, `savetable`, `wipe`, `erase`. PC tool `morpheus_install.py` (OTA, super.img and recovery zips). First split and second ROM on a real phone. Later the same day: the installer is a separate download, has Windows support (untested) and can update Main without erasing its data (`--rom 1 --keep-data`, simulated phone only). A menu for Linux and Windows (`morpheus.sh`, `Morpheus.bat`) sets up the PC by itself |
| Installer for the X678B (2026-12-16) | `morpheus-installer.zip` accepts the Note 30 Pro (X678B) too: it finds out which phone is connected and reads the super size from the phone's own super partition, then checks it against the size Morpheus lists for the ROM. Not tried on an X678B yet. Same behaviour on the X6833B |
| 2.1 for the X678B (2026-12-16) | Port to the Infinix Note 30 Pro (X678B), same features. Tested on an X678B by hadzz_ext (Telegram). The X678B lk has a second eFuse burner ("OFFLINE LOCK"), blocked too. To make room, `oem get_socid`, `flashing lock` and `flashing get_unlock_ability` are removed on the X678B. Screen laid out for its 1080x2400 panel. The X6833B image is unchanged |
| 2.1 for the POVA 5 (2026-12-23) | Port to the TECNO POVA 5 (LH7n, firmware V781), same features. Tested by obsvg216. Base = the lk in Gray Raven's OxygenOS port (Fenrir included). Both eFuse burners ("TRAN Blowing" and "OFFLINE LOCK") blocked; the X6833B's six OEM commands removed. Other images unchanged |
| Installer update (2026-12-23) | `morpheus-installer.zip` takes Android sparse images (`super.img` and others) and expands them while unpacking. The menu always uses its own downloaded fastboot first and shows the phone's reason when a command is refused. Does not support the POVA 5 yet |

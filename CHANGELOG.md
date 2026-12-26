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
| 2.1 (2026-12-12) | New version names, shown on the screen and by `oem morpheus version`. `oem rom help`, `info`, `check`, `savetable`, `wipe`, `erase`. PC tool `morpheus_install.py` (OTA, super.img and recovery zips). First split and second ROM on a real phone. Later the same day: the installer is a separate download, has Windows support (untested) and can update Main without erasing its data (`--rom 1 --keep-data`, simulated phone only). A menu for Linux and Windows (`morpheus.sh`, `Morpheus.bat`) sets up the PC by itself |
| Installer for the X678B (2026-12-16) | `morpheus-installer.zip` accepts the Note 30 Pro (X678B) too: it finds out which phone is connected and reads the super size from the phone's own super partition, then checks it against the size Morpheus lists for the ROM. Not tried on an X678B yet. Same behaviour on the X6833B |
| 2.1 for the X678B (2026-12-16) | Port to the Infinix Note 30 Pro (X678B), same features. Tested on an X678B by hadzz_ext (Telegram). The X678B lk has a second eFuse burner ("OFFLINE LOCK"), blocked too. To make room, `oem get_socid`, `flashing lock` and `flashing get_unlock_ability` are removed on the X678B. Screen laid out for its 1080x2400 panel. The X6833B image is unchanged |
| **2.2** (2026-12-26, X6833B only) | See below. The other devices stay on 2.1 |

## 2.2 (Infinix Note 30, X6833B)
**New**
- New look with a small header on every page. Touch works too, once the phone's own touch firmware is on the card ([how](docs/menu.md#touch)). The buttons always work.
- Start screen: the phone's own logo with "Morpheus Inside". Android starts after 5 seconds. Volume down + POWER opens the menu. After a crash the menu opens by itself.
- **Tools > Show Morpheus:** Always, Only after a crash (default), or Always hidden. The buttons work in every mode.
- **ROMs:** one page for each ROM with start, update, flash, backups, boot options, name, wipe and delete. A page before it explains what is optional and what to avoid.
- **Update from a ROM zip on the SD card**, without a PC. For Main it suggests trying the zip in another ROM first.
- **A ROM that does not start:** after 3 restarts within 3 minutes each, Morpheus goes back to Main.
- **Partition table:** a copy is kept on the SD card and can be put back. If a PC tool moved partitions, Morpheus asks before it repairs anything.
- **Kernel log:** the log of the last starts, also after a crash, saved to the SD card. Off by default. One button for each kind of line: ALL, NORMAL, WARN, ERRORS, CRASH, PANIC. After a panic it opens on PANIC, with a box that says what happened, where, and when. Long lines wrap.
- **Bootloader log:** what happened before the kernel, step by step, for this start and the one before it.
- **Start problems:** if the boot image is damaged, Morpheus says so and offers a repair (backup, boot_b, a file, fastboot). If the phone reset itself soon after the start, the menu opens after one failed start and says so.
- **Settings > Theme:** seven colours, and a moving picture above the main menu (Moon, Lights, Cat, Jeepney, Planets, or Random). Default: green, no picture.
- The rows of the main menu are at the bottom, within reach of your thumb.
- **Protection** against writes to the bootloader and firmware while Android or recovery runs. Off by default.
- Files (SD card), Card page with speed test, Device info, Settings (clock, language, ROM names), Fastboot variables as a table.
- exFAT cards. 48 MHz card speed, with 26 MHz as the fallback.
- **Fastboot screen:** battery, cable and card, a list of the last commands, all new commands, and a way back to the menu.
  - Choose which ROM gets the files you flash. Flash from the SD card without a PC.
  - Everything is read back and compared after writing. It can save the old content first.
  - It asks on the phone before it erases, and when a file does not fit the partition. No answer = nothing is written.
  - Session log, checksums, logs and screenshots to the PC. It refuses an lk without Morpheus or Fenrir.
- **Screenshots** with POWER + Volume up, saved on the SD card.
- **PC installer** in English, Filipino, Indonesian, Russian and Turkish. Error messages also show the English text.
- English, Filipino, Indonesian, Russian and Turkish. The Russian and Turkish texts were not checked by a native speaker yet.
- PC: `morpheus_send.py` sends a file to the SD card over USB.

**Fixed**
- Normal restarts counted as crashes, so the timer stayed off.
- Backups were refused on some phones because of an unused entry in the partition table.
- Key presses filled the bootloader's log. Saved files had a wrong date.
- Battery: shows the level Android last saved, and the checks before writing use it too.
- Large ROM zips: the phone restarted by itself after about 62 MB. The PC installer could take an empty USB packet for the end of the data.
- Menu work now has its own memory (stack), so large jobs can't overwrite the bootloader's.

**For developers who port Morpheus** (the released files are the same with or without this)
- The build looks for every way that is left to burn an eFuse, and stops when it finds one that is not blocked or named.
- `tools/portmap.py` writes a draft device file for another phone and marks what it is not sure about. A draft does not build.
- SD card support is off on a new port until its values were checked. The guide `PORTING.md` is updated.

### Tested
On the developer's X6833B: restarts, flashing and reading back, the erase question, the wrong file question, backup and restore, a boot image that does not start,
and switching between two ROMs with their own PIN. Every page also runs in an emulator.

### Not tested on a phone yet
Three failed starts of an extra ROM, the kernel log of a real crash, putting the partition table back from the SD card, updating Main from a ROM zip,
a third ROM, exFAT on a real card.

### Known problems (to be fixed in 2.3)
- **"The kernel did not start" can say that `boot_a` is damaged although it is fine**, and then "Try again" is missing. It only shows after a start that failed.
  Go to the main menu and choose Start once before you restore a backup.
- `fastboot oem morpheus hash`: the first line shows too many characters. The checksum itself is right.

**Known limits**
- A ROM that hangs without restarting is not noticed: hold POWER to restart, then open the menu.
- Used space of a ROM can't be shown, because Android encrypts it.
- Slot b can't be used for a second copy of a ROM. System updates inside Android are not supported.

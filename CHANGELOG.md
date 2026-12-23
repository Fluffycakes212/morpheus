# Changelog
[< Back to the main page](README.md)

## 2.1 (current)
**Several ROMs on one phone**
- Split the storage, add ROMs and switch between them in the menu
- PC installer for Linux and Windows (Windows not tested yet)
- New `fastboot oem rom` commands

| Added later | What |
|---|---|
| 2026-12-23 | **TECNO POVA 5 (LH7n)**. Tested by obsvg216 (Telegram). [Details](source/docs/LH7N_PORT.md) |
| 2026-12-23 | **TECNO MegaPad 11 (T1101)**. Tested by myutaka (Telegram). [Details](source/docs/T1101_PORT.md) |
| 2026-12-23 | Installer: supports the POVA 5, opens more kinds of ROM zips (sparse images), clearer errors |
| 2026-12-16 | **Infinix Note 30 Pro (X678B)**. Tested by hadzz_ext (Telegram). [Details](source/docs/X678B_PORT.md) |

## 1.1
- Start a recovery or another vendor_boot from the PC without flashing it

## 1.0
- SD card backups: make several, restore one, delete old ones

<details>
<summary><b>Older test versions and technical names</b></summary>

| Version | What |
|---|---|
| 2.0 = v21 | Multi-boot, not released |
| 1.1 = v20 | vendor_boot from RAM |
| 1.0 = v19 | External storage, backup, restore, delete |
| v18 | microSD card in lk, storage-code loader |
| v17 | 6 unused OEM commands removed for space |
| v16 | eFuse burn (Disable_BROM_CMD) blocked |
| v12-v15 | Morpheus look, 10 s auto boot, live fastboot log |
| v11 | `fastboot fetch` |
| v8 | `fastboot boot`, `fastboot continue` fix |
| v6 | Boot menu in lk |

</details>

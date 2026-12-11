# Morpheus for the Infinix Note 30 (X6833B)

Morpheus is a boot manager and SD card backup tool built into the Fenrir lk (the bootloader).
It is an lk file, not a ROM: Android and its data stay as they are.

<p align="center">
  <img src="1_boot_manager.png" width="250" alt="Boot manager">
  <img src="2_external_storage.png" width="250" alt="External storage">
  <img src="3_sd_card.png" width="250" alt="SD card">
</p>
<p align="center">
  <img src="4_backup_pick.png" width="250" alt="Pick partitions to back up">
  <img src="5_backing_up.png" width="250" alt="Backing up">
  <img src="6_restore_choose_backup.png" width="250" alt="Choose a backup to restore">
</p>

## Tested on
| | |
|---|---|
| Phone | Infinix Note 30 (X6833B), MediaTek MT6789 |
| ROM | Project Infinity, Android 17 (CP2A.260605.016) |
| Kernel | Trinity 5.10.269 (KagamiChihiro + KernelSU Next) |
| Bootloader | Fenrir lk, reports locked / green |

**ROM:** stock or custom does not matter: Morpheus only replaces the lk, not Android. What matters is whether
the phone already runs Fenrir:
- **Already on Fenrir:** flash lk_a, no format needed. Android and your data stay as they are (tested).
- **Not on Fenrir yet (stock lk):** follow the Fenrir post first. It lists a data format, because the reported
  boot state changes (unlocked/orange to locked/green) and the encryption may stop opening. Back up first;
  format only if it bootloops or asks for a password.

## Features
- Boot manager on every start: Normal boot, Recovery, Fastboot, Reboot, Power off, 10 s auto boot.
- External storage: SD card name, size, free space and % available (USB drives are not supported).
- Back up partitions to a FAT32 microSD card (boot, init_boot, vendor_boot, dtbo, vbmeta, logo, super, metadata,
  radio/IMEI). Several backups on one card (MORPHEUS/BACKUP01, 02, ...). Every file is read back and checked with SHA-256.
- Restore from any backup: the backup is checked before anything is written, then read back after writing. super is
  always restored with metadata and vbmeta; radio/IMEI partitions only onto the phone they came from.
- Delete old backups from the menu.
- Extra fastboot commands: `fastboot boot`, `fastboot fetch`, `fastboot oem sd ...` (info, backup, list, restore, delete).
- The lk never burns the BootROM-disable eFuse.
- Tested on the phone: boot and vendor_boot on both slots overwritten with random data, restored from the card
  in the menu, Android booted, checksums equal to the originals.

## Download
From [Releases](https://github.com/Fluffycakes212/morpheus/releases/latest):

| File | What |
|---|---|
| `x6833b-fenrir-morpheus-v19-font8.bin` | Current version: several backups on the card, restore from any of them, delete old ones |
| `x6833b-fenrir-morpheus-v19-font8-single-backup.bin` | Previous version: one backup on the card (a new backup replaces the old one) |
| `morpheus-v19-source.zip` | Source code and build script |

Check the images against `SHA256SUMS` before flashing.

## Files in this repo
| File | What |
|---|---|
| `source/` | Build scripts and C code (see `source/README.md`) |
| `1_…png` to `6_…png` | The screens (1080x2460) |
| `CHANGELOG.md` | Versions |
| `SHA256SUMS` | Checksums of the v19 lk images |

## Build
Morpheus is a patch set on top of the Fenrir lk, which is not included here.
Get Fenrir from its own channel, then:

    source/build.sh <fenrir lk image>

The output matches the checksums in `SHA256SUMS`.

## Install
    adb reboot bootloader
    fastboot flash lk_a x6833b-fenrir-morpheus-v19-font8.bin
    fastboot reboot

Keep a copy of your current lk first. Never flash a stock lk or a stock OTA over it.

## Credits
Based on Fenrir: see the Fenrir post for the base and its sharing terms.

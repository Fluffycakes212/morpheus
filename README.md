# Morpheus for the Infinix Note 30 (X6833B), lk images

Morpheus is a boot manager and SD card backup tool built into the Fenrir lk (the bootloader).
It is an lk file, not a ROM: Android and its data stay as they are. Only for the X6833B on the stock ROM.

## Files
| File | What |
|---|---|
| `x6833b-fenrir-morpheus-v19-font8.bin` | Current version: several backups on the card (Backup 01, 02, ...), restore from any of them, delete old ones |
| `x6833b-fenrir-morpheus-v19-font8-single-backup.bin` | Previous version: one backup on the card (a new backup replaces the old one) |
| `1_…png` to `6_…png` | The screens (1080x2460) |
| `SHA256SUMS` | Checksums of the two images |
| `source/` | Source code and build script (see `source/README.md`) |
| `CHANGELOG.md` | Versions |

## Features
- Boot manager on every start: Normal boot, Recovery, Fastboot, Reboot, Power off, 10 s auto boot.
- External storage: SD card name, size, free space and % available (USB drives are not supported).
- Back up partitions to a FAT32 microSD card (boot, init_boot, vendor_boot, dtbo, vbmeta, logo, super, metadata,
  radio/IMEI). Every file is read back and checked with SHA-256.
- Restore: the backup is checked before anything is written, then read back after writing. super is always
  restored with metadata and vbmeta; radio/IMEI partitions only onto the phone they came from.
- Tested on the phone: boot and vendor_boot on both slots overwritten with random data, restored from the card
  in the menu, Android booted, checksums equal to the originals.

## Install
    adb reboot bootloader
    fastboot flash lk_a x6833b-fenrir-morpheus-v19-font8.bin
    fastboot reboot

Keep a copy of your current lk first (`fastboot fetch` is not in stock lk; use your own backup tool).
Never flash a stock lk or a stock OTA over it.

Contains Fenrir: see the Fenrir post for the base and its sharing terms.

# Morpheus for the Infinix Note 30 (X6833B)

Morpheus is a boot manager and SD card backup tool built into the Fenrir lk (the bootloader). Think of it as the
phone's BIOS / UEFI: it runs before Android or any recovery and starts everything else. It is an lk file, not a ROM:
Android and its data stay as they are. Because it starts Android and every recovery, a broken lk means no menu, no
fastboot and no recovery. The phone can still be brought back by reflashing a working lk from download mode
(BootROM / preloader) with a PC tool such as antumbra or mtkclient and the right DA file, so keep a backup of your lk
before flashing.

> [!CAUTION]
> **NOBODY IS RESPONSIBLE FOR BRICKED DEVICES.** Morpheus replaces your phone's bootloader (lk). If something goes
> wrong, it can permanently brick your phone. You use it at your own risk.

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
- Boot a vendor_boot from RAM without flashing it (v20): start a recovery, or Android with a different vendor_boot.
- Extra fastboot commands (see the table below).
- The lk never burns the BootROM-disable eFuse.
- Tested on the phone: boot and vendor_boot on both slots overwritten with random data, restored from the card
  in the menu, Android booted, checksums equal to the originals.

### How is it different from a recovery?
- Morpheus is part of the bootloader, so it starts before Android and before any recovery. The boot menu, fastboot
  and SD backup/restore keep working even if the recovery is missing or broken.
- **Use a recovery without flashing it:** on this phone the recovery lives inside **vendor_boot**. If your custom ROM
  doesn't allow a custom recovery to be flashed (or overwrites it), pick **Fastboot** in the menu, then on the PC:

      fastboot stage vendor_boot.img
      fastboot oem vendor_boot
      fastboot oem recovery

  The recovery starts from RAM once; nothing on the phone is changed. A restart goes back to your flashed vendor_boot.
  Use `fastboot continue` instead of `oem recovery` to start Android with that vendor_boot.
- **Try a custom kernel without flashing it:** `fastboot boot boot.img` starts Android with that kernel from RAM, once.
  If it doesn't boot, just restart: the phone goes back to its own kernel. This also works after `fastboot oem vendor_boot`
  (both from RAM).
- Images must have header v3 or v4 (boot: `ANDROID!`, vendor_boot: `VNDRBOOT`).

### Fastboot commands
Added or fixed by Morpheus (the normal ones such as `flash`, `getvar`, `reboot` work as before):

| Command | What it does |
|---|---|
| `fastboot boot boot.img` | Starts Android with that boot image from RAM, once (header v3/v4). Nothing is flashed |
| `fastboot continue` | Leaves fastboot and boots normally (fixed: stock lk crashed here) |
| `fastboot fetch <partition> <file>` | Reads a partition back to the PC (needs a recent fastboot) |
| `fastboot stage vendor_boot.img` + `fastboot oem vendor_boot` | Keeps that vendor_boot in RAM for the next boot only |
| `fastboot oem recovery` | Boots recovery (from the staged vendor_boot if `oem vendor_boot` was run) |

Additional commands (SD card backup, restore and delete: `fastboot oem sd ...`) are listed in
[source/docs/DESIGN.md](source/docs/DESIGN.md) (section "External storage"),
or on the phone with `fastboot oem sd help`.

### Not a feature yet: dual boot
Dual booting is **not** supported yet. The lk image is too small to hold it next to the current features, and it
needs further testing before it is added. It may also be discontinued and never added.

## Download
From [Releases](https://github.com/Fluffycakes212/morpheus/releases/latest):

| File | What |
|---|---|
| `x6833b-fenrir-morpheus-v20-font8.bin` | Current version: v19 + vendor_boot / recovery from RAM |
| `morpheus-v20-source.zip` | Source code and build script |

Check the image against `SHA256SUMS` before flashing.

## Files in this repo
| File | What |
|---|---|
| `source/` | Build scripts, C code, tests, emulator, docs (see `source/README.md`) |
| `LICENSE` | AGPL-3.0 |
| `1_…png` to `6_…png` | The screens (1080x2460) |
| `CHANGELOG.md` | Versions |
| `SHA256SUMS` | Checksum of the v20 lk image |

## Build
Morpheus is a patch set on top of the Fenrir lk, which is not included here.
Get Fenrir from its own channel, then:

    source/build.sh <fenrir lk image>

The output matches the checksums in `SHA256SUMS`. Add `--test` to also run the unit tests and the screen emulator.

## Porting to another phone
All phone-specific addresses are in one folder, `source/build/devices/x6833b/`. To port Morpheus, make a folder for
your phone and fill it in; the guide is [`source/docs/PORTING.md`](source/docs/PORTING.md). A wrong address means lk
does not boot, so have a working BootROM rollback (mtkclient / antumbra) first.

## Install
    adb reboot bootloader
    fastboot flash lk_a x6833b-fenrir-morpheus-v20-font8.bin
    fastboot reboot

Keep a copy of your current lk first. Never flash a stock lk or a stock OTA over it.

## Credits
- **Fenrir** ([vrtcode/fenrir](https://github.com/vrtcode/fenrir)): the patched lk Morpheus is built on. See the Fenrir
  post for the base file and its sharing terms.
- **Fenrir for the X6833B**: KazeTheLight, with yuutazen and mozzkaa (testing), on Telegram.
- **Testing**: @tawsif4606.
- **font_10x18**: from AOSP `bootable/recovery` (Apache License 2.0).

## License
Morpheus (the build scripts, C code, tests and docs in this repo) is licensed under the
[GNU Affero General Public License v3.0](LICENSE), the same license as Fenrir's source. The Fenrir lk itself and
the vendor lk code it contains are not part of this repo and are not covered by this license.

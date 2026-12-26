# For developers
[< Back to the main page](../README.md)

The technical details: how it works, all commands, building and porting.

## Features
- **Multi-boot (experimental):** up to 7 ROMs, chosen in the boot menu.
- 2.2: start screen (5 s), then a boot menu with ROMs, Recovery, Fastboot, Tools and Power. 2.1: boot manager on every start, 10 s auto boot.
- External storage: SD card name, size, free space and % available (USB drives are not supported).
- Back up partitions to a FAT32 microSD card (boot, init_boot, vendor_boot, dtbo, vbmeta, logo, super, metadata,
  radio/IMEI). Several backups on one card (MORPHEUS/BACKUP01, 02, ...). Every file is read back and checked with SHA-256.
- Restore from any backup: the backup is checked before anything is written, then read back after writing. super is
  always restored with metadata and vbmeta; radio/IMEI partitions only onto the phone they came from.
- Delete old backups from the menu.
- Boot a vendor_boot from RAM without flashing it: start a recovery, or Android with a different vendor_boot.
- Extra fastboot commands.
- The lk never burns the BootROM-disable eFuse.
- Tested on the phone: boot and vendor_boot on both slots overwritten with random data, restored from the card
  in the menu, Android booted, checksums equal to the originals.

## Fastboot commands
Added or fixed by Morpheus (the normal ones such as `flash`, `getvar`, `reboot` work as before):

| Command | What it does |
|---|---|
| `fastboot boot boot.img` | Starts Android with that boot image from RAM, once (header v3/v4). Nothing is flashed |
| `fastboot continue` | Leaves fastboot and boots normally (fixed: stock lk crashed here) |
| `fastboot fetch <partition> <file>` | Reads a partition back to the PC (needs a recent fastboot) |
| `fastboot stage vendor_boot.img` + `fastboot oem vendor_boot` | Keeps that vendor_boot in RAM for the next boot only |
| `fastboot oem recovery` | Boots recovery (from the staged vendor_boot if `oem vendor_boot` was run) |
| `fastboot oem morpheus version` | Installed Morpheus version |
| `fastboot oem rom list` / `info [n]` | ROMs with their sizes / every partition of a ROM |
| `fastboot oem rom check` | Is the phone ready for a split? (tables, slot, battery, SD card) |
| `fastboot oem rom select <n>` | Switches to ROM n and restarts |
| `fastboot oem rom savetable` | Saves the partition table to the SD card |
| `fastboot oem rom wipe <n> yes` | **Erases** the data of ROM n (2..7, not the active one) |
| `fastboot oem rom erase <n> yes` | **Empties** ROM n, keeps its space |
| `fastboot oem rom help` | All ROM commands |
| `fastboot oem rom heal` / `heal keep` / `heal undo` | 2.2: is the partition table still the recorded one / accept it / put the kept one back |
| `fastboot oem rom repair [yes]` | 2.2: repairs a table whose last partition ends too late (without `yes`: only says what it would do) |
| `fastboot oem morpheus gpt` | 2.2: both table headers and the check result (read only) |
| `fastboot oem morpheus protect [none\|minimal\|standard\|strong\|once\|list]` | 2.2: write protection level |
| `fastboot oem morpheus allow-lk` | 2.2: allows flashing an lk that is not Morpheus or Fenrir, once |
| `fastboot oem morpheus settings\|name\|opt\|tz\|clock\|time\|lang` | 2.2: settings from the PC |
| `fastboot flash <partition> <file>` | 2.2: reads back and compares after writing. Asks on the phone when the file is of another kind (a dtbo into boot, for example) |
| `fastboot erase <partition>` | 2.2: asks on the phone first. No answer in 60 seconds = not erased |
| `fastboot oem morpheus hash <partition> [rom]` | 2.2: SHA-256 of a partition (known problem: use the second line, the first one is too long) |
| `fastboot oem morpheus get log\|kernel\|screenshot` | 2.2: bootloader log, kernel log or a picture of the screen, use `source/tools/morpheus_get.py` |

Additional commands (SD card backup, restore and delete: `fastboot oem sd ...`) are listed in
[source/docs/DESIGN.md](../source/docs/DESIGN.md) (section "External storage"),
or on the phone with `fastboot oem sd help`.

## Multi-boot
Several complete ROMs on one phone, each with its own system, kernel, recovery and data. It is not DSU and not a virtual
machine: only the running ROM's partitions carry the normal names (`boot_a`, `super`, `userdata` ...), so ROMs run unmodified.

- **How many:** your main ROM + up to 6 more. Main keeps at least 50 GB, every extra ROM needs about 30.4 GB (10.4 GB system +
  20 GB data), so on a 256 GB phone 1 or 2 extra ROMs are comfortable.
- **Split** (once, on the phone): ROMs > Add a ROM (2.1: Select ROM > ROM storage > Split storage). Needs a FAT32 microSD card (the old partition table
  is saved on it), battery above 30 % and slot a.
- **Install a ROM** from the PC, with the phone in fastboot. The easy way is the menu in `morpheus-installer.zip`: `morpheus.sh` on Linux,
  `Morpheus.bat` on Windows. It sets up the PC by itself. Or with a command (ROM 2 not active):

      python3 source/tools/morpheus_install.py ROM.zip --rom 2

  It takes full OTA zips (`payload.bin`), packages with `super.img` and recovery zips with `system.img.zst` etc. It writes only the
  `r2_...` partitions, reads everything back, and never writes lk, preloader, modem or other firmware. `--keep-data` updates a
  ROM without erasing its data, `--prepare-only` checks a zip without a phone. Needs `fastboot`, `pyusb` and, for .zst files, `zstd`.
  Also a separate download (`morpheus-installer.zip`); Linux and Windows steps: [INSTALLER.md](../source/tools/INSTALLER.md).
  Windows is not tested yet.
- **Switch:** ROMs > the ROM > Start (2.1: Select ROM > choose one > Switch). The phone restarts into it.
- A power cut during a partition table change is repaired at the next start (there are two copies of the table).

### What is ignored in a ROM zip
The installer takes only the ROM itself: `boot`, `init_boot`, `vendor_boot`, `dtbo`, `vbmeta`, `vbmeta_system`, `vbmeta_vendor` and
`super` (system, system_ext, product, vendor, odm ...). Everything else in the zip is skipped:

| Ignored in the zip | What it is |
|---|---|
| `lk`, `fenrir.bin` | Bootloader; Morpheus lives here |
| `preloader` | First boot stage |
| `pgpt` / partition table, `boot_para` | Storage layout, holds the split |
| `tee`, `gz` | Security system |
| `scp`, `sspm`, `spmfw`, `mcupm`, `dpm`, `pi_img`, `tkv`, `dram_para` | Chip firmware and memory settings |
| `md1img` | Modem (mobile network) |
| `connsys_bt`, `connsys_wifi`, `connsys_gnss` | Bluetooth, Wi-Fi and GPS firmware |
| `logo` | Boot logo |
| `nvram`, `nvdata`, `nvcfg`, `protect1`, `protect2`, `proinfo`, `persist` | IMEI, calibration and device data |
| `seccfg`, `sec1`, `efuse`, `otp`, `frp` | Lock state, security and Google lock |
| `misc`, `para`, `expdb`, `tranfs` | Boot messages, logs and vendor data |
| `metadata`, `userdata` | Data in the zip is not used |
| Everything for slot b (`*_b`) | Multi-boot uses slot a only |

> [!IMPORTANT]
> **Changes a ROM brings to these partitions do not take effect.** The phone keeps its own copies and all ROMs share them. For
> example, a new modem, Wi-Fi firmware or boot logo in the zip is not installed. If the zip was made for other firmware than the
> phone has, the installer warns you when it can compare them: such a ROM may not start, or have no signal, sound or Bluetooth.
>
> This protection is only in the PC installer. Flashing the zip from recovery or with another tool can overwrite these partitions.

**State of testing:** split, installation of a second ROM and multi-booting work on the developer's X6833B. It is new and has
been tried on one phone only; long-term use, screen locks in several ROMs and other storage sizes are not tested. How it works:
[MULTIBOOT.md](../source/docs/MULTIBOOT.md).

## Tested devices
| Phone | ROM | Kernel | Bootloader |
|---|---|---|---|
| Infinix Note 30 (X6833B), MediaTek MT6789 | Project Infinity, Android 17 (CP2A.260605.016) | Trinity 5.10.269 (KagamiChihiro + KernelSU Next) | Fenrir lk, reports locked / green, Tested by tawsif4606 (Telegram) |
| Infinix Note 30 Pro (X678B), MediaTek MT6789 | not reported | not reported | Fenrir lk (X678B). Tested by hadzz_ext (Telegram) |
| TECNO POVA 5 (LH7n), MediaTek MT6789 | not reported | not reported | Fenrir lk (LH7n). Tested by obsvg216 (Telegram) |
| TECNO MegaPad 11 (T1101), MediaTek MT6789 | not reported | not reported | the tablet's own lk. Tested by myutaka (Telegram) |

## Files in this repo
| File | What |
|---|---|
| `docs/` | These pages |
| `source/` | Build scripts, C code, tests, emulator, docs (see `source/README.md`) |
| `LICENSE` | AGPL-3.0 |
| `images/` | The screens (1080x2460) |
| `CHANGELOG.md` | Versions |
| `SHA256SUMS` | Checksums of the current images |

## Build
Morpheus is a patch set on top of the Fenrir lk, which is not included here.
Get Fenrir from its own channel, then:

    source/build.sh <fenrir lk image>                               (X6833B)
    MORPHEUS_DEVICE=x678b source/build.sh <X678B fenrir lk image>   (X678B)
    MORPHEUS_DEVICE=lh7n source/build.sh <LH7n fenrir lk image>     (POVA 5, LH7n)

The X6833B builds 2.2, the others 2.1 (`MORPHEUS_REL=2.1` builds the old one for the X6833B too). The output matches the checksums in `SHA256SUMS`. Add `--test` to also run the unit tests and the screen emulator.

## Porting to another phone
All phone-specific addresses are in one folder per phone, `source/build/devices/<phone>/` (`x6833b`, `x678b`, `lh7n`).
`source/tools/portmap.py` finds the X6833B addresses in another lk built from the same source; the X678B port and what had
to change for its smaller lk are in [`source/docs/X678B_PORT.md`](../source/docs/X678B_PORT.md). To port Morpheus, make a folder for
your phone and fill it in; the guide is [`source/docs/PORTING.md`](../source/docs/PORTING.md). A wrong address means lk
does not boot, so have a working BootROM rollback (mtkclient / antumbra) first.

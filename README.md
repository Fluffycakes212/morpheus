# Morpheus for the Infinix Note 30 (X6833B)

Morpheus is a boot manager, multi-boot system and SD card backup tool built into the Fenrir lk (the bootloader). Think of it as the
phone's BIOS / UEFI: it runs before Android or any recovery and starts everything else. It is an lk file, not a ROM:
installing it leaves Android and its data as they are (only the optional multi-boot split erases data). Because it starts Android and every recovery, a broken lk means no menu, no
fastboot and no recovery. The phone can still be brought back by reflashing a working lk from download mode
(BootROM / preloader) with a PC tool such as antumbra or mtkclient and the right DA file, so keep a backup of your lk
before flashing.

> [!CAUTION]
> **NOBODY IS RESPONSIBLE FOR BRICKED DEVICES.** Morpheus replaces your phone's bootloader (lk). If something goes
> wrong, it can permanently brick your phone. You use it at your own risk.

<p align="center">
  <img src="1_boot_manager.png" width="250" alt="Boot manager">
  <img src="2_select_rom.png" width="250" alt="Select ROM">
  <img src="3_split_storage.png" width="250" alt="Split storage">
</p>
<p align="center">
  <img src="4_backup.png" width="250" alt="Back up partitions">
  <img src="5_restore.png" width="250" alt="Restore a backup">
  <img src="6_fastboot.png" width="250" alt="Fastboot mode">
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
- **Already on Fenrir:** flash the lk of your current slot (see [Install](#install)), no format needed. Android and your data stay as they are (tested).
- **Not on Fenrir yet (stock lk):** follow the Fenrir post first. It lists a data format, because the reported
  boot state changes (unlocked/orange to locked/green) and the encryption may stop opening. Back up first;
  format only if it bootloops or asks for a password.

## Features
- **Multi-boot (experimental):** up to 7 ROMs, chosen in the boot menu (see below).
- Boot manager on every start: Normal boot, Select ROM, Recovery, Fastboot, Reboot, Power off, 10 s auto boot.
- External storage: SD card name, size, free space and % available (USB drives are not supported).
- Back up partitions to a FAT32 microSD card (boot, init_boot, vendor_boot, dtbo, vbmeta, logo, super, metadata,
  radio/IMEI). Several backups on one card (MORPHEUS/BACKUP01, 02, ...). Every file is read back and checked with SHA-256.
- Restore from any backup: the backup is checked before anything is written, then read back after writing. super is
  always restored with metadata and vbmeta; radio/IMEI partitions only onto the phone they came from.
- Delete old backups from the menu.
- Boot a vendor_boot from RAM without flashing it: start a recovery, or Android with a different vendor_boot.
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
| `fastboot oem morpheus version` | Installed Morpheus version |
| `fastboot oem rom list` / `info [n]` | ROMs with their sizes / every partition of a ROM |
| `fastboot oem rom check` | Is the phone ready for a split? (tables, slot, battery, SD card) |
| `fastboot oem rom select <n>` | Switches to ROM n and restarts |
| `fastboot oem rom savetable` | Saves the partition table to the SD card |
| `fastboot oem rom wipe <n> yes` | **Erases** the data of ROM n (2..7, not the active one) |
| `fastboot oem rom erase <n> yes` | **Empties** ROM n, keeps its space |
| `fastboot oem rom help` | All ROM commands |

Additional commands (SD card backup, restore and delete: `fastboot oem sd ...`) are listed in
[source/docs/DESIGN.md](source/docs/DESIGN.md) (section "External storage"),
or on the phone with `fastboot oem sd help`.

### Multi-boot (experimental, new in 2.0)
Several complete ROMs on one phone, each with its own system, kernel, recovery and data. It is not DSU and not a virtual
machine: only the running ROM's partitions carry the normal names (`boot_a`, `super`, `userdata` ...), so ROMs run unmodified.

> [!WARNING]
> **The first split ERASES all apps, photos and files of your main ROM.** Back them up to a PC first. Splitting again later
> erases them again. Switching between ROMs does not erase anything.

How a start works:

```mermaid
flowchart TD
    A[Power on]:::phone --> B[Preloader]:::phone
    B --> S{"Which slot is set?"}:::ask
    S -- a --> LA["lk_a: Morpheus"]:::morph
    S -- b --> LB["lk_b: Morpheus"]:::morph
    LA --> T{"Partition table OK?"}:::ask
    LB --> T
    T -- No --> R["Repair from the good copy"]:::morph
    R --> M[Boot menu]:::morph
    T -- Yes --> M
    M --> C{"Change the ROM?"}:::ask
    C -- No --> L["Load the active ROM:<br/>boot, super, userdata"]:::good
    L --> Z[Android starts]:::good
    C -- Yes --> P{"On slot a?"}:::ask
    P -- No --> X["Refused, nothing is changed:<br/>see the slot b note"]:::stop
    P -- Yes --> I{"ROM installed?"}:::ask
    I -- No --> N["Can't be selected:<br/>install it from the PC"]:::stop
    I -- Yes --> W["Swap the partition names<br/>(no data is moved)"]:::morph
    W --> Q[Restart]:::phone
    Q --> B

    classDef phone fill:#424242,stroke:#9e9e9e,color:#ffffff
    classDef morph fill:#1e5aff,stroke:#0b2e99,color:#ffffff
    classDef ask fill:#ffb300,stroke:#8a6100,color:#000000
    classDef good fill:#1b7f3b,stroke:#0d4420,color:#ffffff
    classDef stop fill:#c62828,stroke:#6d1010,color:#ffffff
```

The graph assumes Morpheus is on both `lk_a` and `lk_b`. With no key pressed for 10 seconds the active ROM starts; after a crash
the menu waits.

> [!NOTE]
> **Slot b:** multi-boot works from slot a only. On slot b Morpheus refuses to split, add, delete or switch ROMs and changes nothing.
> - **Switched to slot b by accident** (your ROM is in slot a): `fastboot --set-active=a`, then restart.
> - **Your ROM really runs from slot b** (for example after a system update): don't just switch, slot a may hold an old or
>   incomplete ROM. Back up your files to a PC, make sure `lk_a` has Morpheus or Fenrir (never a stock lk), install your full ROM
>   into slot a in a way that does not replace the lk, set slot a and check that Android starts. Only then split the storage.
> - If slot a does not start, go back with `fastboot --set-active=b`. Don't accept "Factory data reset": both slots use the same data.
>
> These slot b steps are not tested on a phone.

- **How many:** your main ROM + up to 6 more. Main keeps at least 50 GB, every extra ROM needs about 30.4 GB (10.4 GB system +
  20 GB data), so on a 256 GB phone 1 or 2 extra ROMs are comfortable.
- **Split** (once, on the phone): Select ROM > ROM storage > Split storage. Needs a FAT32 microSD card (the old partition table
  is saved on it), battery above 30 % and slot a.
- **Install a ROM** from the PC, with the phone in fastboot and ROM 2 not active:

      python3 source/tools/morpheus_install.py ROM.zip --rom 2

  It takes full OTA zips (`payload.bin`), packages with `super.img` and recovery zips with `system.img.zst` etc. It writes only the
  `r2_...` partitions, reads everything back, and never writes lk, preloader, modem or other firmware. `--keep-data` updates a
  ROM without erasing its data, `--prepare-only` checks a zip without a phone. Needs `fastboot`, `pyusb` and, for .zst files, `zstd`.
  Also a separate download (`morpheus-installer.zip`); Linux and Windows steps: [INSTALLER.md](source/tools/INSTALLER.md).
  Windows is not tested yet.
- **Switch:** Select ROM > choose one > Switch. The phone restarts into it.
- A power cut during a partition table change is repaired at the next start (there are two copies of the table).

**Don't:**
- don't flash a ROM zip from recovery if it contains an lk (`fenrir.bin`, `lk.img`): it replaces Morpheus;
- don't use a ROM's built-in updater (it writes the other slot; multi-boot works from slot a only);
- don't flash a stock package with a PC flash tool (it contains its own partition table);
- don't use Factory reset in a ROM's Settings: the ROMs share one security chip area. Use `fastboot oem rom wipe <n> yes`.

**State of testing:** split, installation of a second ROM and multi-booting work on the developer's X6833B. It is new and has
been tried on one phone only; long-term use, screen locks in several ROMs and other storage sizes are not tested. How it works:
[source/docs/MULTIBOOT.md](source/docs/MULTIBOOT.md).

## Download
From [Releases](https://github.com/Fluffycakes212/morpheus/releases/latest):

| File | What |
|---|---|
| `morpheus-2.1-x6833b.bin` | Current version |
| `morpheus-installer.zip` | PC tool that installs a ROM zip into an extra ROM |
| `morpheus-2.1-source.zip` | Source code and build script |

Check the image against `SHA256SUMS` before flashing. Version names: 1.0 = v19, 1.1 = v20, 2.0 = v21 (not released).

## Files in this repo
| File | What |
|---|---|
| `source/` | Build scripts, C code, tests, emulator, docs (see `source/README.md`) |
| `LICENSE` | AGPL-3.0 |
| `1_…png` to `6_…png` | The screens (1080x2460) |
| `CHANGELOG.md` | Versions |
| `SHA256SUMS` | Checksum of the 2.1 lk image |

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
1. Keep a copy of your current lk first.
2. Check which slot your phone uses:

       adb reboot bootloader
       fastboot getvar current-slot

3. Flash Morpheus to that slot: `lk_a` if it says `a`, `lk_b` if it says `b`.

       fastboot flash lk_a morpheus-2.1-x6833b.bin
       fastboot reboot

4. When Android starts fine, you can flash the other slot too, so Morpheus is there whichever slot is set. Multi-boot needs slot a.

 Never flash a stock lk or a stock OTA over it.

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

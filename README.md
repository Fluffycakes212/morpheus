# Morpheus for the Infinix Note 30 (X6833B)

> I was once a beginner, just like you. I bricked my phone multiple times and lost sleep over flashing the wrong recovery or boot image.
> What made me improve was curiosity, and I know you have it too, because you are reading this. Once you know enough, come and help me
> build great things.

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

> [!NOTE]
> **From the developer**
>
> This came from boredom and a lot of custom ROM testing. I got tired of wiping my data each time, so I built this. With multiple
> ROMs, you can go back to what you had before without formatting your data.
>
> I know this page is not very user-friendly. Most of the information here is for custom ROM developers, so they know how it works. If
> you only want to use it, go straight to [How to add a ROM](#how-to-add-a-rom).
>
> Please take your time and read the guide before you flash. Try to understand what each command does instead of only copying and
> pasting it, because a wrong step can brick your phone, and that part is your responsibility.
>
> Just curious? If your X6833B is already on Fenrir, you can flash `morpheus-2.1-x6833b.bin` just to see what it looks like and
> familiarize yourself with the menus. Back up your current lk first (see [Install](#install)). Your ROM and data stay as they are, as
> long as you don't confirm a split, restore or delete. To go back, flash your lk backup.
>
> Still stuck after reading? That's okay, just ask and include a screenshot of the error.
>
> **Status:** this is an early release, so don't expect it to be perfect. Everything seems to work on my phone so far. I'm now
> restructuring this page and the instructions to make them more user-friendly, and I plan to port Morpheus to other devices soon.
>
> This is my first ever project, so please go easy on me. I'm still learning, and feedback and bug reports are always welcome.
>
> I'm just sharing quality-of-life mods. Enjoy! UwU 😊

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

#### How to add a ROM
**You need:**
- working volume and power buttons (the menu has no touch)
- Morpheus 2.1, running from slot a
- a FAT32 microSD card in the phone and the battery above 30 %
- a PC with `morpheus-installer.zip` extracted, and a ROM zip for the X6833B (don't extract that one)

**Part 1: split the storage** (on the phone, only once; **this erases all apps, photos and files on Main**)
1. Restart the phone and press a volume key to stop the timer. Volume keys move, the power key selects.
2. Open Select ROM > ROM storage > Split storage.
3. Choose how much space Main keeps.
4. Choose "Split now", then "Erase". The phone restarts by itself.

**Part 2: add the ROM** (on the PC)
1. Choose "Fastboot" in the Morpheus menu and connect the phone to the PC.
2. Open the installer: `morpheus.sh` on Linux, `Morpheus.bat` on Windows (not tested yet).
3. Type 2 (Add a ROM) and press Enter.
4. Type the number of a ROM that says "empty" and press Enter.
5. Drag the ROM zip into the window and press Enter.
6. Type `yes` and press Enter.
7. Wait for "Done". Don't unplug the phone before that.

**Part 3: start the new ROM**
1. Type 6 in the installer. The phone restarts.
2. Open Select ROM > your new ROM > Switch.
3. Wait. The first start can take several minutes.

#### Questions
**Why can't I install a ROM directly from the phone?**
Because your files are stored inside Android, which hasn't woken up yet. At that point they are still encrypted, so Morpheus can't
read them.

**What about the SD card?**
Morpheus can read the card, but it can't install ROMs from it. The card uses FAT32, which only allows files up to 4 GB, and Morpheus
would also have to unpack the zip and build a system image of up to 10 GB. SD cards are also slow and wear out faster than the
phone's internal storage, so there is little point in building it. The PC does this work instead.

**Why not from inside Android?**
It would need root and a special app to write to the other ROM's partitions. That hasn't been built.

**Does it wear out the UFS (internal storage) fast?**
Nah, scrolling brainrot every day wears it out way more than flashing a few ROMs 😹. Installing a ROM writes up to about 10 GB once, and
switching ROMs only rewrites a tiny partition table.

#### Details
With no key pressed for 10 seconds the active ROM starts; after a crash the menu waits.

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
- **Install a ROM** from the PC, with the phone in fastboot. The easy way is the menu in `morpheus-installer.zip`: `morpheus.sh` on Linux,
  `Morpheus.bat` on Windows. It sets up the PC by itself. Or with a command (ROM 2 not active):

      python3 source/tools/morpheus_install.py ROM.zip --rom 2

  It takes full OTA zips (`payload.bin`), packages with `super.img` and recovery zips with `system.img.zst` etc. It writes only the
  `r2_...` partitions, reads everything back, and never writes lk, preloader, modem or other firmware. `--keep-data` updates a
  ROM without erasing its data, `--prepare-only` checks a zip without a phone. Needs `fastboot`, `pyusb` and, for .zst files, `zstd`.
  Also a separate download (`morpheus-installer.zip`); Linux and Windows steps: [INSTALLER.md](source/tools/INSTALLER.md).
  Windows is not tested yet.
- **Switch:** Select ROM > choose one > Switch. The phone restarts into it.
- A power cut during a partition table change is repaired at the next start (there are two copies of the table).

#### What is ignored in a ROM zip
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

#### Updating
Back up your files to a PC first. The zip must be a newer version of the **same** ROM. An update of a ROM without erasing its data is
**tested with a simulated phone only**, not on a real one yet.

**Main:**
1. Make Main the active ROM (Select ROM), on slot a, with no built-in system update waiting. Go to fastboot.
2. Run the installer and type `yes`:

       python3 source/tools/morpheus_install.py NEW-ROM.zip --rom 1 --keep-data

3. `fastboot reboot`.

It writes `super` and Main's boot partitions in slot a, never its `userdata` or `metadata`, and reads everything back. If it stops half
way, Main can't start: run the same command again. Don't accept "Factory data reset" in recovery.

**An extra ROM** (here ROM 2): make another ROM active, go to fastboot, then

    python3 source/tools/morpheus_install.py NEW-ROM.zip --rom 2 --keep-data

**Morpheus:** flash the new file to `lk_a` and `lk_b`. The split and all data stay. Don't go back to 1.0 or 1.1 after a split: they
can't switch ROMs.

**Don't:**
- don't flash a ROM zip from recovery if it contains an lk (`fenrir.bin`, `lk.img`): it replaces Morpheus;
- don't use a ROM's built-in updater (it writes the other slot; multi-boot works from slot a only), see [Updating](#updating);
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
| `morpheus-installer.zip` | PC menu that installs a ROM zip into an extra ROM or updates Main: `morpheus.sh` (Linux), `Morpheus.bat` (Windows, not tested yet) |
| `morpheus-commands.txt` | All commands on one page |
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

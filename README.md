<img src="images/1_boot_manager.png" align="right" width="200" alt="The Morpheus boot menu">

# Project Morpheus
**Several ROMs on one phone, SD card backups and a boot menu, for Infinix and TECNO devices.**

Morpheus lets you install **several ROMs on one phone** and choose one when the phone starts. It also backs up and restores partitions
on an SD card. It lives in the bootloader (lk), so it works before Android and before any recovery. It is not a ROM.

> [!CAUTION]
> **NOBODY IS RESPONSIBLE FOR BRICKED DEVICES.** Morpheus replaces your phone's bootloader (lk). If something goes
> wrong, it can permanently brick your phone. You use it at your own risk.

> [!WARNING]
> **The first split ERASES all apps, photos and files of your main ROM.** Back them up to a PC first. Splitting again later
> erases them again. Switching between ROMs does not erase anything.

## Contents
| Start here | |
|---|---|
| [Origin](docs/origin.md) | Why I made Morpheus, and a word to beginners |
| [How does it work?](docs/how-it-works.md) | In simple words first, then the details |

| Guides | |
|---|---|
| [1. Install Morpheus](docs/install.md) | Flash the lk, check your slot |
| [2. Add a ROM](docs/add-a-rom.md) | Split the storage and install a second ROM, step by step |
| [3. Update a ROM](docs/update-a-rom.md) | Newer version of the same ROM without losing data |

| More | |
|---|---|
| [Questions](docs/questions.md) | Why a PC? Does it wear out the storage? Is it a recovery? |
| [For developers](docs/developers.md) | All commands, ignored partitions, building, porting, test setups |
| [Changelog](CHANGELOG.md) | What changed in each version, in short |

<br clear="right">

<details>
<summary><b>Screenshots</b></summary>

| Boot menu | Choose a ROM | Split the storage |
|:---:|:---:|:---:|
| <img src="images/1_boot_manager.png" width="230" alt="Boot menu"> | <img src="images/2_select_rom.png" width="230" alt="Choose a ROM"> | <img src="images/3_split_storage.png" width="230" alt="Split the storage"> |

| Back up | Restore | Fastboot |
|:---:|:---:|:---:|
| <img src="images/4_backup.png" width="230" alt="Back up"> | <img src="images/5_restore.png" width="230" alt="Restore"> | <img src="images/6_fastboot.png" width="230" alt="Fastboot"> |

</details>

## Supported devices
| Phone | File | Status |
|---|---|---|
| Infinix Note 30 (X6833B) | `morpheus-2.1-x6833b.bin` | Tested by tawsif4606 (Telegram) |
| Infinix Note 30 Pro (X678B) | `morpheus-2.1-x678b.bin` | Tested by hadzz_ext (Telegram) |
| TECNO POVA 5 (LH7n) | `morpheus-2.1-lh7n.bin` | Tested by obsvg216 (Telegram) |
| TECNO MegaPad 11 tablet (T1101) | `morpheus-2.1-t1101.bin` | Tested by myutaka (Telegram) |

> [!NOTE]
> **X678B users:** back up your current lk first and flash one slot, as on the X6833B. SD card support uses the X6833B's pin and
> power settings (same chip). The PC installer (`morpheus-installer.zip`) works on the X678B too (it reads the super
> size from the phone); that part is not tested on an X678B yet. Details: [X678B port notes](source/docs/X678B_PORT.md). Please [report](#feedback-and-bugs) what happens.

> [!NOTE]
> **POVA 5 (LH7n) users:** back up your current lk first and flash one slot. The file is built on the lk from firmware V781 (Gray Raven's
> OxygenOS port, Fenrir included). SD card support uses the X6833B's pin and power settings (same chip). The PC installer supports
> the POVA 5, not tested on a real one yet. Details: [LH7n port notes](source/docs/LH7N_PORT.md). Please [report](#feedback-and-bugs) what happens.

> [!NOTE]
> **MegaPad 11 (T1101) users:** back up your current lk first and flash one slot. Starting a vendor_boot from RAM is not included, and
> Android still reports the bootloader as unlocked. Details: [T1101 port notes](source/docs/T1101_PORT.md). Please [report](#feedback-and-bugs) what happens.

Each file only works on its own device. The phone files need the phone to already run **Fenrir** for that model.

## Never do this
- don't flash a ROM zip from recovery if it contains an lk (`fenrir.bin`, `lk.img`): it replaces Morpheus;
- don't use a ROM's built-in updater (it writes the other slot; multi-boot works from slot a only), see [Update a ROM](docs/update-a-rom.md);
- don't flash a stock package with a PC flash tool (it contains its own partition table);
- don't use Factory reset in a ROM's Settings: the ROMs share one security chip area. Use `fastboot oem rom wipe <n> yes`.

## Download
From [Releases](https://github.com/Fluffycakes212/morpheus/releases/latest):

| File | What |
|---|---|
| `morpheus-2.1-x6833b.bin` | Current version, Infinix Note 30 (X6833B) |
| `morpheus-2.1-x678b.bin` | Current version, Infinix Note 30 Pro (X678B) |
| `morpheus-2.1-lh7n.bin` | Current version, TECNO POVA 5 (LH7n) |
| `morpheus-2.1-t1101.bin` | Current version, TECNO MegaPad 11 (T1101) |
| `morpheus-installer.zip` | PC menu that installs a ROM zip into an extra ROM or updates Main: `morpheus.sh` (Linux), `Morpheus.bat` (Windows, not tested yet). All devices above |
| `morpheus-commands.txt` | All commands on one page |
| `morpheus-2.1-source.zip` | Source code and build script |

Check the image against `SHA256SUMS` before flashing. Version names: 1.0 = v19, 1.1 = v20, 2.0 = v21 (not released).

## Feedback and bugs
This is a small solo project, so it would be a big help if you could give feedback or help me find and fix bugs.

- **Found a bug or have an idea?** [Open an issue](https://github.com/Fluffycakes212/morpheus/issues).
- **Please include:** your phone model, your ROM, the Morpheus version, what you did, and a screenshot or the full error text.
- **Tried it and it works?** Tell me that too, especially on Windows, which is not tested yet.

Hide your serial number and IMEI in screenshots.

## Credits
- **Fenrir** ([vrtcode/fenrir](https://github.com/vrtcode/fenrir)): the patched lk Morpheus is built on. See the Fenrir
  post for the base file and its sharing terms.
- **Fenrir for the X6833B and X678B**: KazeTheLight, on Telegram (X6833B testing: yuutazen and mozzkaa).
- **Testing** (all on Telegram): tawsif4606 (X6833B), hadzz_ext (X678B), obsvg216 (POVA 5, LH7n), myutaka (MegaPad 11, T1101).
- **LH7n base lk**: Gray Raven (OxygenOS port, Fenrir included).
- **font_10x18**: from AOSP `bootable/recovery` (Apache License 2.0).

## License
Morpheus (the build scripts, C code, tests and docs in this repo) is licensed under the
[GNU Affero General Public License v3.0](LICENSE), the same license as Fenrir's source. The Fenrir lk itself and
the vendor lk code it contains are not part of this repo and are not covered by this license.

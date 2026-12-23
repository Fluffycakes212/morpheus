# Morpheus for the Infinix Note 30 (X6833B), Note 30 Pro (X678B) and TECNO POVA 5 (LH7n)

> I was once a beginner, just like you. I bricked my phone multiple times and lost sleep over flashing the wrong recovery or boot image.
> What made me improve was curiosity, and I know you have it too, because you are reading this. Once you know enough, come and help me
> build great things.

Morpheus lets you install **several ROMs on one phone** and choose one when the phone starts. It also backs up and restores partitions
on an SD card. It lives in the bootloader (lk), so it works before Android and before any recovery. It is not a ROM.

> [!CAUTION]
> **NOBODY IS RESPONSIBLE FOR BRICKED DEVICES.** Morpheus replaces your phone's bootloader (lk). If something goes
> wrong, it can permanently brick your phone. You use it at your own risk.

> [!WARNING]
> **The first split ERASES all apps, photos and files of your main ROM.** Back them up to a PC first. Splitting again later
> erases them again. Switching between ROMs does not erase anything.

<p align="center">
  <img src="images/1_boot_manager.png" width="250" alt="Boot manager">
  <img src="images/2_select_rom.png" width="250" alt="Select ROM">
  <img src="images/3_split_storage.png" width="250" alt="Split storage">
</p>
<p align="center">
  <img src="images/4_backup.png" width="250" alt="Back up partitions">
  <img src="images/5_restore.png" width="250" alt="Restore a backup">
  <img src="images/6_fastboot.png" width="250" alt="Fastboot mode">
</p>

## Supported devices
| Phone | File | Status |
|---|---|---|
| Infinix Note 30 (X6833B) | `morpheus-2.1-x6833b.bin` | Tested by tawsif4606 (Telegram) |
| Infinix Note 30 Pro (X678B) | `morpheus-2.1-x678b.bin` | Tested by hadzz_ext (Telegram) |
| TECNO POVA 5 (LH7n) | `morpheus-2.1-lh7n.bin` | Tested by obsvg216 |

> [!NOTE]
> **X678B users:** back up your current lk first and flash one slot, as on the X6833B. SD card support uses the X6833B's pin and
> power settings (same chip). The PC installer (`morpheus-installer.zip`) works on the X678B too (it reads the super
> size from the phone); that part is not tested on an X678B yet. Details: [X678B port notes](source/docs/X678B_PORT.md). Please [report](#feedback-and-bugs) what happens.

> [!NOTE]
> **POVA 5 (LH7n) users:** back up your current lk first and flash one slot. The file is built on the lk from firmware V781 (Gray Raven's
> OxygenOS port, Fenrir included). SD card support uses the X6833B's pin and power settings (same chip). The PC installer does
> not support the POVA 5 yet. Details: [LH7n port notes](source/docs/LH7N_PORT.md). Please [report](#feedback-and-bugs) what happens.

Each file only works on its own phone. Every file needs the phone to already run **Fenrir** for that model.

### Coming soon
| Device | Status |
|---|---|
| TECNO MegaPad 11 (T1101) | In progress, not released yet |

No file for it yet. Please don't flash a build from another device on it.

## Where do you want to go?
| Page | What you find there |
|---|---|
| [1. Install Morpheus](docs/install.md) | Flash the lk, check your slot |
| [2. Add a ROM](docs/add-a-rom.md) | Split the storage and install a second ROM, step by step |
| [3. Update a ROM](docs/update-a-rom.md) | Newer version of the same ROM without losing data |
| [Questions](docs/questions.md) | Why a PC? Does it wear out the storage? Is it a recovery? |
| [For developers](docs/developers.md) | How it works, all commands, ignored partitions, building, porting |
| [Changelog](CHANGELOG.md) | What changed in each version |

## How to add a ROM
The step-by-step guide has its own page: **[Add a ROM](docs/add-a-rom.md)**.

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
| `morpheus-installer.zip` | PC menu that installs a ROM zip into an extra ROM or updates Main: `morpheus.sh` (Linux), `Morpheus.bat` (Windows, not tested yet). X6833B and X678B, not the POVA 5 |
| `morpheus-commands.txt` | All commands on one page |
| `morpheus-2.1-source.zip` | Source code and build script |

Check the image against `SHA256SUMS` before flashing. Version names: 1.0 = v19, 1.1 = v20, 2.0 = v21 (not released).

## Feedback and bugs
This is a small solo project, so it would be a big help if you could give feedback or help me find and fix bugs.

- **Found a bug or have an idea?** [Open an issue](https://github.com/Fluffycakes212/morpheus/issues).
- **Please include:** your phone model, your ROM, the Morpheus version, what you did, and a screenshot or the full error text.
- **Tried it and it works?** Tell me that too, especially on Windows, which is not tested yet.

Hide your serial number and IMEI in screenshots.

## Tested devices
| Phone | ROM | Kernel | Bootloader |
|---|---|---|---|
| Infinix Note 30 (X6833B), MediaTek MT6789 | Project Infinity, Android 17 (CP2A.260605.016) | Trinity 5.10.269 (KagamiChihiro + KernelSU Next) | Fenrir lk, reports locked / green, Tested by tawsif4606|
| Infinix Note 30 Pro (X678B), MediaTek MT6789 | not reported | not reported | Fenrir lk (X678B). Tested by hadzz_ext (Telegram) |
| TECNO POVA 5 (LH7n), MediaTek MT6789 | not reported | not reported | Fenrir lk (LH7n). Tested by obsvg216 |

> [!NOTE]
> **From the developer**
>
> This came from boredom and a lot of custom ROM testing. I got tired of wiping my data each time, so I built this. With multiple
> ROMs, you can go back to what you had before without formatting your data.
>
> The technical pages are not very user-friendly. They are for custom ROM developers, so they know how it works. If you only want to
> use it, start with [Install](docs/install.md) and [Add a ROM](docs/add-a-rom.md).
>
> Please take your time and read the guide before you flash. Try to understand what each command does instead of only copying and
> pasting it, because a wrong step can brick your phone, and that part is your responsibility.
>
> Just curious? If your X6833B is already on Fenrir, you can flash `morpheus-2.1-x6833b.bin` just to see what it looks like and
> familiarize yourself with the menus. Back up your current lk first (see [Install](docs/install.md)). Your ROM and data stay as they are, as
> long as you don't confirm a split, restore or delete. To go back, flash your lk backup.
>
> Still stuck after reading? That's okay, just ask and include a screenshot of the error.
>
> **Status:** this is an early release, so don't expect it to be perfect. Everything seems to work on my phone so far. I'm now
> restructuring this page and the instructions to make them more user-friendly, and I plan to port Morpheus to other devices soon.
>
> This is my first ever project, so please go easy on me. I'm still learning, and every bit of [feedback](#feedback-and-bugs) helps.
>
> I'm just sharing quality-of-life mods. Enjoy! UwU 😊

## Credits
- **Fenrir** ([vrtcode/fenrir](https://github.com/vrtcode/fenrir)): the patched lk Morpheus is built on. See the Fenrir
  post for the base file and its sharing terms.
- **Fenrir for the X6833B and X678B**: KazeTheLight, on Telegram (X6833B testing: yuutazen and mozzkaa).
- **Testing**: @tawsif4606; hadzz_ext on Telegram (X678B); obsvg216 (POVA 5, LH7n).
- **LH7n base lk**: Gray Raven (OxygenOS port, Fenrir included).
- **font_10x18**: from AOSP `bootable/recovery` (Apache License 2.0).

## License
Morpheus (the build scripts, C code, tests and docs in this repo) is licensed under the
[GNU Affero General Public License v3.0](LICENSE), the same license as Fenrir's source. The Fenrir lk itself and
the vendor lk code it contains are not part of this repo and are not covered by this license.

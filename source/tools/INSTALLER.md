# Morpheus ROM installer

Puts a ROM zip into an extra ROM (ROM 2..7), or updates Main (ROM 1), of an Infinix Note 30 (X6833B) Note 30 Pro (X678B), TECNO POVA 5 (LH7n), or a TECNO MegaPad 11 tablet (T1101, experimental), with Morpheus 2.0 or newer.
The tool finds out which device is connected and reads the size of its super partition from it (X678B, LH7n and T1101: not tested on
a real device yet).
Keep all files in the same folder. Don't extract the ROM zip.

**Before:** split the storage on the phone (ROMs > Add a ROM; on 2.1 Select ROM > ROM storage; the first split ERASES the main ROM's data). The extra ROM
you install into must not be the active one. Up to 21 GB of free space is needed on the PC.

## The easy way: the menu
Phone in fastboot, connected by USB, then:
- **Linux:** run `morpheus.sh` (right-click > Run as executable, or `./morpheus.sh` in a terminal)
- **Windows:** double-click `Morpheus.bat` (**not tested on a real Windows PC yet**)

It tests the PC and downloads what is missing into the folder `_tools` (fastboot from Google, packages from PyPI, on Windows Python from
python.org; nothing is installed in the system). Then choose: show my ROMs, add a ROM, update a ROM, switch, erase a ROM's data, restart.
It speaks English, Filipino, Indonesian, Russian and Turkish: it takes the language of the PC, or choose 8 in the menu. You always confirm
with `yes`. Error messages also show the English text, so you can send them. Russian and Turkish were not checked by a native speaker yet.
It asks before it changes anything and never flashes lk. The menu is tested with a simulated phone only.

On some Windows PCs the Google USB driver is needed: Device Manager > the phone > Update driver > "Android Bootloader Interface".

The rest of this page is for typing the commands yourself.

## Linux
    sudo apt install fastboot zstd python3-usb
    python3 morpheus_install.py ROM.zip --rom 2

## Windows (experimental: not tested on a real Windows PC yet)
1. Install Python from python.org and tick "Add python.exe to PATH".
2. Download Google's platform-tools (version 34 or newer) and add its folder to PATH.
3. Phone in fastboot, connected by USB: `fastboot devices` must show it. If not, install the Google USB driver.
4. In a terminal in this folder:

       py -m pip install pyusb libusb-package zstandard
       py morpheus_install.py "C:\Users\you\Downloads\ROM.zip" --rom 2

The tool checks the phone and its USB reader before it writes anything, and asks you to type `yes`.

## Updating Main (tested with a simulated phone only)
Back up your files. Main must be the active ROM, on slot a, with no built-in system update waiting, and the zip a newer version of the
same ROM:

    python3 morpheus_install.py NEW-ROM.zip --rom 1 --keep-data

Main's `userdata` and `metadata` are never written. If it stops half way, Main can't start: run the same command again.

## Options
| Option | What it does |
|---|---|
| `--rom N` | which ROM to overwrite (2 if left out); 1 = update Main, only with `--keep-data` |
| `--keep-data` | update the same ROM without erasing its data |
| `--prepare-only` | only unpack and check the zip, no phone needed (X6833B; for the X678B, LH7n and T1101 leave it out, the super size comes from the device) |

For an extra ROM it writes only the `rN_...` partitions; for Main only `super` and the boot partitions of slot a. Never lk, preloader,
modem or other firmware: changes a ROM zip brings there do not take effect (list: [For developers](https://github.com/Fluffycakes212/morpheus/blob/main/docs/developers.md)). If it stops half way, run it again: that ROM
can't start until the last step is done. Then restart and choose the ROM under ROMs (2.1: Select ROM).

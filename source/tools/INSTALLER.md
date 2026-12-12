# Morpheus ROM installer

Puts a ROM zip into an extra ROM (ROM 2..7) of an Infinix Note 30 (X6833B) with Morpheus 2.0 or newer.
Keep `morpheus_install.py` and `fbfetch.py` in the same folder. Don't extract the ROM zip.

**Before:** split the storage on the phone (Select ROM > ROM storage; the first split ERASES the main ROM's data). The ROM you
install into must not be the active one. Up to 21 GB of free space is needed on the PC.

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

## Options
| Option | What it does |
|---|---|
| `--rom N` | which ROM to overwrite (2 if left out) |
| `--keep-data` | update the same ROM without erasing its data |
| `--prepare-only` | only unpack and check the zip, no phone needed |

It writes only the `rN_...` partitions, never lk, preloader, modem or the main ROM. If it stops half way, run it again: that ROM
counts as empty until the last step. Then restart and choose the ROM under Select ROM.

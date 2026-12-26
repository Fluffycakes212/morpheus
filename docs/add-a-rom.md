# Add a ROM
[< Back to the main page](../README.md)

> [!WARNING]
> **The first split ERASES all apps, photos and files of your main ROM.** Back them up to a PC first. Splitting again later
> erases them again. Switching between ROMs does not erase anything.

**You need:**
- working volume and power buttons
- Morpheus, running from slot a. The steps are for 2.2 (X6833B); the words for 2.1 are in brackets
- a FAT32 microSD card in the phone and the battery above 30 %
- a PC with `morpheus-installer.zip` extracted, and a ROM zip for your phone, X6833B, X678B, LH7n or T1101 (don't extract that one)

**Part 1: split the storage** (on the phone, only once; **this erases all apps, photos and files on Main**)
1. Restart the phone. At the start screen hold Volume down + POWER, then let go (2.1: press a volume key to stop the timer). Volume keys move, the power key selects.
2. Open ROMs, read the page, choose "I understand", then "Add a ROM" (2.1: Select ROM > ROM storage > Split storage).
3. Choose how much space Main keeps.
4. Confirm the split and the erase. The phone restarts by itself.

**Part 2 without a PC (2.2):** copy the ROM zip to `MORPHEUS/UPDATES` on the SD card, then ROMs > the empty ROM > install from the zip.

**Part 2 with the PC**
1. Choose "Fastboot" in the Morpheus menu and connect the phone to the PC.
2. Open the installer: `morpheus.sh` on Linux, `Morpheus.bat` on Windows (not tested yet).
3. Type 2 (Add a ROM) and press Enter.
4. Type the number of a ROM that says "empty" and press Enter.
5. Drag the ROM zip into the window and press Enter.
6. Type `yes` and press Enter.
7. Wait for "Done". Don't unplug the phone before that.

**Part 3: start the new ROM**
1. Type 6 in the installer. The phone restarts.
2. Open ROMs > your new ROM > Start (2.1: Select ROM > your new ROM > Switch).
3. Wait. The first start can take several minutes.

With no key pressed the active ROM starts after 5 seconds (2.1: 10); after a crash the menu waits. To go back: ROMs > Main > Start (2.1: Select ROM > Main > Switch).

Next: [Update a ROM](update-a-rom.md) or [Questions](questions.md)

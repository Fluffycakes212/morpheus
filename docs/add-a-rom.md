# Add a ROM
[< Back to the main page](../README.md)

> [!WARNING]
> **The first split ERASES all apps, photos and files of your main ROM.** Back them up to a PC first. Splitting again later
> erases them again. Switching between ROMs does not erase anything.

**You need:**
- working volume and power buttons (the menu has no touch)
- Morpheus 2.1, running from slot a
- a FAT32 microSD card in the phone and the battery above 30 %
- a PC with `morpheus-installer.zip` extracted, and a ROM zip for your phone, X6833B or X678B (don't extract that one). The installer does not support the POVA 5 (LH7n) yet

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

With no key pressed for 10 seconds the active ROM starts; after a crash the menu waits. To go back: Select ROM > Main > Switch.

Next: [Update a ROM](update-a-rom.md) or [Questions](questions.md)

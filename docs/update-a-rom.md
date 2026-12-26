# Update a ROM without losing data
[< Back to the main page](../README.md)

## From the SD card (2.2, X6833B)
**Updating Main this way is not tested on a phone yet: back up your files to a PC first.**

1. Copy the **full** ROM zip to `MORPHEUS/UPDATES` on the SD card. Small OTA files that only hold the changes don't work.
2. ROMs > the ROM > Update or flash > Update from a ROM zip > pick the zip.
3. For Main you get two choices:
   - **Try in another ROM first:** installs the zip into ROM 2 or ROM 3. Main is not touched. That ROM is erased first and starts without your apps. When you
     come back, Morpheus asks: install it in Main, keep trying, or remove it. It shows whether the ROM runs on your phone, not whether your own data survives the update.
   - **Update Main now:** keeps apps and data and makes a backup first, if the card has room.
4. The whole zip is checked before anything is written, and everything is read back.

Lk, preloader and other firmware in the zip are never written.

## From the PC
Back up your files to a PC first. The zip must be a newer version of the **same** ROM. An update of a ROM without erasing its data is
**tested with a simulated phone only**, not on a real one yet.

**Main:**
1. Make Main the active ROM (ROMs > Main > Start; 2.1: Select ROM), on slot a, with no built-in system update waiting. Go to fastboot.
2. Run the installer and type `yes`:

       python3 morpheus_install.py NEW-ROM.zip --rom 1 --keep-data

3. `fastboot reboot`.

It writes `super` and Main's boot partitions in slot a, never its `userdata` or `metadata`, and reads everything back. If it stops half
way, Main can't start: run the same command again. Don't accept "Factory data reset" in recovery.

**An extra ROM** (here ROM 2): make another ROM active, go to fastboot, then

    python3 morpheus_install.py NEW-ROM.zip --rom 2 --keep-data

**Morpheus:** flash the new file to `lk_a` and `lk_b`. The split and all data stay. Don't go back to 1.0 or 1.1 after a split: they
can't switch ROMs.

Run the commands in the extracted `morpheus-installer` folder. Easier: start its menu and choose 3 (Update a ROM).

# Update a ROM without losing data
[< Back to the main page](../README.md)

Back up your files to a PC first. The zip must be a newer version of the **same** ROM. An update of a ROM without erasing its data is
**tested with a simulated phone only**, not on a real one yet.

**Main:**
1. Make Main the active ROM (Select ROM), on slot a, with no built-in system update waiting. Go to fastboot.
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

# Install Morpheus
[< Back to the main page](../README.md)

**Infinix Note 30 (X6833B), Note 30 Pro (X678B), TECNO POVA 5 (LH7n) and MegaPad 11 (T1101) only, each with its own file.** A wrong lk can brick your phone.
The X678B file was tested by hadzz_ext (Telegram), the POVA 5 file by obsvg216 (Telegram), the MegaPad 11 file by myutaka (Telegram).

## Before you start
Stock or custom ROM does not matter: Morpheus only replaces the lk, not Android. What matters is whether
the phone already runs Fenrir:
- **Already on Fenrir:** flash the lk of your current slot (see below), no format needed. Android and your data stay as they are (tested).
- **Not on Fenrir yet (stock lk):** follow the Fenrir post first. It lists a data format, because the reported
  boot state changes (unlocked/orange to locked/green) and the encryption may stop opening. Back up first;
  format only if it bootloops or asks for a password.

## Steps
Download the file for your phone: [Morpheus 2.2](https://github.com/Fluffycakes212/morpheus/releases/latest) for the Note 30 (X6833B), [Morpheus 2.1](https://github.com/Fluffycakes212/morpheus/releases/tag/morpheus-2.1) for the other devices.

1. Keep a copy of your current lk first.
2. Check which slot your phone uses:

       adb reboot bootloader
       fastboot getvar current-slot

3. Flash Morpheus to that slot: `lk_a` if it says `a`, `lk_b` if it says `b`.

       fastboot flash lk_a morpheus-2.2-x6833b.bin      (Note 30, X6833B)
       fastboot flash lk_a morpheus-2.1-x678b.bin       (Note 30 Pro, X678B)
       fastboot flash lk_a morpheus-2.1-lh7n.bin        (POVA 5, LH7n)
       fastboot flash lk_a morpheus-2.1-t1101.bin       (MegaPad 11, T1101)
       fastboot reboot

4. When Android starts fine, you can flash the other slot too, so Morpheus is there whichever slot is set. Multi-boot needs slot a.

**Never** flash a stock lk or a stock OTA over it.

**Update from 2.1 (X6833B):** flash the new file the same way. The split, the ROMs and all data stay. Back up important files first: a direct update from 2.1 was not tested on a phone.

## After the first start (2.2)
The phone shows its logo with "Morpheus Inside" and starts Android after 5 seconds. **Hold Volume down + POWER at that screen, then let go: the
menu opens.** What every page does: [The menu](menu.md).

## If something goes wrong
Morpheus starts Android and every recovery, so a broken lk means no menu, no fastboot and no recovery. The phone can still be brought
back by reflashing a working lk from download mode (BootROM / preloader) with a PC tool such as antumbra or mtkclient and the right DA
file. That is why you need the backup of your lk.

## If your phone uses slot b
Multi-boot works from slot a only. On slot b Morpheus refuses to split, add, delete or switch ROMs and changes nothing.
- **Switched to slot b by accident** (your ROM is in slot a): `fastboot --set-active=a`, then restart.
- **Your ROM really runs from slot b** (for example after a system update): don't just switch, slot a may hold an old or
  incomplete ROM. Back up your files to a PC, make sure `lk_a` has Morpheus or Fenrir (never a stock lk), install your full ROM
  into slot a in a way that does not replace the lk, set slot a and check that Android starts. Only then split the storage.
- If slot a does not start, go back with `fastboot --set-active=b`. Don't accept "Factory data reset": both slots use the same data.

These slot b steps are not tested on a phone.

Next: [Add a ROM](add-a-rom.md)

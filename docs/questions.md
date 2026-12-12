# Questions
[< Back to the main page](../README.md)

## Why can't I install a ROM directly from the phone?
Because your files are stored inside Android, which hasn't woken up yet. At that point they are still encrypted, so Morpheus can't
read them.

## What about the SD card?
Morpheus can read the card, but it can't install ROMs from it. The card uses FAT32, which only allows files up to 4 GB, and Morpheus
would also have to unpack the zip and build a system image of up to 10 GB. SD cards are also slow and wear out faster than the
phone's internal storage, so there is little point in building it. The PC does this work instead.

## Why not from inside Android?
It would need root and a special app to write to the other ROM's partitions. That hasn't been built.

## Does it wear out the UFS (internal storage) fast?
Nah, scrolling brainrot every day wears it out way more than flashing a few ROMs 😹. Installing a ROM writes up to about 10 GB once, and
switching ROMs only rewrites a tiny partition table.

## How is it different from a recovery?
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

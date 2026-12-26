# Questions
[< Back to the main page](../README.md)

## Do I need more than one ROM?
No. For everyday use, one Android is enough. Back up and Restore are also in Tools > Card (2.2). They save the system, not your apps and photos.

## Do I need a PC?
For the first install, and as the way back if the bootloader itself breaks. From 2.2 on (X6833B), Morpheus can also install and update ROMs from a
zip on the SD card. It can't read a zip in Android's internal storage, because that is encrypted until Android starts. On 2.1 the PC installs the ROMs.

## Can I use a big SD card?
On 2.2 yes, FAT32 and exFAT. On FAT32 a single file can be up to 4 GB. On 2.1 only FAT32.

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

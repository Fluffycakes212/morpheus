# How does it work?
[< Back to the main page](../README.md)

The first half is for everyone. The parts you can open at the end are for people who want the details.

## The short version
Your phone starts in steps. Morpheus sits in the step before Android, so it can ask you what to start.

    Power on  >  Preloader  >  lk + Morpheus  >  the ROM you chose
                               (you are here)

- **It is not a ROM and not a recovery.** It is a part of the bootloader (lk).
- **It works even if Android or the recovery is broken**, because it starts before them.
- **Press nothing** and your active ROM starts after 5 seconds (2.1: 10 seconds).

## How can one phone hold several ROMs?
Think of the storage as a house. The split builds extra rooms, and each ROM gets its own.

| Each ROM has its own | All ROMs share |
|---|---|
| System and apps | Morpheus (the bootloader) |
| Kernel and recovery | Modem, Wi-Fi and Bluetooth firmware |
| Your files and settings | IMEI and calibration |

When you switch, Morpheus only changes the **name tags** on the rooms. Nothing is copied or erased, so switching is quick.
Only the **first split** (and splitting again) erases Main's data, because the rooms get new sizes.

## What keeps it safe?
- Before a split, the old storage map is saved to your SD card.
- There are two copies of the storage map. If the power goes out during a change, the next start repairs it.
- A backup is checked before anything is restored, and read again after writing.
- The part of the bootloader that can permanently switch off the rescue mode (an eFuse) is blocked.

It can still go wrong: keep a copy of your lk, as in [Install Morpheus](install.md).

---

## The details

<details open>
<summary><b>What happens when I switch ROMs?</b></summary>

Android looks for partitions by name: `boot_a`, `super`, `userdata` and so on. Only the active ROM has these names.

| State | Partition names |
|---|---|
| Active ROM | `boot_a`, `vendor_boot_a`, `super`, `metadata`, `userdata` ... |
| ROM 2, not active | `r2_boot`, `r2_vendor_boot`, `r2_super`, `r2_metadata`, `r2_userdata` ... |
| Main, while ROM 2 is active | `m2_boot`, `m2_super`, `m2_userdata` ... |

A switch renames these entries in the partition table and restarts. The ROMs themselves are not changed.

</details>

<details>
<summary><b>What does the split write?</b></summary>

1. Saves the old partition table to `MORPHEUS/GPTnn.BIN` on the SD card.
2. Checks the new table in memory (overlaps, sizes, names).
3. Clears `metadata` and the start of `userdata`, for Main and the new ROMs. Android formats them at the next start.
4. Writes the backup copy of the table, reads it back, then the main copy, and reads that back.

Main keeps at least 50 GB. Every extra ROM needs about 30.4 GB (10.4 GB system + 20 GB data).

</details>

<details>
<summary><b>Where is Morpheus stored?</b></summary>

In the `lk` partition. A small part is patched into Fenrir's lk. The larger part (SD card, backups, multi-boot) sits further back in the
same partition and is loaded when it is needed. Boot images and Android are not changed.

</details>

<details>
<summary><b>What is not proven yet?</b></summary>

Long-term use, screen locks in several ROMs and other storage sizes. An A/B system update inside an extra ROM does not work: use the PC
installer.

</details>

More: [For developers](developers.md) and [MULTIBOOT.md](../source/docs/MULTIBOOT.md).

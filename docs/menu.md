# The menu (2.2, X6833B)
[< Back to the main page](../README.md)

**Open it:** hold Volume down + POWER at the start screen, then let go. After a crash it opens by itself. Volume keys move, POWER selects.

| Page | What you do there |
|---|---|
| Start | Starts the ROM in use |
| ROMs | One page for each ROM: start, update, flash, backups, boot options, name, wipe, delete. Add a ROM |
| Recovery, Fastboot | The fastboot screen shows which ROM and slot flashing goes to |
| Tools > Protection | Blocks writes to the bootloader and firmware while Android runs. Off by default |
| Tools > Logs > Kernel logs | The last starts, marked CRASH, STOPPED or OK. Turn them on in a ROM's boot options |
| Tools > Logs > Bootloader log | What happened before the kernel, step by step: this start and the one before it. Always on |
| Tools > Update Morpheus | A new Morpheus `.bin` from `MORPHEUS/UPDATES` |
| Tools > Files | Files on the SD card |
| Tools > Card | Speed, speed test, backups, partition table copy |
| Tools > Show Morpheus | Always, Only after a crash, Always hidden |
| Tools > Settings | Clock, language (5), theme (7 colours, a picture above the main menu), ROM names, boot options |
| Tools > Device info, Fastboot variables | Facts about the phone |
| Power | Restart, power off, download mode |

## The fastboot screen
| Row | What it does |
|---|---|
| Target | Which ROM gets the files you flash |
| Flash from the SD card | Without a PC |
| Session log | Every command of this session with its time and result; can be saved to the card |
| Commands | All commands stock fastboot does not have |
| Safety | Check after writing (on), save the old one first (off), ask before erasing (on) |
| Restart | Android, recovery, fastboot, power off |

It also shows the battery, the cable and the SD card. Hold the red button (or POWER) for 2 seconds to say yes to a dangerous question.
A picture of the screen: POWER + Volume up. It goes to `MORPHEUS/SHOTS`. Not while something is being written.

## Reading a log
Tap a button (ALL, NORMAL, WARN, ERRORS, CRASH, PANIC) or press POWER for the next one. Volume keys or a swipe turn the page. Hold POWER or a finger for the options.
Red = what went wrong, amber = a warning, white = normal, grey = the details of a crash. In the bootloader log, a good start has "fail" lines too: look at STEPS first.

## When Android does not start
| Page | What it means |
|---|---|
| The kernel did not start | Android did not start. Your apps and photos are not touched. **Known problem in 2.2: it can say "damaged" although the boot image is fine.** Go to the main menu and choose Start once before you restore anything |
| Stopped very early | Probable, not certain: the phone reset itself soon after the start, or the start left no kernel log. Works with the kernel log off too. Try again first |

## Folders on the SD card
| Folder | What goes in |
|---|---|
| `MORPHEUS/UPDATES` | ROM zips and Morpheus `.bin` files |
| `MORPHEUS/BOOT` | boot and vendor_boot images to start once or flash |
| `MORPHEUS/TOUCH` | the touch firmware |

`fastboot` mode + `python3 morpheus_send.py FILE` puts a file into `MORPHEUS/UPDATES` over USB.

## Touch
The touch chip has no memory of its own: it needs its firmware at every start. It belongs to the maker, so it is not part of Morpheus. Copy it from your own phone (needs root):
`/vendor/firmware/ilitek_ts_fw.bin` to `MORPHEUS/TOUCH/ilitek_ts_fw.bin` on the card. Without it only the buttons work.

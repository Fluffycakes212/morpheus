# LH7n port

Port of the X6833B release 2.1 to the LH7n (firmware V781, project `lh7n_h894`, MT6789). Base = the lk.img in Gray Raven's OxygenOS port (package `CPH2767_16.0.10.600(EX01)`, "Fenrir included";
lk build fe25b4c1c_202504161325, the same source commit as the X6833B and X678B). **Experimental: PC build + emulator only, not tested on a phone.**

- Base: that firmware's `images/lk.img` = `base/lh7n-fenrir.bin` (sha 8a7f40c9). It already carries Fenrir's lk patches
  (the 5 lk-section sites match the X6833B Fenrir); bl2_ext/aee were not compared.
- Build: `build/build_lh7n.sh [--pin]` -> `out/lh7n/morpheus-2.1-lh7n.bin` (sha aa187d15).
- Same lk size and layout as the X6833B (0xe0060 B, text end 0x8d000); most data addresses are identical, functions after
  0x5c000 shift by -0x10c, the rest by 0 or +4. Every function mapped 1.00 with portmap; NOBLOW_SITE set by hand (0xd0b8).
- Panel 1080x2460 (ili7807s / ft8726 `_lh7n`), so the X6833B layout is used unchanged.
- eFuse: "TRAN Blowing" call at 0xd0b8 removed; "OFFLINE LOCK" (0x66874, like the X678B) blocked at 0x66898 (`tbz` -> `b`
  to the "not supported" path). No call to either blow routine is left (checked). AVB anti-rollback OTP kept (stock behaviour).
- Commands removed: only the X6833B six (p2u, dump_pllk_log, printk-ratelimit, usb2jtag, off-mode-charge, cdms). The dead
  OFFLINE LOCK code and helpers hold the split chunk B and SD code; 1028 B of lk text free.
- Tests: fastboot_boot, fastboot_fetch, freespace, multiboot, vendorboot, sdcard, backup all pass; emulator 28/28.
- Unverified: SD board values (`board.h`, copied from the X6833B), whether the phone's other lk sections are Fenrir.

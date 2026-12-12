# Fenrir lk internals and Morpheus patches (reference)

Reference for the Fenrir lk of the Infinix Note 30 (X6833B, MT6789, 1080x2460, A/B), the stock lk that
Morpheus is patched into. Every address below that the code uses is defined once in
`build/devices/x6833b/device.py` (porting: `PORTING.md`). Addresses are **lk-section offsets**: file offset = offset + 0x200. lk code is
PC-relative, so offset = address for analysis. Runtime base 0xffff000050f00000. Tools: `tools/` (run with
`.venv/bin/python -I`).

## Container
- 0x200 header (magic 0x58881688), then sections lk, bl2_ext, aee, lk_main_dtb, each followed by cert1/cert2.
- lk size 0xe0ec8. **cert2 holds sha256(lk body padded to 16 B)** at file 0xe1bda (Fenrir recomputes it,
  so every builder does too).
- Base image `base/x6833b-fenrir.bin` (sha b36e49a8…) = the `lk` in the Infinity X ROM payload (zero
  padding aside).

## Free space (audited for references)
The table is the v14 layout (10x18 font). For font8 see below; v17 freed more (see v17); after v19 lk text has
~800 B left and big code goes in the storage code ("Storage code").

| Cave | Range | Used by | Free |
|---|---|---|---|
| cave1 (code) | lk+0x400..0xFF0 | v14 Morpheus chunk A 0x400..0xcf0 (replaced the v6 menu), fastboot boot 0xd00..0xe43, v14 chunk C (fastboot LOG core) 0xe44..0xfb4 | 16 B (0xcf0..0xd00), 60 B (0xfb4..0xff0) |
| cave2 | lk+0x187c..0x2400 | font 0x1880..0x2120, Morpheus data 0x2120..0x23ff | 1 B |
| cave3 | lk+0x8c5b9..0x8d000 (end of the last code page, executable) | fastboot fetch 0x8c5bc..0x8c8ff, Morpheus primitives + fastboot screen + LOG hooks 0x8c900..0x8cfe0 | 32 B |
| rodata end | lk+0xc0b50..0xc1000 (zero padding before .data at 0xc1000; lk header +0x2e0; no refs) | Morpheus data 0xc0b60..0xc0e1b | 485 B (data only, read-only) |
| - | lk+0x953f1..0x95fa5 | mid-rodata | risky, don't use |

Free space in **font8** (v15-font8/v16-font8): the font at 0x1880..0x2120 is gone; all UI data sits in
cave2 0x1880.. (1,581 of 2,944 B, ~1.36 KB free, executable), rodata end padding fully free (1,184 B), chunk B
64 B, C 60 B, A 12 B: ~2.6 KB in total. Putting data in the rodata padding first would make ~2.6 KB code space.

## Patches (in build order; `build/build.sh` rebuilds and verifies all of them)
### v6: boot menu (`build/build_bootmenu_v6.py`, sha 51821894…)
- Hook: boot_mode_check 0xa56c. The hook replaces `mov w0,#1` at 0xa6c8 with `b 0x400`; the normal path
  replays it and continues at 0xa6cc. To set a mode, put it in w8 and branch to 0xa60c
  (strb w8,[x20,#0x1f0]). Modes: 2 recovery, 0x63 fastboot, 4 factory, 8 KPOC.
- Charger skip: if 0x17728() != 0 and the boot reason (0x3470) is not in the table at 0xc1380
  (10 entries), the menu is not shown (same rule lk uses).
- Screen: old AOSP recovery look, font_10x18 x2 at lk+0x1880 (bit-packed, 23 B/glyph), content from y=150.
  Items: Normal boot, Recovery, Fastboot, [Safe boot, View last kernel log, Download mode = greyed SOON],
  Reboot, Power off. Vol Up/Down move (wraps, skips SOON), Power selects. No timeout.
- Size: UI 3,345 B (font 2,208 + drawing 868 + strings 269), logic 992 B.

### v8: `fastboot boot` + continue fix (`build/add_fastboot_boot.py`, sha 7882a296…)
- 0x58bc `bl 0x4c90` (set_active registration) -> fbb_reg 0xd00: also registers "boot" -> fbb_cmd 0xd24.
- fbb_cmd(arg x0, data x1, size w2): needs "ANDROID!", header v3/v4, size >= 0x1000; sets the pending
  flag MAGIC 0x7B00B007 in download_max [0x112078] (only `download:` reads it), logs
  "[Trinity] fastboot boot: RAM image %p, %u bytes", tail-calls continue 0x5f50.
- 0x5c3c `bl free` of the 64 MB download buffer -> fbb_free 0xd88: skipped while pending (64 MB stays
  allocated; lk heap grows from the 288 MB BL33 arena at 0x50f00000).
- 0x4d118 `mov x0,x28` in load_vfy_boot 0x4cd04 -> fbb_load 0xda4: for the avb loaded-partition "boot"
  entry (slot_data x23, +0x18 = array of {name,data,size,preloaded}, stride 0x20, index w25-1):
  x28 = download buffer, entry updated (preloaded=1), flag cleared. x28 feeds the header parse 0x9a20
  and the boot-image base setter 0xa440 ([0x1131e0], used by the kernel/ramdisk getters 0x9e38...).
- **Continue fix, 0x58e4**: `bl app_load_modem(NULL,0x63)` -> `mov w0,#1`. STOCK lk bug: fastboot setup
  loads the modem only for `getvar version-baseband`, which reserves md_mem_usage (512 MB window at
  0xdc000000, 32 MB aligned, below 4 GB; ~85 MB kept after loading). Any boot out of fastboot
  (continue/boot) calls app_load_modem 0x207fc again from io_task, the mblock allocation fails and lk panics
  ("mblock_alloc_range failed", HALT spinning). Side effect of the fix: version-baseband is empty.

### v11: `fastboot fetch` (`build/add_fastboot_fetch.py`, sha 4be5d2b4…)
- 0xd20 (fbb_reg's final `b 0x4c90`) -> fbf_more 0x8c5bc: registers boot, "fetch:" -> fbf_cmd 0x8c5f0,
  publishes max-fetch-size=0x4000000 (publish_variable 0x4d54 strdups both strings).
- fbf_cmd parses "<name>[:off[:size]]" (hex 0x.. or decimal); bio_open_by_label 0x5d3dc, then bio_open
  0x5d2e0; device size [dev+0x20]; bio_read 0x5d468 into the download buffer; "DATA%08x" (0x8ee5b) via
  usb_write 0x971c; data in 16 KB writes; okay(""). Read-only. bio_close 0x5d36c.
- **ZLP gotcha**: the USB is MediaTek QMU (mu3d). Every IN transfer whose length is a multiple of 512 ends
  with a zero-length packet, and the Linux host's 1 MB read stops there ("Failed to read all 1048576 bytes";
  lk then blocks in usb_write until a long-press). Two sources, both switched off during the data phase
  and restored afterwards:
  1. GPD ZLP flag = (ep byte [ep+0x2d] != 1), ep = [0x1122b8] (v10 fixed only this one);
  2. QMU "HW mode" TX ZLP = QCR2 0x11200808 (VA 0xffff000011200808) bit 0x1000000 << (ep-1), set by
     the qmu start 0x4bf68 for dir 0x80 (v11).
- Verified: lk_a matches v11, boot_a matches Trinity_v2_boot_a.img, vendor_boot_a matches the backup;
  ~35 MB/s. Intermittent: 2 of 16 64 MB fetches failed mid-way ("handle_ept_complete: EP1/in FAIL status
  ffffffff" -> stock usb_write error -> "fastboot: oops!" -> lk reboots back into fastboot). Harmless; retry.

### v12: Morpheus Phase 1 (`build/build_morpheus.py`, sha 8329a81d…)
- Same hook (0xa6c8 `b 0x400`), charger rule, exits (w8 -> 0xa60c / replay + 0xa6cc / halt) as v6; the v6
  code at 0x400..0xc50 is overwritten (only the hook referenced it; checked over the whole lk). Font kept.
- Chunk A 0x400 (menu, info 0x588 = slot + battery, reason, draw_all, logline, item, wait_release).
  Chunk B 0x8c900 (fill 0x8c900, box, text 0x8ca48, title, dlist, flush, grestore, gsetup = display +
  palette setup, header = shared top of every screen, fbs_h1 0x8cdfc, fbs_h2 0x8ce18, fbs 0x8ce34).
  A and B call each other; the builder assembles B, then A, then B again (sizes don't depend on targets).
  Data: cave2 0x2120, then 0xe44.., then the rodata end padding 0xc0b60...
- **Fastboot screen**: lk's fastboot setup 0x57e0.. starts with `bl 0x1cf7c` at 0x57cc (shows the plain
  "fastboot" logo picture from the logo partition) -> fbs_h1: draws the Morpheus fastboot screen, falls back
  to the logo if there is no display. `bl 0x5088` (USB/fastboot start, args x0 = 64 MB buffer, w1 = size)
  at 0x5c34 -> fbs_h2: redraws it now that every variable is published, then tail-calls 0x5088 with x0/x1
  untouched. Variables: list head [0x112060], node {next, name, value} (publish_variable 0x4d54 prepends);
  secure/unlocked are published at 0x6904 (0x68b4, Fenrir spoof), before 0x5c34.
- State block at x28 (stack, 0x100 B): fb, W, H, Bpp, stride, saved fg/bg, crash, mV, %, reason ptr,
  16 native colours, "slot a", battery text, suffix ptr, 80 B line buffer. Colours are passed as palette
  indices; fill() converts.
- Display list (static parts): 2-byte aligned records, op 1 fill / 2 box (x,y,w,h u16) / 3 text
  (x,y u16, scale, spacing, NUL string), 0 = end. Generated from `build/morpheus_layout.py`.
- Items 0 Normal, 1 Recovery (mode 2), 2 Fastboot (mode 0x63), 3 Reboot (halt 1,1), 4 Power off (halt 2,0);
  5..8 SOON (mask 0x1e0). A move repaints only the two rows, then a full flush.
- Keystone gotcha: `adr xN, <absolute>` is mis-encoded; use adrp+add for data (builder helper `ld`).

### v13: Morpheus without serialno (`build/build_morpheus.py`, sha 55096365…)
- v12 minus the serialno row on the fastboot screen. The variable-name list now ends with an explicit empty
  name; v12 only stopped because an alignment pad byte happened to follow it (a shorter list ran on into
  the next string "-" and drew a stray row; caught by the emulator).

### v14: auto-boot timer + live fastboot LOG (`build/build_morpheus.py`, sha acedb809…)
- Same builder as v12/v13 (v11 in). Code chunks A 0x400, B 0x8c900, C 0xe44 (v13 kept data at 0xe44; moved
  to the rodata end). Labels are resolved across chunks by counting instruction lines (all 4 bytes).
- **Timer**: menu regs w23 = deadline (ms clock 0xd794 + 10000), w24 = running, w25 = seconds on screen.
  `tick` each loop pass: time up -> Normal boot (k_ok with item 0); else redraws the text when the second
  changes, the bar every pass, flush. `tstop` at the top of k_up/k_down. Crash boot: not started.
- **Fastboot LOG hooks**: 0x549c `blr x8` (handler call; x20 = command text, x0/x1/w2 args) -> fbl_cmd: adds
  the line, calls the handler, and if state [0x112050] is still 1 (no reply; lk then sends "unknown reason"
  itself) marks it FAIL. 0x504c okay's `b ack 0x4e9c` -> fbl_okay; 0x5020 fail's `bl ack` -> fbl_failh;
  0x53fc printf("[unknown command]..", x1 = cmd) -> fbl_unk. lk's unknown/no-reply FAILs are written to USB
  directly (0x527c/0x5564), not via fail(), so nothing is logged twice.
- **No RAM state**: fbl(retag, newtag, msg, colour) reads the framebuffer: a slot is used when the probe pixel
  inside its tag's '[' is not background. Full -> per-row memcpy scroll. 32 bpp only (else no log).
- ack 0x4e9c(code, reason) sets state 2 for OKAY and FAIL alike, hence the separate okay/fail hooks.

### v15 (`build/build_morpheus.py`, sha 1fc20679…; on both slots 2026-12-11 until v16)
- item(): bar + name + description via nth(list, n); no dots. draw_all: log lines 0-1 only.
- k_ok -> bootlog (w27 = 1 when the timer chose): logline(s) from s_acts, flush, WDT kick, udelay 800 ms.
- tick: redraws only when the 100 ms step (w26) changes; bar width = TBIN_W*step/100.

### v15-font8 (`build/build_morpheus.py`, the default; sha a82c2c4a…; main branch since 2026-12-11)
- Same code as v15; text() reads lk's CP437 8x16 font at 0xa533c (16 B/glyph, indexed by char, MSB = left
  pixel) instead of the bit-packed font_10x18. CW,CH = 8,16 in `morpheus_layout.py` (positions derived from
  them). The old font area 0x1880..0x2120 is zeroed and data starts at 0x1880. Preview/emu honour the variable.

### v16: eFuse blow blocked (`build/add_noblow.py`; v16 sha 6c77b77d… from v15, v16-font8 sha edb7cdd7… from v15-font8)
- 0xd0b8 `bl 0x311a8` -> `nop`. Only those 4 bytes + cert2 change (the builder asserts it). See "eFuses".
- On the phone 2026-12-11: lk_a = v16-font8, lk_b = v16. pl_lk: the routine's lines ("readed flags error",
  "bypass blow") are gone; "[TRAN Blowing] don't below." stays (it is 0x31280, read-only); blow_disbrom=0.

### v17-font8: 6 OEM commands removed (`build/add_freespace.py`; sha ce2395e9…, storage chain v17s a1254b37…)
- OEM table 0xc0740: oem p2u, dump_pllk_log, printk-ratelimit, usb2jtag, off-mode-charge, cdms now point to a 12 B
  stub that answers "FAIL command removed". Unlock commands (get_socid, get_key, set_enckey, tran_skip_confirm_key,
  tran_unlock, flashing *) untouched. Their code + the dead eFuse routine 0x311a8 and private helpers are zeroed
  (zero = udf #0). Not 0x65938 (shared with vbat). The builder checks every branch/adr/VA reference first.
- 1,584 B freed. Test: `test/test_freespace.py`.

### v18-font8: microSD card + storage-code loader (`build/add_sdcard.py`, C in `build/sd/`; sha 6afe9c21…)
- C compiled with clang (`~/kernel/clang-r416183b`), each function placed first-fit into free lk text, constants
  into the rodata padding, linked at lk's real addresses (`LK_SYMS` in the builder). No screen change.
- "oem p2u" slot -> `oem sd`. Fixes in lk's SD path: 0x26ae0 CMD2-twice fix (see "SD card / msdc1"); UHS cap 0x40
  cleared after msdc_init. Loader for the storage code: see "Storage code". Test: `test/test_sdcard.py`.

### v19-font8: External storage (storage chain; sha c473eb43…, on lk_a AND lk_b 2026-12-11)
- Chain: `MORPHEUS_STORAGE=1 build_morpheus.py` (v15s: "External storage" item + two `nop` hook sites in the menu,
  symbols in `v15s-font8.bin.syms.json`) -> add_noblow (v16s) -> add_freespace (v17s) -> `add_sdcard.py v17s out
  syms.json` (v19). The SD layer moved from lk text into the storage code (`ovl/sdhw.c`); lk keeps ovl_load,
  cmd_sd, menu_probe / menu_open (~1.1 KB). FlashID line skipped (0x26a24).
- First v19 (single backup, sha 297a3b01…) was replaced the same day by the multi-backup build.
- Tests: `test/test_backup.py IMAGE` (50 checks on mkfs.fat card images, helper `test/fatread.py`) and
  `MORPHEUS_STORAGE=1 test/emu.py out/v19-font8.bin storage` (backup + restore + delete through the real screens).
- Phone: backups == `fastboot fetch` hashes; 22-partition backup from the menu (592 MB); restore test passed
  (boot/vendor_boot a+b overwritten with random data, restored from the menu, Android booted, sha256 == originals).

### v20-font8: vendor_boot from RAM (`build/add_vendorboot.py`; sha 7c14c344…)
- load_vfy_boot's avb loop handles "vendor_boot" at 0x4d174 (`mov x0,x28; bl 0x9a20; str x28,[sp,#8]` -> 0xa440's 2nd
  arg), the twin of the "boot" site 0x4d118. lk copies ALL vendor ramdisks (0xa0b0/0xa1d8) then the boot ramdisk every boot;
  recovery vs normal is only `androidboot.force_normal_boot=1` (0xc988/0xca00), left out when boot mode [0x1131f0] == 2.
  A/B (suffix byte != 0, 0xccc4) uses load_vfy_boot(0) in recovery mode too.
- **lk frees the boot and vendor_boot buffers** after loading (0xc514 free(0x9c88()), 0xc528 free(0x9d00())): an override
  must be a real malloc block (fastboot boot's image is the download buffer's base, so it is).
- The fastboot variable list is freed at fastboot exit (0x4d00), so it cannot carry state into the boot. No spare global
  was found (the removed OEM handlers used none of their own): state is a trailer in the download buffer's last 64 B.
- PC fastboot wraps any non-`ANDROID!` file given to `fastboot boot` in a new boot image: use `fastboot stage`.

### 2.0 / 2.1: multi-boot (`build.sh`; 2.1 sha 43d24ec6…)
- `MORPHEUS_STORAGE=1 MORPHEUS_MULTI=1 MORPHEUS_REL=2.1`. Engine, table layout, write order, tests and limits: `MULTIBOOT.md`.
  Storage code ~63 KB; ~950 B of lk text free. lk cuts a fastboot answer line at 59 characters.

## eFuses (checked 2026-12-11)
- **Transsion "TRAN Blowing"** 0x311a8 (called once per boot from 0xd0b8, removed in v16): 0x317f0 reads the
  `tran_devctrl` block in proinfo at offset 0x220000 (512 B; magic 0x0d7a5525 + checksum 0x31304). If the magic
  matches, flags bit0 ("don't blow") is clear and vbat >= 3750 mV: reads eFuse word 8, ORs 0x100
  (**Disable_BROM_CMD**) and blows it via 0x3b430 -> eFuse writer 0x3b044 (one-time, irreversible; "This field
  can only be blown once"). The routine keeps no state.
- 0x31280 (0xd0bc) only reads eFuse word 8 and appends `androidboot.blow_disbrom=%d`; prints "don't below." when 0.
- Other tran_devctrl readers: anti-rollback 0x30f04 ("magic mismatch, tran_devctrl.magic = 0x0" on this phone)
  and the signed-unlock check ("UNLOCK_VFY") at 0x30dc0 (offset 0x220004). lk never writes proinfo (its only
  nearby bio_write, 0x304e4, writes `para`). The writer would be Android (Transsion service/OTA), a service
  tool via DA, or the factory. This phone: block present but no magic.
- AVB anti-rollback OTP: 0x72d30/0x72d50 -> 0x3b038 -> 0x3b044 burn rollback versions when a newer stock image
  boots ("[avb] set ver %d to group %d"). Not blocked (normal MediaTek behaviour). This phone: otp_ver=0.
- The X6833B preloader has MediaTek's factory eFuse writer, built off
  ("[EFUSE] Writer disable", "MTK_EFUSE_WRITER_RESERVE_CODESIZE off"). Secure boot fuses are already blown
  ("hw sbc is enable"). Don't modify the preloader.
- If Disable_BROM_CMD were blown: the phone works as before; the BootROM download mode (0e8d:0003) is gone, so a
  broken preloader = hard brick. The preloader's own download port (0e8d:2000) should still work (by the fuse
  name; not confirmed on this chip).

## Download mode (checked 2026-12-11)
- lk has no reboot-to-BROM/download path (no strings, no handler).
- The preloader enumerates as 0e8d:2000 for ~2.6 s on **every** boot (measured during a plain reboot) and
  accepts a flash tool then: antumbra started first + `adb reboot` connected without any key combo (DA loaded).
- Plan for the menu item: screen "Start antumbra on the PC, then press POWER" (VOL = cancel) -> halt(1,1)
  reboot. ~60-100 B. A longer wait would need preloader changes (not allowed).
- antumbra's real BootROM path is its `crash` command (from the DA), not reachable from lk. Not needed.

## Memory permissions (static check 2026-12-11, for a runtime "overlay")
- lk = littlekernel with VM. Start code 0x0..0x2ac builds the page tables from the initial mappings table at
  0xc1000 ({paddr, vaddr, size, flags, name}; DRAM arena 0x50f00000 -> 0xffff000050f00000, size 0x12000000).
  Attributes for normal memory (literals 0x2b0..0x2e8), by kernel VA:
  | Range | What | Permission |
  |---|---|---|
  | 0x50f00000..0x50f8d000 | lk text (lk+0..0x8d000) | read-only, **executable** (attr 0x...788) |
  | 0x50f8d000..0x50fc1000 | rodata | read-only, not executable (PXN) |
  | 0x50fc1000..0x510cc000 | .data + .bss | read-write, not executable (UXN+PXN) |
  | rest of the arena (heap) | malloc memory | read-write, not executable (UXN+PXN) |
- SCTLR_EL1.WXN is set at 0x270 (writable => never executable).
- So: code copied into the heap can NOT run as is, and lk text can't be written at runtime.
- Way around (lk's own API): `vmm_alloc_physical` 0x5cf64(aspace, name, size, &va, align_log2, paddr,
  vmm_flags, arch_mmu_flags) maps given physical pages at a new kernel VA. Kernel aspace = 0x1c2b90 (as used
  at 0x1006c). arch_mmu_map (PTE build ~0x44d0..0x4548): flags bits 3:2 -> AP (0x4 user, 0x8 read-only),
  0x10 = NO_EXECUTE (adds UXN|PXN), 0x20 = NS. Flags 0x8 = read-only + executable, allowed under WXN.
  Physical address of an arena VA = VA - 0xffff000000000000.
- Overlay recipe (untested): memalign 4 KB buffer, bio_read the code from the lk partition tail, clean D-cache
  to PoU, vmm_alloc_physical(0x1c2b90, name, size, &va, 12, pa, 0, 0x8), invalidate I-cache, call va.

## Dead code (static scan 2026-12-11, `tools/deadscan.py`)
- Every function in lk text is referenced (by bl/b/adr/adrp+add or an 8-byte VA in data): nothing is dead as
  shipped. (The scan's 20 "unreferenced" starts were mid-function prologues after an early-exit check.)
- Code that becomes dead if we drop OEM fastboot commands: the OEM table 0xc0740 ({u64 flags, name VA,
  handler VA}, 13 entries, stride 0x18) is the ONLY reference to each handler:
  | Command | Handler | Size |
  |---|---|---|
  | oem p2u | 0x5f70..0x5ff8 | 136 |
  | oem dump_pllk_log | 0x5ff8..0x6098 | 160 |
  | oem printk-ratelimit | 0x6098..0x612c | 148 |
  | oem usb2jtag | 0x612c..0x6204 | 216 |
  | oem off-mode-charge | 0x6204..0x6298 | 148 |
  | oem get_socid | 0x6298..0x6420 | 392 |
  | oem get_key / set_enckey / tran_skip_confirm_key | 0x683c / 0x6868 / 0x695c | 44 each |
  | flashing unlock | 0x6988..0x6c20 | 664 |
  | flashing lock | 0x6c20..0x6e78 | 600 |
  | flashing get_unlock_ability | 0x6e78..0x6ed8 | 96 |
  | oem cdms | 0x4ccdc..0x4cd04 | 40 |
  0x5f70..0x6420 (p2u .. get_socid) is one contiguous 1200 B block. Note 0x68b4 (Fenrir's secure/unlocked
  spoof) sits between get_socid and get_key: never touch 0x6420..0x683c.
- To free a handler: point its table entry at a stub that fails "removed" (or drop the entry), then reuse
  the handler's bytes. Text is executable, so no overlay/MMU trick is needed.

## lk API used by the patches
- **Video**: init 0x3983c (idempotent; NULLs the ready ptr on a bad fb). ctx ptr 0x1bfdd0: +0x10 Bpp,
  +0x14 W, +0x18 H, stride = W*Bpp. fb ptr 0x1bfdf8. set_color(r,g,b) 0x3970c -> native pixel in
  [0x1bfddc]; force alpha 0xff on 32 bpp; restore fg/bg (0x1bfddc/0x1bfde4) before leaving.
  Flush mt_disp_update(0,0,W,H) 0x46fbc. 8x16 CP437 font 0xa533c. video_printf 0x395cc.
- **Keys**: detect_key 0x1cb30 (0 VolUp, 1 VolDown, 2 Power). udelay 0x5e168. WDT kick 0x39bd0.
- **Time**: current_time 0xd794 -> u32 ms (cntpct scaled; used by lk's [PROFILE] logs).
- **Info**: slot suffix 0x16f90 ("_a"); vbat mV 0x16cc0 (<0 = error); snprintf 0x5ed00; strlen 0x60728;
  strcmp 0x60654; wdt status 0x12c68; exp type 0x12c98; boot-reason name tables (stride 0x2c: u32 key +
  name): exception 0xc13a8 (6), HW bits 0xc14b0 (7), normal 0xc15e4 (13). boot reason 0x3470.
- **Power**: halt 0x183d4(action, reason): (1,1) reboot, (2,0) power off; (1,7) after set-mode
  0x39ad8(3) = reboot-bootloader.
- **Memory**: malloc 0x5e614, free 0x5e744, memcpy 0x60330. Log printf 0x5f9b4.
- **Fastboot**: register 0x4c90(name, handler, 1, 0) (prefix match; handler(arg, data, size));
  okay 0x503c; fail 0x5004; publish_variable 0x4d54; command list in fastboot init 0x57e0..0x58c0;
  OEM table 0xc0740 (13 entries, pointers are runtime VAs). Globals: dl base [0x112070] (malloc'd 64 MB
  at 0x5c24, freed at 0x5c3c), dl max [0x112078], last dl size [0x1120b0]. usb_read 0x963c (16 KB
  chunks), usb_write 0x971c (one request; IN ep [0x1122b8]). udc_request_queue 0x4aabc; GPD insert 0x4bef8.
  Command loop 0x51f0..0x5634: state [0x112050] (1 command, 2 replied, 4 continue), handler call `blr x8` at
  0x549c, ack 0x4e9c. `continue` 0x5f50 = okay, state 4, notify_boot_linux (event 0xc1850) -> wait_for_boot_linux 0xd140
  -> boot path 0xcc98.
- **Storage**: bio_open 0x5d2e0 (by name), bio_open_by_label 0x5d3dc (partition name, e.g. "boot_a"),
  bio_close 0x5d36c, bio_read 0x5d468(dev, buf, off, len), bio_write 0x5d4d8.
- **Boot path**: mt_boot_init 0xd04c (mode 0x63 -> fastboot 0x573c, else notify_boot_linux);
  load_vfy_boot 0x4cd04 (avb_slot_verify 0x7b7b8); boot_linux_fdt 0xbf90; io_task loads scp/spm/dpm/modem
  (app_load_modem 0x207fc, asserts at 0xb9c0).
- Not present: microSD init (only sdcard_deinit), FAT, USB host, fetch/upload (added in v11).

## SD card / msdc1 (research 2026-12-11; built in v18, moved into the storage code in v19)
Sources: Android's live device tree (`/sys/firmware/fdt`), `/proc/pl_lk`, pinctrl debugfs, and the vendor_boot
modules `pinctrl-mt6789.ko`, `mt6358-regulator.ko`, `clk-mt6789*.ko` (tables decoded from their .rodata).
- **Hardware**: controller msdc1 at 0x11240000 (+ top 0x11ef0000), host-index 1, 4-bit, IRQ 0x87. Card power
  vmmc = PMIC **VMCH** (2.9-3.3 V), signal power vqmmc = **VMC** (1.8-3.3 V). Card detect = GPIO 7, active high
  (reads 1 with a card in). Pins (mode 1): 71 CLK (pull-down), 72 CMD, 73-76 DAT0-3 (pull-up), drive 3.
  The user's card: 32 GB SDHC "SD32G", MBR, partition 1 FAT32 (type 0x0c) from LBA 2048.
- **lk already has the whole MediaTek MMC stack** (msdc.c, mmc_core.c), SD path included; never run (UFS boot):
  - emmc_init_stage1 0x27b44 = recipe: zero host 0x1360f0 (0xb0 B) + card 0x136250 (0x298 B), host[0x58]=1800
    (I/O mV; only `== 0x708` is tested), 0xe56c(&host[0x68]), msdc_init 0x252e4(host), mmc_init_card_stage1
    0x2610c(host, card), 0x264f4(card, 1) = stage2 wrapper (eMMC EXT_CSD + registers bootdevice/preloader/rpmb;
    **asserts -> HALT on any error**). Host struct byte 0 = host id. Called only from 0x253c if [0x100056f0] bit 10.
  - msdc_init 0x252e4: id != 0 -> base 0x11240000/top 0x11ef0000; config table 0xc3c94 (0x14 B per host;
    host 1 bus width 4), source-clock table ptr 0xc3cf0 -> entry 4 = 192 MHz for host 1 (RW .data); calls the
    **empty power hook 0x48a0c (host 1 only)**; pad setup 0x48e68: for host 1 it writes the *reference-board*
    pins: GPIO mode 0x100053a0 (pins 82-87, wrong for this phone: pin 82 is in use) and iocfg_br 0x11d40060..0x120
    -> save/restore those around msdc_init. No clock code at all (relies on the preloader).
  - mmc_init_card_stage1 0x2610c: host id != 0 -> SD handshake (CMD8 0x1aa, CMD55+ACMD41 loop).
  - stage2 core 0x26734(host, card, flag) (SD/eMMC, "SDCard" strings); call it directly, not 0x264f4.
  - mmc_bio_register 0x27a08(name, part 0 = user area, blocks, host, card): bio device + read/write ops, then
    partition scan 0x61c1c. Name string "sdmmc1" already exists at 0x9ddbd (unused).
- **PMIC** via pwrap 0x4c41c(w0: 0 read / 1 write, w1 reg, w2 value, x3 &u16 result). MT6358 regs:
  VMCH enable 0x1cd8 bit0, vsel 0x1e48 bits 8-10 (idx 2/3/5 = 2.9/3.0/3.3 V), status 0x1ce6 bit15;
  VMC enable 0x1cc4 bit0, vsel 0x1e4c bits 8-11 (idx 4/10/11/13 = 1.8/2.9/3.0/3.3 V), status 0x1cd2 bit15.
  (VMCH_EINT variant: 0x1d70.) Android leaves both off while the card is idle.
- **Pins**: GPIO mode 0x10005380 bits 28-31 (pin 71), 0x10005390 bits 0-19 (72-76), value 1. Pads in iocfg_rt
  0x11ea0000: drv 0x30 bits 9-26 (3 bits/pin, value 3), smt 0x140 bits 16-21, ies 0x80 bits 1-6, pupd 0xb0
  bits 0-5 (1 = pull-down: pin 71 only), r0 0xe0 bits 0-5 (= 0,1,1,1,1,1), r1 0xf0 bits 0-5 (= 1,0,0,0,0,0).
- **Clocks**: infracfg_ao 0x10001000 CG set 0x88 / clr 0x8c / sta 0x94: bit 4 msdc1 (hclk), bit 16 msdc1 source.
  topckgen 0x10000000 mux msdc30_1_sel: cfg 0x80 (set 0x84, clr 0x88) bits 8-10 parent, bit 15 gate (1 = off),
  update 0x10000004 bit 29. Parents: 0 26 MHz, 1 univpll_d6_d2, 2 mainpll_d6_d2, 3 mainpll_d7_d2, 4 msdcpll_d2
  (192 MHz, what Android uses). First version: parent 0 + source table entry patched to 26 MHz.
- lk maps all of 0x10000000..0x1fffffff as device memory ("io"), so every register above is reachable.
- **Phone tests 2026-12-11 (v18-font8 on lk_a):** (1) card answers CMD8/ACMD41 (`ocr` 0xC1FF8000, S18A=1), lk then
  tries CMD11 and fails: no 1.8 V switch on this board -> fix: clear host caps bit 0x40 (host+0x28) after msdc_init.
  (2) with that, ACMD41 ready (0xC0FF8000, S18A=0), but **CMD2 (R2, 136-bit) always times out** (MSDC_INT CMDTMO 0x200,
  ~600 tries with tuning, "Fail in SEND_CID" err 6). Same with 3.3 V, 500 ms power-off, lk's 192 MHz source, lk's
  pad writes kept. Short responses work. The lk path: stage2 core resends CMD55+ACMD41 (0x129) until bit 31, prints
  "[SD1] ocr", then CMD2 (opcode struct {2, arg 0, resp 2}) via mmc_cmd 0x23978.
- **Android's live msdc1 registers** while the card is busy (read with `tools/msdcdump`, a read-only LKM that
  refuses when the clocks are gated; `tools/msdcdump/android_live_20261211.txt`): CFG 0x02100091, PATCH_BIT0
  0x403c0007 (lk 0x403c000f), PATCH_BIT1 0xfffe4340 (lk 0xffe64340), PATCH_BIT2 0x1488180f (RESPWAIT 3, CFGRESP 0,
  CFGCRCSTS 1 = async FIFO), SDC_CFG 0x13090000, SDC_FIFO_CFG 0x228 = 0x040c0080, top +0 0xbf94 / +4 0xfe8.
  PMIC while active: VMCH 0x1cd8=1, vsel 0x1e48=0x200 (2.9 V), VMC vsel 0x1e4c=0x400 (1.8 V, UHS), 0x1d70=1 (vmmc is
  the VMCH_EINT_LOW regulator). DT: ocr-voltage 0x30000, max 200 MHz, SDR104.
- **Raw commands work (phone, 2026-12-11, `oem sdinit x`):** with lk's msdc_init + our power/pins/clock and the
  commands written straight to SDC_ARG 0x38 / SDC_CMD 0x34 (op | type<<7; 1 R1/R7, 2 R2, 3 R3), polling MSDC_INT 0xc
  (bit 8 CMDRDY, 9 TMO, 10 CRC; write-1-clear), responses in 0x40..0x4c: CMD8 -> 0x1aa, ACMD41(0x40300000) ready after
  4 tries (0xc0ff8000), **CMD2 R2 -> CID 9f544953 44333247 6199f001 1b015305** (= Android's), CMD3 -> RCA 1.
  So the hardware setup is right and the fault is in lk's stage 1/2 path (its first CMD2 already times out: the card
  is not in the ready state then). lk's send 0x23604 / wait 0x237c8 look fine (waits CMDBUSY, clears only seen bits).
- **Reply line reliable** (`sdinit x`, 2 runs): 200x CMD13 on each sampling edge = 400/400 answered, no TMO/CRC
  (status 0x700 = stby + ready). A full raw run takes 0.64 s. So lk's own path loses replies: CMD2 TMO from stage 1
  (and once even after a raw ACMD41), CMD3 TMO once (retry ok), CMD7 TMO forever (card already selected). Only
  difference left vs the raw path: raw clears all MSDC_INT bits before each command, lk only clears what it saw.
  Test build: lk's send tail 0x237b4 patched -> `sd_cmd_hook` (clear INT, 100 us, ARG, CMD).
- **ROOT CAUSE (found 2026-12-11): lk's SD stage 2 sends CMD2 twice.** After the first CMD2 and the CID parse
  ("FlashID" bootconfig, 0x26a14..0x26adc) it runs a second CMD2 loop 0x26ae0..0x26b0c and only goes to CMD3 (0x26b5c)
  when that succeeds. An SD card answers CMD2 once (then it is in the ident state) -> ~600 TMO lines, "Fail in
  SEND_CID", err 6. Fix: 0x26ae0 `ldr w8,[sp,#0x48]` -> `b 0x26b5c`. With it (+ UHS cap 0x40 cleared) lk's own
  stage 1 + stage 2 work: "sdmmc1: 29832 MB, block 512"; MBR/FAT32 read; 16 MB via lk == Android's read; ~9.6 MB/s.
  The raw/stat tests (lk send/wait 200/200, CMD2 via lk send/wait fine, lk_printf / 100 ms delay harmless) are what
  ruled everything else out. The send hook 0x237b4 is probably not needed (to re-test without it when stripping).
- Read the card from the PC: `tools/fbfetch.py sdmmc1 <off> <size> <file>` (fetch: over pyusb; the stock client
  asks `partition-size:sdmmc1`, which lk does not publish).

## Debugging on the phone
- **Previous boots' preloader + lk logs live in the `expdb` partition** (128 MB): root
  `dd if=/dev/block/by-name/expdb`, pull, `strings -n 6`. `/proc/pl_lk` = current boot only.
- `fastboot oem dump_pllk_log` exists (untested).
- Current boot's preloader+lk log: `adb shell su -c "cat /proc/pl_lk"` (use `grep -a`, it contains binary).
- Long adb jobs: USB drops now and then; run them detached on the phone (setsid script writing a file), then read it.
- lk panics/asserts usually end in "HALT: spinning forever" (looks like a hang); a long-press reboots.

## Keystone quirks (builders)
- No `//` comments (v6 builder strips them), no numeric local labels, labels must not look like
  registers (use `lbl_*`). Label addresses: every instruction is 4 bytes, so count lines (see the
  add_* builders); strings go after the code.

## Storage code (runtime loader, v18-font8, phone-tested 2026-12-11)
- lk text has ~800 B left, so bigger features (FAT32, backup/restore) live in **`build/sd/ovl/`**, linked at
  VA 0xffff00004e000000 + 64 (free: between pl_boottags 0x48600000 and ram 0x50f00000 in the initial mappings
  table 0xc1000; within +-128 MB of lk text, so `bl` reaches lk directly) and stored at **lk partition offset
  0x300000** (the image file is zero-padded to there; flashing the file writes it).
- Header 64 B: "MORPHOVL", u32 size, u32 entry (from code start), u64 VA, u32 FNV-1a of the code, pad, then the
  linked addresses of the resident sd_start / sd_hw_off / sd_present / ovl_load (a stale tail from another
  build is refused).
- Resident ovl_load (sd.c): bio_open_by_label("lk" + slot suffix 0x16f90), read the header + code into
  malloc(n + 4 KB) aligned up (malloc 0x5e614 has no alignment), check, `dc cvau` + dsb, vmm_alloc_physical(
  0x1c2b90, "morpheus", n, &va, 12, pa, 1 = VALLOC_SPECIFIC, 8 = RO+X), ic iallu + dsb + isb, call.
  No unmap exists: the mapping stays until reboot; a second call gets -5 (VA taken), frees its buffer and reuses
  the mapping if its header matches (else "storage code changed: reboot first").
- `oem sd` (OEM slot of "oem p2u"): init / off resident, the rest goes to ovl_main(arg, msg) (nonzero = FAIL msg).
  "oem dump_pllk_log" is back to the v17 "removed" stub.
- Phone: `oem sd init` works without the old send hook 0x237b4 (only the 0x26ae0 CMD2 fix is needed);
  `oem sd hello` twice -> code at 0xffff00004e000040, sha256 self-test ok (2nd call = reused mapping);
  16 MB of the card read == the earlier hash 15ef2c76.
- SHA-256: lk's AVB copy at 0x7b068.. turned out to be SHA-512; the storage code has its own (sha256.c).
- **v19-font8 (phone 2026-12-11):** the SD layer (power/pins/clocks/card setup) moved from lk text into the storage
  code (ovl/sdhw.c); lk keeps ovl_load, cmd_sd and menu_probe/menu_open (~1.1 KB). Header link words = resident
  ovl_load, cmd_sd. Card name = CID PNM via CMD7(0) deselect, CMD10 (R2, lk type 2), CMD7(rca) select (type 8 = R1b),
  through mmc_cmd 0x23978 with the stage-2 struct {op, arg, type, resp[4], 0x64, 5}; RCA at card+0x1c. FAT32: MBR part 1
  (0x0b/0x0c) -> BPB, free from FSInfo (else counts the FAT). Storage C is built with -ffixed-x28 so it can call the
  menu's asm primitives (fill/box/text/header/flush read the state block via x28). Menu state block grew to 0x120:
  +256 SOON mask (u32, run time), +264 item-5 description pointer.
- **FlashID**: lk's SD stage 2 appends "FlashID=NOCONFIGEMMCDEV+<CID>" to the kernel cmdline (bl 0xfe18 at 0x26adc),
  after the real UFS one. Skipped since v19/v18 (0x26a24 `cbz w10` -> `b 0x26ae0`, user OK); checked on the phone:
  only `FlashID=Hosing+eUFS2.2_256` left.
- **Backup layout on the card (v19, `ovl/backup.c` + `fat.c`)**: FAT32 (MBR partition 1). One folder per backup,
  `MORPHEUS/BACKUP01..99`. Each partition -> file(s) in 2 GiB pieces (8.3 names `MBii_ppp.BIN`, long names
  `<part>.img` / `<part>.img.NNN`), each read back and checked with SHA-256. `BACKUP.TXT` (sizes, hashes, phone
  serial from lk 0xd1a0) is written last: no BACKUP.TXT = incomplete. Old single-backup cards (files right in
  `MORPHEUS/`) are moved into BACKUP01 on the next write. Delete removes one folder.
- Partitions (`parts[]`): boot, init_boot, vendor_boot, dtbo, vbmeta, vbmeta_system, vbmeta_vendor, logo (both
  slots); super, metadata; radio: nvram, nvdata, nvcfg, protect1, protect2. Restore rules: super brings metadata +
  all vbmeta; radio only onto the phone with the same serial; every piece is checked before anything is written.
- Fastboot: `oem sd init|off` (resident), `info|wtest|backup <p,..|all>|list [n]|restore [n:]<p,..>|delete <n>|hello`
  (storage code, ovl.c). Speed ~4 MB/s of partition data (26 MHz).

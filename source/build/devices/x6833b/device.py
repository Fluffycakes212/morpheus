# Morpheus device file: Infinix Note 30 (X6833B), MediaTek MT6789, Fenrir lk.
# EVERY address the builders, the C code and the emulator use comes from here (C: via LK_SYMS + board.h).
# Addresses are lk-section offsets (file offset = offset + LK_OFF). To port Morpheus to another phone, copy this
# folder to build/devices/<name>/, find each item again in that phone's Fenrir lk (docs/PORTING.md), and build
# with MORPHEUS_DEVICE=<name>. Values marked "ours" are where Morpheus puts its own code/data (free space).

NAME = "x6833b"
MODEL = "Infinix Note 30 (X6833B)"
SOC = "MT6789"
SCREEN_W, SCREEN_H = 1080, 2460            # the layout (build/morpheus_layout.py) is drawn for this size

# ---------------- image format ----------------
LK_OFF = 0x200                             # lk section starts after the 512 B MediaTek header
LK_SIZE = 0xe0ec8                          # lk section size (header +0x4)
CERT2_MIN, CERT2_MAX = 0xe10d0, 0xe1fd0    # file range where cert2 stores sha256(lk body padded to 16 B)
VA = 0xffff000050f00000                    # lk runtime base (offset 0 = this VA)
TEXT_END = 0x8d000                         # end of executable lk text
LK_ARENA_SIZE = 0x12000000                 # lk's DRAM arena (heap) from VA, initial mappings table 0xc1000
BASE_SHA = "b36e49a8"                      # the stock Fenrir lk the chain starts from

# expected input sha256 prefix of each builder (the chain: base -> v6 -> v8 -> v11 -> v15 -> v16 -> v17 -> v18/v19)
IN_V6 = BASE_SHA                                                         # build_bootmenu_v6.py
IN_V8 = "51821894"                                                       # add_fastboot_boot.py (v6)
IN_V11 = "7882a296"                                                      # add_fastboot_fetch.py (v8)
IN_MORPHEUS = "4be5d2b4"                                                 # build_morpheus.py (v11)
IN_NOBLOW = {"1fc20679": "v15", "a82c2c4a": "v15-font8", "77602eb6": "v15s-font8", "067f1a76": "v15m-font8", "ab73dea5": "rel15", "486739fa": "rel22-15", "db920324": "dev15", "7d38cedf": "pub15"}
IN_FREESPACE = {"edb7cdd7": "v16-font8", "55040578": "v16s-font8", "d2aa1e21": "v16m-font8", "badb71f6": "rel16", "1dae0bc8": "rel22-16", "f8184cbc": "dev16", "fb73591f": "pub16"}
IN_SDCARD = {"ce2395e9": "v17-font8"}
IN_SDCARD_STORAGE = {"a1254b37": "v17s-font8", "ae9414c5": "v17m-font8", "96190a51": "rel17", "537990a8": "rel22-17", "4652fdbe": "dev17", "88488db6": "pub17"}
IN_VENDORBOOT = {"c473eb43": "v19-font8", "7de9516d": "v21sd-font8", "91b3d29d": "relsd", "a7898b51": "rel22-sd", "7127e4d2": "relsd-touch1", "2bb9e83a": "devsd", "4683340b": "pubsd"}                                # add_vendorboot.py

# ---------------- lk functions ----------------
DETECT_KEY = 0x1cb30        # detect_key(k): 0 VOL up, 1 VOL down, 2 POWER; nonzero = held
UDELAY = 0x5e168
WDT_KICK = 0x39bd0
CURTIME = 0xd794            # current_time() -> u32 ms
V_INIT = 0x3983c            # video init (idempotent)
V_CLEAN = 0x397f0           # v6 only: clear text console
V_ROWS = 0x397e4            # v6 only: text rows
V_CURSOR = 0x39690          # v6 only: set cursor
V_PRINTF = 0x395cc          # v6 only: video_printf
SETCOLOR = 0x3970c          # video_set_color(r, g, b) -> native pixel in VIDEO_FG
DISP_UPDATE = 0x46fbc       # mt_disp_update(x, y, w, h): logs "fb dump", cleans the cache of the whole screen, then DISP_TRIGGER(1)
DISP_TRIGGER = 0x47cb0      # the display refresh mt_disp_update ends with (w0 = 1)
DISP_FLAGS = 0x1c1fa0       # byte, bit 0: the display has a framebuffer (else mt_disp_update only logs)
HALT = 0x183d4              # platform_halt(action, reason): (1,1) reboot, (2,0) power off
BOOT_REASON = 0x3470        # preloader boot reason
CHG_CHECK = 0x17728         # nonzero -> charger-boot rule applies
GET_SUFFIX = 0x16f90        # slot suffix "_a" / "_b"
GET_VBAT = 0x16cc0          # battery mV, < 0 on error
GET_SERIAL = 0xd1a0         # serial number string
WDT_STATUS = 0x12c68        # bool(u32 *rc_wdt_status)
EXP_TYPE = 0x12c98          # bool(u32 *rc_exp_type)
SNPRINTF = 0x5ed00
STRLEN = 0x60728
STRCMP = 0x60654
MEMCPY = 0x60330
MEMSET = 0x6052c
PRINTF = 0x5f9b4            # lk log printf (pl_lk / expdb)
MALLOC = 0x5e614
FREE = 0x5e744
APP_LOAD_MODEM = 0x207fc
# fastboot
FB_REGISTER = 0x4c90        # fastboot_register(name, handler, 1, 0)
FB_PUBLISH = 0x4d54         # publish_variable(name, value)
FB_OKAY = 0x503c
FB_FAIL = 0x5004
FB_INFO = 0x4f64
FB_ACK = 0x4e9c             # ack(code, reason): sends OKAY / FAIL
FB_CONTINUE = 0x5f50        # `continue` handler
FB_LOGO = 0x1cf7c           # draws the plain fastboot logo picture
FB_START = 0x5088           # fastboot USB start (called after all variables are published)
USB_WRITE = 0x971c          # usb_write(buf, len)
# storage (bio)
BIO_OPEN = 0x5d2e0
BIO_OPEN_LABEL = 0x5d3dc
BIO_CLOSE = 0x5d36c
BIO_READ = 0x5d468
BIO_WRITE = 0x5d4d8
# MMC stack, PMIC, memory map (C code)
PWRAP = 0x4c41c
MUTEX_INIT = 0xe56c
MSDC_INIT = 0x252e4
MMC_INIT_STAGE1 = 0x2610c
MMC_INIT_STAGE2_CORE = 0x26734
MMC_BIO_REGISTER = 0x27a08
MMC_CMD = 0x23978
VMM_ALLOC_PHYSICAL = 0x5cf64

# ---------------- lk data ----------------
NORMAL_BR_TABLE = 0xc1380   # 10 boot reasons that boot normally (others -> charging mode)
EXP_TBL, HW_TBL, BR_TBL = 0xc13a8, 0xc14b0, 0xc15e4   # boot-reason name tables (stride 0x2c: u32 key + name)
CRASH_REASON_MASK = 0x340000608   # bit n = boot reason n counts as a crash: 3 wdt, 9 wdt_sw, 10 wdt_hw, 0x1e ocp, 0x20 power_loss, 0x21 RebootException
LK_FONT8 = 0xa533c          # CP437 8x16 font (16 B per glyph)
VIDEO_CTX = 0x1bfdd0        # ptr to video ctx: +0x10 Bpp, +0x14 W, +0x18 H
VIDEO_FG = 0x1bfddc         # fg native pixel
VIDEO_BG = 0x1bfde4         # bg (v6: fg ^ bg)
VIDEO_FB = 0x1bfdf8         # framebuffer ptr
FB_STATE = 0x112050         # fastboot state: 1 command running, 2 replied, 4 continue
FB_VARLIST = 0x112060       # variable list head: node {next, name, value}
FB_DL_BASE = 0x112070       # 64 MB download buffer
FB_DL_MAX = 0x112078        # download max (fastboot boot keeps its pending flag here)
FB_DL_SIZE = 0x1120b0       # last download size
BOOT_MODE = 0x1131f0        # boot mode byte (getter 0xa4d8): 2 recovery, 0x63 fastboot
USB_IN_EP = 0x1122b8        # fastboot IN endpoint struct ptr (+0x2d zlp flag, +0x1c ep number)
USB_QCR2 = 0xffff000011200808   # USB QMU QCR2 (VA): TX ZLP hardware-mode bits 0x1000000 << (ep-1)
OEM_TABLE, OEM_ENTRIES = 0xc0740, 13   # {u64 flags, name VA, handler VA}, stride 0x18
S_LK_EMPTY = 0x8faa4        # "" in lk rodata
S_LK_DATA = 0x8ee5b         # "DATA%08x"
S_LK_UNKCMD = 0x8dde8       # lk's "unknown command" text
S_LK_NOREPLY = 0x8ddc0      # lk's "unknown reason" text
KERNEL_ASPACE = 0x1c2b90
EMMC_HOST = 0x1360f0        # 0xb0 B static eMMC host struct (unused on this UFS phone)
EMMC_CARD = 0x136250        # 0x298 B static eMMC card struct
MSDC_SRC_HZ_TBL = 0xc3cf0   # ptr to the msdc source-clock table (host 1 = entry 4)

# ---------------- hook sites (instruction we replace) ----------------
HOOK_MENU = 0xa6c8          # `mov w0,#1` in boot_mode_check, followed by `bl DETECT_KEY` -> b menu
RET_NORMAL = 0xa6dc         # v6: continue the original flow
RET_SETMODE = 0xa60c        # strb w8,[x20,#0x1f0]: boot mode in w8 (2 recovery, 0x63 fastboot)
HOOK_FB_REGISTER = 0x58bc   # `bl FB_REGISTER` (set_active) in fastboot init
HOOK_FB_FREE = 0x5c3c       # `bl FREE` of the download buffer
HOOK_AVB_LOAD = 0x4d118     # `mov x0, x28` in load_vfy_boot
HOOK_MODEM = 0x58e4         # `bl APP_LOAD_MODEM` in fastboot setup
HOOK_AVB_VENDOR = 0x4d174   # `mov x0, x28` in load_vfy_boot for avb's "vendor_boot" entry (v20)
HOOK_FB_LOGO = 0x57cc       # `bl FB_LOGO`
HOOK_FB_START = 0x5c34      # `bl FB_START`
H_CMD, H_OKAY, H_FAIL, H_UNK = 0x549c, 0x504c, 0x5020, 0x53fc   # command call / okay / fail / unknown printf
NOBLOW_SITE, EFUSE_BLOW = 0xd0b8, 0x311a8   # `bl EFUSE_BLOW` (Transsion eFuse burn) -> nop
# burner calls that stay (fusecheck.py stops the build at any other one): the firmware's own rollback counters, not touched by Morpheus
FUSE_CHECKED = {("lk", 0x72d4c): "rollback counter (set_avb_otp_ver)", ("bl2_ext", 0x5e73c): "rollback counter (sec_otp_ver_update)"}
SD_CMD2_SITE, SD_CMD3 = 0x26ae0, 0x26b5c    # lk SD stage 2: second CMD2 -> b CMD3
SD_CMD2_ORIG = 0xb9404be8                   # `ldr w8, [sp, #0x48]` expected at SD_CMD2_SITE
SD_FLASHID_SITE = 0x26a24                   # `cbz w10, SD_CMD2_SITE` -> b (skip the FlashID cmdline)

# ---------------- free space (ours) ----------------
V6_CAVE, V6_CAVE_END = 0x400, 0xff0        # zero padding before the vectors at 0x1000
V6_END = 0xc50                             # end of the v6 menu code
FONT10 = 0x1880                            # AOSP font_10x18 (v6..v15) / font8 data start
CAVE2_END = 0x2400
FBB_CODE = 0xd00                           # fastboot boot code (cave1 tail)
FETCH_HOOK = 0xd20                         # last insn of fbb_reg (`b FB_REGISTER`) -> b fbf_more
FETCH_CODE, FETCH_CODE_END = 0x8c5bc, 0x8d000   # cave3: end of the last code page
MORPHEUS_A = (0x400, 0xd00)                # main logic (replaces the v6 menu)
MORPHEUS_B = (0x8c900, 0x8d000)            # drawing primitives + fastboot screen/LOG hooks
MORPHEUS_C = (0xe44, 0xff0)                # fastboot LOG core
MORPHEUS_D = (0x2120, 0x2400)              # data after the 10x18 font
MORPHEUS_D3 = (0xc0b60, 0xc1000)           # zero padding at the end of rodata (data only)
MORPHEUS_E = (0x2300, 0x2400)              # storage builds: menu hooks (font8)
MORPHEUS_D_STORAGE_END = 0x2300
# v17: freed ranges (end exclusive) and the "command removed" stub
FREESPACE = [
    (0x5f70, 0x6298, "oem p2u, dump_pllk_log, printk-ratelimit, usb2jtag, off-mode-charge handlers"),
    (0x4ccdc, 0x4cd04, "oem cdms handler"),
    (0x639b8, 0x63aac, "helper of the deprecated handlers"),
    (0x668b8, 0x669e0, "helpers of the deprecated handlers"),
    (0x311a8, 0x31280, "TRAN Blowing eFuse routine (call removed in v16)"),
    (0x3b430, 0x3b43c, "eFuse blow helper (only caller 0x311a8)"),
]
FREESPACE_STUB = 0x5f70
# v18/v19: free code pieces for the C code (first fit) and read-only data
SD_CODE = [(0x1eb0, 0x2400), (0x5f90, 0x6298), (0x668b8, 0x669e0), (0x639b8, 0x63aac), (0x311a8, 0x31280),
           (0x8cfc0, 0x8d000), (0xfb4, 0xff0), (0x4ccdc, 0x4cd04), (0x3b430, 0x3b43c), (0xcf4, 0xd00)]
SD_RODATA = (0xc0b60, 0xc1000)
# v20: vendor_boot from RAM (add_vendorboot.py): code after the SD layer's piece in the freed OEM handlers,
# command names after the SD layer's rodata
VB_CODE = (0x5fe0, 0x6298)
VB_NAMES = (0xc0c60, 0xc0e00)   # command names (32 B) + messages
OVL_OFF, OVL_VA, OVL_MAX = 0x300000, 0xffff00004e000000, 0x40000   # storage code: lk partition offset, VA, max size
IO_PAGES = [0x10000000, 0x10001000, 0x10005000, 0x11240000, 0x11d40000, 0x11ea0000, 0x11ef0000]  # emulator: SD regs
SD_CARD_DETECT = (0x10005200, 7)           # GPIO data-in register, bit (also in board.h)
SD_ON = "checked on the phone: Android's live registers, backups and a restore"

UDC_QUEUE, H_RX = 0x4aabc, 0x96dc            # developer build: USB receive loop `bl udc_request_queue` (progress)
FB_FLASH_CMD, H_FLASH_REG = 0x75e4, 0x7480   # "flash:" handler; its registration `adrp x1` at +0, `add x1, x1, #0x5e4` at +8
KERN_NEXT, H_KERN = 0x66094, 0xc52c          # developer build: first call after the kernel is unpacked (0xc504) -> hk_kern; KERN_NEXT = what was called there
FB_ERASE_CMD, H_ERASE_REG = 0x7740, 0x749c   # "erase:" handler; its registration, same two instructions
EVENT_WAIT, H_UWAIT, H_UONLINE = 0xe418, 0x96ec, 0x99c8   # event_wait_timeout; USB receive loop `bl`, wait for the cable `b`
FB_ACTIVE_CMD, H_ACTIVE_REG = 0x5ebc, 0x58a8   # "set_active:" handler; its registration, same two instructions

# lk symbols the C code links against (build/sd/lk.h)
LK_SYMS = dict(memset=MEMSET, memcpy=MEMCPY, snprintf=SNPRINTF, lk_printf=PRINTF, udelay=UDELAY,
               malloc=MALLOC, free=FREE, fastboot_info=FB_INFO, fastboot_okay=FB_OKAY, fastboot_fail=FB_FAIL,
               bio_open=BIO_OPEN, bio_close=BIO_CLOSE, bio_read=BIO_READ, bio_write=BIO_WRITE,
               bio_open_by_label=BIO_OPEN_LABEL, pwrap=PWRAP, mutex_init=MUTEX_INIT, msdc_init=MSDC_INIT,
               mmc_init_card_stage1=MMC_INIT_STAGE1, mmc_init_card_stage2_core=MMC_INIT_STAGE2_CORE,
               mmc_bio_register=MMC_BIO_REGISTER, emmc_host=EMMC_HOST, emmc_card=EMMC_CARD,
               msdc_src_hz_tbl=MSDC_SRC_HZ_TBL, slot_suffix=GET_SUFFIX, vmm_alloc_physical=VMM_ALLOC_PHYSICAL,
               kernel_aspace=KERNEL_ASPACE, detect_key=DETECT_KEY, wdt_kick=WDT_KICK, mmc_cmd=MMC_CMD,
               get_serial=GET_SERIAL, get_vbat=GET_VBAT, cur_ms=CURTIME,
               platform_halt=HALT, set_color=SETCOLOR, video_fg=VIDEO_FG,
               udc_request_queue=UDC_QUEUE, flash_cmd=FB_FLASH_CMD, active_cmd=FB_ACTIVE_CMD, erase_cmd=FB_ERASE_CMD, usb_write=USB_WRITE, event_wait_timeout=EVENT_WAIT, pmic_key=0x2a20c, key_codes=0xc1abc, bl_version=0x6420, fb_product=0x8df8f,
               boot_mode=0xa4d8, kern_next=KERN_NEXT, wdt_exp=EXP_TYPE,
               kcmd_add=0xfe18, kcmd_buf=0x115b90, mb_tab=0x11dbb0,
               disp_trigger=DISP_TRIGGER, disp_flags=DISP_FLAGS)

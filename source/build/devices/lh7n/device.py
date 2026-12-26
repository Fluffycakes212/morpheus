# Morpheus device file: LH7n (lh7n_h894, firmware V781). Base lk from Gray Raven's OxygenOS port (package CPH2767_16.0.10.600 EX01, "Fenrir included"), MediaTek MT6789, Fenrir lk.
# Port of the x6833b reference (same lk source commit fe25b4c1c, build 202504161325). Base = the lk.img of that firmware
# (base/lh7n-fenrir.bin, sha 8a7f40c9), which already carries Fenrir's lk patches. Addresses found with tools/portmap.py
# (all functions/hooks unique 1.00 except NOBLOW_SITE, set by hand), data via the same adrp refs (all votes agree).
# Panel ili7807s / ft8726 (_lh7n), 1080x2460 like the X6833B. Chain as on the X678B (build/build_lh7n.sh): noblow + freespace
# before Morpheus, chunk B split. Same commands removed as on the X6833B (unlock commands kept).
# Tested by obsvg216 (Telegram). SD board values (board.h) are copied from the X6833B (same SoC; unverified here).

NAME = "lh7n"
MODEL = "TECNO POVA 5 (LH7n)"
SOC = "MT6789"
SCREEN_W, SCREEN_H = 1080, 2460
SLIM = True                                # 2.2: shorter fallback fastboot screen (lk space)
MODEL_CHIP = "LH7N"
LINE2 = "Fenrir-LH7N-H894"

# ---------------- image format ----------------
LK_OFF = 0x200
LK_SIZE = 0xe0060
CERT2_MIN, CERT2_MAX = 0xe0260, 0xe1200
VA = 0xffff000050f00000
TEXT_END = 0x8d000
LK_ARENA_SIZE = 0x12000000
BASE_SHA = "8a7f40c9"

IN_V6 = BASE_SHA
IN_V8 = "7d31b078"
IN_V11 = "555a0f73"
IN_NOBLOW = {"42b0e8a1": "v11"}
IN_FREESPACE = {"6afb899a": "nb"}
IN_MORPHEUS = "dbca71f3"
IN_SDCARD = {}
IN_SDCARD_STORAGE = {"a0c1ce0e": "rel15", "5510553b": "pub15"}
IN_VENDORBOOT = {"9745a393": "relsd", "3e4ea036": "pubsd"}

# ---------------- lk functions ----------------
DETECT_KEY = 0x1cb34
UDELAY = 0x5e05c
WDT_KICK = 0x39bd4
CURTIME = 0xd798
V_INIT = 0x39840
V_CLEAN = 0x397f4
V_ROWS = 0x397e8
V_CURSOR = 0x39694
V_PRINTF = 0x395d0
SETCOLOR = 0x39710
DISP_UPDATE = 0x46fc0
HALT = 0x183d8
BOOT_REASON = 0x3470
CHG_CHECK = 0x1772c
GET_SUFFIX = 0x16f94
GET_VBAT = 0x16cc4
GET_SERIAL = 0xd1a4
WDT_STATUS = 0x12c6c
EXP_TYPE = 0x12c9c
SNPRINTF = 0x5ebf4
STRLEN = 0x6061c
STRCMP = 0x60548
MEMCPY = 0x60224
MEMSET = 0x60420
PRINTF = 0x5f8a8
MALLOC = 0x5e508
FREE = 0x5e638
APP_LOAD_MODEM = 0x20800
FB_REGISTER = 0x4c90
FB_PUBLISH = 0x4d54
FB_OKAY = 0x503c
FB_FAIL = 0x5004
FB_INFO = 0x4f64
FB_ACK = 0x4e9c
FB_CONTINUE = 0x5f50
FB_LOGO = 0x1cf80
FB_START = 0x5088
USB_WRITE = 0x971c
BIO_OPEN = 0x5d1d4
BIO_OPEN_LABEL = 0x5d2d0
BIO_CLOSE = 0x5d260
BIO_READ = 0x5d35c
BIO_WRITE = 0x5d3cc
PWRAP = 0x4c420
MUTEX_INIT = 0xe570
MSDC_INIT = 0x252e8
MMC_INIT_STAGE1 = 0x26110
MMC_INIT_STAGE2_CORE = 0x26738
MMC_BIO_REGISTER = 0x27a0c
MMC_CMD = 0x2397c
VMM_ALLOC_PHYSICAL = 0x5ce58

# ---------------- lk data (same as x6833b except the OEM table) ----------------
NORMAL_BR_TABLE = 0xc1380
EXP_TBL, HW_TBL, BR_TBL = 0xc13a8, 0xc14b0, 0xc15e4
CRASH_REASON_MASK = 0x340000608
LK_FONT8 = 0xa533c
VIDEO_CTX = 0x1bfdd0
VIDEO_FG = 0x1bfddc
VIDEO_BG = 0x1bfde4
VIDEO_FB = 0x1bfdf8
FB_STATE = 0x112050
FB_VARLIST = 0x112060
FB_DL_BASE = 0x112070
FB_DL_MAX = 0x112078
FB_DL_SIZE = 0x1120b0
BOOT_MODE = 0x1131f0
USB_IN_EP = 0x1122b8
USB_QCR2 = 0xffff000011200808
OEM_TABLE, OEM_ENTRIES = 0xc0928, 13
S_LK_EMPTY = 0x8faa4
S_LK_DATA = 0x8ee5b
S_LK_UNKCMD = 0x8dde8
S_LK_NOREPLY = 0x8ddc0
KERNEL_ASPACE = 0x1c2b90
EMMC_HOST = 0x1360f0
EMMC_CARD = 0x136250
MSDC_SRC_HZ_TBL = 0xc3cf0

# ---------------- hook sites ----------------
HOOK_MENU = 0xa6c8
RET_NORMAL = 0xa6dc
RET_SETMODE = 0xa60c
HOOK_FB_REGISTER = 0x58bc
HOOK_FB_FREE = 0x5c3c
HOOK_AVB_LOAD = 0x4d11c
HOOK_MODEM = 0x58e4
HOOK_AVB_VENDOR = 0x4d178
HOOK_FB_LOGO = 0x57cc
HOOK_FB_START = 0x5c34
H_CMD, H_OKAY, H_FAIL, H_UNK = 0x549c, 0x504c, 0x5020, 0x53fc
NOBLOW_SITE, EFUSE_BLOW = 0xd0b8, 0x311ac
# Transsion "OFFLINE LOCK" 0x66874 (called at 0xd0c0): same routine as on the X678B; its `tbz w8, #2` -> `b` ("not
# supported" path): the fuse is still read and reported on the cmdline, the blow is never reached.
NOBLOW_EXTRA = [(0x66898, 0x361001a8, 0x1400000d)]
# burner calls that stay (fusecheck.py stops the build at any other one): the firmware's own rollback counters, not touched by Morpheus
FUSE_CHECKED = {("lk", 0x72f34): "rollback counter (set_avb_otp_ver)", ("bl2_ext", 0x5e62c): "rollback counter (sec_otp_ver_update)"}
SD_CMD2_SITE, SD_CMD3 = 0x26ae4, 0x26b60
SD_CMD2_ORIG = 0xb9404be8
SD_FLASHID_SITE = 0x26a28
SD_SEND_TAIL = 0x237b8

# ---------------- free space (ours) ----------------
V6_CAVE, V6_CAVE_END = 0x400, 0xff0
V6_END = 0xc50
FONT10 = 0x1880
CAVE2_END = 0x2400
FBB_CODE = 0xd00
FETCH_HOOK = 0xd20
FETCH_CODE, FETCH_CODE_END = 0x8c7a4, 0x8d000
MORPHEUS_A = (0x400, 0xd00)
MORPHEUS_B = [(0x8caf0, 0x8d000), (0x6696c, 0x66bc8), (0x638ac, 0x639a0), (0x311ac, 0x31284)]   # split, first fit
MORPHEUS_C = (0xe44, 0xff0)
MORPHEUS_D = (0x2120, 0x2400)
MORPHEUS_D3 = (0xc0d40, 0xc0d40)           # rodata padding is kept for the SD rodata / v20 names
MORPHEUS_E = (0x2300, 0x2400)
MORPHEUS_D_STORAGE_END = 0x2300
FREESPACE = [
    (0x5f70, 0x6298, "oem p2u, dump_pllk_log, printk-ratelimit, usb2jtag, off-mode-charge handlers"),
    (0x4cce0, 0x4cd08, "oem cdms handler"),
    (0x638ac, 0x639a0, "helper of the deprecated handlers"),
    (0x6696c, 0x66aa0, "OFFLINE LOCK: eFuse blow loop (unreachable after noblow)"),
    (0x66aa0, 0x66bc8, "helpers of the deprecated handlers"),
    (0x6689c, 0x668c0, "OFFLINE LOCK: battery check before the blow (unreachable after noblow)"),
    (0x311ac, 0x31284, "TRAN Blowing eFuse routine (call removed by noblow)"),
    (0x3b434, 0x3b440, "eFuse blow helper (its callers are gone)"),
]
FREESPACE_STUB = 0x5f70
SD_CODE = [(0x1ed0, 0x2300), (0x638ac, 0x639a0), (0x311ac, 0x31284), (0x338, 0x400), (0xfb4, 0xff0), (0x23c4, 0x2400),
           (0x1348, 0x1380), (0x1548, 0x1580), (0x1748, 0x1780), (0xcd0, 0xd00), (0x4cce0, 0x4cd08), (0x3b434, 0x3b440),
           (0x6689c, 0x668c0)]
SD_RODATA = [(0xc0d40, 0xc0ee0)]
VB_CODE = (0x5f90, 0x6298)                 # freed OEM handlers after the stub
VB_NAMES = (0xc0ee0, 0xc1000)
OVL_OFF, OVL_VA, OVL_MAX = 0x300000, 0xffff00004e000000, 0x40000
IO_PAGES = [0x10000000, 0x10001000, 0x10005000, 0x11240000, 0x11d40000, 0x11ea0000, 0x11ef0000]
SD_CARD_DETECT = (0x10005200, 7)           # copied from X6833B: UNVERIFIED
SD_ON = "NOT CHECKED: values copied from the X6833B (same chip). Kept on because 2.1 was released with it"

LK_SYMS = dict(memset=MEMSET, memcpy=MEMCPY, snprintf=SNPRINTF, lk_printf=PRINTF, udelay=UDELAY,
               malloc=MALLOC, free=FREE, fastboot_info=FB_INFO, fastboot_okay=FB_OKAY, fastboot_fail=FB_FAIL,
               bio_open=BIO_OPEN, bio_close=BIO_CLOSE, bio_read=BIO_READ, bio_write=BIO_WRITE,
               bio_open_by_label=BIO_OPEN_LABEL, pwrap=PWRAP, mutex_init=MUTEX_INIT, msdc_init=MSDC_INIT,
               mmc_init_card_stage1=MMC_INIT_STAGE1, mmc_init_card_stage2_core=MMC_INIT_STAGE2_CORE,
               mmc_bio_register=MMC_BIO_REGISTER, emmc_host=EMMC_HOST, emmc_card=EMMC_CARD,
               msdc_src_hz_tbl=MSDC_SRC_HZ_TBL, slot_suffix=GET_SUFFIX, vmm_alloc_physical=VMM_ALLOC_PHYSICAL,
               kernel_aspace=KERNEL_ASPACE, detect_key=DETECT_KEY, wdt_kick=WDT_KICK, mmc_cmd=MMC_CMD,
               get_serial=GET_SERIAL, get_vbat=GET_VBAT, cur_ms=CURTIME,
               platform_halt=HALT)

# ---------------- 2.2 (developer source): found with tools/mapdev.py, see the x6833b file for what each one is ----------------
DISP_TRIGGER = 0x47cb4
DISP_FLAGS = 0x1c1fa0
UDC_QUEUE = 0x4aac0
H_RX = 0x96dc
FB_FLASH_CMD = 0x75e4
H_FLASH_REG = 0x7480
KERN_NEXT = 0x65f88
H_KERN = 0xc52c
EVENT_WAIT = 0xe41c
H_UWAIT = 0x96ec
H_UONLINE = 0x99c8
FB_ACTIVE_CMD = 0x5ebc
H_ACTIVE_REG = 0x58a8
BL_HDR = 0x1c2c60
BL_BUF = 0x1c2c70
LK_SYMS.update(udc_request_queue=UDC_QUEUE, flash_cmd=FB_FLASH_CMD, active_cmd=FB_ACTIVE_CMD, event_wait_timeout=EVENT_WAIT,
               kern_next=KERN_NEXT, wdt_exp=EXP_TYPE, disp_trigger=DISP_TRIGGER, disp_flags=DISP_FLAGS, set_color=SETCOLOR, video_fg=VIDEO_FG,
               pmic_key=0x2a210, key_codes=0xc1abc, bl_version=0x6420, fb_product=0x8df8f, boot_mode=0xa4d8, kcmd_add=0xfe1c, kcmd_buf=0x115b90, mb_tab=0x11dbb0)

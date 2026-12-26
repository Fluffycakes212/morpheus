# Morpheus device file: Infinix Note 30 Pro (X678B), MediaTek MT6789, Fenrir lk.
# Port of the x6833b reference (same lk source commit fe25b4c1c, Feb 2025). Base = the X678B Fenrir lk
# (base/x678b-fenrir.bin, sha c76787c8; from the Fenrir post, not in this repo). Every lk address below was found with tools/portmap.py
# (masked-instruction match of the x6833b address: all functions/hooks scored 1.00 unique except the video
# helpers, which differ only in data offsets; data globals by decoding the same adrp refs, all votes agree)
# and the font/strings/boot-reason tables were compared byte for byte. Panel: nt37703 AMOLED 1080x2400.
# Differences that matter: text ends at 0x8b000 (tail cave 1092 B, x6833b 2631 B), rodata padding only 72 B,
# so the chain is reordered (build/build_x678b.sh: noblow + freespace before Morpheus) and chunk B is split.
# Tested on an X678B by hadzz_ext (Telegram), 2026-12-16. SD board values (board.h) are copied from the X6833B (same SoC; unverified here).

NAME = "x678b"
MODEL = "Infinix Note 30 Pro (X678B)"
SOC = "MT6789"
SCREEN_W, SCREEN_H = 1080, 2400
FOOT_RULE_Y, FOOT_Y = 2236, 2266          # footer rule + text (x6833b: 2296, 2326); 60 px shorter panel
SLIM = True                                # 2.2: shorter fallback fastboot screen (lk space)
MODEL_CHIP = "X678B"
LINE2 = "Fenrir-X678B-H894"

# ---------------- image format ----------------
LK_OFF = 0x200
LK_SIZE = 0xc73d8
CERT2_MIN, CERT2_MAX = 0xc75e0, 0xc8400    # cert2 lk-body sha256 at file 0xc80ea
VA = 0xffff000050f00000
TEXT_END = 0x8b000                         # start code literal 0x2d8: rodata from 0x50f8b000
LK_ARENA_SIZE = 0x12000000                 # initial mappings table at 0xbe000 (same DRAM entry as x6833b)
BASE_SHA = "c76787c8"

# chain checksums (filled by build/build_x678b.sh --pin)
IN_V6 = BASE_SHA
IN_V8 = "eb053efe"
IN_V11 = "e3cca983"
IN_NOBLOW = {"e39f9c05": "v11"}
IN_FREESPACE = {"7691b780": "nb"}
IN_MORPHEUS = "fe762d86"
IN_SDCARD = {}
IN_SDCARD_STORAGE = {"878f47a6": "rel15", "7b1bd283": "pub15"}
IN_VENDORBOOT = {"6ed8c663": "relsd", "5970ba7f": "pubsd"}

# ---------------- lk functions ----------------
DETECT_KEY = 0x1b968
UDELAY = 0x5c474
WDT_KICK = 0x38a08
CURTIME = 0xd790
V_INIT = 0x38674
V_CLEAN = 0x38628
V_ROWS = 0x3861c
V_CURSOR = 0x384c8
V_PRINTF = 0x38404
SETCOLOR = 0x38544
DISP_UPDATE = 0x45df4
HALT = 0x183d0
BOOT_REASON = 0x3468
CHG_CHECK = 0x17724
GET_SUFFIX = 0x16f8c
GET_VBAT = 0x16cbc
GET_SERIAL = 0xd19c
WDT_STATUS = 0x12c64
EXP_TYPE = 0x12c94
SNPRINTF = 0x5d00c
STRLEN = 0x5ea34
STRCMP = 0x5e960
MEMCPY = 0x5e63c
MEMSET = 0x5e838
PRINTF = 0x5dcc0
MALLOC = 0x5c920
FREE = 0x5ca50
APP_LOAD_MODEM = 0x1f634
FB_REGISTER = 0x4c88
FB_PUBLISH = 0x4d4c
FB_OKAY = 0x5034
FB_FAIL = 0x4ffc
FB_INFO = 0x4f5c
FB_ACK = 0x4e94
FB_CONTINUE = 0x5f48
FB_LOGO = 0x1bdb4
FB_START = 0x5080
USB_WRITE = 0x9714
BIO_OPEN = 0x5b5ec
BIO_OPEN_LABEL = 0x5b6e8
BIO_CLOSE = 0x5b678
BIO_READ = 0x5b774
BIO_WRITE = 0x5b7e4
PWRAP = 0x4b254
MUTEX_INIT = 0xe568
MSDC_INIT = 0x2411c
MMC_INIT_STAGE1 = 0x24f44
MMC_INIT_STAGE2_CORE = 0x2556c
MMC_BIO_REGISTER = 0x26840
MMC_CMD = 0x227b0
VMM_ALLOC_PHYSICAL = 0x5b270

# ---------------- lk data ----------------
NORMAL_BR_TABLE = 0xbe380
EXP_TBL, HW_TBL, BR_TBL = 0xbe3a8, 0xbe4b0, 0xbe5e4
CRASH_REASON_MASK = 0x340000608            # tables byte-identical to x6833b
LK_FONT8 = 0xa2684
VIDEO_CTX = 0x19fd50
VIDEO_FG = 0x19fd5c
VIDEO_BG = 0x19fd64
VIDEO_FB = 0x19fd78
FB_STATE = 0xf2050
FB_VARLIST = 0xf2060
FB_DL_BASE = 0xf2070
FB_DL_MAX = 0xf2078
FB_DL_SIZE = 0xf20b0
BOOT_MODE = 0xf31f0
USB_IN_EP = 0xf22b8
USB_QCR2 = 0xffff000011200808
OEM_TABLE, OEM_ENTRIES = 0xbdba8, 13
S_LK_EMPTY = 0x8daa4
S_LK_DATA = 0x8ce5b
S_LK_UNKCMD = 0x8bde8
S_LK_NOREPLY = 0x8bdc0
KERNEL_ASPACE = 0x1a28f8
EMMC_HOST = 0x116048
EMMC_CARD = 0x1161a8
MSDC_SRC_HZ_TBL = 0xc0cb8

# ---------------- hook sites ----------------
HOOK_MENU = 0xa6c0
RET_NORMAL = 0xa6d4
RET_SETMODE = 0xa604
HOOK_FB_REGISTER = 0x58b4
HOOK_FB_FREE = 0x5c34
HOOK_AVB_LOAD = 0x4bf50
HOOK_MODEM = 0x58dc
HOOK_AVB_VENDOR = 0x4bfac
HOOK_FB_LOGO = 0x57c4
HOOK_FB_START = 0x5c2c
H_CMD, H_OKAY, H_FAIL, H_UNK = 0x5494, 0x5044, 0x5018, 0x53f4
NOBLOW_SITE, EFUSE_BLOW = 0xd0b0, 0x2ffe0
# X678B only: Transsion "OFFLINE LOCK" 0x64c8c (called at 0xd0b8 every boot) blows eFuse index 6 bit 0 via
# 0x3a268 when proinfo's tran_devctrl flag bit 2 is set and vbat > 3749 mV. Patch: its `tbz w8, #2, 0x64ce4`
# ("not supported" path) -> `b 0x64ce4`: the fuse is still read and offline_lock_state/version still go on the
# cmdline, the blow is never reached. (site, expected insn word, new insn word)
NOBLOW_EXTRA = [(0x64cb0, 0x361001a8, 0x1400000d)]
# burner calls that stay (fusecheck.py stops the build at any other one): the firmware's own rollback counters, not touched by Morpheus
FUSE_CHECKED = {("lk", 0x7134c): "rollback counter (set_avb_otp_ver)", ("bl2_ext", 0x5ca44): "rollback counter (sec_otp_ver_update)"}
SD_CMD2_SITE, SD_CMD3 = 0x25918, 0x25994
SD_CMD2_ORIG = 0xb9404be8
SD_FLASHID_SITE = 0x2585c
SD_SEND_TAIL = 0x225ec                       # lk's MMC send tail (x6833b 0x237b4): the tests check it is untouched

# ---------------- free space (ours) ----------------
V6_CAVE, V6_CAVE_END = 0x400, 0xff0
V6_END = 0xc50
FONT10 = 0x1880
CAVE2_END = 0x2400
FBB_CODE = 0xd00
FETCH_HOOK = 0xd20
FETCH_CODE, FETCH_CODE_END = 0x8abbc, 0x8b000
MORPHEUS_A = (0x400, 0xd00)
MORPHEUS_B = [(0x5f80, 0x6418), (0x64d84, 0x64fe0), (0x61cc4, 0x61db8), (0x2ffe0, 0x300b8)]   # chunk B split over freed code
MORPHEUS_C = (0xe44, 0xff0)
MORPHEUS_D = (0x2120, 0x2400)
MORPHEUS_D3 = (0xbdfc0, 0xbe000)           # 64 B of rodata padding
MORPHEUS_E = (0x2300, 0x2400)
MORPHEUS_D_STORAGE_END = 0x2300
# freespace runs BEFORE Morpheus on this device (build_x678b.sh)
FREESPACE_DEPRECATE = ["oem p2u", "oem dump_pllk_log", "oem printk-ratelimit", "oem usb2jtag", "oem off-mode-charge",
                       "oem cdms", "oem get_socid", "flashing lock", "flashing get_unlock_ability"]
FREESPACE_KEEP = ["flashing unlock", "oem set_enckey",
                  "oem get_key", "oem tran_skip_confirm_key"]
FREESPACE = [
    (0x5f68, 0x6418, "oem p2u, dump_pllk_log, printk-ratelimit, usb2jtag, off-mode-charge, get_socid handlers"),
    (0x4bb14, 0x4bb3c, "oem cdms handler"),
    (0x61cc4, 0x61db8, "helper of the deprecated handlers"),
    (0x64eb8, 0x64fe0, "helpers of the deprecated handlers"),
    (0x2ffe0, 0x300b8, "TRAN Blowing eFuse routine (call removed by noblow)"),
    (0x64cb4, 0x64cd8, "OFFLINE LOCK: battery check before the blow (unreachable after noblow)"),
    (0x64d84, 0x64eb8, "OFFLINE LOCK: eFuse blow loop + its messages' calls (unreachable after noblow)"),
    (0x3a268, 0x3a274, "eFuse blow helper (its two callers are gone)"),
    (0x6c18, 0x6ed0, "flashing lock + flashing get_unlock_ability handlers (not needed with Fenrir; v20 code goes here)"),
]
FREESPACE_STUB = 0x5f68
# what is left after chunk B (0x5f80..0x63e4, 0x64d84..0x64fe0), first fit. Entry 0 is replaced by the free part of
# cave2 after Morpheus' data (add_sdcard.py), cut at VB_NAMES. The 56 B pieces are the zero tails of three exception
# vectors (each entry ends with `b 0x183c`, nothing jumps there).
SD_CODE = [(0x1ed0, 0x21e0), (0x61cc4, 0x61db8), (0x2ffe0, 0x300b8), (0x338, 0x400), (0x63e4, 0x6418), (0xfb4, 0xff0),
           (0x23c4, 0x2400), (0x1348, 0x1380), (0x1548, 0x1580), (0x1748, 0x1780), (0xcd0, 0xd00), (0x4bb14, 0x4bb3c),
           (0x3a268, 0x3a274)]
SD_RODATA = [(0x8af00, 0x8b000), (0xbdfc0, 0xbe000)]   # end of lk text after fetch (readable) + rodata padding
VB_CODE = (0x6c18, 0x6ed0)                 # freed flashing lock + get_unlock_ability (696 B, exactly the v20 code)
VB_NAMES = (0x21e0, 0x2300)                # cave2 end: v20 command names + messages (read-only use)
OVL_OFF, OVL_VA, OVL_MAX = 0x300000, 0xffff00004e000000, 0x40000
IO_PAGES = [0x10000000, 0x10001000, 0x10005000, 0x11240000, 0x11d40000, 0x11ea0000, 0x11ef0000]
SD_CARD_DETECT = (0x10005200, 7)           # copied from X6833B: UNVERIFIED on the X678B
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
DISP_TRIGGER = 0x46ae8
DISP_FLAGS = 0x1a1f20
UDC_QUEUE = 0x498f4
H_RX = 0x96d4
FB_FLASH_CMD = 0x75dc
H_FLASH_REG = 0x7478
KERN_NEXT = 0x643a0
H_KERN = 0xc524
EVENT_WAIT = 0xe414
H_UWAIT = 0x96e4
H_UONLINE = 0x99c0
FB_ACTIVE_CMD = 0x5eb4
H_ACTIVE_REG = 0x58a0
BL_HDR = 0x1a29c8
BL_BUF = 0x1a29d8
LK_SYMS.update(udc_request_queue=UDC_QUEUE, flash_cmd=FB_FLASH_CMD, active_cmd=FB_ACTIVE_CMD, event_wait_timeout=EVENT_WAIT,
               kern_next=KERN_NEXT, wdt_exp=EXP_TYPE, disp_trigger=DISP_TRIGGER, disp_flags=DISP_FLAGS, set_color=SETCOLOR, video_fg=VIDEO_FG,
               pmic_key=0x29044, key_codes=0xbea84, bl_version=0x6418, fb_product=0x8bf8f, boot_mode=0xa4d0, kcmd_add=0xfe14, kcmd_buf=0xf5b90, mb_tab=0xfdbb0)

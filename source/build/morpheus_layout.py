# Morpheus screen layout (v15: menu in the fastboot-screen style, timer, boot log, live fastboot log), shared by build/build_morpheus.py (lk code + data) and
# design/morpheus_preview.py (PC preview). Coordinates are for the 1080x2460 panel.
# The builder stores HEADER, MAIN and FB as display lists; the dynamic parts (slot, battery, menu, log) are drawn
# by lk code with the constants below, and the preview mirrors that code.

import os as _os
import device as _dev
W, H = _dev.SCREEN_W, _dev.SCREEN_H
FOOT_RULE_Y, FOOT_Y = getattr(_dev, "FOOT_RULE_Y", 2296), getattr(_dev, "FOOT_Y", 2326)   # footer rule / text
# font: 'lk8x16' = lk's own CP437 8x16 font at lk+0xa533c ("font8", the main branch since 2026-12-11: frees the
# 2208 B font in cave2); '10x18' = the AOSP font kept in cave2 (v15/v16 on lk_b). Choose with MORPHEUS_FONT=10x18.
FONT_KIND = _os.environ.get('MORPHEUS_FONT', 'lk8x16')
# MORPHEUS_DEV=1: developer build (X6833B): a second 3D block title DEVELOPER MODE under MORPHEUS (red face, dark red
# depth, drawn by the resident C code dev_hdr), everything below it DY px lower, red version text, the 2.2 items
# (Boot slot b once, Restore boot_a, power-off confirm) and "Developer tools". Needs MORPHEUS_MULTI=1 + MORPHEUS_REL.
DEV = _os.environ.get('MORPHEUS_DEV', '0') == '1'
PUB = DEV and _os.environ.get('MORPHEUS_PUB', '0') == '1'     # public release of the developer source (2.2, build/build_pub.sh): no DEV tag, no "-dev"
DY = 84 if DEV else 0
assert FONT_KIND in ('10x18', 'lk8x16')
CW, CH = (8, 16) if FONT_KIND == 'lk8x16' else (10, 18)
import device as _dev
LKFONT = _dev.LK_FONT8                   # lk's CP437 8x16 font (from the device file)

# palette: index -> RGB. lk code passes these indices; fill() converts to native pixels.
PAL = [
    (0, 0, 0),         # 0  BG
    (0, 255, 65),      # 1  TITLE face
    (0, 90, 30),       # 2  TITLE depth (3D offset copy)
    (0, 140, 40),      # 3  FRAME rules / chip outlines
    (150, 255, 170),   # 4  SUB subtitle
    (220, 230, 220),   # 5  ITEM menu text
    (90, 160, 100),    # 6  LABEL section labels, footer help
    (30, 90, 255),     # 7  BLUE  BOOT OPTIONS group (bar + dot)
    (220, 30, 40),     # 8  RED   MAINTENANCE group (bar + dot)
    (70, 80, 70),      # 9  SOON greyed
    (0, 200, 230),     # 10 [ OK ]
    (255, 179, 0),     # 11 [WARN]
    (255, 82, 82),     # 12 [FAIL]
    (158, 158, 158),   # 13 [INFO]
    (255, 255, 255),   # 14 WHITE selected text / dot
    (60, 200, 90),     # 15 battery level (> 30 %)
]
BG, TITLE, DEPTH, FRAME, SUB, ITEM, LABEL, BLUE, RED, SOON, OK, WARN, FAIL, INFO, WHITE, BATT = range(16)

# MORPHEUS block title: 5x7 letters, bit 4 = left column
LETTERS = {
    'M': ["10001", "11011", "10101", "10001", "10001", "10001", "10001"],
    'O': ["01110", "10001", "10001", "10001", "10001", "10001", "01110"],
    'R': ["11110", "10001", "10001", "11110", "10100", "10010", "10001"],
    'P': ["11110", "10001", "10001", "11110", "10000", "10000", "10000"],
    'H': ["10001", "10001", "10001", "11111", "10001", "10001", "10001"],
    'E': ["11111", "10000", "10000", "11110", "10000", "10000", "11111"],
    'U': ["10001", "10001", "10001", "10001", "10001", "10001", "01110"],
    'S': ["01111", "10000", "10000", "01110", "00001", "00001", "11110"],
}
TITLE_WORD = "MORPHEUS"
TITLE_BITS = bytes(int(row, 2) for ch in TITLE_WORD for row in LETTERS[ch])   # 56 bytes
T_BLK, T_GAP, T_OFF, T_Y = 16, 16, 8, 205
T_PITCH = 5*T_BLK + T_GAP                                                     # 96
T_X0 = (W - (len(TITLE_WORD)*5*T_BLK + (len(TITLE_WORD)-1)*T_GAP)) // 2       # 164

def tw(s, sc, sp=0): return len(s)*(CW*sc + sp) - sp

# chips
CHIP_Y, CHIP_H = 476 + DY, 84
CHIP_W = (W - 120 - 40) // 3                       # 306
CHIP_X = [60 + i*(CHIP_W + 20) for i in range(3)]  # 60, 386, 712
SLOT_X, SLOT_Y = CHIP_X[1] + (CHIP_W - tw("slot a", 2))//2, CHIP_Y + 24
BATT_X = CHIP_X[2]
BLEV_X, BLEV_Y, BLEV_W, BLEV_H = BATT_X + 27, CHIP_Y + 32, 50, 20   # level fill inside the outline
BTXT_X, BTXT_Y = BATT_X + 104, CHIP_Y + 24
# mV at 0,10,...,100 % (rough Li-ion OCV curve; under load at boot it reads a bit low)
BATT_MV = [3400, 3680, 3740, 3780, 3820, 3870, 3930, 4000, 4080, 4180, 4330]
if DEV: BATT_MV = [3427, 3699, 3754, 3794, 3829, 3882, 3983, 4080, 4194, 4316, 4433]     # 2.2: this phone's own battery table (vendor_boot, 25 C, at rest; design/suggested/battery-table)

def batt_pct(mv):   # mirrors the lk code exactly
    if mv < 0 or mv <= BATT_MV[0]: return 0
    if mv >= BATT_MV[10]: return 100
    i = 0
    while mv >= BATT_MV[i+1]: i += 1
    return 10*i + (10*(mv - BATT_MV[i])) // (BATT_MV[i+1] - BATT_MV[i])

# menu, same style as the fastboot screen: x2 text, 48 px rows, name column + grey description column,
# sections = rule + spaced label. Selected row = bar in the group colour, white text. No dots.
ITEMS = ["Normal boot", "Recovery", "Fastboot", "Reboot", "Power off",   # BOOT OPTIONS
         "Fastboot variables", "View last kernel log", "Safe boot",
         "Download mode"]                                                  # EXPERIMENTAL
DESCS = ["start Android", "start recovery", "flash over USB", "restart the phone", "shut down",
         "soon", "soon", "soon", "soon"]
N_START = 5
SOON_MASK = 0x1E0            # items 5..8 greyed ("soon"): the cursor skips them
# MORPHEUS_STORAGE=1 (v19+): "External storage" as the first EXPERIMENTAL item. Its description and greyed state
# are set at run time by the SD code (card name + size, or greyed "none" without a card).
STORAGE = _os.environ.get('MORPHEUS_STORAGE', '0') == '1'
STORE = 5
if STORAGE:
    ITEMS.insert(STORE, "External storage")
    DESCS.insert(STORE, "none")
    SOON_MASK = 0x3E0
# MORPHEUS_MULTI=1 (v21+, needs MORPHEUS_STORAGE=1): "Select ROM" as the second BOOT OPTIONS item. The storage code
# fills in "start <ROM>" and "<n> installed" at run time.
MULTI = _os.environ.get('MORPHEUS_MULTI', '0') == '1'
ROMSEL = None
if MULTI:
    assert STORAGE, "MORPHEUS_MULTI needs MORPHEUS_STORAGE=1"
    ROMSEL = 1
    ITEMS.insert(ROMSEL, "Select ROM")
    DESCS.insert(ROMSEL, "not available")
    N_START, STORE, SOON_MASK = 6, 6, 0x7C0
I_RECOVERY, I_REBOOT, I_OFF = (2, 4, 5) if MULTI else (1, 3, 4)
# items the storage code runs (menu_open with the item number); the others are lk's own boot actions
C_ITEMS = (1 << ROMSEL | 1 << STORE) if MULTI else 1 << STORE
I_SLOTB = I_DEVT = I_RESTB = None
if DEV:
    assert MULTI, "MORPHEUS_DEV needs MORPHEUS_MULTI=1"
    I_SLOTB = 2
    ITEMS.insert(I_SLOTB, "Boot slot b once"); DESCS.insert(I_SLOTB, "start slot b one time")
    N_START, STORE = 7, 7
    I_RECOVERY, I_REBOOT, I_OFF = 3, 5, 6
    I_DEVT, I_RESTB = 8, 9
    ITEMS[I_DEVT:I_DEVT] = ["Developer tools", "Restore boot_a"]
    DESCS[I_DEVT:I_DEVT] = ["slots, ROM backups, flash", "copy boot_b over it"]
    SOON_MASK = 0x3C00 | 1 << STORE        # External storage greyed until the SD code finds a card
    C_ITEMS = 1 << ROMSEL | 1 << I_SLOTB | 1 << I_OFF | 1 << STORE | 1 << I_DEVT | 1 << I_RESTB
if DEV and getattr(_dev, "SLIM", False): DESCS = [""] * len(DESCS)       # fallback menu without descriptions
ROW_DY = 48
LABEL1_Y = 628 + DY
ITEM_Y = [LABEL1_Y + 54 + ROW_DY*i for i in range(N_START)]
RULE2_Y = ITEM_Y[-1] + ROW_DY + 34
LABEL2_Y = RULE2_Y + 28
ITEM_Y += [LABEL2_Y + 54 + ROW_DY*i for i in range(len(ITEMS) - N_START)]
MENU_END = ITEM_Y[-1] + ROW_DY + 34
BAR_X, BAR_W, BAR_DY, BAR_H = 60, W - 120, -6, ROW_DY
ITXT_X, ITXT_SC = 72, 2
DESC_X = 560                 # same column as the fastboot command descriptions
# actions: 0 normal, 1 recovery (mode 2), 2 fastboot (mode 0x63), 3 reboot, 4 power off
# boot log: what the LOG shows after a choice, held BOOT_HOLD_US before lk goes on
ACTS = ["Booting Android", "Booting recovery", "Entering fastboot mode", "Rebooting", "Powering off"]
if MULTI: ACTS.insert(ROMSEL, "")
if DEV: ACTS.insert(I_SLOTB, "")
S_AUTO = "No key pressed: auto boot"
BOOT_HOLD_US = 800000

# auto-boot timer (between the menu and LOG): text line + shrinking bar, redrawn by lk code
TMR_MS = 10000
TMR_Y = MENU_END + 30                                 # text line (x2)
TBAR_X, TBAR_Y, TBAR_W, TBAR_H = 72, TMR_Y + 54, W - 144, 28    # 2 px outline
TBIN = 6                                              # inner fill inset
TBIN_X, TBIN_Y, TBIN_W, TBIN_H = TBAR_X + TBIN, TBAR_Y + TBIN, TBAR_W - 2*TBIN, TBAR_H - 2*TBIN
TCLR_X, TCLR_Y, TCLR_W, TCLR_H = 60, TMR_Y, W - 120, TBAR_Y + TBAR_H - TMR_Y   # cleared before each redraw
S_TMR = "Booting in %ds . %s" if MULTI else "Booting in %ds . Normal boot"
TMR_STEP = 100               # the bar moves in 100 ms steps (10 redraws/s keeps the key loop quick)
S_TSTOP = "Auto boot stopped"
S_TCRASH = "Auto boot off: last boot crashed"

def tmr_bar(rem):   # inner bar width for `rem` ms left (mirrors the lk code: whole 100 ms steps)
    return TBIN_W*(rem // TMR_STEP) // (TMR_MS // TMR_STEP)

# log
LOG_RULE_Y = TBAR_Y + TBAR_H + 30
LOG_LABEL_Y = LOG_RULE_Y + 28
LOG_Y0, LOG_DY = LOG_LABEL_Y + 54, 48
LOG_TAG_X, LOG_MSG_X = 72, 72 + tw("[ OK ]", 2) + 20
TAGS = ["[ OK ]", "[WARN]", "[FAIL]", "[INFO]", "[ .. ]"]   # colour = OK + index; 4 = running (white)
T_OK, T_WARN, T_FAIL, T_INFO, T_RUN = range(5)

# static display lists: ('fill'|'box', colour, x, y, w, h) or ('text', colour, x, y, scale, spacing, str)
# HEADER is shared by every screen (title, slot and battery are drawn by code on top of it).
def subtitle(t, y=352 + DY):
    w = tw(t, 2, 10)
    return [('text', SUB, (W - w)//2, y, 2, 10, t),
            ('fill', FRAME, 60, y + 17, (W - w)//2 - 90, 3),
            ('fill', FRAME, (W + w)//2 + 30, y + 17, (W - w)//2 - 90, 3)]
LINE2 = getattr(_dev, "LINE2", "Vanguard-v1.2-Fenrir-X6833B-H894")
MODEL_CHIP = getattr(_dev, "MODEL_CHIP", "X6833B")
REL = _os.environ.get('MORPHEUS_REL', '')          # release number, 2.1 and up (build/build_rel.sh)
FIX22 = bool(REL) and tuple(int(x) for x in REL.split('.')) >= (2, 2) and _os.environ.get('MORPHEUS_DEV') != '1'      # fixes new in release 2.2 (sd/ovl_rel22/README.txt)
VER = ("Morpheus " + REL if REL else "Morpheus v1") + ("-dev" if DEV and not PUB else "")
HEADER = [
    ('text', LABEL, (W - tw(LINE2, 2))//2, 404 + DY, 2, 0, LINE2),
    *[('box', FRAME, x, CHIP_Y, CHIP_W, CHIP_H) for x in CHIP_X],
    ('text', ITEM, CHIP_X[0] + (CHIP_W - tw(MODEL_CHIP, 2))//2, CHIP_Y + 24, 2, 0, MODEL_CHIP),
    ('box', ITEM, BATT_X + 22, CHIP_Y + 27, 60, 30),
    ('fill', ITEM, BATT_X + 82, CHIP_Y + 36, 5, 12),
    ('fill', FRAME, 60, 600 + DY, W - 120, 3),
    ('fill', FRAME, 60, FOOT_RULE_Y, W - 120, 2),
    ('text', RED if DEV and not PUB else TITLE, W - 72 - tw(VER, 2), FOOT_Y, 2, 0, VER),
]
HELP = "VOL: navigate   POWER: select"
MAIN = [
    *subtitle("BOOT MANAGER"),
    ('text', LABEL, 72, LABEL1_Y, 2, 6, "BOOT OPTIONS"),
    ('fill', FRAME, 60, RULE2_Y, W - 120, 3),
    ('text', LABEL, 72, LABEL2_Y, 2, 6, "EXPERIMENTAL"),
    ('fill', FRAME, 60, MENU_END, W - 120, 3),
    ('fill', FRAME, 60, LOG_RULE_Y, W - 120, 3),
    ('text', LABEL, 72, LOG_LABEL_Y, 2, 6, "LOG"),
    ('text', LABEL, 72, FOOT_Y, 2, 0, HELP),
]

# fastboot screen (drawn when lk enters fastboot mode): DEVICE = live values from lk's variable list
# serialno is left off the screen on purpose: read it with `fastboot devices`
# max-download-size / max-fetch-size hidden too
FB_VARS = ["product", "current-slot", "secure", "unlocked"]
FB_VAR_X, FB_VAR_Y0, FB_DY = 72, 682 + DY, 48
FB_VAL_X = 72 + tw("max-download-size", 2) + 40        # 452 (kept from v13)
_cy = FB_VAR_Y0 + FB_DY*len(FB_VARS) + 34                # rule under DEVICE
FB_CMDS = [("flash <part> <file>", "write a partition"),
           ("fetch <part> <file>", "read a partition"),
           ("boot <boot.img>", "one-time RAM boot"),
           ("getvar all", "list all variables"),
           ("reboot", "restart to Android"),
           ("reboot recovery", "restart to recovery"),
           ("continue", "boot the active slot")]
if DEV and getattr(_dev, "SLIM", False): FB_CMDS = []        # small lks: the storage code draws the real fastboot screen, this list is only the fallback
FB_DESC_X = 560
_sy = _cy + 28 + 54 + FB_DY*len(FB_CMDS) + 34            # rule under COMMANDS
# live fastboot LOG: one line per command, tag "[ .. ]" while it runs, then [ OK ] / [FAIL] when lk answers;
# a FAIL adds a red line with lk's reason. When full it scrolls up a line. lk keeps no state: a slot is in
# use when the pixel at (LOG_TAG_X + PROBE_DX, y + PROBE_DY) (inside the '[' of its tag) is not background.
FB_LOG_Y0 = _sy + 82
FB_LOG_N = (FOOT_RULE_Y - 16 - FB_LOG_Y0) // LOG_DY
FB_MSG_MAX = (W - 60 - LOG_MSG_X) // (2*CW)                 # characters of a command shown
S_FBWAIT = "Waiting for commands over USB"
FB = [
    *subtitle("FASTBOOT MODE"),
    ('text', LABEL, 72, 628 + DY, 2, 6, "DEVICE"),
    ('fill', FRAME, 60, _cy, W - 120, 3),
    ('text', LABEL, 72, _cy + 28, 2, 6, "FASTBOOT COMMANDS"),
    *[e for i, (c, d) in enumerate(FB_CMDS) for e in (
        ('text', ITEM, 72, _cy + 82 + FB_DY*i, 2, 0, c),
        ('text', LABEL, FB_DESC_X, _cy + 82 + FB_DY*i, 2, 0, d))],
    ('fill', FRAME, 60, _sy, W - 120, 3),
    ('text', LABEL, 72, _sy + 28, 2, 6, "LOG"),
    ('text', INFO, LOG_TAG_X, FB_LOG_Y0, 2, 0, "[INFO]"),
    ('text', ITEM, LOG_MSG_X, FB_LOG_Y0, 2, 0, S_FBWAIT),
    ('text', LABEL, 72, FOOT_Y, 2, 0, "Exit: fastboot reboot"),
]

def encode_static(lst):
    """Display list bytes (2-byte aligned records; op 1 fill, 2 box, 3 text, 0 end)."""
    out = bytearray()
    for e in lst:
        if e[0] in ('fill', 'box'):
            op, c, x, y, w, h = e
            out += bytes([1 if op == 'fill' else 2, c]) + b''.join(v.to_bytes(2, 'little') for v in (x, y, w, h))
        else:
            _, c, x, y, sc, sp, s = e
            out += bytes([3, c]) + x.to_bytes(2, 'little') + y.to_bytes(2, 'little') + bytes([sc, sp]) + s.encode() + b'\0'
            if len(out) & 1: out += b'\0'
    return bytes(out + b'\0\0')

# log/text strings used by the lk code (the preview uses the same ones)
S_REASON = "Boot reason: %s"
S_NOCRASH, S_CRASHED = "Last crash: none found", "Last crash: previous boot"
S_UNKCMD = "unknown command"      # same text lk sends; 0x8dde8 in lk (the builder checks)
S_NOREPLY = "unknown reason"      # lk's reply when a handler did not answer; 0x8ddc0

def font_glyph(ch):   # glyph as CH rows of CW bools (shared by the builder and the preview)
    import os, re
    here = os.path.dirname(os.path.abspath(__file__))
    if FONT_KIND == 'lk8x16':
        # lk's font from the device's stock Fenrir lk (MORPHEUS_BASE, default base/<device>-fenrir.bin)
        base = os.environ.get('MORPHEUS_BASE') or os.path.join(here, '..', 'base', _dev.NAME + '-fenrir.bin')
        lk = open(base, 'rb').read()[_dev.LK_OFF:]
        g = lk[LKFONT + 16*ord(ch):LKFONT + 16*ord(ch) + 16]
        return [[g[r] >> (7 - c) & 1 for c in range(8)] for r in range(16)]
    t = open(os.path.join(here, '..', 'fonts', 'font_10x18.h')).read()
    px = []
    for b in [int(x, 16) for x in re.findall(r'0x[0-9a-fA-F]+', t.split('.rundata')[1])]:
        if b == 0: break
        px += [1 if b & 0x80 else 0] * (b & 0x7f)
    g = ord(ch) - 32
    return [[px[r*960 + g*10 + c] for c in range(10)] for r in range(18)]
_br = font_glyph('[')
PROBE_DY, PROBE_DX = next((2*r + 1, 2*c + 1) for r in range(CH//2, CH) for c in range(CW) if _br[r][c])   # x2 text

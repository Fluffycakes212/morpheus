# Morpheus v15: replaces the v6 boot menu look in the v11 image (v11 = v6 menu + fastboot boot + fetch).
# Usage: build_morpheus.py <v11.bin> <out.bin>
#
# Same hook and behaviour as v6 (b 0x400 at 0xa6c8, charger rule, POWER selects) plus a 10 s auto-boot
# timer (lk ms clock 0xd794; any key stops it; never started after a crash boot) and a live fastboot LOG.
# Screen per docs/DESIGN.md (layout data in build/morpheus_layout.py). Space used (all audited free on v11):
#   A  lk+0x400..0xd00   main logic (overwrites the v6 menu code; only the hook references it)
#   B  lk+0x8c900..0x8d000 drawing primitives, fastboot screen + log hooks (cave3 after fetch, executable)
#   C  lk+0xe44..0xff0  fastboot log core (cave1 tail after fastboot boot, executable; v13 kept data here)
#   D  lk+0x2120..0x2400 data: display list, title bitmap, palette, strings (cave2 after the font)
#   D3 lk+0xc0b60..0xc1000 data overflow (zero padding at the end of rodata; nothing references it)
# Fastboot screen: 0x57cc `bl 0x1cf7c` (logo) -> fbs_h1 and 0x5c34 `bl 0x5088` -> fbs_h2 both draw it;
# fbs_h1 falls back to the logo when there is no display.
# Fastboot LOG hooks: 0x549c `blr x8` (command handler call) -> fbl_cmd, okay's `b ack` 0x504c -> fbl_okay,
# fail's `bl ack` 0x5020 -> fbl_failh, unknown command printf 0x53fc -> fbl_unk. The log keeps no state in
# RAM: the framebuffer is the state (see morpheus_layout FB_LOG_*).
# The v6 font at lk+0x1880 is reused. fbb (0xd00..0xe43) and fetch (0x8c5bc..0x8c8ff) are untouched.
import sys, os, re, hashlib, keystone, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import morpheus_layout as L
import device as DV                       # the device file (build/devices/<MORPHEUS_DEVICE>/device.py)
from device import mov64

SRC, DST = sys.argv[1], sys.argv[2]
SRC_SHA = DV.IN_MORPHEUS                 # v11-fetch
LK_OFF, LK_SIZE = DV.LK_OFF, DV.LK_SIZE
A, A_END = DV.MORPHEUS_A
# MORPHEUS_B: one (start, end) range, or a list of ranges (small lks: chunk B is cut at function boundaries that
# cannot fall through and the pieces are packed first-fit; calls between pieces become absolute branches)
B_RANGES = [DV.MORPHEUS_B] if isinstance(DV.MORPHEUS_B[0], int) else list(DV.MORPHEUS_B)
B, B_END = B_RANGES[0]
D, D_END = DV.MORPHEUS_D
C, C_END = DV.MORPHEUS_C                  # v13 used it for data; now code
D3, D3_END = DV.MORPHEUS_D3               # zero padding at the end of rodata; no refs
FB_HOOK1, FB_LOGO = DV.HOOK_FB_LOGO, DV.FB_LOGO     # fastboot entry: `bl show_fastboot_logo` -> fbs_h1
FB_HOOK2, FB_START = DV.HOOK_FB_START, DV.FB_START  # after all variables are published: `bl fastboot_init` -> fbs_h2
VARLIST = DV.FB_VARLIST                  # fastboot variable list head: node {next, name, value}
STRCMP = DV.STRCMP
FONT = DV.FONT10
CURTIME = DV.CURTIME                     # lk ms clock (u32)
MEMCPY = DV.MEMCPY; PRINTF = DV.PRINTF
FB_STATE = DV.FB_STATE                   # fastboot state: 1 = command running, no reply yet
FB_ACK = DV.FB_ACK                       # ack(code "OKAY"/"FAIL", reason): sends the reply
H_CMD, H_OKAY, H_FAIL, H_UNK = DV.H_CMD, DV.H_OKAY, DV.H_FAIL, DV.H_UNK
S_LK_UNKCMD, S_LK_NOREPLY = DV.S_LK_UNKCMD, DV.S_LK_NOREPLY

DETECT_KEY=DV.DETECT_KEY; UDELAY=DV.UDELAY; WDT_KICK=DV.WDT_KICK; V_INIT=DV.V_INIT
RET_SETMODE=DV.RET_SETMODE; HOOK=DV.HOOK_MENU
BOOT_REASON=DV.BOOT_REASON; CHG_CHECK=DV.CHG_CHECK; NORMAL_BR_TABLE=DV.NORMAL_BR_TABLE
GET_SUFFIX=DV.GET_SUFFIX; GET_VBAT=DV.GET_VBAT; WDT_STATUS=DV.WDT_STATUS; EXP_TYPE=DV.EXP_TYPE
EXP_TBL=DV.EXP_TBL; HW_TBL=DV.HW_TBL; BR_TBL=DV.BR_TBL
SNPRINTF=DV.SNPRINTF; STRLEN=DV.STRLEN; SETCOLOR=DV.SETCOLOR; DISP_UPDATE=DV.DISP_UPDATE; HALT=DV.HALT
VBASE=DV.pg(DV.VIDEO_CTX)                 # video globals page: ctx, fb, fg, bg
assert all(DV.pg(a) == VBASE for a in (DV.VIDEO_FB, DV.VIDEO_FG, DV.VIDEO_BG))
NI = len(L.ITEMS)
def pg(a): return a & ~0xfff
def lo(a): return a & 0xfff

# ---------------- data (cave2) ----------------
data_items = [
    ("d_hdr",   L.encode_static(L.HEADER)),
    ("d_main",  L.encode_static(L.MAIN)),
    ("d_fb",    L.encode_static(L.FB)),
    ("s_fbvars", b"".join(n.encode() + b"\0" for n in L.FB_VARS) + b"\0"),   # empty name ends the list
    ("s_dash",  b"-\0"),
    ("d_title", L.TITLE_BITS),
    ("d_itemy", b''.join(y.to_bytes(2, 'little') for y in L.ITEM_Y)),
    ("d_batt",  b''.join(v.to_bytes(2, 'little') for v in L.BATT_MV)),
    ("d_pal",   bytes(c for rgb in L.PAL for c in rgb)),
    ("s_items", b"\0".join(s.encode() for s in L.ITEMS) + b"\0"),
    ("s_descs", b"\0".join(s.encode() for s in L.DESCS) + b"\0"),
    ("s_acts",  b"\0".join(s.encode() for s in L.ACTS) + b"\0"),
    ("s_auto",  L.S_AUTO.encode() + b"\0"),
    ("s_tags",  b"".join(t.encode() + b"\0" for t in L.TAGS)),
    ("s_q",     b"?\0"),
    ("s_qv",    b"?V\0"),
    ("s_reboot", b"reboot\0"),
    ("s_fslotc", b"slot %s\0"),
    ("s_fbv",   b"%d.%02dV %d\0"),          # "%" appended by code (no %% reliance)
    ("s_freason", L.S_REASON.encode() + b"\0"),
    ("s_nocrash", L.S_NOCRASH.encode() + b"\0"),
    ("s_crashed", L.S_CRASHED.encode() + b"\0"),
    ("s_tmr",   L.S_TMR.encode() + b"\0"),
    ("s_tstop", L.S_TSTOP.encode() + b"\0"),
    ("s_tcrash", L.S_TCRASH.encode() + b"\0"),
]
# first fit: cave2, then the rodata end padding
FONT_END = FONT + 96*23                   # end of the v6 font_10x18
D0 = FONT if L.FONT_KIND == 'lk8x16' else D      # font8: the old font bytes are free (zeroed below)
REGIONS = [[D0, DV.MORPHEUS_D_STORAGE_END if L.STORAGE else D_END, bytearray()], [D3, D3_END, bytearray()]]
Dd = {}
for name, blob in data_items:
    for base, end, buf in REGIONS:
        pad = len(buf) & 1                     # halfword tables stay aligned
        if base + len(buf) + pad + len(blob) <= end:
            buf += bytes(pad); Dd[name] = base + len(buf); buf += blob; break
    else:
        raise SystemExit("no room for " + name)
assert all(len(t) == 6 for t in L.TAGS) and L.OK + L.T_RUN == L.WHITE

# x28 block (on the stack): screen + state
B_FB, B_W, B_H, B_BPP, B_STRIDE, B_FG, B_BGC = 0, 8, 12, 16, 20, 24, 28
B_CRASH, B_MV, B_PCT, B_REASON, B_EXP, B_STAT = 32, 36, 40, 48, 56, 60
B_PAL, B_SLOT, B_BATT, B_SUF, B_BUF = 64, 128, 140, 160, 168      # pal 16x4; buf 80 -> 248
FRAME = 0x160                                                       # 0x60 saved regs + 0x100 block
# storage builds (MORPHEUS_STORAGE=1): run-time SOON mask + item 5 description pointer (set by the SD code)
B_SOON, B_DESC5 = 256, 264
if L.STORAGE:
    FRAME = 0x180
B_ROMN = 0
if L.MULTI:     # description pointer per item (0 = the fixed text), then the active ROM's name
    B_DESC5, B_ROMN = None, 264 + 8*len(L.ITEMS)
    FRAME = (0x60 + B_ROMN + 8 + 15) & ~15
    if L.DEV:   # + the new C menu's result (u32 at B_ROMN + 8): 0x100 | boot mode, 0 = not run
        B_ACT = B_ROMN + 8
        FRAME = (0x60 + B_ACT + 8 + 15) & ~15
SOONLD = f"ldr  w9, [x28, #{B_SOON}]" if L.STORAGE else f"mov  w9, #{L.SOON_MASK:#x}"
# hook sites the SD builder (build/add_sdcard.py) turns into calls: a `nop` after these exact instructions
HK_PROBE_SIG = (f"str  xzr, [x28, #{B_DESC5}]", "mov  x0, x28", "nop")
HK_OPEN_SIG = ("mov  x0, x28", "mov  x1, #0x5354", "nop")
HK_EARLY_SIG = ()
if L.MULTI:
    HK_PROBE_SIG = (f"mov  w1, #{8*len(L.ITEMS)}", "mov  x0, x28", "nop")
    HK_OPEN_SIG = ("mov  x0, x28", "mov  w1, w21", "nop")
    HK_EARLY_SIG = ("add  x28, sp, #0x60", "mov  x0, x28", "nop")

# developer build: the new fastboot screen (storage code, dev.c) gets the screen draw and every LOG event first;
# the `nop`s become `bl dev_fbs` / `bl dev_fbl` (build/add_sdcard.py); w0 = 1 back = done, the asm draws nothing
FBS_DEV = FBL_DEV = ""
HK_FBS_SIG = ("mov  x29, sp", "mov  x9, #0x4642", "nop")
HK_FBL_SIG = ("stp  x2, x3, [sp, #32]", "mov  x9, #0x464c", "nop")
if L.DEV:
    FBS_DEV = """    stp  x29, x30, [sp, #-0x10]!
    mov  x29, sp
    mov  x9, #0x4642
    nop
    ldp  x29, x30, [sp], #0x10
    cbz  w0, lbl_fbsa
    ret
lbl_fbsa:
"""
    FBL_DEV = """    stp  x29, x30, [sp, #-0x30]!
    mov  x29, sp
    stp  x0, x1, [sp, #16]
    stp  x2, x3, [sp, #32]
    mov  x9, #0x464c
    nop
    mov  w9, w0
    ldp  x0, x1, [sp, #16]
    ldp  x2, x3, [sp, #32]
    ldp  x29, x30, [sp], #0x30
    cbz  w9, lbl_fbla
    ret
lbl_fbla:
"""

def ld(reg, name):   # address of a data label (keystone mis-encodes `adr` to an absolute address)
    a = Dd[name]
    return f"adrp {reg}, {pg(a):#x}\n    add  {reg}, {reg}, #{lo(a):#x}"

# text glyph loop: the AOSP 10x18 bit-packed font in cave2, or lk's own 8x16 font (variant font8)
TEXT_10x18 = r'''lbl_tch:
    ldrb w9, [x19], #1
    cbz  w9, lbl_tdone
    sub  w9, w9, #32
    cmp  w9, #95
    b.hi lbl_tadv
    adrp x24, %(fpg)s
    add  x24, x24, #%(flo)s
    mov  w10, #23
    umaddl x24, w9, w10, x24
    mov  w25, #0
lbl_trow:
    mov  w27, #0
lbl_tbit:
    mov  w9, #10
    madd w10, w25, w9, w27
    lsr  w11, w10, #3
    ldrb w11, [x24, w11, uxtw]
    and  w12, w10, #7
    mov  w13, #7
    sub  w12, w13, w12
    lsr  w11, w11, w12
    tbz  w11, #0, lbl_tskip
    mul  w0, w27, w22
    add  w0, w0, w20
    mul  w1, w25, w22
    add  w1, w1, w21
    mov  w2, w22
    mov  w3, w22
    mov  w4, w23
    bl   fill
lbl_tskip:
    add  w27, w27, #1
    cmp  w27, #10
    b.lo lbl_tbit
    add  w25, w25, #1
    cmp  w25, #18
    b.lo lbl_trow
lbl_tadv:
    mov  w9, #10
    madd w20, w9, w22, w20
    add  w20, w20, w26
    b    lbl_tch
'''
TEXT_LK = r'''lbl_tch:
    ldrb w9, [x19], #1
    cbz  w9, lbl_tdone
    adrp x24, %(fpg)s
    add  x24, x24, #%(flo)s
    add  x24, x24, x9, lsl #4
    mov  w25, #0
lbl_trow:
    mov  w27, #0
lbl_tbit:
    ldrb w11, [x24, w25, uxtw]
    mov  w13, #7
    sub  w12, w13, w27
    lsr  w11, w11, w12
    tbz  w11, #0, lbl_tskip
    mul  w0, w27, w22
    add  w0, w0, w20
    mul  w1, w25, w22
    add  w1, w1, w21
    mov  w2, w22
    mov  w3, w22
    mov  w4, w23
    bl   fill
lbl_tskip:
    add  w27, w27, #1
    cmp  w27, #8
    b.lo lbl_tbit
    add  w25, w25, #1
    cmp  w25, #16
    b.lo lbl_trow
    mov  w9, #8
    madd w20, w9, w22, w20
    add  w20, w20, w26
    b    lbl_tch
'''
TEXT_LOOP = (TEXT_LK if L.FONT_KIND == 'lk8x16' else TEXT_10x18) % dict(
    fpg=hex(pg(L.LKFONT if L.FONT_KIND == 'lk8x16' else FONT)), flo=hex(lo(L.LKFONT if L.FONT_KIND == 'lk8x16' else FONT)))

# ---------------- chunk B: primitives (cave3) ----------------
# fill(x,y,w,h,ci) leaf, clips right/bottom; box(x,y,w,h,ci) 2 px outline;
# text(x,y,str,scale,ci,spacing) -> w0 end x, x1 past the NUL; title(); dlist(x0)
def make_b(G):
  HDR_TAIL = ("    bl   text\n    ldp  x29, x30, [sp], #0x20\n    mov  x0, x28\n    nop\n" if L.DEV else
              "    ldp  x29, x30, [sp], #0x20\n    b    text\n")
  return f"""
fill:
    add  x9, x28, #{B_PAL}
    ldr  w4, [x9, w4, uxtw #2]
    ldr  w9, [x28, #{B_W}]
    add  w10, w0, w2
    cmp  w10, w9
    b.le lbl_f1
    sub  w2, w9, w0
lbl_f1:
    ldr  w9, [x28, #{B_H}]
    add  w10, w1, w3
    cmp  w10, w9
    b.le lbl_f2
    sub  w3, w9, w1
lbl_f2:
    cmp  w2, #0
    b.le lbl_fret
    cmp  w3, #0
    b.le lbl_fret
    ldr  x11, [x28, #{B_FB}]
    ldr  w12, [x28, #{B_BPP}]
    ldr  w13, [x28, #{B_STRIDE}]
    mul  w14, w1, w13
    add  x11, x11, w14, uxtw
    mul  w14, w0, w12
    add  x11, x11, w14, uxtw
lbl_frow:
    mov  x15, x11
    mov  w16, w2
lbl_fpx:
    cmp  w12, #2
    b.eq lbl_fh
    cmp  w12, #3
    b.eq lbl_f3
    str  w4, [x15], #4
    b    lbl_fnx
lbl_fh:
    strh w4, [x15], #2
    b    lbl_fnx
lbl_f3:
    strb w4, [x15]
    lsr  w17, w4, #8
    strb w17, [x15, #1]
    lsr  w17, w4, #16
    strb w17, [x15, #2]
    add  x15, x15, #3
lbl_fnx:
    subs w16, w16, #1
    b.ne lbl_fpx
    add  x11, x11, w13, uxtw
    subs w3, w3, #1
    b.ne lbl_frow
lbl_fret:
    ret

box:
    stp  x29, x30, [sp, #-0x40]!
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    str  x23, [sp, #48]
    mov  w19, w0
    mov  w20, w1
    mov  w21, w2
    mov  w22, w3
    mov  w23, w4
    mov  w3, #2
    bl   fill
    mov  w0, w19
    add  w1, w20, w22
    sub  w1, w1, #2
    mov  w2, w21
    mov  w3, #2
    mov  w4, w23
    bl   fill
    mov  w0, w19
    mov  w1, w20
    mov  w2, #2
    mov  w3, w22
    mov  w4, w23
    bl   fill
    add  w0, w19, w21
    sub  w0, w0, #2
    mov  w1, w20
    mov  w2, #2
    mov  w3, w22
    mov  w4, w23
    bl   fill
    ldr  x23, [sp, #48]
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #0x40
    ret

text:
    stp  x29, x30, [sp, #-0x60]!
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    stp  x25, x26, [sp, #64]
    str  x27, [sp, #80]
    mov  x19, x2
    mov  w20, w0
    mov  w21, w1
    mov  w22, w3
    mov  w23, w4
    mov  w26, w5
{TEXT_LOOP}lbl_tdone:
    mov  w0, w20
    mov  x1, x19
    ldr  x27, [sp, #80]
    ldp  x25, x26, [sp, #64]
    ldp  x23, x24, [sp, #48]
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #0x60
    ret

title:
    stp  x29, x30, [sp, #-0x50]!
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    str  x25, [sp, #64]
    mov  w19, #0
lbl_tipass:
    {ld('x20', 'd_title')}
    mov  w21, #0
lbl_tibyte:
    ldrb w22, [x20, w21, uxtw]
    mov  w9, #7
    udiv w23, w21, w9
    msub w24, w23, w9, w21
    mov  w25, #0
lbl_ticol:
    mov  w9, #4
    sub  w9, w9, w25
    lsr  w9, w22, w9
    tbz  w9, #0, lbl_tinext
    mov  w9, #{L.T_PITCH}
    mul  w0, w23, w9
    add  w0, w0, w25, lsl #4
    add  w0, w0, #{L.T_X0}
    lsl  w1, w24, #4
    add  w1, w1, #{L.T_Y}
    cbnz w19, lbl_tiface
    add  w0, w0, #{L.T_OFF}
    add  w1, w1, #{L.T_OFF}
lbl_tiface:
    mov  w2, #{L.T_BLK}
    mov  w3, #{L.T_BLK}
    mov  w9, #{L.DEPTH}
    sub  w4, w9, w19
    bl   fill
lbl_tinext:
    add  w25, w25, #1
    cmp  w25, #5
    b.lo lbl_ticol
    add  w21, w21, #1
    cmp  w21, #{len(L.TITLE_BITS)}
    b.lo lbl_tibyte
    add  w19, w19, #1
    cmp  w19, #2
    b.lo lbl_tipass
    ldr  x25, [sp, #64]
    ldp  x23, x24, [sp, #48]
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #0x50
    ret

dlist:
    stp  x29, x30, [sp, #-0x20]!
    mov  x29, sp
    str  x19, [sp, #16]
    mov  x19, x0
lbl_dl:
    ldrb w9, [x19]
    cbz  w9, lbl_dlend
    ldrb w4, [x19, #1]
    ldrh w0, [x19, #2]
    ldrh w1, [x19, #4]
    cmp  w9, #3
    b.eq lbl_dltext
    ldrh w2, [x19, #6]
    ldrh w3, [x19, #8]
    add  x19, x19, #10
    cmp  w9, #1
    b.ne lbl_dlbox
    bl   fill
    b    lbl_dl
lbl_dlbox:
    bl   box
    b    lbl_dl
lbl_dltext:
    ldrb w3, [x19, #6]
    ldrb w5, [x19, #7]
    add  x2, x19, #8
    bl   text
    add  x19, x1, #1
    lsr  x19, x19, #1
    lsl  x19, x19, #1
    b    lbl_dl
lbl_dlend:
    ldr  x19, [sp, #16]
    ldp  x29, x30, [sp], #0x20
    ret

flush:
    mov  w0, #0
    mov  w1, #0
    ldp  w2, w3, [x28, #{B_W}]
    b    {DISP_UPDATE:#x}

grestore:
    adrp x8, {VBASE:#x}
    ldr  w0, [x28, #{B_FG}]
    str  w0, [x8, #{lo(DV.VIDEO_FG):#x}]
    ldr  w0, [x28, #{B_BGC}]
    str  w0, [x8, #{lo(DV.VIDEO_BG):#x}]
    ret

// gsetup: x28 block <- display geometry, saved fg/bg, native palette. w0 = 0 if no display.
gsetup:
    stp  x29, x30, [sp, #-0x20]!
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    bl   {V_INIT:#x}
    adrp x8, {VBASE:#x}
    ldr  x9, [x8, #{lo(DV.VIDEO_CTX):#x}]
    mov  w0, #0
    cbz  x9, lbl_gsret
    ldr  x10, [x8, #{lo(DV.VIDEO_FB):#x}]
    cbz  x10, lbl_gsret
    str  x10, [x28, #{B_FB}]
    ldp  w11, w12, [x9, #0x14]
    stp  w11, w12, [x28, #{B_W}]
    ldr  w13, [x9, #0x10]
    str  w13, [x28, #{B_BPP}]
    mul  w14, w11, w13
    str  w14, [x28, #{B_STRIDE}]
    ldr  w0, [x8, #{lo(DV.VIDEO_FG):#x}]
    str  w0, [x28, #{B_FG}]
    ldr  w0, [x8, #{lo(DV.VIDEO_BG):#x}]
    str  w0, [x28, #{B_BGC}]
    {ld('x19', 'd_pal')}
    mov  w20, #0
lbl_pal:
    ldrb w0, [x19]
    ldrb w1, [x19, #1]
    ldrb w2, [x19, #2]
    bl   {SETCOLOR:#x}
    adrp x8, {VBASE:#x}
    ldr  w0, [x8, #{lo(DV.VIDEO_FG):#x}]
    ldr  w9, [x28, #{B_BPP}]
    cmp  w9, #4
    b.ne lbl_pal2
    orr  w0, w0, #0xff000000
lbl_pal2:
    add  x9, x28, #{B_PAL}
    str  w0, [x9, w20, uxtw #2]
    add  x19, x19, #3
    add  w20, w20, #1
    cmp  w20, #{len(L.PAL)}
    b.lo lbl_pal
    mov  w0, #1
lbl_gsret:
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #0x20
    ret

// header: clear screen, shared header list, 3D title, slot + battery chips (needs info first)
header:
    stp  x29, x30, [sp, #-0x20]!
    mov  x29, sp
    mov  w0, #0
    mov  w1, #0
    ldp  w2, w3, [x28, #{B_W}]
    mov  w4, #{L.BG}
    bl   fill
    {ld('x0', 'd_hdr')}
    bl   dlist
    bl   title
    mov  w0, #{L.SLOT_X}
    mov  w1, #{L.SLOT_Y}
    add  x2, x28, #{B_SLOT}
    mov  w3, #2
    mov  w4, #{L.ITEM}
    mov  w5, #0
    bl   text
    ldr  w9, [x28, #{B_MV}]
    tbnz w9, #31, lbl_hbt
    ldr  w9, [x28, #{B_PCT}]
    mov  w4, #{L.BATT}
    cmp  w9, #30
    b.gt lbl_hbc
    mov  w4, #{L.WARN}
    cmp  w9, #15
    b.gt lbl_hbc
    mov  w4, #{L.FAIL}
lbl_hbc:
    mov  w10, #{L.BLEV_W}
    mul  w2, w9, w10
    mov  w10, #100
    udiv w2, w2, w10
    mov  w0, #{L.BLEV_X}
    mov  w1, #{L.BLEV_Y}
    mov  w3, #{L.BLEV_H}
    bl   fill
lbl_hbt:
    mov  w0, #{L.BTXT_X}
    mov  w1, #{L.BTXT_Y}
    add  x2, x28, #{B_BATT}
    mov  w3, #2
    mov  w4, #{L.ITEM}
    mov  w5, #0
{HDR_TAIL}
// ---------- fastboot screen ----------
fbs_h1:
    stp  x29, x30, [sp, #-0x10]!
    mov  x29, sp
    bl   fbs
    ldp  x29, x30, [sp], #0x10
    cbz  w0, lbl_logo
    ret
lbl_logo:
    b    {FB_LOGO:#x}

fbs_h2:
    stp  x29, x30, [sp, #-0x20]!
    mov  x29, sp
    stp  x0, x1, [sp, #16]
    bl   fbs
    ldp  x0, x1, [sp, #16]
    ldp  x29, x30, [sp], #0x20
    b    {FB_START:#x}

// fbs: draw the fastboot screen; w0 = 1 drawn, 0 no display
fbs:
{FBS_DEV}    sub  sp, sp, #{FRAME:#x}
    stp  x29, x30, [sp]
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    stp  x25, x26, [sp, #64]
    stp  x27, x28, [sp, #80]
    add  x28, sp, #0x60
    bl   gsetup
    cbz  w0, lbl_fbsret
    bl   {G['info']:#x}
    bl   header
    {ld('x0', 'd_fb')}
    bl   dlist
    {ld('x19', 's_fbvars')}
    mov  w20, #{L.FB_VAR_Y0}
lbl_fv:
    ldrb w9, [x19]
    cbz  w9, lbl_fvend
    mov  w0, #{L.FB_VAR_X}
    mov  w1, w20
    mov  x2, x19
    mov  w3, #2
    mov  w4, #{L.LABEL}
    mov  w5, #0
    bl   text
    mov  x21, x1
    adrp x9, {pg(VARLIST):#x}
    ldr  x22, [x9, #{lo(VARLIST):#x}]
lbl_fvl:
    {ld('x2', 's_dash')}
    cbz  x22, lbl_fvdraw
    ldr  x0, [x22, #8]
    mov  x1, x19
    bl   {STRCMP:#x}
    cbz  w0, lbl_fvhit
    ldr  x22, [x22]
    b    lbl_fvl
lbl_fvhit:
    ldr  x2, [x22, #16]
lbl_fvdraw:
    mov  w0, #{L.FB_VAL_X}
    mov  w1, w20
    mov  w3, #2
    mov  w4, #{L.ITEM}
    mov  w5, #0
    bl   text
    mov  x19, x21
    add  w20, w20, #{L.FB_DY}
    b    lbl_fv
lbl_fvend:
    bl   flush
    bl   grestore
    mov  w0, #1
lbl_fbsret:
    ldp  x27, x28, [sp, #80]
    ldp  x25, x26, [sp, #64]
    ldp  x23, x24, [sp, #48]
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp]
    add  sp, sp, #{FRAME:#x}
    ret

// ---------- fastboot LOG hooks (core: fbl in chunk C) ----------
// fbl_cmd replaces `blr x8` (handler call) in the command loop; x20 = the command text
fbl_cmd:
    stp  x29, x30, [sp, #-0x30]!
    mov  x29, sp
    stp  x0, x1, [sp, #16]
    stp  x2, x8, [sp, #32]
    mov  w0, #-1
    mov  w1, #{L.T_RUN}
    mov  x2, x20
    mov  w3, #{L.ITEM}
    bl   {G['fbl']:#x}
    ldp  x0, x1, [sp, #16]
    ldp  x2, x8, [sp, #32]
    blr  x8
    adrp x9, {pg(FB_STATE):#x}
    ldr  w9, [x9, #{lo(FB_STATE):#x}]
    cmp  w9, #1
    b.ne lbl_fcr
    adrp x0, {pg(S_LK_NOREPLY):#x}
    add  x0, x0, #{lo(S_LK_NOREPLY):#x}
    bl   {G['fbl_fail']:#x}
lbl_fcr:
    ldp  x29, x30, [sp], #0x30
    ret


// fbl_tag(slot w0, tag w1): clear the tag cell, draw the tag in its colour
fbl_tag:
    stp  x29, x30, [sp, #-0x20]!
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    mov  w9, #{L.LOG_DY}
    mov  w10, #{LY}
    madd w19, w0, w9, w10
    mov  w20, w1
    mov  w0, #{L.LOG_TAG_X}
    mov  w1, w19
    mov  w2, #{L.tw('[ OK ]', 2)}
    mov  w3, #{2*L.CH}
    mov  w4, #{L.BG}
    bl   {G['fill']:#x}
    {ld('x2', 's_tags')}
    mov  w9, #7
    umaddl x2, w20, w9, x2
    mov  w0, #{L.LOG_TAG_X}
    mov  w1, w19
    mov  w3, #2
    add  w4, w20, #{L.OK}
    mov  w5, #0
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #0x20
    b    {G['text']:#x}
"""

# ---------------- chunk C: fastboot LOG core (cave1 tail) ----------------
# fbl(retag w0, new tag w1, msg x2, msg colour w3); w0/w1 < 0 = skip. The framebuffer is the state:
# slot i is used when the probe pixel inside its tag's '[' is not background (32 bpp only, else no log).
LY = L.FB_LOG_Y0
def make_c(G):
  return f"""
fbl:
{FBL_DEV}    sub  sp, sp, #{FRAME:#x}
    stp  x29, x30, [sp]
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    stp  x25, x26, [sp, #64]
    stp  x27, x28, [sp, #80]
    add  x28, sp, #0x60
    mov  w23, w0
    mov  w24, w1
    mov  x25, x2
    mov  w26, w3
    cbnz x25, lbl_fbm
    {ld('x25', 's_q')}
lbl_fbm:
    bl   {G['gsetup']:#x}
    cbz  w0, lbl_fbret
    ldr  w9, [x28, #{B_BPP}]
    cmp  w9, #4
    b.ne lbl_fbgr
    ldr  x20, [x28, #{B_FB}]
    ldr  w21, [x28, #{B_STRIDE}]
    ldr  w22, [x28, #{B_PAL}]
    mov  w19, #0
lbl_fbp:
    mov  w9, #{L.LOG_DY}
    mov  w10, #{LY + L.PROBE_DY}
    madd w9, w19, w9, w10
    mul  w9, w9, w21
    add  x9, x20, w9, uxtw
    ldr  w9, [x9, #{(L.LOG_TAG_X + L.PROBE_DX)*4}]
    cmp  w9, w22
    b.eq lbl_fbpd
    add  w19, w19, #1
    cmp  w19, #{L.FB_LOG_N}
    b.lo lbl_fbp
lbl_fbpd:
    tbnz w23, #31, lbl_fbnr
    cbz  w19, lbl_fbnr
    sub  w0, w19, #1
    mov  w1, w23
    bl   {G['fbl_tag']:#x}
lbl_fbnr:
    tbnz w24, #31, lbl_fbdone
    cmp  w19, #{L.FB_LOG_N}
    b.lo lbl_fbslot
    mov  w27, #{LY}
lbl_fbs:
    mul  w9, w27, w21
    add  x0, x20, w9, uxtw
    mov  w10, #{L.LOG_DY}
    umaddl x1, w10, w21, x0
    mov  w2, w21
    bl   {MEMCPY:#x}
    add  w27, w27, #1
    cmp  w27, #{LY + (L.FB_LOG_N - 1)*L.LOG_DY}
    b.lo lbl_fbs
    mov  w19, #{L.FB_LOG_N - 1}
lbl_fbslot:
    mov  w9, #{L.LOG_DY}
    mov  w10, #{LY}
    madd w27, w19, w9, w10
    mov  w0, #{L.TCLR_X}
    mov  w1, w27
    mov  w2, #{L.TCLR_W}
    mov  w3, #{L.LOG_DY}
    mov  w4, #{L.BG}
    bl   {G['fill']:#x}
    mov  w0, w19
    mov  w1, w24
    bl   {G['fbl_tag']:#x}
    add  x2, x28, #{B_BUF}
    mov  w9, #0
lbl_fbc:
    ldrb w10, [x25, w9, uxtw]
    strb w10, [x2, w9, uxtw]
    cbz  w10, lbl_fbct
    add  w9, w9, #1
    cmp  w9, #{L.FB_MSG_MAX}
    b.lo lbl_fbc
    strb wzr, [x2, w9, uxtw]
lbl_fbct:
    mov  w0, #{L.LOG_MSG_X}
    mov  w1, w27
    mov  w3, #2
    mov  w4, w26
    mov  w5, #0
    bl   {G['text']:#x}
lbl_fbdone:
    bl   {G['flush']:#x}
lbl_fbgr:
    bl   {G['grestore']:#x}
lbl_fbret:
    ldp  x27, x28, [sp, #80]
    ldp  x25, x26, [sp, #64]
    ldp  x23, x24, [sp, #48]
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp]
    add  sp, sp, #{FRAME:#x}
    ret

"""

ks = keystone.Ks(keystone.KS_ARCH_ARM64, keystone.KS_MODE_LITTLE_ENDIAN)
def asm(src, base):
    src = re.sub(r"\s*//.*", "", src)
    if L.STORAGE:   # branches to labels of another chunk -> absolute addresses (storage builds split A into A + E)
        own = set(re.findall(r"^\s*(\w+):", src, re.M))
        src = re.sub(r"^(\s*(?:bl|b|b\.\w+|cbn?z\s+\w+,|tbn?z\s+\w+,\s*#\d+,)\s+)([a-z_]\w*)\s*$",
                     lambda m: m.group(1) + (m.group(2) if m.group(2) in own or m.group(2) not in G else hex(G[m.group(2)])),
                     src, flags=re.M)
    return bytes(ks.asm(src, base)[0] or b"")
def labels(src, base):   # every instruction line is 4 bytes: label address = base + 4 * lines before it
    src = re.sub(r"\s*//.*", "", src)
    out, n = {}, 0
    for line in src.splitlines():
        line = line.strip()
        if not line: continue
        m = re.fullmatch(r"(\w+):", line)
        if m: out[m.group(1)] = base + 4*n
        else: n += 1
    return out, 4*n

# ---------------- chunk A: menu logic (v6 region) ----------------
def make_tt(G):
  return f"""
// tstop: first key press stops the timer for good (the caller flushes)
tstop:
    cbz  w24, lbl_tsr
    mov  w24, #0
    {ld('x0', 's_tstop')}
    mov  w1, #{L.LABEL}
    mov  w2, #{L.TCLR_H}
    b    tline
lbl_tsr:
    ret

// tline(str x0, colour w1, rows to clear w2): clear the timer area from the top, draw the text line
tline:
    stp  x29, x30, [sp, #-0x20]!
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    mov  x19, x0
    mov  w20, w1
    mov  w3, w2
    mov  w0, #{L.TCLR_X}
    mov  w1, #{L.TCLR_Y}
    mov  w2, #{L.TCLR_W}
    mov  w4, #{L.BG}
    bl   {G['fill']:#x}
    mov  w0, #{L.LOG_TAG_X}
    mov  w1, #{L.TMR_Y}
    mov  x2, x19
    mov  w3, #2
    mov  w4, w20
    mov  w5, #0
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #0x20
    b    {G['text']:#x}

"""

def make_e(G):   # storage builds only: cave2 tail 0x2300..0x2400 (font8)
  return make_tt(G) + f"""
// k_store: "External storage" chosen: the SD code runs its screens (x0 = state block), then the menu comes back
k_store:
    {HK_OPEN_SIG[0]}
    {HK_OPEN_SIG[1]}
    nop
    bl   draw_all
    ldr  w9, [x28, #{B_SOON}]
    lsr  w9, w9, {"w21" if L.MULTI else "#%d" % L.STORE}
    tbz  w9, #0, lbl_ks1
    mov  w21, #0
lbl_ks1:
    mov  w0, #0
    mov  w1, #0
    bl   item
    mov  w0, w21
    mov  w1, #1
    bl   item
    {ld('x0', 's_tstop')}
    mov  w1, #{L.LABEL}
    mov  w2, #{L.TCLR_H}
    bl   tline
    bl   {G['flush']:#x}
    b    loop
"""

def make_a(G):
  TT_SRC = make_tt(G)
  STORE_PROBE = STORE_OK = STORE_DESC = ""
  if L.STORAGE:
    STORE_PROBE = f"""    mov  w9, #{L.SOON_MASK:#x}
    str  w9, [x28, #{B_SOON}]
    {HK_PROBE_SIG[0]}
    {HK_PROBE_SIG[1]}
    nop
"""
    STORE_OK = f"""    cmp  w21, #{L.STORE}
    b.eq k_store
"""
    STORE_DESC = f"""    ldr  x9, [x28, #{B_DESC5}]
    cmp  w19, #{L.STORE}
    ccmp x9, #0, #4, eq
    csel x0, x9, x0, ne
"""
  EARLY = CMENU = ""
  if L.DEV:   # the new C menu ran in the probe hook (dev.c ui_main): act on its result, else the asm menu
    CMENU = f"""    ldr  w9, [x28, #{B_ACT}]
    tbz  w9, #8, lbl_cmenu
    bl   {G['grestore']:#x}
    and  w8, w9, #0xff
    b    leave
lbl_cmenu:
"""
  if L.MULTI:
    EARLY = "    mov  x0, x28\n    nop\n"
    STORE_PROBE = f"    {ld('x9', 's_items')}\n    str  x9, [x28, #{B_ROMN}]\n" + STORE_PROBE
    STORE_OK += f"""    cmp  w21, #{L.ROMSEL}
    b.eq k_store
"""
    if L.DEV:   # every item the storage code runs, one test
      STORE_OK = f"""    mov  w9, #{L.C_ITEMS:#x}
    lsr  w9, w9, w21
    tbnz w9, #0, k_store
"""
    STORE_DESC = f"""    add  x9, x28, w19, uxtw #3
    ldr  x9, [x9, #264]
    cmp  x9, #0
    csel x0, x9, x0, ne
"""
  return f"""
menu:
    sub  sp, sp, #{FRAME:#x}
    stp  x29, x30, [sp]
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    stp  x25, x26, [sp, #64]
    stp  x27, x28, [sp, #80]
    add  x28, sp, #0x60
{EARLY}    // same rule lk uses: no menu if this boot would go to charging mode
    bl   {CHG_CHECK:#x}
    cbz  w0, show
    bl   {BOOT_REASON:#x}
    adrp x9, {pg(NORMAL_BR_TABLE):#x}
    add  x9, x9, #{lo(NORMAL_BR_TABLE):#x}
    mov  w10, #0
lbl_br:
    ldr  w11, [x9, w10, uxtw #2]
    cmp  w0, w11
    b.eq show
    add  w10, w10, #1
    cmp  w10, #10
    b.lo lbl_br
    mov  w8, #0
    b    leave
show:
    bl   {G['gsetup']:#x}
    cbz  w0, no_disp
    bl   {G['info']:#x}
{"" if L.DEV else STORE_PROBE}    bl   reason
{STORE_PROBE if L.DEV else ""}{CMENU}    bl   draw_all
    mov  w21, #0
    bl   wait_release
    // auto-boot timer: w23 = deadline (ms), w24 = running, w25 = seconds on screen, w26 = 100 ms step
    // on screen; w27 = 1 when the timer chose (for the boot log)
    mov  w24, #0
    mov  w27, #0
    ldr  w9, [x28, #{B_CRASH}]
    cbz  w9, lbl_tgo
    {ld('x0', 's_tcrash')}
    mov  w1, #{L.WARN}
    mov  w2, #{L.TCLR_H}
    bl   tline
    bl   {G['flush']:#x}
    b    loop
lbl_tgo:
    bl   {CURTIME:#x}
    mov  w9, #{L.TMR_MS}
    add  w23, w0, w9
    mov  w24, #1
    mov  w25, #0
    mov  w26, #-1
loop:
    cbz  w24, lbl_nt
    bl   tick
    cbz  w0, lbl_nt
    mov  w21, #0
    mov  w27, #1
    b    k_ok
lbl_nt:
    bl   {WDT_KICK:#x}
    mov  w0, #0
    bl   {DETECT_KEY:#x}
    tbnz w0, #0, k_up
    mov  w0, #1
    bl   {DETECT_KEY:#x}
    tbnz w0, #0, k_down
    mov  w0, #2
    bl   {DETECT_KEY:#x}
    tbnz w0, #0, k_ok
    movz w0, #20000
    bl   {UDELAY:#x}
    b    loop
k_up:
    bl   tstop
    mov  w22, w21
lbl_up:
    cbnz w21, lbl_up1
    mov  w21, #{NI}
lbl_up1:
    sub  w21, w21, #1
    {SOONLD}
    lsr  w9, w9, w21
    tbnz w9, #0, lbl_up
    b    k_moved
k_down:
    bl   tstop
    mov  w22, w21
lbl_dn:
    add  w21, w21, #1
    cmp  w21, #{NI}
    csel w21, wzr, w21, hs
    {SOONLD}
    lsr  w9, w9, w21
    tbnz w9, #0, lbl_dn
k_moved:
    mov  w0, w22
    mov  w1, #0
    bl   item
    mov  w0, w21
    mov  w1, #1
    bl   item
    bl   {G['flush']:#x}
    bl   wait_release
    b    loop
k_ok:
    bl   wait_release
{STORE_OK}    bl   bootlog
    bl   {G['grestore']:#x}
    cmp  w21, #{L.I_REBOOT}
    b.eq do_reboot
    cmp  w21, #{L.I_OFF}
    b.eq do_off
    mov  w8, #0
    cbz  w21, leave
    mov  w8, #2
    cmp  w21, #{L.I_RECOVERY}
    b.eq leave
    mov  w8, #0x63
    b    leave
do_reboot:
    mov  w0, #1
    mov  w1, #1
    bl   {HALT:#x}
do_off:
    mov  w0, #2
    mov  w1, #0
    bl   {HALT:#x}
no_disp:
    mov  w8, #0
leave:
    ldp  x27, x28, [sp, #80]
    ldp  x25, x26, [sp, #64]
    ldp  x23, x24, [sp, #48]
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp]
    add  sp, sp, #{FRAME:#x}
    cbz  w8, go_normal
    b    {RET_SETMODE:#x}
go_normal:
    mov  w0, #1
    b    {HOOK + 4:#x}

// ---------- info: slot, battery (also used by the fastboot screen) ----------
info:
    stp  x29, x30, [sp, #-0x30]!
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    bl   {GET_SUFFIX:#x}
    {ld('x19', 's_q')}
    ldrb w9, [x0]
    cbz  w9, lbl_i1
    add  x19, x0, #1
lbl_i1:
    str  x19, [x28, #{B_SUF}]
    add  x0, x28, #{B_SLOT}
    mov  w1, #12
    {ld('x2', 's_fslotc')}
    mov  x3, x19
    bl   {SNPRINTF:#x}
    bl   {GET_VBAT:#x}
    str  w0, [x28, #{B_MV}]
    // battery percent: linear between the 10 % points of d_batt
    mov  w1, #0
    tbnz w0, #31, lbl_pdone
    {ld('x9', 'd_batt')}
    ldrh w10, [x9]
    cmp  w0, w10
    b.ls lbl_pdone
    mov  w1, #100
    ldrh w10, [x9, #20]
    cmp  w0, w10
    b.hs lbl_pdone
    mov  w11, #0
lbl_pl:
    add  w12, w11, #1
    ldrh w13, [x9, w12, uxtw #1]
    cmp  w0, w13
    b.lo lbl_pf
    mov  w11, w12
    b    lbl_pl
lbl_pf:
    ldrh w10, [x9, w11, uxtw #1]
    sub  w14, w0, w10
    sub  w13, w13, w10
    mov  w15, #10
    mul  w14, w14, w15
    udiv w14, w14, w13
    madd w1, w11, w15, w14
lbl_pdone:
    str  w1, [x28, #{B_PCT}]
    // battery text "3.92V 68%" or "?V"
    mov  w5, w1
    add  x0, x28, #{B_BATT}
    mov  w1, #16
    ldr  w9, [x28, #{B_MV}]
    tbnz w9, #31, lbl_bnv
    {ld('x2', 's_fbv')}
    mov  w10, #1000
    udiv w3, w9, w10
    msub w4, w3, w10, w9
    mov  w10, #10
    udiv w4, w4, w10
    bl   {SNPRINTF:#x}
    add  x0, x28, #{B_BATT}
    bl   {STRLEN:#x}
    add  x9, x28, #{B_BATT}
    mov  w10, #37
    strb w10, [x9, w0, uxtw]
    add  w0, w0, #1
    strb wzr, [x9, w0, uxtw]
    b    lbl_bpf
lbl_bnv:
    {ld('x2', 's_qv')}
    bl   {SNPRINTF:#x}
lbl_bpf:
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #0x30
    ret

// ---------- boot reason (same logic as v6) ----------
reason:
    stp  x29, x30, [sp, #-0x30]!
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    str  wzr, [x28, #{B_CRASH}]
    bl   {BOOT_REASON:#x}
    mov  w21, w0
    cmp  w21, #4
    b.ne lbl_rb
    add  x0, x28, #{B_STAT}
    bl   {WDT_STATUS:#x}
    tbz  w0, #0, lbl_rr
    add  x0, x28, #{B_EXP}
    bl   {EXP_TYPE:#x}
    tbz  w0, #0, lbl_rr
    ldr  w1, [x28, #{B_EXP}]
    adrp x0, {pg(EXP_TBL):#x}
    add  x0, x0, #{lo(EXP_TBL):#x}
    mov  w2, #6
    bl   lookup
    cbnz x0, lbl_crash
    ldr  w1, [x28, #{B_STAT}]
    adrp x9, {pg(HW_TBL):#x}
    add  x9, x9, #{lo(HW_TBL):#x}
    mov  w10, #7
lbl_hw:
    ldr  w11, [x9]
    bics wzr, w11, w1
    b.eq lbl_hwf
    add  x9, x9, #0x2c
    subs w10, w10, #1
    b.ne lbl_hw
lbl_rr:
    {ld('x0', 's_reboot')}
    b    lbl_rset
lbl_hwf:
    add  x0, x9, #4
    {'b    lbl_rset' if L.FIX22 else ''}
lbl_crash:
    mov  w9, #1
    str  w9, [x28, #{B_CRASH}]
    b    lbl_rset
lbl_rb:
    mov  w1, w21
    adrp x0, {pg(BR_TBL):#x}
    add  x0, x0, #{lo(BR_TBL):#x}
    mov  w2, #13
    bl   lookup
    {ld('x9', 's_q')}
    cmp  x0, #0
    csel x0, x9, x0, eq
    {mov64('x9', DV.CRASH_REASON_MASK)}
    cmp  w21, #64
    b.hs lbl_rset
    lsr  x9, x9, x21
    and  w9, w9, #1
    str  w9, [x28, #{B_CRASH}]
lbl_rset:
    str  x0, [x28, #{B_REASON}]
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #0x30
    ret

lookup:
    ldr  w9, [x0]
    cmp  w9, w1
    b.eq lbl_lk1
    add  x0, x0, #0x2c
    subs w2, w2, #1
    b.ne lookup
    mov  x0, #0
    ret
lbl_lk1:
    add  x0, x0, #4
    ret

// ---------- whole screen ----------
draw_all:
    stp  x29, x30, [sp, #-0x20]!
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    bl   {G['header']:#x}
    {ld('x0', 'd_main')}
    bl   {G['dlist']:#x}
    mov  w19, #0
lbl_dit:
    mov  w0, w19
    cmp  w19, #0
    cset w1, eq
    bl   item
    add  w19, w19, #1
    cmp  w19, #{NI}
    b.lo lbl_dit
    // log
    add  x0, x28, #{B_BUF}
    mov  w1, #80
    {ld('x2', 's_freason')}
    ldr  x3, [x28, #{B_REASON}]
    bl   {SNPRINTF:#x}
    ldr  w9, [x28, #{B_CRASH}]
    mov  w0, #0
    mov  w1, #0
    mov  w2, #{L.ITEM}
    cbz  w9, lbl_l0
    mov  w1, #2
    mov  w2, #{L.FAIL}
lbl_l0:
    add  x3, x28, #{B_BUF}
    bl   logline
    ldr  w9, [x28, #{B_CRASH}]
    mov  w1, #0
    {ld('x3', 's_nocrash')}
    cbz  w9, lbl_l1
    mov  w1, #1
    {ld('x3', 's_crashed')}
lbl_l1:
    mov  w0, #1
    mov  w2, #{L.ITEM}
    bl   logline
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #0x20
    b    {G['flush']:#x}

// logline(line w0, tag w1, msg colour w2, msg x3)
logline:
    stp  x29, x30, [sp, #-0x30]!
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    mov  w9, #{L.LOG_DY}
    mov  w10, #{L.LOG_Y0}
    madd w19, w0, w9, w10
    mov  w20, w2
    mov  x21, x3
    {ld('x2', 's_tags')}
    mov  w9, #7
    umaddl x2, w1, w9, x2
    add  w4, w1, #{L.OK}
    mov  w0, #{L.LOG_TAG_X}
    mov  w1, w19
    mov  w3, #2
    mov  w5, #0
    bl   {G['text']:#x}
    mov  w0, #{L.LOG_MSG_X}
    mov  w1, w19
    mov  x2, x21
    mov  w3, #2
    mov  w4, w20
    mov  w5, #0
    bl   {G['text']:#x}
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #0x30
    ret

// item(index w0, selected w1): bar (group colour when selected), name, description
item:
    stp  x29, x30, [sp, #-0x40]!
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    str  x23, [sp, #48]
    mov  w19, w0
    mov  w20, w1
    {ld('x9', 'd_itemy')}
    ldrh w21, [x9, w19, uxtw #1]
    mov  w22, #{L.BLUE}
    cmp  w19, #{L.N_START}
    cinc w22, w22, hs
    mov  w0, #{L.BAR_X}
    sub  w1, w21, #{-L.BAR_DY}
    mov  w2, #{L.BAR_W}
    mov  w3, #{L.BAR_H}
    cmp  w20, #0
    mov  w9, #{L.BG}
    csel w4, w22, w9, ne
    bl   {G['fill']:#x}
    {SOONLD}
    lsr  w9, w9, w19
    tst  w9, #1
    mov  w10, #{L.ITEM}
    mov  w11, #{L.SOON}
    csel w22, w11, w10, ne
    mov  w10, #{L.LABEL}
    csel w23, w11, w10, ne
    cmp  w20, #0
    mov  w10, #{L.WHITE}
    csel w22, w10, w22, ne
    csel w23, w10, w23, ne
    {ld('x0', 's_items')}
    mov  w1, w19
    bl   nth
    mov  x2, x0
    mov  w0, #{L.ITXT_X}
    mov  w1, w21
    mov  w3, #{L.ITXT_SC}
    mov  w4, w22
    mov  w5, #0
    bl   {G['text']:#x}
    {ld('x0', 's_descs')}
    mov  w1, w19
    bl   nth
{STORE_DESC}    mov  x2, x0
    mov  w0, #{L.DESC_X}
    mov  w1, w21
    mov  w3, #2
    mov  w4, w23
    mov  w5, #0
    bl   {G['text']:#x}
    ldr  x23, [sp, #48]
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #0x40
    ret

// nth(list x0, n w1) -> x0 = the n-th NUL-terminated string
nth:
    cbz  w1, lbl_nthr
lbl_nth1:
    ldrb w9, [x0], #1
    cbnz w9, lbl_nth1
    sub  w1, w1, #1
    b    nth
lbl_nthr:
    ret

// bootlog: LOG lines for the choice in w21 (w27 = 1: the timer ran out), shown BOOT_HOLD_US before acting
bootlog:
    stp  x29, x30, [sp, #-0x20]!
    mov  x29, sp
    str  x19, [sp, #16]
    mov  w19, #2
    cbz  w27, lbl_bl1
    mov  w0, w19
    mov  w1, #{L.T_INFO}
    mov  w2, #{L.ITEM}
    {ld('x3', 's_auto')}
    bl   logline
    mov  w19, #3
lbl_bl1:
    {ld('x0', 's_acts')}
    mov  w1, w21
    bl   nth
    mov  x3, x0
    mov  w0, w19
    mov  w1, #{L.T_RUN}
    mov  w2, #{L.ITEM}
    bl   logline
    bl   {G['flush']:#x}
    bl   {WDT_KICK:#x}
    movz w0, #{L.BOOT_HOLD_US & 0xffff:#x}
    movk w0, #{L.BOOT_HOLD_US >> 16:#x}, lsl #16
    bl   {UDELAY:#x}
    ldr  x19, [sp, #16]
    ldp  x29, x30, [sp], #0x20
    ret

// ---------- auto-boot timer (uses the menu's w23 deadline, w24 running, w25 seconds shown) ----------
// tick: w0 = 1 when the time is up, else redraws the line (when the second changes) and the bar
tick:
    stp  x29, x30, [sp, #-0x20]!
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    bl   {CURTIME:#x}
    subs w19, w23, w0
    b.le lbl_tkx
    mov  w9, #{L.TMR_STEP}
    udiv w20, w19, w9
    mov  w0, #0
    cmp  w20, w26
    b.eq lbl_tkr
    mov  w26, w20
    add  w3, w19, #999
    mov  w9, #1000
    udiv w3, w3, w9
    cmp  w3, w25
    b.eq lbl_tkb
    mov  w25, w3
    add  x0, x28, #{B_BUF}
    mov  w1, #80
    {ld('x2', 's_tmr')}
{f"    ldr  x4, [x28, #{B_ROMN}]" + chr(10) if L.MULTI else ""}    bl   {SNPRINTF:#x}
    add  x0, x28, #{B_BUF}
    mov  w1, #{L.ITEM}
    mov  w2, #{2*L.CH}
    bl   tline
lbl_tkb:
    mov  w0, #{L.TBAR_X}
    mov  w1, #{L.TBAR_Y}
    mov  w2, #{L.TBAR_W}
    mov  w3, #{L.TBAR_H}
    mov  w4, #{L.FRAME}
    bl   {G['box']:#x}
    mov  w9, #{L.TBIN_W}
    mul  w19, w20, w9
    mov  w9, #{L.TMR_MS // L.TMR_STEP}
    udiv w19, w19, w9
    mov  w0, #{L.TBIN_X}
    mov  w1, #{L.TBIN_Y}
    mov  w2, w19
    mov  w3, #{L.TBIN_H}
    mov  w4, #{L.BLUE}
    bl   {G['fill']:#x}
    add  w0, w19, #{L.TBIN_X}
    mov  w1, #{L.TBIN_Y}
    mov  w2, #{L.TBIN_W}
    sub  w2, w2, w19
    mov  w3, #{L.TBIN_H}
    mov  w4, #{L.BG}
    bl   {G['fill']:#x}
    bl   {G['flush']:#x}
    mov  w0, #0
    b    lbl_tkr
lbl_tkx:
    mov  w0, #1
lbl_tkr:
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #0x20
    ret

{"" if L.STORAGE else TT_SRC}// ---------- fastboot LOG hooks, part 2 (A had room) ----------
// fbl_okay replaces okay's `b ack` (x0 "OKAY", x1 reason)
fbl_okay:
    stp  x29, x30, [sp, #-0x20]!
    mov  x29, sp
    stp  x0, x1, [sp, #16]
    mov  w0, #{L.T_OK}
    mov  w1, #-1
    bl   {G['fbl']:#x}
    b    lbl_fback

// fbl_failh replaces fail's `bl ack` (x0 "FAIL", x1 reason)
fbl_failh:
    stp  x29, x30, [sp, #-0x20]!
    mov  x29, sp
    stp  x0, x1, [sp, #16]
    mov  x0, x1
    bl   fbl_fail
lbl_fback:
    ldp  x0, x1, [sp, #16]
    ldp  x29, x30, [sp], #0x20
    b    {FB_ACK:#x}

// fbl_unk replaces the "[unknown command]" printf (x0 fmt, x1 command)
fbl_unk:
    stp  x29, x30, [sp, #-0x20]!
    mov  x29, sp
    stp  x0, x1, [sp, #16]
    mov  x2, x1
    mov  w0, #-1
    mov  w1, #{L.T_FAIL}
    mov  w3, #{L.ITEM}
    bl   {G['fbl']:#x}
    adrp x0, {pg(S_LK_UNKCMD):#x}
    add  x0, x0, #{lo(S_LK_UNKCMD):#x}
    bl   fbl_fail
    ldp  x0, x1, [sp, #16]
    ldp  x29, x30, [sp], #0x20
    b    {PRINTF:#x}

// fbl_fail(reason x0): last line -> [FAIL], add a red reason line
fbl_fail:
    mov  x2, x0
    mov  w0, #{L.T_FAIL}
    mov  w1, #{L.T_FAIL}
    mov  w3, #{L.FAIL}
    b    {G['fbl']:#x}

wait_release:
    stp  x29, x30, [sp, #-0x10]!
    mov  x29, sp
lbl_wr:
    bl   {WDT_KICK:#x}
    movz w0, #20000
    bl   {UDELAY:#x}
    mov  w0, #0
    bl   {DETECT_KEY:#x}
    tbnz w0, #0, lbl_wr
    mov  w0, #1
    bl   {DETECT_KEY:#x}
    tbnz w0, #0, lbl_wr
    mov  w0, #2
    bl   {DETECT_KEY:#x}
    tbnz w0, #0, lbl_wr
    movz w0, #40000
    bl   {UDELAY:#x}
    ldp  x29, x30, [sp], #0x10
    ret
"""
CHUNKS = [("A", A, A_END, make_a), ("B", B, B_END, make_b), ("C", C, C_END, make_c)]
if len(B_RANGES) > 1:
    assert L.STORAGE, "split chunk B needs the storage build's cross-chunk branch rewrite"
    _blk, _cur = [], []
    _last = ""
    for _ln in make_b(collections.defaultdict(int)).splitlines():
        _m = re.fullmatch(r"([a-z]\w*):", _ln.strip())
        if _m and not _m.group(1).startswith("lbl_") and _cur and re.match(r"(ret|b|br)\b(?!\.)", _last):
            _blk.append(_cur); _cur = []
        _cur.append(_ln)
        _t = re.sub(r"\s*//.*", "", _ln).strip()
        if _t and not _t.endswith(":"): _last = _t
    _blk.append(_cur)
    _sizes = [labels("\n".join(b), 0)[1] for b in _blk]
    _fill = [0] * len(B_RANGES); _where = []
    for _sz in _sizes:            # first fit, keeping order inside each range
        _k = next(k for k, (s0, e0) in enumerate(B_RANGES) if s0 + _fill[k] + _sz <= e0)
        _where.append(_k); _fill[_k] += _sz
    def _mk_piece(k):
        def mk(G):
            lines = make_b(G).splitlines()
            out, i = [], 0
            for n, b in enumerate(_blk):
                if _where[n] == k: out += lines[i:i + len(b)]
                i += len(b)
            return "\n".join(out) + "\n"
        return mk
    CHUNKS[1:2] = [("B" if k == 0 else "B%d" % (k + 1), s0, e0, _mk_piece(k)) for k, (s0, e0) in enumerate(B_RANGES) if _fill[k]]
E, E_END = DV.MORPHEUS_E
if L.STORAGE:
    assert L.FONT_KIND == 'lk8x16', "storage builds are font8 only"
    CHUNKS.append(("E", E, E_END, make_e))
G = collections.defaultdict(int)          # pass 1: unknown targets = 0 (sizes do not depend on targets)
for _ in range(2):
    new = {}
    for name, base, end, mk in CHUNKS:
        lab, size = labels(mk(G), base)
        assert not set(lab) & set(new), "duplicate label"
        new.update(lab)
    G = new
CODE = {}
for name, base, end, mk in CHUNKS:
    src_ = mk(G)
    lab, size = labels(src_, base)
    assert all(G[k] == v for k, v in lab.items())
    CODE[name] = asm(src_, base)
    assert len(CODE[name]) == size, "chunk %s: %d B assembled, %d counted" % (name, len(CODE[name]), size)
    print("chunk", name, size, "/", end - base)
    assert base + size <= end, "chunk %s %d B > %d" % (name, size, end - base)
code_a, code_b, code_c = CODE["A"], CODE["B"], CODE["C"]
BCH = [(n, b, e) for n, b, e, _ in CHUNKS if n.startswith("B")]
P = {k: v for k, v in G.items() if any(b <= v < e for _, b, e in BCH) and not k.startswith("lbl_")}

# ---------------- patch ----------------
src = open(SRC, 'rb').read()
assert hashlib.sha256(src).hexdigest().startswith(SRC_SHA), "source is not v11-fetch"
img = bytearray(src)
lk = lambda a: LK_OFF + a
assert img[lk(HOOK):lk(HOOK)+4] == bytes(ks.asm(f"b {A:#x}", HOOK)[0]), "v6 hook missing"
assert img[lk(FB_HOOK1):lk(FB_HOOK1)+4] == bytes(ks.asm(f"bl {FB_LOGO:#x}", FB_HOOK1)[0]), "fastboot logo call missing"
assert img[lk(FB_HOOK2):lk(FB_HOOK2)+4] == bytes(ks.asm(f"bl {FB_START:#x}", FB_HOOK2)[0]), "fastboot init call missing"
assert img[lk(DV.V6_END):lk(A_END)] == bytes(A_END - DV.V6_END), "v6 region tail not empty"
for _n, _b, _e in BCH:
    assert img[lk(_b):lk(_e)] == bytes(_e - _b), "chunk %s range %#x not empty" % (_n, _b)
assert img[lk(C):lk(C_END)] == bytes(C_END - C), "cave1 tail not empty"
for a, t in ((S_LK_UNKCMD, L.S_UNKCMD), (S_LK_NOREPLY, L.S_NOREPLY)):
    assert img[lk(a):lk(a)+len(t)+1] == t.encode() + b"\0", "lk string %#x" % a
HOOKS = [(H_CMD, "blr x8", "bl {fbl_cmd}"), (H_OKAY, f"b {FB_ACK:#x}", "b {fbl_okay}"),
         (H_FAIL, f"bl {FB_ACK:#x}", "bl {fbl_failh}"), (H_UNK, f"bl {PRINTF:#x}", "bl {fbl_unk}")]
for a, old, new in HOOKS:
    assert img[lk(a):lk(a)+4] == bytes(ks.asm(old, a)[0]), "hook site %#x is not `%s`" % (a, old)
if L.FONT_KIND == 'lk8x16':
    assert any(img[lk(FONT):lk(FONT_END)]), "v6 font expected at %#x" % FONT
    img[lk(FONT):lk(FONT_END)] = bytes(FONT_END - FONT)      # font8: lk's own font is used instead
for base, end, buf in REGIONS:
    assert img[lk(base):lk(end)] == bytes(end - base), "data cave %#x not empty" % base
img[lk(A):lk(A_END)] = code_a + bytes(A_END - A - len(code_a))     # v6 menu code replaced
for _n, _b, _e in BCH:
    img[lk(_b):lk(_b)+len(CODE[_n])] = CODE[_n]
img[lk(C):lk(C)+len(code_c)] = code_c
if L.STORAGE:
    img[lk(E):lk(E)+len(CODE["E"])] = CODE["E"]
    # syms for the SD builder: drawing primitives + the two hook sites
    import json
    def find_sig(sig):
        pat = b"".join(bytes(ks.asm(x, 0)[0]) for x in sig)
        assert img.count(pat) == 1, sig
        return img.index(pat) - LK_OFF + 8
    extra = dict(info=G['info'], hk_early=find_sig(HK_EARLY_SIG), multi=1) if L.MULTI else {}
    if L.DEV:   # header's last `nop` -> b dev_hdr (resident C: DEVELOPER MODE title, charging "+")
      extra.update(dev=1, hk_hdr=find_sig(("ldp  x29, x30, [sp], #0x20", "mov  x0, x28", "nop")), dy=L.DY,
                   i_slotb=L.I_SLOTB, i_off=L.I_OFF, i_devt=L.I_DEVT, i_restb=L.I_RESTB,
                   hk_fbs=find_sig(HK_FBS_SIG), hk_fbl=find_sig(HK_FBL_SIG))
    json.dump(dict(extra, **{k: G[k] for k in ('fill', 'box', 'text', 'dlist', 'flush', 'header', 'grestore', 'gsetup')},
                   hk_probe=find_sig(HK_PROBE_SIG), hk_open=find_sig(HK_OPEN_SIG), B_SOON=B_SOON, B_DESC5=B_DESC5),
              open(DST + '.syms.json', 'w'), indent=1)
for a, old, new in HOOKS:
    img[lk(a):lk(a)+4] = bytes(ks.asm(new.format(**{k: hex(v) for k, v in G.items()}), a)[0])
img[lk(FB_HOOK1):lk(FB_HOOK1)+4] = bytes(ks.asm(f"bl {G['fbs_h1']:#x}", FB_HOOK1)[0])
img[lk(FB_HOOK2):lk(FB_HOOK2)+4] = bytes(ks.asm(f"bl {G['fbs_h2']:#x}", FB_HOOK2)[0])
for base, end, buf in REGIONS:
    img[lk(base):lk(base)+len(buf)] = buf

DV.fix_cert2(src, img)
open(DST, 'wb').write(img)
print("Morpheus: A %d/%d B at %#x, B %d/%d B at %#x, C %d/%d B at %#x, data" % (
    len(code_a), A_END - A, A, len(code_b), B_END - B, B, len(code_c), C_END - C, C),
    ", ".join("%d/%d B at %#x" % (len(b), e - a, a) for a, e, b in REGIONS),
    {k: hex(v) for k, v in P.items()})
print("sha256", hashlib.sha256(img).hexdigest())

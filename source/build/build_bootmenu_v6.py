# Builds patched Fenrir lk with an on-screen boot menu
import sys, keystone, hashlib
SRC, DST = sys.argv[1], sys.argv[2]
LK_OFF = 0x200  # lk section data starts after 512-byte MTK header
CAVE = 0x400  # lk-section offset of cave
CAVE_END = 0xFF0

DETECT_KEY=0x1cb30; UDELAY=0x5e168; WDT_KICK=0x39bd0
V_INIT=0x3983c; V_CLEAN=0x397f0; V_ROWS=0x397e4; V_CURSOR=0x39690; V_PRINTF=0x395cc
RET_NORMAL=0xA6DC  # continue original flow
RET_SETMODE=0xA60C  # strb w8,[x20,#0x1f0]
# no idle timeout: menu waits for a choice

BOOT_REASON=0x3470  # lk: preloader boot reason
CHG_CHECK=0x17728  # lk: non-zero -> charger-boot logic applies
NORMAL_BR_TABLE=0xc1380  # lk: 10 boot reasons that boot normally
HOOK = 0xA6C8  # "mov w0,#1" (factory-key check) in boot_mode_check
GET_SUFFIX=0x16f90  # lk: "_a"/"_b"
GET_VBAT=0x16cc0  # lk: battery mV, <0 on error
WDT_STATUS=0x12c68  # lk: bool(u32 *rc_wdt_status)
EXP_TYPE=0x12c98  # lk: bool(u32 *rc_exp_type)
EXP_TBL=0xc13a8; HW_TBL=0xc14b0; BR_TBL=0xc15e4  # lk bootreason name tables
SNPRINTF=0x5ed00; STRLEN=0x60728
SETCOLOR=0x3970c  # lk: video_set_color(r,g,b) -> native pixel in [0x1bfddc]
DISP_UPDATE=0x46fbc  # lk: mt_disp_update(x,y,w,h)
HALT=0x183d4  # lk: platform_halt(action, reason)
FONT=0x1880  # old AOSP recovery font_10x18
FONT_END=FONT+96*23
SC=2  # pixel scale -> 20x36 per character
VBASE=0x1bf000  # lk video globals page: +0xdd0 ctx, +0xdf8 fb, +0xddc fg, +0xde4 fg^bg
DISABLED=0x38  # items 3,4,5 greyed out

def pg(a): return a & ~0xfff
def lo(a): return a & 0xfff

# gfx block at x28: +0 fb, +8 W, +12 H, +16 Bpp, +20 stride
P_BG, P_AMBER, P_INFO, P_WARN, P_ITEM, P_BAR, P_WHITE, P_DIM, P_GREY, P_RULE = [24 + 4*i for i in range(10)]

asm = f"""
menu:
    sub  sp, sp, #0x110
    stp  x29, x30, [sp]
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    stp  x25, x26, [sp, #64]
    stp  x27, x28, [sp, #80]
    add  x28, sp, #0x60
    // --- same rule lk uses: no menu if this boot would go to charging mode ---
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
    bl   {V_INIT:#x}
    adrp x8, {VBASE:#x}
    ldr  x9, [x8, #0xdd0]
    cbz  x9, no_disp
    ldr  x10, [x8, #0xdf8]
    cbz  x10, no_disp
    str  x10, [x28]
    ldp  w11, w12, [x9, #0x14]
    stp  w11, w12, [x28, #8]
    ldr  w13, [x9, #0x10]
    str  w13, [x28, #16]
    mul  w14, w11, w13
    str  w14, [x28, #20]
    ldr  w0, [x8, #0xddc]
    str  w0, [x28, #160]
    ldr  w0, [x8, #0xde4]
    str  w0, [x28, #164]
    // palette -> native pixel values (lk converts; force opaque alpha on 32-bit)
    adr  x19, s_pal
    mov  w20, #0
lbl_pal:
    ldrb w0, [x19]
    ldrb w1, [x19, #1]
    ldrb w2, [x19, #2]
    bl   {SETCOLOR:#x}
    adrp x8, {VBASE:#x}
    ldr  w0, [x8, #0xddc]
    ldr  w9, [x28, #16]
    cmp  w9, #4
    b.ne lbl_pal2
    orr  w0, w0, #0xff000000
lbl_pal2:
    add  x9, x28, #24
    str  w0, [x9, w20, uxtw #2]
    add  x19, x19, #3
    add  w20, w20, #1
    cmp  w20, #10
    b.lo lbl_pal
    bl   info
    mov  w21, #0
    mov  w0, w21
    bl   redraw
    bl   wait_release
loop:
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
    add  w21, w21, #7
    and  w21, w21, #7
    mov  w9, #{DISABLED:#x}
    lsr  w9, w9, w21
    tbnz w9, #0, k_up
    b    k_moved
k_down:
    add  w21, w21, #1
    and  w21, w21, #7
    mov  w9, #{DISABLED:#x}
    lsr  w9, w9, w21
    tbnz w9, #0, k_down
k_moved:
    mov  w0, w21
    bl   redraw
    bl   wait_release
    b    loop
k_ok:
    bl   wait_release
    ldr  w1, [x28, #168]
    add  w1, w1, #84
    mov  w0, #48
    adr  x2, s_go
    mov  w3, #{SC}
    ldr  w4, [x28, #{P_AMBER}]
    bl   text
    mov  w0, w21
    bl   name_ptr
    mov  x2, x0
    ldr  w1, [x28, #168]
    add  w1, w1, #84
    mov  w0, #88
    mov  w3, #{SC}
    ldr  w4, [x28, #{P_AMBER}]
    bl   text
    bl   flush
    adrp x8, {VBASE:#x}
    ldr  w0, [x28, #160]
    str  w0, [x8, #0xddc]
    ldr  w0, [x28, #164]
    str  w0, [x8, #0xde4]
    cmp  w21, #6
    b.eq do_reboot
    cmp  w21, #7
    b.eq do_off
    mov  w8, w21                 // 0 normal, 1 recovery, 2 fastboot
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
    mov  w8, #0                  // no usable display: boot normally
leave:
    ldp  x27, x28, [sp, #80]
    ldp  x25, x26, [sp, #64]
    ldp  x23, x24, [sp, #48]
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp]
    add  sp, sp, #0x110
    cbz  w8, go_normal
    cmp  w8, #1
    mov  w8, #2
    b.eq go_set
    mov  w8, #0x63
go_set:
    b    {RET_SETMODE:#x}
go_normal:
    mov  w0, #1                  // replay the instruction the hook replaced
    b    {HOOK + 4:#x}

// ---------- info line: "X6833B | Slot a | 3.92V | " + reason ----------
info:
    stp  x29, x30, [sp, #-0x30]!
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    bl   {GET_SUFFIX:#x}
    adr  x19, s_q
    ldrb w9, [x0]
    cbz  w9, lbl_i1
    add  x19, x0, #1
lbl_i1:
    bl   {GET_VBAT:#x}
    mov  w20, w0
    // reason
    str  wzr, [x28, #64]
    bl   {BOOT_REASON:#x}
    mov  w21, w0
    cmp  w21, #4
    b.ne lbl_rb
    add  x0, x28, #156
    bl   {WDT_STATUS:#x}
    tbz  w0, #0, lbl_rr
    add  x0, x28, #152
    bl   {EXP_TYPE:#x}
    tbz  w0, #0, lbl_rr
    ldr  w1, [x28, #152]
    adrp x0, {pg(EXP_TBL):#x}
    add  x0, x0, #{lo(EXP_TBL):#x}
    mov  w2, #6
    bl   lookup
    cbnz x0, lbl_crash
    ldr  w1, [x28, #156]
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
    adr  x0, s_reboot
    b    lbl_rset
lbl_hwf:
    add  x0, x9, #4
lbl_crash:
    mov  w9, #1
    str  w9, [x28, #64]
    b    lbl_rset
lbl_rb:
    mov  w1, w21
    adrp x0, {pg(BR_TBL):#x}
    add  x0, x0, #{lo(BR_TBL):#x}
    mov  w2, #13
    bl   lookup
    adr  x9, s_q
    cmp  x0, #0
    csel x0, x9, x0, eq
    movz x9, #0x0608
    movk x9, #0x4000, lsl #16
    movk x9, #0x3, lsl #32       // crash-like: 3 wdt, 9 wdt_sw, 10 wdt_hw, 0x1e ocp, 0x20 power_loss, 0x21 RebootException
    cmp  w21, #64
    b.hs lbl_rset
    lsr  x9, x9, x21
    and  w9, w9, #1
    str  w9, [x28, #64]
lbl_rset:
    str  x0, [x28, #144]
    // text
    add  x0, x28, #68
    mov  w1, #72
    mov  x3, x19
    tbnz w20, #31, lbl_nov
    adr  x2, s_fmt
    mov  w9, #1000
    udiv w4, w20, w9
    msub w5, w4, w9, w20
    mov  w9, #10
    udiv w5, w5, w9
    b    lbl_pf
lbl_nov:
    adr  x2, s_fmt2
lbl_pf:
    bl   {SNPRINTF:#x}
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #0x30
    ret

// x0 = table, w1 = key, w2 = count -> x0 = name or 0 (leaf)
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

// ---------- whole screen for selection w0 ----------
redraw:
    stp  x29, x30, [sp, #-0x30]!
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    mov  w19, w0
    mov  w0, #0
    mov  w1, #0
    ldp  w2, w3, [x28, #8]
    ldr  w4, [x28, #{P_BG}]
    bl   fill
    mov  w0, #48
    mov  w1, #150
    adr  x2, s_title
    mov  w3, #{SC}
    ldr  w4, [x28, #{P_AMBER}]
    bl   text
    mov  w0, #48
    mov  w1, #200
    add  x2, x28, #68
    mov  w3, #{SC}
    ldr  w4, [x28, #{P_INFO}]
    bl   text
    add  x0, x28, #68
    bl   {STRLEN:#x}
    mov  w9, #{10*SC}
    mul  w0, w0, w9
    add  w0, w0, #48
    mov  w1, #200
    ldr  x2, [x28, #144]
    mov  w3, #{SC}
    ldr  w9, [x28, #64]
    ldr  w4, [x28, #{P_INFO}]
    ldr  w10, [x28, #{P_WARN}]
    cmp  w9, #0
    csel w4, w10, w4, ne
    bl   text
    mov  w1, #258
    ldr  w4, [x28, #{P_BAR}]
    mov  w3, #4
    bl   hrule
    mov  w20, #276
    mov  w21, #0
lbl_it:
    cmp  w21, #4
    b.eq lbl_sep
    cmp  w21, #6
    b.ne lbl_nosep
lbl_sep:
    add  w1, w20, #4
    mov  w3, #2
    ldr  w4, [x28, #{P_RULE}]
    bl   hrule
    add  w20, w20, #12
lbl_nosep:
    cmp  w21, w19
    b.ne lbl_nobar
    mov  w1, w20
    mov  w3, #56
    ldr  w4, [x28, #{P_BAR}]
    bl   hrule
lbl_nobar:
    mov  w9, #{DISABLED:#x}
    lsr  w22, w9, w21
    and  w22, w22, #1
    ldr  w4, [x28, #{P_ITEM}]
    ldr  w10, [x28, #{P_GREY}]
    cmp  w22, #0
    csel w4, w10, w4, ne
    ldr  w10, [x28, #{P_WHITE}]
    cmp  w21, w19
    csel w4, w10, w4, eq
    mov  w0, w21
    bl   name_ptr
    mov  x2, x0
    mov  w0, #48
    add  w1, w20, #10
    mov  w3, #{SC}
    bl   text
    cbz  w22, lbl_nosoon
    ldr  w0, [x28, #8]
    sub  w0, w0, #128
    add  w1, w20, #10
    adr  x2, s_soon
    mov  w3, #{SC}
    ldr  w4, [x28, #{P_GREY}]
    bl   text
lbl_nosoon:
    add  w20, w20, #64
    add  w21, w21, #1
    cmp  w21, #8
    b.lo lbl_it
    add  w1, w20, #6
    mov  w3, #4
    ldr  w4, [x28, #{P_BAR}]
    bl   hrule
    str  w20, [x28, #168]
    mov  w0, #48
    add  w1, w20, #30
    adr  x2, s_help
    mov  w3, #{SC}
    ldr  w4, [x28, #{P_DIM}]
    bl   text
    bl   flush
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #0x30
    ret

// full-width rule: y = w1, h = w3, colour = w4 (tail-calls fill)
hrule:
    mov  w0, #30
    ldr  w2, [x28, #8]
    sub  w2, w2, #60
    b    fill

flush:
    mov  w0, #0
    mov  w1, #0
    ldp  w2, w3, [x28, #8]
    b    {DISP_UPDATE:#x}

// ---------- fill(x, y, w, h, colour) (leaf; clips right/bottom) ----------
fill:
    ldr  w9, [x28, #8]
    add  w10, w0, w2
    cmp  w10, w9
    b.le lbl_f1
    sub  w2, w9, w0
lbl_f1:
    ldr  w9, [x28, #12]
    add  w10, w1, w3
    cmp  w10, w9
    b.le lbl_f2
    sub  w3, w9, w1
lbl_f2:
    cmp  w2, #0
    b.le lbl_fret
    cmp  w3, #0
    b.le lbl_fret
    ldr  x11, [x28]
    ldr  w12, [x28, #16]
    ldr  w13, [x28, #20]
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

// ---------- text(x, y, str, scale, colour): old AOSP recovery 10x18 font, scaled ----------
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
lbl_tch:
    ldrb w9, [x19], #1
    cbz  w9, lbl_tdone
    sub  w9, w9, #32
    cmp  w9, #95
    b.hi lbl_tadv
    adrp x24, {pg(FONT):#x}
    add  x24, x24, #{lo(FONT):#x}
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
    b    lbl_tch
lbl_tdone:
    ldr  x27, [sp, #80]
    ldp  x25, x26, [sp, #64]
    ldp  x23, x24, [sp, #48]
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #0x60
    ret

// x0 = label of item w0 (leaf; only x0, x9, x10)
name_ptr:
    adr  x10, s_items
lbl_np:
    cbz  w0, lbl_npd
lbl_np2:
    ldrb w9, [x10], #1
    cbnz w9, lbl_np2
    sub  w0, w0, #1
    b    lbl_np
lbl_npd:
    mov  x0, x10
    ret

// wait until vol up / vol down / power all released
wait_release:
    stp  x29, x30, [sp, #-0x10]!
    mov  x29, sp
lbl_l2: bl   {WDT_KICK:#x}
    movz w0, #20000
    bl   {UDELAY:#x}
    mov  w0, #0
    bl   {DETECT_KEY:#x}
    tbnz w0, #0, lbl_l2
    mov  w0, #1
    bl   {DETECT_KEY:#x}
    tbnz w0, #0, lbl_l2
    mov  w0, #2
    bl   {DETECT_KEY:#x}
    tbnz w0, #0, lbl_l2
    movz w0, #40000
    bl   {UDELAY:#x}
    ldp  x29, x30, [sp], #0x10
    ret
"""
items = [b"Normal boot", b"Recovery", b"Fastboot", b"Safe boot (no modules)",
         b"View last kernel log", b"Download mode", b"Reboot", b"Power off"]
strings = [
 ("s_items", b"\0".join(items)),
 ("s_title", b"Boot Manager (Fenrir lk)"),
 ("s_fmt",   b"X6833B | Slot %s | %d.%02dV | "),
 ("s_fmt2",  b"X6833B | Slot %s | ?V | "),
 ("s_q",     b"?"),
 ("s_reboot",b"reboot"),
 ("s_soon",  b"SOON"),
 ("s_help",  b"VOL up/down: move    POWER: select"),
 ("s_go",    b"> "),
 ("s_pal",   bytes([0x00,0x00,0x00,  # BG black
                    0xff,0xff,0x00,  # title old recovery yellow
                    0xff,0xff,0x00,  # info yellow
                    0xff,0x40,0x40,  # warn red (crash reason)
                    0x40,0x60,0xff,  # items old recovery blue
                    0x40,0x60,0xff,  # bar/rules blue
                    0xff,0xff,0xff,  # selected text white
                    0xff,0xff,0x00,  # help yellow
                    0x50,0x50,0x50,  # greyed dark grey
                    0x40,0x60,0xff])),  # separators blue
]
# two-pass: assemble with string labels appended as .byte data
def build():
    data = ""
    for name, s in strings:
        data += f"{name}:\n" + ".byte " + ",".join(str(b) for b in s + b"\0") + "\n"
    import re
    src = re.sub(r"\s*//.*", "", asm)
    full = src + "\n.align 2\n" + data
    ks = keystone.Ks(keystone.KS_ARCH_ARM64, keystone.KS_MODE_LITTLE_ENDIAN)
    enc, _ = ks.asm(full, CAVE)
    return bytes(enc)
code = build()
assert CAVE + len(code) <= CAVE_END, hex(len(code))

img = bytearray(open(SRC, 'rb').read())
assert hashlib.sha256(img).hexdigest().startswith("b36e49a8"), "unexpected source image"
assert img[LK_OFF+CAVE:LK_OFF+CAVE_END] == bytes(CAVE_END-CAVE), "cave not empty"
# verify hook site is what we expect
ks = keystone.Ks(keystone.KS_ARCH_ARM64, keystone.KS_MODE_LITTLE_ENDIAN)
exp = bytes(ks.asm("mov w0, #1", HOOK)[0])
assert img[LK_OFF+HOOK+4:LK_OFF+HOOK+8] == bytes(ks.asm(f"bl {DETECT_KEY:#x}", HOOK+4)[0]), "hook+4 mismatch"
assert img[LK_OFF+HOOK:LK_OFF+HOOK+4] == exp, "hook site mismatch"
img[LK_OFF+CAVE:LK_OFF+CAVE+len(code)] = code
# old AOSP recovery font
import re as _re, os as _os
_t = open(_os.path.join(_os.path.dirname(_os.path.abspath(__file__)), '..', 'fonts', 'font_10x18.h')).read()
_px = []
for _b in [int(x, 16) for x in _re.findall(r'0x[0-9a-fA-F]+', _t.split('.rundata')[1])]:
    if _b == 0: break
    _px += [1 if _b & 0x80 else 0] * (_b & 0x7f)
assert len(_px) == 960*18
blob = bytearray()
for g in range(96):
    bits = [_px[r*960 + g*10 + c] for r in range(18) for c in range(10)] + [0]*4
    blob += bytes(int(''.join(map(str, bits[i:i+8])), 2) for i in range(0, 184, 8))
assert len(blob) == FONT_END - FONT and FONT_END <= 0x2400
assert img[LK_OFF+FONT:LK_OFF+FONT_END] == bytes(len(blob)), "font cave not empty"
img[LK_OFF+FONT:LK_OFF+FONT_END] = blob
img[LK_OFF+HOOK:LK_OFF+HOOK+4] = bytes(ks.asm(f"b {CAVE:#x}", HOOK)[0])
# Fenrir keeps cert2 consistent: it stores sha256(lk body padded to 16 B)
LK_SIZE = 0xe0ec8
LK_PAD = (LK_SIZE + 15)//16*16
src = open(SRC, 'rb').read()
old_h = hashlib.sha256(src[LK_OFF:LK_OFF+LK_PAD]).digest()
assert src.count(old_h) == 1, "cert2 lk hash not found exactly once"
pos = src.index(old_h)
assert 0xe10d0 < pos < 0xe1fd0, hex(pos)  # inside lk's cert1/cert2 area
new_h = hashlib.sha256(bytes(img[LK_OFF:LK_OFF+LK_PAD])).digest()
img[pos:pos+32] = new_h
print("cert2 lk hash @%#x: %s -> %s" % (pos, old_h.hex()[:16], new_h.hex()[:16]))
open(DST, 'wb').write(img)
print("menu code", hex(len(code)), "bytes at lk+%#x; hook at lk+%#x" % (CAVE, HOOK))
print("sha256", hashlib.sha256(img).hexdigest())

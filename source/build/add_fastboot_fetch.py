# Adds `fastboot fetch <partition> <file>` (read-only) on top of the v8 image (v6 menu + fastboot boot).
#
# Host protocol (AOSP fastboot): getvar max-fetch-size, getvar partition-size:<p>, then per chunk
# "fetch:<p>:0x<offset>:0x<size>" -> device "DATA%08x", raw bytes, "OKAY".
#
# lk pieces used (lk-section offsets):
#   0x4c90 fastboot_register(name, handler, 1, 0)   0x4d54 publish_variable(name, value) (strdups both)
#   0x503c fastboot_okay(msg)  0x5004 fastboot_fail(msg)  0x971c usb_write(buf, len) -> bytes or -1
#   0x5d3dc bio_open_by_label(name)  0x5d2e0 bio_open(name)  0x5d36c bio_close(dev)
#   0x5d468 bio_read(dev, buf, off, len) -> bytes (clamped to [dev+0x20] = device size)
#   0x5ed00 snprintf  0x8ee5b "DATA%08x"  0x8faa4 ""   [0x112070] 64 MB download buffer (staging)
# Patch: 0xd20 (last insn of fbb_reg, `b fastboot_register` for "boot") -> `b fbf_more`, which registers
# "boot", then "fetch:", and publishes max-fetch-size = 0x4000000. Code lives in cave3 (lk+0x8c5bc..0x8d000).
# Data is sent in 16 KB usb_write calls (same size lk's usb_read uses). The IN endpoint ([0x1122b8]) has
# byte +0x2d != 1 -> udc_request_queue 0x4aabc sets the QMU GPD ZLP flag (GPD byte 0xf bit 5), so every
# 512-multiple write would end with a zero-length packet, and the host's 1 MB read stops there ("Failed to
# read all 1048576 bytes", seen on v9). During the data phase the byte is set to 1 (no ZLP), then restored.
# That alone did NOT fix it (v10): lk runs TX ZLP in QMU "HW mode" - qmu start 0x4bf68 (dir 0x80) sets
# QCR2 (0x11200808, VA 0xffff000011200808) bit 0x1000000 << (ep-1), so the controller adds the ZLP itself.
# v11 also clears that bit during the data phase and writes the original QCR2 value back afterwards.
import sys, os, hashlib, keystone
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import device as D
from device import pg, lo, mov64
SRC, DST = sys.argv[1], sys.argv[2]
SRC_SHA = D.IN_V11                   # v8-fbboot
LK_OFF, LK_SIZE = D.LK_OFF, D.LK_SIZE
CODE = D.FETCH_CODE; CODE_END = D.FETCH_CODE_END

REG = D.FB_REGISTER; PUBLISH = D.FB_PUBLISH; FB_OKAY = D.FB_OKAY; FB_FAIL = D.FB_FAIL; USB_WRITE = D.USB_WRITE
BIO_OPEN_LABEL = D.BIO_OPEN_LABEL; BIO_OPEN = D.BIO_OPEN; BIO_CLOSE = D.BIO_CLOSE; BIO_READ = D.BIO_READ
SNPRINTF = D.SNPRINTF; S_DATA = D.S_LK_DATA; S_EMPTY = D.S_LK_EMPTY
G = pg(D.FB_DL_BASE)
assert pg(D.USB_IN_EP) == G
HOOK = D.FETCH_HOOK                  # `b FB_REGISTER` at the end of fbb_reg (v8)
MAXF = 0x4000000

asm = f"""
fbf_more:
    stp  x29, x30, [sp, #-16]!
    mov  x29, sp
    bl   {REG:#x}
    adr  x0, s_fetch
    adr  x1, fbf_cmd
    mov  w2, #1
    mov  w3, #0
    bl   {REG:#x}
    adr  x0, s_mfs
    adr  x1, s_mfs_val
    bl   {PUBLISH:#x}
    ldp  x29, x30, [sp], #16
    ret

fbf_cmd:
    sub  sp, sp, #0xa0
    stp  x29, x30, [sp]
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    add  x9, sp, #64
    mov  w10, #0
lbl_nm:
    ldrb w11, [x0], #1
    cbz  w11, lbl_nmz
    cmp  w11, #58
    b.eq lbl_nme
    cmp  w10, #62
    b.hs lbl_badarg
    strb w11, [x9, w10, uxtw]
    add  w10, w10, #1
    b    lbl_nm
lbl_nmz:
    sub  x0, x0, #1
lbl_nme:
    strb wzr, [x9, w10, uxtw]
    cbz  w10, lbl_badarg
    bl   parse
    mov  x19, x1
    bl   parse
    mov  x20, x1
    add  x0, sp, #64
    bl   {BIO_OPEN_LABEL:#x}
    cbnz x0, lbl_have
    add  x0, sp, #64
    bl   {BIO_OPEN:#x}
    cbz  x0, lbl_nopart
lbl_have:
    mov  x21, x0
    ldr  x9, [x21, #0x20]
    cmp  x19, x9
    b.hs lbl_range
    sub  x10, x9, x19
    cbz  x20, lbl_rest
    cmp  x20, x10
    b.ls lbl_szok
lbl_rest:
    mov  x20, x10
lbl_szok:
    movz x11, #{MAXF >> 16:#x}, lsl #16
    cmp  x20, x11
    b.hi lbl_big
    adrp x22, {G:#x}
    ldr  x22, [x22, #{lo(D.FB_DL_BASE):#x}]
    cbz  x22, lbl_rderr_c
    mov  x0, x21
    mov  x1, x22
    mov  x2, x19
    mov  x3, x20
    bl   {BIO_READ:#x}
    mov  x23, x0
    mov  x0, x21
    bl   {BIO_CLOSE:#x}
    cmp  x23, x20
    b.ne lbl_rderr
    add  x0, sp, #128
    mov  w1, #16
    adrp x2, {pg(S_DATA):#x}
    add  x2, x2, #{lo(S_DATA):#x}
    mov  w3, w20
    bl   {SNPRINTF:#x}
    add  x0, sp, #128
    mov  w1, #12
    bl   {USB_WRITE:#x}
    cmp  w0, #12
    b.ne lbl_out
    adrp x9, {G:#x}
    ldr  x23, [x9, #{lo(D.USB_IN_EP):#x}]
    ldrb w21, [x23, #0x2d]
    mov  w9, #1
    strb w9, [x23, #0x2d]
    {mov64('x9', D.USB_QCR2)}
    ldr  w19, [x9]
    ldrb w10, [x23, #0x1c]
    sub  w10, w10, #1
    mov  w11, #0x1000000
    lsl  w11, w11, w10
    bic  w12, w19, w11
    str  w12, [x9]
lbl_tx:
    cbz  x20, lbl_done
    mov  x9, #0x4000
    cmp  x20, x9
    csel x24, x20, x9, lo
    mov  x0, x22
    mov  w1, w24
    bl   {USB_WRITE:#x}
    cmp  w0, w24
    b.ne lbl_txerr
    add  x22, x22, x24
    sub  x20, x20, x24
    b    lbl_tx
lbl_txerr:
    mov  w24, #0
    b    lbl_restore
lbl_done:
    mov  w24, #1
lbl_restore:
    strb w21, [x23, #0x2d]
    {mov64('x9', D.USB_QCR2)}
    str  w19, [x9]
    cbz  w24, lbl_out
    adrp x0, {pg(S_EMPTY):#x}
    add  x0, x0, #{lo(S_EMPTY):#x}
    bl   {FB_OKAY:#x}
    b    lbl_out
lbl_range:
    adr  x19, s_range
    b    lbl_failc
lbl_big:
    adr  x19, s_big
    b    lbl_failc
lbl_rderr_c:
    adr  x19, s_rderr
lbl_failc:
    mov  x0, x21
    bl   {BIO_CLOSE:#x}
    mov  x0, x19
    b    lbl_fail
lbl_rderr:
    adr  x0, s_rderr
    b    lbl_fail
lbl_nopart:
    adr  x0, s_nopart
    b    lbl_fail
lbl_badarg:
    adr  x0, s_badarg
lbl_fail:
    bl   {FB_FAIL:#x}
lbl_out:
    ldp  x23, x24, [sp, #48]
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp]
    add  sp, sp, #0xa0
    ret

parse:
    mov  x1, #0
    mov  x12, #10
    ldrb w9, [x0]
    cmp  w9, #48
    b.ne lbl_pl
    ldrb w9, [x0, #1]
    orr  w9, w9, #0x20
    cmp  w9, #120
    b.ne lbl_pl
    add  x0, x0, #2
    mov  x12, #16
lbl_pl:
    ldrb w9, [x0]
    sub  w10, w9, #48
    cmp  w10, #10
    b.lo lbl_pacc
    orr  w10, w9, #0x20
    sub  w10, w10, #87
    cmp  w10, #10
    b.lo lbl_pend
    cmp  x10, x12
    b.hs lbl_pend
lbl_pacc:
    madd x1, x1, x12, x10
    add  x0, x0, #1
    b    lbl_pl
lbl_pend:
    cmp  w9, #58
    b.ne lbl_pret
    add  x0, x0, #1
lbl_pret:
    ret
"""
strings = [("s_fetch", b"fetch:"), ("s_mfs", b"max-fetch-size"), ("s_mfs_val", b"0x%x" % MAXF),
           ("s_badarg", b"usage: fetch:<partition>[:offset[:size]]"),
           ("s_nopart", b"no such partition"), ("s_range", b"offset beyond partition end"),
           ("s_big", b"size > max-fetch-size"), ("s_rderr", b"partition read failed")]
for name, data in strings:
    z = ','.join(str(c) for c in data + bytes(1))
    asm += f"{name}:\n    .byte {z}\n"

ks = keystone.Ks(keystone.KS_ARCH_ARM64, keystone.KS_MODE_LITTLE_ENDIAN)
code = bytes(ks.asm(asm, CODE)[0])
assert CODE + len(code) <= CODE_END, hex(len(code))
def label_addr(lbl):   # every arm64 instruction is 4 bytes; labels sit before the strings
    pre = asm.split(f"\n{lbl}:")[0]
    return CODE + 4*sum(1 for l in pre.splitlines() if l.strip() and not l.strip().endswith(':'))
A = {l: label_addr(l) for l in ("fbf_more", "fbf_cmd", "parse")}

src = open(SRC, 'rb').read()
assert hashlib.sha256(src).hexdigest().startswith(SRC_SHA), "source is not v8-fbboot"
img = bytearray(src)
lk = lambda a: LK_OFF + a
assert img[lk(CODE):lk(CODE_END)] == bytes(CODE_END - CODE), "cave3 not empty"
assert img[lk(HOOK):lk(HOOK)+4] == bytes(ks.asm(f"b {REG:#x}", HOOK)[0]), "hook site mismatch"
img[lk(CODE):lk(CODE)+len(code)] = code
img[lk(HOOK):lk(HOOK)+4] = bytes(ks.asm(f"b {A['fbf_more']:#x}", HOOK)[0])

D.fix_cert2(src, img)
open(DST, 'wb').write(img)
print("fetch code %d B at lk+%#x;" % (len(code), CODE), {k: hex(v) for k, v in A.items()})
print("sha256", hashlib.sha256(img).hexdigest())

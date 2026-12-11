# Adds `fastboot boot <boot.img>` to a Fenrir lk image
import sys, hashlib, keystone
SRC, DST = sys.argv[1], sys.argv[2]
SRC_SHA = "51821894"  # v6-oldrecovery
LK_OFF, LK_SIZE = 0x200, 0xe0ec8
CODE = 0xD00; CODE_END = 0xFF0  # cave1 tail (v6 menu ends at 0xc50)

REG = 0x4c90; FB_FAIL = 0x5004; CONTINUE = 0x5f50; FREE = 0x5e744; PRINTF = 0x5f9b4
MODEM_SITE = 0x58e4; APP_LOAD_MODEM = 0x207fc
REG_SITE = 0x58bc; FREE_SITE = 0x5c3c; LOAD_SITE = 0x4d118
G = 0x112000  # fastboot globals page: +0x70 dl base, +0x78 dl max, +0xb0 dl size
MAGIC = 0x7B00B007

asm = f"""
fbb_reg:
    stp  x29, x30, [sp, #-16]!
    mov  x29, sp
    bl   {REG:#x}
    adr  x0, s_boot
    adr  x1, fbb_cmd
    mov  w2, #1
    mov  w3, #0
    ldp  x29, x30, [sp], #16
    b    {REG:#x}

fbb_cmd:
    cmp  w2, #0x1000
    b.lo lbl_bad
    ldr  x9, [x1]
    movz x10, #0x4e41
    movk x10, #0x5244, lsl #16
    movk x10, #0x494f, lsl #32
    movk x10, #0x2144, lsl #48
    cmp  x9, x10
    b.ne lbl_bad
    ldr  w9, [x1, #0x28]
    sub  w9, w9, #3
    cmp  w9, #1
    b.hi lbl_bad
    adrp x9, {G:#x}
    movz w11, #{MAGIC & 0xffff:#x}
    movk w11, #{MAGIC >> 16:#x}, lsl #16
    str  w11, [x9, #0x78]
    stp  x29, x30, [sp, #-16]!
    mov  x29, sp
    adr  x0, s_log
    bl   {PRINTF:#x}
    ldp  x29, x30, [sp], #16
    b    {CONTINUE:#x}
lbl_bad:
    adr  x0, s_bad
    b    {FB_FAIL:#x}

fbb_free:
    adrp x9, {G:#x}
    ldr  w10, [x9, #0x78]
    movz w11, #{MAGIC & 0xffff:#x}
    movk w11, #{MAGIC >> 16:#x}, lsl #16
    cmp  w10, w11
    b.ne {FREE:#x}
    ret

fbb_load:
    adrp x9, {G:#x}
    ldr  w10, [x9, #0x78]
    movz w11, #{MAGIC & 0xffff:#x}
    movk w11, #{MAGIC >> 16:#x}, lsl #16
    cmp  w10, w11
    b.ne lbl_ld_out
    str  wzr, [x9, #0x78]
    ldr  x28, [x9, #0x70]
    ldr  w10, [x9, #0xb0]
    ldr  x11, [x23, #0x18]
    sub  w12, w25, #1
    add  x11, x11, x12, lsl #5
    str  x28, [x11, #8]
    str  x10, [x11, #0x10]
    mov  w12, #1
    strb w12, [x11, #0x18]
lbl_ld_out:
    mov  x0, x28
    ret
"""
strings = [("s_boot", b"boot"),
           ("s_bad", b"not a v3/v4 boot image (ANDROID!)"),
           ("s_log", b"[Trinity] fastboot boot: RAM image %p, %u bytes\n")]
for name, data in strings:
    z = ','.join(str(c) for c in data + bytes(1))
    asm += f"{name}:\n    .byte {z}\n"

ks = keystone.Ks(keystone.KS_ARCH_ARM64, keystone.KS_MODE_LITTLE_ENDIAN)
enc, _ = ks.asm(asm, CODE)
code = bytes(enc)
assert CODE + len(code) <= CODE_END, hex(len(code))
# symbol addresses: re-assemble prefixes to find label offsets
def label_addr(lbl):  # every arm64 instruction is 4 bytes
    pre = asm.split(f"\n{lbl}:")[0]
    return CODE + 4*sum(1 for l in pre.splitlines() if l.strip() and not l.strip().endswith(':'))
A = {l: label_addr(l) for l in ("fbb_reg", "fbb_cmd", "fbb_free", "fbb_load")}

src = open(SRC, 'rb').read()
assert hashlib.sha256(src).hexdigest().startswith(SRC_SHA), "source is not v6-oldrecovery"
img = bytearray(src)
lk = lambda a: LK_OFF + a
assert img[lk(CODE):lk(CODE_END)] == bytes(CODE_END - CODE), "cave not empty"
for site, orig in ((MODEM_SITE, f"bl {APP_LOAD_MODEM:#x}"), (REG_SITE, f"bl {REG:#x}"), (FREE_SITE, f"bl {FREE:#x}"), (LOAD_SITE, "mov x0, x28")):
    assert img[lk(site):lk(site)+4] == bytes(ks.asm(orig, site)[0]), f"site {site:#x} mismatch"
img[lk(CODE):lk(CODE)+len(code)] = code
img[lk(REG_SITE):lk(REG_SITE)+4] = bytes(ks.asm(f"bl {A['fbb_reg']:#x}", REG_SITE)[0])
img[lk(FREE_SITE):lk(FREE_SITE)+4] = bytes(ks.asm(f"bl {A['fbb_free']:#x}", FREE_SITE)[0])
img[lk(LOAD_SITE):lk(LOAD_SITE)+4] = bytes(ks.asm(f"bl {A['fbb_load']:#x}", LOAD_SITE)[0])
img[lk(MODEM_SITE):lk(MODEM_SITE)+4] = bytes(ks.asm("mov w0, #1", MODEM_SITE)[0])

LK_PAD = (LK_SIZE + 15)//16*16
old_h = hashlib.sha256(src[LK_OFF:LK_OFF+LK_PAD]).digest()
assert src.count(old_h) == 1 and 0xe10d0 < src.index(old_h) < 0xe1fd0
pos = src.index(old_h)
img[pos:pos+32] = hashlib.sha256(bytes(img[LK_OFF:LK_OFF+LK_PAD])).digest()
open(DST, 'wb').write(img)
print("fastboot-boot code %d B at lk+%#x;" % (len(code), CODE), {k: hex(v) for k, v in A.items()})
print("sha256", hashlib.sha256(img).hexdigest())

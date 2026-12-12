#!/usr/bin/env python3
# v20-font8: vendor_boot from RAM (boot recovery or Android with a vendor_boot that is not flashed).
#   fastboot stage vendor_boot.img      the image goes into lk's 64 MB download buffer as is
#   fastboot oem vendor_boot            checks it (VNDRBOOT, header v3/v4, size) and keeps it for the next boot
#   fastboot oem recovery               boots recovery (boot mode 2) - with the staged vendor_boot if armed
#   fastboot continue                   boots Android with it; `fastboot boot boot.img` = both from RAM
# Nothing is written to the phone; a restart goes back to the flashed vendor_boot.
#
# lk has no spare variable we could use, so the state lives in the download buffer itself (lk offsets):
#  - vb_cmd ("oem vendor_boot", OEM slot of "oem dump_pllk_log"): computes the image length from its header,
#    copies it into its own malloc block (lk frees the vendor_boot buffer after loading it, 0xc528: a pointer into
#    the download buffer made free() fault - phone test 2026-12-12), writes a trailer {magic "MORPHVB1", length,
#    block, sum of the copied u64 words} in the last 64 B of the download buffer and lowers the download max
#    [FB_DL_MAX] below the trailer page, so a following `fastboot boot` download cannot overwrite it.
#    The download size is cleared, so it cannot be armed twice from a buffer the copy has overwritten.
#  - vb_rec ("oem recovery", slot of "oem off-mode-charge"): boot mode byte = 2, then lk's `continue`. lk then
#    leaves out androidboot.force_normal_boot=1 and init starts recovery from the vendor ramdisks (A/B: boot and
#    vendor_boot are loaded as for a normal boot).
#  - vb_start (HOOK_FB_START, chained to Morpheus' fbs_h2): clears the trailer of every new download buffer, so a
#    copy from an earlier fastboot session (or an earlier boot: lk's heap is not cleared) is never used.
#  - vb_free (HOOK_FB_FREE, chained to fbb_free): keeps the download buffer at fastboot exit while a trailer is set.
#  - vb_load (HOOK_AVB_VENDOR, `mov x0, x28` for avb's "vendor_boot" entry in load_vfy_boot, the twin of
#    fastboot boot's 0x4d118): if the trailer is valid (block inside lk's heap arena, sum matches; left in place: vb_start clears it) and the sum matches, x28 = the copy and the
#    AvbPartitionData entry is updated, exactly like fbb_load does for "boot". Any mismatch -> flashed vendor_boot.
# Usage: add_vendorboot.py <v19-font8> <out>
import sys, os, hashlib, struct, keystone
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import device as D
SRC, DST = sys.argv[1], sys.argv[2]
LK_OFF, VA = D.LK_OFF, D.VA
lk = lambda a: LK_OFF + a
CODE, CODE_END = D.VB_CODE
NAMES = D.VB_NAMES                      # rodata for the two command names
G = D.pg(D.FB_DL_BASE)
DL_BASE, DL_MAX, DL_SIZE = D.lo(D.FB_DL_BASE), D.lo(D.FB_DL_MAX), D.lo(D.FB_DL_SIZE)
BUF = 0x4000000                         # lk's download buffer size (fastboot setup: malloc(0x4000000))
TRAILER = BUF - 0x40
LIMIT = BUF - 0x1000                    # the copy ends below the last page (trailer page)
MAGIC = 0x3142564850524f4d              # "MORPHVB1"
VNDR = 0x544f4f4252444e56               # "VNDRBOOT"
MODE_PG, MODE_LO = D.pg(D.BOOT_MODE), D.lo(D.BOOT_MODE)

src = open(SRC, 'rb').read()
h = hashlib.sha256(src).hexdigest()
assert h[:8] in D.IN_VENDORBOOT, "source is not v19-font8 (%s)" % h[:8]
img = bytearray(src)
L = src[LK_OFF:LK_OFF + D.LK_SIZE]
md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
def insn(a):
    i = next(md.disasm(L[a:a + 4], a)); return i.mnemonic, i.op_str
def bl_target(a):
    m, o = insn(a); assert m == 'bl', (hex(a), m, o); return int(o.split('#')[-1], 16)
FBS_H2 = bl_target(D.HOOK_FB_START)      # Morpheus fastboot screen hook (tail-calls FB_START)
FBB_FREE = bl_target(D.HOOK_FB_FREE)     # fastboot boot: keeps the buffer while its image is pending
assert insn(D.HOOK_AVB_VENDOR) == ('mov', 'x0, x28'), insn(D.HOOK_AVB_VENDOR)

def align(reg):   # x15 += round_up(w<reg>, page); x14 = page - 1
    return f"""
    add  {reg}, {reg}, x14
    bic  {reg}, {reg}, x14
    add  x15, x15, {reg}"""

asm = f"""
vb_cmd:
    adrp x9, {G:#x}
    ldr  x10, [x9, #{DL_BASE:#x}]
    ldr  w11, [x9, #{DL_SIZE:#x}]
    cbz  x10, lbl_none
    cmp  w11, #0x1000
    b.lo lbl_none
    ldr  x12, [x10]
    {D.mov64('x13', VNDR)}
    cmp  x12, x13
    b.ne lbl_bad
    ldr  w12, [x10, #8]
    sub  w12, w12, #3
    cmp  w12, #1
    b.hi lbl_bad
    ldr  w13, [x10, #12]
    cmp  w13, #0x800
    b.lo lbl_bad
    cmp  w13, #0x10, lsl #12
    b.hi lbl_bad
    sub  w14, w13, #1
    tst  w13, w14
    b.ne lbl_bad
    mov  x15, xzr
    ldr  w16, [x10, #0x830]
    {align('x16')}
    ldr  w16, [x10, #0x18]
    {align('x16')}
    ldr  w16, [x10, #0x834]
    {align('x16')}
    cbz  w12, lbl_v3
    ldr  w16, [x10, #0x840]
    {align('x16')}
    ldr  w16, [x10, #0x84c]
    {align('x16')}
lbl_v3:
    cmp  x15, x11
    b.hi lbl_short
    stp  x29, x30, [sp, #-48]!
    mov  x29, sp
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    mov  x19, x10
    mov  x21, x15
    add  x0, x15, #8
    bl   {D.MALLOC:#x}
    cbz  x0, lbl_oom
    mov  x20, x0
    mov  x1, x19
    mov  x2, x21
    bl   {D.MEMCPY:#x}
    add  x17, x21, #7
    lsr  x17, x17, #3
    mov  x2, x20
    mov  x3, xzr
lbl_csum:
    cbz  x17, lbl_csummed
    ldr  x4, [x2], #8
    add  x3, x3, x4
    sub  x17, x17, #1
    b    lbl_csum
lbl_csummed:
    {D.mov64('x4', TRAILER)}
    add  x4, x19, x4
    {D.mov64('x5', MAGIC)}
    stp  x5, x21, [x4]
    stp  x20, x3, [x4, #16]
    adrp x9, {G:#x}
    {D.mov64('x5', LIMIT)}
    str  w5, [x9, #{DL_MAX:#x}]
    str  wzr, [x9, #{DL_SIZE:#x}]
    adr  x0, s_ok
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #48
    b    {D.FB_OKAY:#x}
lbl_oom:
    adr  x0, s_oom
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #48
    b    {D.FB_FAIL:#x}
lbl_none:
    adr  x0, s_none
    b    {D.FB_FAIL:#x}
lbl_bad:
    adr  x0, s_bad
    b    {D.FB_FAIL:#x}
lbl_short:
    adr  x0, s_short
    b    {D.FB_FAIL:#x}

vb_rec:
    adrp x9, {MODE_PG:#x}
    mov  w10, #2
    strb w10, [x9, #{MODE_LO:#x}]
    b    {D.FB_CONTINUE:#x}

vb_start:
    add  x9, x0, x1
    stur xzr, [x9, #-0x40]
    b    {FBS_H2:#x}

vb_free:
    {D.mov64('x9', TRAILER)}
    ldr  x10, [x0, x9]
    {D.mov64('x11', MAGIC)}
    cmp  x10, x11
    b.ne {FBB_FREE:#x}
    ret

vb_load:
    adrp x9, {G:#x}
    ldr  x10, [x9, #{DL_BASE:#x}]
    cbz  x10, lbl_ld_out
    {D.mov64('x11', TRAILER)}
    add  x11, x10, x11
    ldp  x12, x13, [x11]
    ldp  x14, x15, [x11, #16]
    {D.mov64('x16', MAGIC)}
    cmp  x12, x16
    b.ne lbl_ld_out
    {D.mov64('x16', D.VA)}
    sub  x16, x14, x16
    {D.mov64('x17', D.LK_ARENA_SIZE)}
    cmp  x16, x17
    b.hs lbl_ld_out
    add  x17, x13, #7
    lsr  x17, x17, #3
    mov  x2, x14
    mov  x12, xzr
lbl_sum:
    cbz  x17, lbl_summed
    ldr  x3, [x2], #8
    add  x12, x12, x3
    sub  x17, x17, #1
    b    lbl_sum
lbl_summed:
    cmp  x12, x15
    b.ne lbl_ld_out
    mov  x28, x14
    ldr  x2, [x23, #0x18]
    sub  w3, w25, #1
    add  x2, x2, x3, lsl #5
    str  x28, [x2, #8]
    str  x13, [x2, #0x10]
    mov  w3, #1
    strb w3, [x2, #0x18]
    stp  x29, x30, [sp, #-16]!
    mov  x29, sp
    adr  x0, s_log
    mov  x1, x28
    mov  x2, x13
    bl   {D.PRINTF:#x}
    ldp  x29, x30, [sp], #16
lbl_ld_out:
    mov  x0, x28
    ret
"""
strings = [("s_ok", b"vendor_boot kept in RAM for the next boot"),
           ("s_none", b"stage a vendor_boot image first (fastboot stage)"),
           ("s_bad", b"not a v3/v4 vendor_boot image (VNDRBOOT)"),
           ("s_short", b"vendor_boot image is cut short"),
           ("s_oom", b"out of memory for the vendor_boot copy"),
           ("s_log", b"[Morpheus] vendor_boot from RAM: %p, %u bytes\n")]
# strings go into the rodata padding after the command names (adr can't reach it: adrp + add)
SADDR, at = {}, NAMES[0] + 32
for name, data in strings:
    SADDR[name] = at; at += len(data) + 1
assert at <= NAMES[1]
for name, a in SADDR.items():
    asm = asm.replace(f"adr  x0, {name}\n", f"adrp x0, {D.pg(a):#x}\n    add  x0, x0, #{D.lo(a):#x}\n")
assert "adr  x0, s_" not in asm

ks = keystone.Ks(keystone.KS_ARCH_ARM64, keystone.KS_MODE_LITTLE_ENDIAN)
code = bytes(ks.asm(asm, CODE)[0])
assert CODE + len(code) <= CODE_END, "code %d B does not fit" % len(code)
def label_addr(lbl):   # every instruction is 4 bytes; labels sit before the strings
    pre = asm.split(f"\n{lbl}:")[0]
    return CODE + 4 * sum(1 for l in pre.splitlines() if l.strip() and not l.strip().endswith(':'))
A = {l: label_addr(l) for l in ("vb_cmd", "vb_rec", "vb_start", "vb_free", "vb_load")}
# check the label arithmetic against the real encoding: each label must start with the expected instruction
for l, first in (("vb_cmd", "adrp"), ("vb_rec", "adrp"), ("vb_start", "add"), ("vb_free", "mov"), ("vb_load", "adrp")):
    i = next(md.disasm(code[A[l] - CODE:A[l] - CODE + 4], A[l]))
    assert i.mnemonic == first, (l, i.mnemonic)

assert L[CODE:CODE_END] == bytes(CODE_END - CODE), "code space not empty"
img[lk(CODE):lk(CODE) + len(code)] = code

# command names + OEM table slots (both are v17 "command removed" stubs; flags kept)
names = {"oem dump_pllk_log": ("oem vendor_boot", "vb_cmd"), "oem off-mode-charge": ("oem recovery", "vb_rec")}
at = NAMES[0]
assert L[NAMES[0]:NAMES[1]] == bytes(NAMES[1] - NAMES[0]), "name space not empty"
done = set()
for k in range(D.OEM_ENTRIES):
    e = D.OEM_TABLE + 0x18 * k
    flags, name, handler = struct.unpack_from('<QQQ', L, e)
    n = L[name - VA:L.index(b'\0', name - VA)].decode()
    if n in names:
        new, fn = names[n]
        assert handler == VA + D.FREESPACE_STUB, '%s is not the v17 stub' % n
        img[lk(at):lk(at) + len(new) + 1] = new.encode() + b'\0'
        struct.pack_into('<QQ', img, lk(e + 8), VA + at, VA + A[fn])
        at += len(new) + 1; done.add(n)
assert done == set(names) and at <= NAMES[0] + 32
for name, data in strings:
    img[lk(SADDR[name]):lk(SADDR[name]) + len(data) + 1] = data + b'\0'

def bl(site, dst):
    return struct.pack('<I', 0x94000000 | (((dst - site) >> 2) & 0x3ffffff))
img[lk(D.HOOK_FB_START):lk(D.HOOK_FB_START) + 4] = bl(D.HOOK_FB_START, A['vb_start'])
img[lk(D.HOOK_FB_FREE):lk(D.HOOK_FB_FREE) + 4] = bl(D.HOOK_FB_FREE, A['vb_free'])
img[lk(D.HOOK_AVB_VENDOR):lk(D.HOOK_AVB_VENDOR) + 4] = bl(D.HOOK_AVB_VENDOR, A['vb_load'])

pos = D.fix_cert2(src, img)
diff = [i for i in range(len(src)) if src[i] != img[i]]
ok = [(lk(CODE), lk(CODE_END)), (lk(NAMES[0]), lk(NAMES[1])), (pos, pos + 32)] + \
     [(lk(s), lk(s) + 4) for s in (D.HOOK_FB_START, D.HOOK_FB_FREE, D.HOOK_AVB_VENDOR)] + \
     [(lk(D.OEM_TABLE), lk(D.OEM_TABLE + 0x18 * D.OEM_ENTRIES))]
assert all(any(a <= i < b for a, b in ok) for i in diff), "unexpected change"
open(DST, 'wb').write(img)
print("vendorboot: v19-font8 + vendor_boot from RAM: code %d B at lk+%#x (%d B free left);" % (len(code), CODE, CODE_END - CODE - len(code)),
      {k: hex(v) for k, v in A.items()})
print("sha256", hashlib.sha256(img).hexdigest())

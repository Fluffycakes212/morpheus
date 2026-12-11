# Adds `fastboot boot <boot.img>` to a Fenrir lk image (applied on top of the v6 boot menu image).
#
# How it works (lk-section offsets; code is PC-relative so file offset = address + 0x200):
#  1. 0x58bc  `bl fastboot_register` (set_active)  -> bl fbb_reg: registers set_active, then "boot".
#  2. fbb_cmd(arg, data, size): checks "ANDROID!" + header v3/v4, sets a pending flag in the
#     download_max global [0x112078] (only read by `download:`; MAGIC > 64 MB so it still passes),
#     then tail-calls the `continue` handler 0x5f50 (OKAY, leave fastboot, normal boot).
#  3. 0x5c3c  `bl free` of the 64 MB download buffer -> bl fbb_free: keeps the buffer if pending.
#  4. 0x4d118 `mov x0, x28` in load_vfy_boot (avb loaded-partition "boot" entry, just before the
#     header parse 0x9a20 and the boot-image base setter 0xa440) -> bl fbb_load: if pending,
#     x28 = download buffer and the AvbPartitionData entry {name,data,size,preloaded} is updated.
#  5. 0x58e4 `bl app_load_modem(NULL, 0x63)` in fastboot setup (only used for getvar version-baseband)
#     -> `mov w0,#1` (its error path). Stock lk bug: that load reserves md_mem_usage (512 MB), so any
#     boot after fastboot (continue/boot) re-runs app_load_modem in io_task, mblock_alloc fails and lk
#     panics ("mblock_alloc_range failed", HALT spinning) - seen in expdb 2026-12-10.
#  Then cert2's sha256 of the lk body is recomputed (Fenrir keeps it consistent).
import sys, os, hashlib, keystone
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import device as D
SRC, DST = sys.argv[1], sys.argv[2]
SRC_SHA = D.IN_V8                    # v6-oldrecovery
LK_OFF, LK_SIZE = D.LK_OFF, D.LK_SIZE
CODE = D.FBB_CODE; CODE_END = D.V6_CAVE_END   # cave1 tail (after the v6 menu)

REG = D.FB_REGISTER; FB_FAIL = D.FB_FAIL; CONTINUE = D.FB_CONTINUE; FREE = D.FREE; PRINTF = D.PRINTF
MODEM_SITE = D.HOOK_MODEM; APP_LOAD_MODEM = D.APP_LOAD_MODEM
REG_SITE = D.HOOK_FB_REGISTER; FREE_SITE = D.HOOK_FB_FREE; LOAD_SITE = D.HOOK_AVB_LOAD
G = D.pg(D.FB_DL_BASE)               # fastboot globals page: dl base, dl max, dl size
DL_BASE, DL_MAX, DL_SIZE = D.lo(D.FB_DL_BASE), D.lo(D.FB_DL_MAX), D.lo(D.FB_DL_SIZE)
assert D.pg(D.FB_DL_MAX) == G and D.pg(D.FB_DL_SIZE) == G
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
    str  w11, [x9, #{DL_MAX:#x}]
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
    ldr  w10, [x9, #{DL_MAX:#x}]
    movz w11, #{MAGIC & 0xffff:#x}
    movk w11, #{MAGIC >> 16:#x}, lsl #16
    cmp  w10, w11
    b.ne {FREE:#x}
    ret

fbb_load:
    adrp x9, {G:#x}
    ldr  w10, [x9, #{DL_MAX:#x}]
    movz w11, #{MAGIC & 0xffff:#x}
    movk w11, #{MAGIC >> 16:#x}, lsl #16
    cmp  w10, w11
    b.ne lbl_ld_out
    str  wzr, [x9, #{DL_MAX:#x}]
    ldr  x28, [x9, #{DL_BASE:#x}]
    ldr  w10, [x9, #{DL_SIZE:#x}]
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
def label_addr(lbl):   # every arm64 instruction is 4 bytes; labels sit before the strings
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

D.fix_cert2(src, img)
open(DST, 'wb').write(img)
print("fastboot-boot code %d B at lk+%#x;" % (len(code), CODE), {k: hex(v) for k, v in A.items()})
print("sha256", hashlib.sha256(img).hexdigest())

# Unicorn test of v20's vendor_boot from RAM (build/add_vendorboot.py) on the real image bytes.
# Usage: test_vendorboot.py <v20-font8> [real vendor_boot.img]
import sys, os, struct, hashlib
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'build'))
import device as DEV
from unicorn import *
from unicorn.arm64_const import *
img = open(sys.argv[1], 'rb').read(); lk = img[DEV.LK_OFF:DEV.LK_OFF + DEV.LK_SIZE]
REAL = sys.argv[2] if len(sys.argv) > 2 else None
VA = DEV.VA
DL, BUF, STACK, ENT = 0x40000000, 0x4000000, 0x30000000, 0x31000000
HEAP = VA + 0x4000000                  # malloc stub: blocks inside lk's heap arena (vb_load checks the range)
TRAILER = BUF - 0x40
MAGIC = 0x3142564850524f4d
G = DEV.pg(DEV.FB_DL_BASE)

def oem(name):
    for k in range(DEV.OEM_ENTRIES):
        f, n, h = struct.unpack_from('<QQQ', lk, DEV.OEM_TABLE + 0x18 * k)
        if lk[n - VA:lk.index(b'\0', n - VA)] == name.encode():
            return h - VA, f
    raise KeyError(name)
VB_CMD, VB_FLAGS = oem('oem vendor_boot'); VB_REC, REC_FLAGS = oem('oem recovery')
def bl_target(a):
    w, = struct.unpack_from('<I', lk, a); assert w >> 26 == 0x25, hex(a)
    off = (w & 0x3ffffff) << 2
    return a + (off - (1 << 28) if off & (1 << 27) else off)
VB_START, VB_FREE, VB_LOAD = bl_target(DEV.HOOK_FB_START), bl_target(DEV.HOOK_FB_FREE), bl_target(DEV.HOOK_AVB_VENDOR)
def b_target(a):    # unconditional `b`
    w, = struct.unpack_from('<I', lk, a); assert w >> 26 == 0x05, hex(a)
    off = (w & 0x3ffffff) << 2
    return a + (off - (1 << 28) if off & (1 << 27) else off)
FBS_H2, FBB_FREE = b_target(VB_START + 8), 0xd88      # vb_start tail-calls Morpheus' fbs_h2 (x6833b 0x8cdf8)
STOPS = {DEV.MALLOC: 'MALLOC', DEV.MEMCPY: 'MEMCPY', DEV.FB_OKAY: 'OKAY', DEV.FB_FAIL: 'FAIL', DEV.FB_CONTINUE: 'CONTINUE', FBB_FREE: 'FBB_FREE',
         FBS_H2: 'FBS_H2', DEV.PRINTF: 'PRINTF', 0xFFF0: 'RET'}

def mk():
    mu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    mu.mem_map(0, 0x200000); mu.mem_write(0, lk)
    mu.mem_map(DL, BUF); mu.mem_map(STACK - 0x10000, 0x10000); mu.mem_map(ENT, 0x1000); mu.mem_map(HEAP, 0x4000000)
    mu.heap = [HEAP + 0x10]; mu.nomem = False
    mu.reg_write(UC_ARM64_REG_SP, STACK - 0x100); mu.reg_write(UC_ARM64_REG_X30, 0xFFF0)
    mu.mem_write(G + DEV.lo(DEV.FB_DL_BASE), struct.pack('<Q', DL))
    mu.mem_write(G + DEV.lo(DEV.FB_DL_MAX), struct.pack('<I', BUF))
    return mu
def call(mu, pc, keep=('PRINTF', 'MALLOC', 'MEMCPY'), count=60_000_000):
    log = []
    def hook(mu, addr, size, _):
        n = STOPS[addr]
        regs = [mu.reg_read(r) for r in (UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2)]
        log.append((n, regs))
        if n == 'MALLOC':
            a = 0 if mu.nomem else mu.heap[0]; mu.heap[0] += (regs[0] + 0x1f) & ~0xf
            mu.reg_write(UC_ARM64_REG_X0, a)
        if n == 'MEMCPY':
            mu.mem_write(regs[0], bytes(mu.mem_read(regs[1], regs[2])))
        if n in keep: mu.reg_write(UC_ARM64_REG_PC, mu.reg_read(UC_ARM64_REG_X30))
        else: mu.emu_stop()
    hs = [mu.hook_add(UC_HOOK_CODE, hook, begin=a, end=a) for a in STOPS]
    mu.emu_start(pc, 0x10000000, count=count)
    for h in hs: mu.hook_del(h)
    return log
def u32(mu, a): return struct.unpack('<I', mu.mem_read(a, 4))[0]
def u64(mu, a): return struct.unpack('<Q', mu.mem_read(a, 8))[0]
def cstr(mu, a): return bytes(mu.mem_read(a, 80)).split(b'\0')[0]
ok = True
def check(c, m):
    global ok; ok &= bool(c); print(('PASS ' if c else 'FAIL ') + m)

def vendor(ver=4, ps=4096, rsz=10000, dsz=3000, tsz=108, bc=0, magic=b'VNDRBOOT'):
    h = bytearray(0x850)
    h[0:8] = magic; struct.pack_into('<III', h, 8, ver, ps, 0); struct.pack_into('<I', h, 24, rsz)
    struct.pack_into('<II', h, 0x830, 0x850 if ver == 4 else 0x840, dsz)
    struct.pack_into('<IIII', h, 0x840, tsz, 1, 108, bc)
    al = lambda x: (x + ps - 1) // ps * ps
    n = al(len(h) if ver == 4 else 0x840) + al(rsz) + al(dsz) + (al(tsz) + al(bc) if ver == 4 else 0)
    body = bytes(h) + bytes((i * 7 + 3) & 0xff for i in range(n - len(h)))
    return body, n

def stage(data, size=None):
    mu = mk(); mu.mem_write(DL, data)
    mu.mem_write(G + DEV.lo(DEV.FB_DL_SIZE), struct.pack('<I', len(data) if size is None else size))
    return mu

check(VB_FLAGS == 1 and REC_FLAGS == 1, "OEM slots: oem vendor_boot / oem recovery registered (flags 1)")

# 1. arm a good v4 image
data, n = vendor()
mu = stage(data + bytes(5000))
log = call(mu, VB_CMD)
names = [l[0] for l in log]
check(names == ['MALLOC', 'MEMCPY', 'OKAY'], "v4: malloc, memcpy, OKAY (%s)" % names)
t = DL + TRAILER
blk = u64(mu, t + 16)
check(u64(mu, t) == MAGIC and u64(mu, t + 8) == n, "v4: trailer magic + length %d" % n)
check(log[0][1][0] == n + 8 and blk == HEAP + 0x10 and log[1][1] == [blk, DL, n], "v4: own malloc block (n + 8), memcpy(block, staged, n)")
check(bytes(mu.mem_read(blk, n)) == data[:n], "v4: block == staged image")
s_ = sum(struct.unpack_from('<%dQ' % ((n + 7) // 8), bytes(mu.mem_read(blk, (n + 7) // 8 * 8)))) & (2**64 - 1)
check(u64(mu, t + 24) == s_, "v4: checksum stored")
check(u32(mu, G + DEV.lo(DEV.FB_DL_MAX)) == BUF - 0x1000, "v4: download max lowered below the trailer page")
check(u32(mu, G + DEV.lo(DEV.FB_DL_SIZE)) == 0, "v4: download size cleared")
check(mu.reg_read(UC_ARM64_REG_SP) == STACK - 0x100, "v4: stack balanced")
mu.reg_write(UC_ARM64_REG_X30, 0xFFF0); log2 = call(mu, VB_CMD)
check([l[0] for l in log2] == ['FAIL'] and cstr(mu, log2[0][1][0]).startswith(b'stage a vendor_boot'), "second arm without a new stage: FAIL")
armed = mu; off = blk - DL
mu = stage(data); mu.nomem = True; log = call(mu, VB_CMD)
check([l[0] for l in log] == ['MALLOC', 'FAIL'] and cstr(mu, log[1][1][0]).startswith(b'out of memory')
      and u64(mu, DL + TRAILER) == 0 and mu.reg_read(UC_ARM64_REG_SP) == STACK - 0x100, "malloc fails: FAIL out of memory, nothing armed, stack balanced")

# 2. boot-time hook: swaps x28 and the AvbPartitionData entry
def load(mu, entry_idx=2, flash_ptr=0x12345000):
    mu.mem_write(ENT, bytes(0x100))
    mu.mem_write(ENT + 0x20 * entry_idx, struct.pack('<QQQB', 0x99, flash_ptr, 0x4000000, 0))
    mu.mem_write(ENT + 0x800, struct.pack('<Q', ENT))       # slot_data: +0x18 = entry array
    mu.reg_write(UC_ARM64_REG_X23, ENT + 0x800 - 0x18); mu.reg_write(UC_ARM64_REG_X25, entry_idx + 1)
    mu.reg_write(UC_ARM64_REG_X28, flash_ptr); mu.reg_write(UC_ARM64_REG_X30, 0xFFF0)
    mu.reg_write(UC_ARM64_REG_SP, STACK - 0x100)
    sp = mu.reg_read(UC_ARM64_REG_SP)
    log = call(mu, VB_LOAD)
    e = ENT + 0x20 * entry_idx
    return log, mu.reg_read(UC_ARM64_REG_X0), mu.reg_read(UC_ARM64_REG_X28), u64(mu, e + 8), u64(mu, e + 16), mu.mem_read(e + 24, 1)[0], sp == mu.reg_read(UC_ARM64_REG_SP)
log, x0, x28, eptr, esz, pre, bal = load(armed)
check(x0 == x28 == blk and eptr == blk and esz == n and pre == 1 and bal, "load: x0/x28 + entry -> RAM copy, size, preloaded, stack balanced")
check([l[0] for l in log] == ['PRINTF', 'RET'] and log[0][1][1:] == [blk, n], "load: logs the RAM image to lk's log")
log, x0, x28, eptr, esz, pre, bal = load(armed)
check(x0 == blk, "load: trailer kept (a second load_vfy_boot gets the same image)")
# corrupt one byte -> flashed vendor_boot
armed.mem_write(blk + 1234, b'\xee')
log, x0, x28, eptr, esz, pre, bal = load(armed)
check(x0 == x28 == eptr == 0x12345000 and esz == 0x4000000 and pre == 0, "load: checksum mismatch -> flashed vendor_boot untouched")
# no fastboot this boot (download base 0)
mu = mk(); mu.mem_write(G + DEV.lo(DEV.FB_DL_BASE), bytes(8))
log, x0, *_ = load(mu)
check(x0 == 0x12345000 and [l[0] for l in log] == ['RET'], "load: no fastboot session -> flashed vendor_boot")
mu = mk()
log, x0, *_ = load(mu)
check(x0 == 0x12345000, "load: no trailer -> flashed vendor_boot")
mu = mk(); mu.mem_write(DL + TRAILER, struct.pack('<QQQQ', MAGIC, 16, 0x12345000, 0))
log, x0, *_ = load(mu)
check(x0 == 0x12345000, "load: block outside lk's heap -> flashed vendor_boot")

# 3. bad images
for name, (d, sz) in {
        "wrong magic": (vendor(magic=b'ANDROID!')[0], None), "header v2": (vendor(ver=2)[0], None),
        "header v5": (vendor(ver=5)[0], None), "page size 3000": (vendor(ps=3000)[0], None),
        "page size 0x20000": (vendor(ps=0x20000)[0], None)}.items():
    mu = stage(d, sz); log = call(mu, VB_CMD)
    check([l[0] for l in log] == ['FAIL'] and cstr(mu, log[0][1][0]).startswith(b'not a v3/v4 vendor_boot')
          and u64(mu, DL + TRAILER) == 0 and u32(mu, G + DEV.lo(DEV.FB_DL_MAX)) == BUF, "%s: FAIL, nothing armed" % name)
d, n3 = vendor(ver=3)
mu = stage(d); log = call(mu, VB_CMD)
check([l[0] for l in log][-1] == 'OKAY' and u64(mu, DL + TRAILER + 8) == n3, "v3: OKAY, length %d (no table/bootconfig)" % n3)
d, nn = vendor(rsz=20000, tsz=108, bc=100)
mu = stage(d, nn - 1); log = call(mu, VB_CMD)
check([l[0] for l in log] == ['FAIL'] and cstr(mu, log[0][1][0]).startswith(b'vendor_boot image is cut short'), "cut short: FAIL")
mu = stage(b'VNDRBOOT', 0x800); log = call(mu, VB_CMD)
check([l[0] for l in log] == ['FAIL'] and cstr(mu, log[0][1][0]).startswith(b'stage a vendor_boot'), "staged < 4 KB: FAIL")
d, nbig = vendor(rsz=40 * 2**20)
mu = stage(d); log = call(mu, VB_CMD)
bb = u64(mu, DL + TRAILER + 16)
check([l[0] for l in log][-1] == 'OKAY' and bytes(mu.mem_read(bb, nbig)) == d[:nbig], "40 MB image: copy intact")

# 4. recovery, fastboot start, free
mu = mk(); log = call(mu, VB_REC)
check([l[0] for l in log] == ['CONTINUE'] and mu.mem_read(DEV.BOOT_MODE, 1)[0] == 2, "oem recovery: boot mode 2, then continue")
mu = mk(); mu.mem_write(DL + TRAILER, struct.pack('<Q', MAGIC))
mu.reg_write(UC_ARM64_REG_X0, DL); mu.reg_write(UC_ARM64_REG_X1, BUF)
log = call(mu, VB_START)
check([l[0] for l in log] == ['FBS_H2'] and log[0][1][:2] == [DL, BUF] and u64(mu, DL + TRAILER) == 0, "fastboot start: trailer cleared, fbs_h2 gets x0/x1")
mu = mk(); mu.mem_write(DL + TRAILER, struct.pack('<Q', MAGIC)); mu.reg_write(UC_ARM64_REG_X0, DL)
log = call(mu, VB_FREE)
check([l[0] for l in log] == ['RET'], "exit with a copy: download buffer kept")
mu = mk(); mu.reg_write(UC_ARM64_REG_X0, DL)
log = call(mu, VB_FREE)
check([l[0] for l in log] == ['FBB_FREE'] and log[0][1][0] == DL, "exit without a copy: on to fbb_free (buffer)")

# 5. the real image, as `fastboot stage` sends it (64 MB with AVB footer)
if REAL:
    d = open(REAL, 'rb').read()
    mu = stage(d); log = call(mu, VB_CMD)
    nr = u64(mu, DL + TRAILER + 8); br = u64(mu, DL + TRAILER + 16)
    check([l[0] for l in log][-1] == 'OKAY', "real %s: OKAY, length %d" % (os.path.basename(REAL), nr))
    avb_size = struct.unpack_from('>Q', d, len(d) - 64 + 12)[0] if d[-64:-60] == b'AVBf' else None
    check(bytes(mu.mem_read(br, nr)) == d[:nr] and nr == avb_size, "real: copy == image, length == AVB footer's original image size")
    log, x0, *_ = load(mu)
    check(x0 == br, "real: boot hook uses it")
print("vendorboot: all passed" if ok else "vendorboot: FAILED")
sys.exit(0 if ok else 1)

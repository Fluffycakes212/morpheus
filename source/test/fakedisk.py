# A fake copy of the phone's storage (LUN sdc) for the multi-boot tests: the real partition table (test/fixtures/
# gpt_*.bin, read from the phone 2026-12-12), everything else empty. Plus independent readers of the table:
# table() (Python), preloader() (the phone's real preloader code), kernel() (the kernel's efi.c compiled for the PC).
import os, struct, zlib, subprocess, re, tempfile
HERE = os.path.dirname(os.path.abspath(__file__)); FX = os.path.join(HERE, 'fixtures')
EMMC = os.environ.get('MORPHEUS_DEVICE') == 't1101'      # the tablet: the same table on a disk with 512-byte blocks (made up: no dump of a tablet's table yet)
BS, NB = (512, 62576640 * 8) if EMMC else (4096, 62576640)
S1, SF = 4096 // BS, BS // 512           # blocks per 4 KB; 512 B sectors per block
PRI, BAK, ENT = 34, 33 if EMMC else 9, 32 if EMMC else 4  # blocks of the main copy, of the backup copy, of the 128 entries
LU, BE = (NB - 34, NB - 33) if EMMC else (62576631, 62576632)     # last usable block, entries of the backup copy
L0 = lambda x: x * S1                    # a block number of the phone's table: first block of a partition, last block
L1 = lambda x: LU if x == 62576631 else (x + 1) * S1 - 1
Z = bytes(BS)

import bootimg
class Disk:
    def __init__(s, real=True):
        s.d, s.log, s.fail_at = {}, [], None
        if real:
            p = open(FX + '/gpt_pri.bin', 'rb').read(); b = open(FX + '/gpt_bak.bin', 'rb').read()
            if EMMC:
                h = bytearray(p[4096:4096 + 512]); n = struct.unpack_from('<I', h, 80)[0]; e = bytearray(p[8192:8192 + 128*128])
                for i in range(n):
                    x, y = struct.unpack_from('<2Q', e, i*128 + 32)
                    if x: struct.pack_into('<2Q', e, i*128 + 32, L0(x), L1(y))
                for at, alt, el in ((1, NB - 1, 2), (NB - 1, 1, BE)):
                    struct.pack_into('<4Q', h, 24, at, alt, 34, LU); struct.pack_into('<Q', h, 72, el); struct.pack_into('<I', h, 88, zlib.crc32(e[:n*128]))
                    struct.pack_into('<I', h, 16, 0); struct.pack_into('<I', h, 16, zlib.crc32(h[:92])); s.put(at, bytes(h)); s.put(el, bytes(e))
            else:
                for i in range(34): s.put(i, p[i*BS:i*BS + BS])
                for i in range(9): s.put(NB - 9 + i, b[i*BS:i*BS + BS])
            for n, m, o in (('boot_a', bootimg.boot(1), 0), ('vendor_boot_a', b'VNDRBOOT', 0), ('super', b'gDla', S1),
                            ('userdata', b'main data', 0), ('metadata', b'main keys', 0)):
                s.put(s.table()[n][0] + o, m.ljust(4096, b'\x11'))
    def put(s, l, b):
        if len(b) > BS:
            for i in range(0, len(b), BS): s.put(l + i//BS, b[i:i + BS].ljust(BS, b'\0'))
            return
        if b == Z: s.d.pop(l, None)
        else: s.d[l] = bytes(b)
    def get(s, l): return s.d.get(l, Z)
    def copy(s): x = Disk(False); x.d = dict(s.d); return x
    def read(s, off, n):
        a, e = off // BS, -(-(off + n) // BS)
        if e - a > 64 and not any(a <= k < e for k in s.d): return bytes(n)
        return b''.join(s.get(i) for i in range(a, e))[off % BS:off % BS + n]
    def write(s, off, data):
        assert off % BS == 0 and len(data) % BS == 0, 'unaligned write'
        l, n = off // BS, len(data) // BS
        if s.fail_at is not None and len(s.log) >= s.fail_at: return False
        s.log.append((l, n, bytes(data) if any(data) else None))
        if not any(data):
            for k in [k for k in s.d if l <= k < l + n]: del s.d[k]
        else:
            for i in range(n): s.put(l + i, data[i*BS:i*BS + BS])
        return True
    def ok(s, at):      # this copy is completely valid
        h = s.get(at)
        if h[:8] != b'EFI PART' or zlib.crc32(h[:16] + bytes(4) + h[20:92]) != struct.unpack_from('<I', h, 16)[0]: return False
        e, n = struct.unpack_from('<QI', h, 0x48)
        return struct.unpack_from('<Q', h, 24)[0] == at and zlib.crc32(s.read(e*BS, n*128)) == struct.unpack_from('<I', h, 0x58)[0]
    def raw(s, at=1):
        e, n = struct.unpack_from('<QI', s.get(at), 0x48); return s.read(e*BS, n*128)
    def entries(s, at=1):
        r = s.raw(at)
        return [(r[i+56:i+128].decode('utf-16le').split('\0')[0], *struct.unpack_from('<2Q', r, i+32)) for i in range(0, len(r), 128)]
    def table(s, at=1): return {n: (a, b) for n, a, b in s.entries(at)}
    def same(s): return s.raw(1) == s.raw(NB - 1)
    def sound(s):       # both copies valid + equal, no overlaps, no empty entry, names unique; '' = fine
        if not (s.ok(1) and s.ok(NB - 1)): return 'a copy is not valid'
        if not s.same(): return 'copies differ'
        e = s.entries()
        if len({n for n, _, _ in e}) != len(e): return 'double name'
        q = sorted((a, b, n) for n, a, b in e)
        if q[0][0] == 0 or any(b < a for a, b, _ in q): return 'bad range'
        for x, y in zip(q, q[1:]):
            if x[1] >= y[0]: return 'overlap %s %s' % (x[2], y[2])
        g = [s.raw()[i*128+16:i*128+32] for i in range(len(e))]
        if len(set(g)) != len(g): return 'double GUID'
        return '' if q[-1][1] <= LU else 'past the end'

_K = None
def kernel(dk):         # the phone kernel's parser: names in order, or None
    if EMMC: return [n for n, _, _ in dk.entries()] if dk.ok(1) else None      # the harness is for 4 KB blocks: checksums only
    global _K
    if _K is None:
        _K = os.path.join(tempfile.mkdtemp(prefix='morpheus-k-'), 'kparse')
        r = subprocess.run(['gcc', '-w', '-O1', '-I', FX + '/kparse', '-o', _K, FX + '/kparse/h.c'], capture_output=True, text=True)
        assert r.returncode == 0, r.stderr[:800]
    p, k = _K + '.p', _K + '.k'
    open(p, 'wb').write(b''.join(dk.get(i) for i in range(34))); open(k, 'wb').write(b''.join(dk.get(NB - 9 + i) for i in range(9)))
    o = subprocess.run([_K, p, k, str(NB)], capture_output=True, text=True).stdout
    return [l.split()[1] for l in o.splitlines() if re.match(r'\d+ \S+ \d+ \d+$', l)] if 'R 1' in o else None

def preloader(dk):      # the phone's preloader code (dump of 2026-12-12): (accepted, which copy, number of entries)
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC
    if EMMC or not os.path.exists(FX + '/pl_a.bin'): return dk.ok(1) or dk.ok(NB - 1), 'primary', len(dk.entries()) if dk.ok(1) else 0     # no dump (not shared): only the checksums
    PL = open(FX + '/pl_a.bin', 'rb').read()[0x1000:][:0x5a728]; B = 0x200f10
    u = Uc(UC_ARCH_ARM, UC_MODE_THUMB); u.mem_map(0x100000, 0x200000); u.mem_write(B, PL); u.mem_map(0x40000000, 0x200000); u.mem_map(0x7f0000, 0x20000)
    u.mem_write(0x2f3160, struct.pack('<I', 0x40000000)); dev = 0x40180000; u.mem_write(dev, struct.pack('<II', 2, BS))
    u.mem_write(dev + 0x2c, struct.pack('<I', 0x7f0001)); u.mem_write(0x7f0000, b'\x70\x47'*8); tab = 0x40190000; rd = []
    def ret(v, hi=None):
        u.reg_write(UC_ARM_REG_R0, v & 0xffffffff)
        if hi is not None: u.reg_write(UC_ARM_REG_R1, hi)
        u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR) | 1)
    def h(uc, a, sz, _):
        o = a - B
        if o == 0x35bfc: ret(3)
        elif o == 0x5280: ret(dev)
        elif a == 0x7f0000: t = NB*BS; ret(t, t >> 32)
        elif o == 0x32f28: ret(0)
        elif o == 0x218c0:
            buf = u.reg_read(UC_ARM_REG_R0); l = u.reg_read(UC_ARM_REG_R2) | u.reg_read(UC_ARM_REG_R3) << 32
            n = struct.unpack('<I', u.mem_read(u.reg_read(UC_ARM_REG_SP), 4))[0]; rd.append(l); u.mem_write(buf, dk.read(l*BS, n)); ret(0)
    u.hook_add(UC_HOOK_CODE, h)
    u.reg_write(UC_ARM_REG_SP, 0x2ef000); u.reg_write(UC_ARM_REG_R0, tab); u.reg_write(UC_ARM_REG_LR, 0x7f0009)
    u.emu_start((B + 0x21450) | 1, 0x7f0008, count=30000000)
    k = 0
    while k < 192 and struct.unpack('<I', u.mem_read(tab + k*20 + 16, 4))[0]: k += 1
    return u.reg_read(UC_ARM_REG_R0) == 0, 'backup' if NB - 1 in rd else 'primary', k

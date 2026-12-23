# Fix for the third-party Morpheus 2.1 T1101 port (lk-t1101-latest.img, sha 90e439b2):
# gpt_open calls bio_open_by_label("bootdevice") (0x5a820, matches partition labels) instead of
# bio_open("bootdevice") (0x5a724, matches device names) -> NULL -> "PARTITION TABLE PROBLEM: can't read the storage".
# Rewrites that one bl in both overlay copies (0x280000, 0x300000) and recomputes the header FNV.
import sys, struct, hashlib
src, dst = sys.argv[1], sys.argv[2]
d = bytearray(open(src, 'rb').read())
assert hashlib.sha256(d).hexdigest().startswith('90e439b2'), 'unexpected input'
LK_VA = 0xffff000050f00000
SITE, OLD, NEW = 0xffff00004e00548c, LK_VA + 0x5a820, LK_VA + 0x5a724
def bl(pc, t): return struct.pack('<I', 0x94000000 | (((t - pc) >> 2) & 0x3ffffff))
for O in (0x280000, 0x300000):
    assert d[O:O+8] == b'MORPHOVL'
    ln, entry, ova, fnv = struct.unpack_from('<IIQI', d, O + 8)
    off = O + 64 + (SITE - (ova + 64))
    assert d[off:off+4] == bl(SITE, OLD), 'call site differs'
    d[off:off+4] = bl(SITE, NEW)
    h = 0x811c9dc5
    for x in d[O+64:O+64+ln]: h = ((h ^ x) * 0x01000193) & 0xffffffff
    struct.pack_into('<I', d, O + 24, h)
    print('copy %#x: fnv %08x -> %08x' % (O, fnv, h))
open(dst, 'wb').write(d)
print(dst, hashlib.sha256(d).hexdigest()[:8])

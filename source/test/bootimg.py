# Small but complete boot images for the tests: header v4 + a gzip kernel (nostart.c checks both at every start).
import gzip, struct, random
def kernel(n=0x30000, ver='5.10.209-Trinity', seed=1):
    r = random.Random(seed); return bytes(r.getrandbits(8) for _ in range(0x1000)) + bytes(n) + b'Linux version %s (x) #1 SMP\n' % ver.encode() + bytes(0x2000)
def boot(seed=1, ver=4, kern=None, size=0, osv=0):
    g = gzip.compress(kern if kern is not None else kernel(seed=seed), 6, mtime=0); h = bytearray(4096); h[:8] = b'ANDROID!'; struct.pack_into('<IIII', h, 8, len(g), 0, osv, 1584); struct.pack_into('<I', h, 40, ver)
    b = bytes(h) + g; b += bytes(-len(b) % 4096); return b.ljust(size, b'\0')

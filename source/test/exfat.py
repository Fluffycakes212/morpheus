# Independent exFAT reader / writer for the tests (not the lk code), written from Microsoft's public specification.
# make(path, mb, cluster, table, first) -> card made by mkfs.exfat; files(path, folder) -> what is in a folder (checksums,
# name hashes, bitmap checked on the way); fsck(path) = the official fsck.exfat; Card = writer, also "in one piece" files.
import os, struct, subprocess, zlib
SEC = 512
def up(s): return s.upper()
def name_hash(n):
    h = 0
    for b in up(n).encode('utf-16le'): h = (((h & 1) << 15) + (h >> 1) + b) & 0xffff
    return h
def set_sum(b):
    s = 0
    for i, x in enumerate(b):
        if i not in (2, 3): s = (((s & 1) << 15) + (s >> 1) + x) & 0xffff
    return s

def mbr(parts):                                 # [(type, first, sectors)]
    m = bytearray(512)
    for i, (t, a, n) in enumerate(parts): m[0x1be + 16 * i + 4] = t; struct.pack_into('<II', m, 0x1be + 16 * i + 8, a, n)
    m[510:] = b'\x55\xaa'; return bytes(m)
def gpt(parts, total):                          # [(first, sectors)]
    e = bytearray(128 * 128)
    for i, (a, n) in enumerate(parts):
        e[128 * i:128 * i + 16] = bytes.fromhex('a2a0d0ebe5b9334487c068b6b72699c7'); e[128 * i + 16] = i + 1
        struct.pack_into('<QQ', e, 128 * i + 32, a, a + n - 1)
    h = bytearray(512); h[:8] = b'EFI PART'
    struct.pack_into('<IIIIQQQQ', h, 8, 0x10000, 92, 0, 0, 1, total - 1, 34, total - 34)
    struct.pack_into('<QIII', h, 72, 2, 128, 128, zlib.crc32(e)); struct.pack_into('<I', h, 16, zlib.crc32(h[:92]))
    return mbr([(0xee, 1, total - 1)]) + bytes(h) + bytes(e)

def mkfs(path, first, nsec, cluster, extra=()):
    t = path + '.mk'
    with open(t, 'wb') as f: f.truncate(nsec * 512)
    r = subprocess.run(['mkfs.exfat', '-q', '-c', str(cluster), '-L', 'BIGCARD', *extra, t], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    subprocess.run(['dd', 'if=' + t, 'of=' + path, 'bs=512', 'seek=%d' % first, 'conv=sparse,notrunc', 'status=none'], check=True); os.remove(t)
def make(path, mb, cluster, table='mbr', extra=()):
    total = mb << 11; first = 0 if table is None else 2048
    with open(path, 'wb') as f:
        f.truncate(total * 512)
    mkfs(path, first, total - first - (34 if table == 'gpt' else 0), cluster, extra)
    if table:
        with open(path, 'r+b') as f: f.write(mbr([(7, first, total - first)]) if table == 'mbr' else gpt([(first, total - first - 34)], total))
    return path

class Vol:
    def __init__(self, path, mode='rb'):
        self.f = open(path, mode); s0 = self.rd(0, 512); cand = [0] + [struct.unpack_from('<I', s0, 0x1be + 16 * i + 8)[0] for i in range(4)]
        if s0[0x1c2] == 0xee: cand = [struct.unpack_from('<Q', self.rd(1024 + 128 * i, 128), 32)[0] for i in range(4)]
        self.base = next(c for c in cand if self.rd(c * 512 + 3, 8) == b'EXFAT   ') * 512
        b = self.rd(self.base, 512)
        self.len, = struct.unpack_from('<Q', b, 72); fo, fl, ho, self.nclus, self.root = struct.unpack_from('<5I', b, 80)
        self.flags, = struct.unpack_from('<H', b, 106); assert b[108] == 9; self.cb = 512 << b[109]
        self.fat_off = self.base + fo * 512; self.data = self.base + ho * 512; self.fat = bytearray(self.rd(self.fat_off, (self.nclus + 2) * 4))
        self.bm_at = None
        for e in self.raw_entries(self.chain(self.root)):
            if e[0] == 0x81: self.bm_at, self.bm_len = self.coff(struct.unpack_from('<I', e, 20)[0]), struct.unpack_from('<Q', e, 24)[0]
        self.bm = bytearray(self.rd(self.bm_at, self.bm_len))
    def rd(self, off, n): self.f.seek(off); return self.f.read(n)
    def wr(self, off, b): self.f.seek(off); self.f.write(b)
    def get(self, c): return struct.unpack_from('<I', self.fat, 4 * c)[0]
    def coff(self, c): return self.data + (c - 2) * self.cb
    def used(self, c): return self.bm[(c - 2) // 8] >> ((c - 2) & 7) & 1
    def chain(self, c, n=0):
        if n: return list(range(c, c + n))
        out = []
        while 2 <= c < self.nclus + 2: out.append(c); assert len(out) <= self.nclus, 'loop'; c = self.get(c)
        return out
    def raw_entries(self, cl):
        for c in cl:
            b = self.rd(self.coff(c), self.cb)
            for i in range(0, len(b), 32):
                if b[i] == 0: return
                yield b[i:i + 32]
    def ls(self, cl):
        es = list(self.raw_entries(cl)); out = []; i = 0
        while i < len(es):
            if es[i][0] != 0x85: i += 1; continue
            n = es[i][1]; s = es[i:i + n + 1]; assert len(s) == n + 1 and s[1][0] == 0xc0 and all(x[0] == 0xc1 for x in s[2:]), 'entry set'
            assert struct.unpack_from('<H', s[0], 2)[0] == set_sum(b''.join(s)), 'set checksum'
            nl = s[1][3]; name = b''.join(x[2:] for x in s[2:])[:2 * nl].decode('utf-16le'); assert len(s) - 2 == (nl + 14) // 15
            assert struct.unpack_from('<H', s[1], 4)[0] == name_hash(name), 'name hash'
            valid, = struct.unpack_from('<Q', s[1], 8); c, size = struct.unpack_from('<IQ', s[1], 20)
            cl2 = self.chain(c, -(-size // self.cb) if s[1][1] & 2 else 0) if size else []
            assert len(cl2) == -(-size // self.cb), 'chain length of ' + name; assert all(self.used(x) for x in cl2), 'bitmap of ' + name
            out.append(dict(name=name, attr=struct.unpack_from('<H', s[0], 4)[0], size=size, valid=valid, clus=c, cl=cl2, one=bool(s[1][1] & 2), at=i)); i += n + 1
        return out
    def find(self, folder):
        cl = self.chain(self.root)
        for comp in [x for x in folder.split('/') if x]:
            m = [e for e in self.ls(cl) if up(e['name']) == up(comp)]
            assert len(m) <= 1, 'twice: ' + comp
            if not m or not m[0]['attr'] & 0x10: return None
            cl = m[0]['cl']
        return cl

def files(path, folder='MORPHEUS'):
    v = Vol(path); cl = v.find(folder)
    if cl is None: return None, True
    out = {}
    for e in v.ls(cl):
        assert e['name'] not in out, 'twice: ' + e['name']
        out[e['name']] = dict(e, data=b''.join(v.rd(v.coff(c), v.cb) for c in e['cl'])[:e['size']] if not e['attr'] & 0x10 and e['size'] < 1 << 28 else None)
    return out, True

def fsck(path, in_use=False):              # in_use: the test stopped while the card was still open
    v = Vol(path); t = path + '.fs'
    subprocess.run(['dd', 'if=' + path, 'of=' + t, 'bs=512', 'skip=%d' % (v.base // 512), 'count=%d' % v.len, 'conv=sparse', 'status=none'], check=True)
    r = subprocess.run(['fsck.exfat', '-n', t], capture_output=True, text=True); os.remove(t)
    txt = r.stdout + r.stderr
    return r.returncode == 0 and 'clean' in txt and 'corrupted' not in txt.replace('files corrupted 0', '') and (in_use or not v.flags & 2), txt.strip().splitlines()[-4:]

class Card(Vol):
    """puts folders and files on the card; one=True: in one piece, no FAT links, as Windows and Android write them"""
    def __init__(self, path, one=True): super().__init__(path, 'r+b'); self.one = one; self.dirs = {'': (self.root, None)}; self.hint = 3
    def alloc(self, n, one):
        out, c = [], self.hint
        while len(out) < n:
            if not self.used(c): out.append(c)
            elif one: out = []
            c += 1
        self.hint = c
        for x in out: self.bm[(x - 2) // 8] |= 1 << ((x - 2) & 7)
        for a, b in zip(out, out[1:] + [0xffffffff]): struct.pack_into('<I', self.fat, 4 * a, 0x77777777 if one else b)  # rubbish on purpose: must not be read
        return out
    def put(self, folder, name, attr, first, size, one, valid=None):
        nl = len(name); need = 2 + (nl + 14) // 15; b = bytearray(32 * need); b[0] = 0x85; b[1] = need - 1; struct.pack_into('<H', b, 4, attr)
        for o in (8, 12, 16): struct.pack_into('<I', b, o, 0x5d8b0000)
        b[32] = 0xc0; b[33] = 3 if one and size else 1; b[35] = nl; struct.pack_into('<H', b, 36, name_hash(name))
        struct.pack_into('<Q', b, 40, size if valid is None else valid); struct.pack_into('<IQ', b, 52, first, size)
        for i in range(need - 2): b[64 + 32 * i] = 0xc1; x = name[15 * i:15 * i + 15].encode('utf-16le'); b[66 + 32 * i:66 + 32 * i + len(x)] = x
        struct.pack_into('<H', b, 2, set_sum(b)); cl = self.dirs[folder]; cl = self.chain(self.root) if cl[1] is None else cl[1]
        raw = bytearray(b''.join(self.rd(self.coff(c), self.cb) for c in cl)); i = 0
        while raw[i]: i += 32
        assert i + len(b) <= len(raw), 'test folder full'; raw[i:i + len(b)] = b
        for k, c in enumerate(cl): self.wr(self.coff(c), bytes(raw[k * self.cb:(k + 1) * self.cb]))
    def mkdir(self, path, nclus=1):
        parent, _, name = path.rpartition('/'); cl = self.alloc(nclus, self.one)
        for c in cl: self.wr(self.coff(c), bytes(self.cb))
        self.put(parent, name, 0x10, cl[0], nclus * self.cb, self.one); self.dirs[path] = (cl[0], cl)
    def add(self, folder, name, data, n83=None, valid=None, one=None, size=None):
        one = self.one if one is None else one; size = len(data) if size is None else size; cl = self.alloc(-(-size // self.cb), one) if size else [0]
        for k in range(-(-len(data) // self.cb)): self.wr(self.coff(cl[k]), bytes(data[k * self.cb:(k + 1) * self.cb]))
        self.put(folder, name, 0x20, cl[0], size, one, valid); return cl
    def close(self): self.wr(self.fat_off, bytes(self.fat)); self.wr(self.bm_at, bytes(self.bm)); self.f.close()

# Independent FAT32 writer for the tests (not the lk code): put folders and files with long names on a mkfs.fat card
# image, so the file manager has something to browse. Usage: c = Card(path); c.mkdir('ROMs'); c.add('ROMs', 'boot.img', data)
import struct

class Card:
    def __init__(self, path):
        self.f = open(path, 'r+b')
        s0 = self.rd(0, 512)
        self.base = struct.unpack_from('<I', s0, 0x1c6)[0] * 512 if s0[0x1c2] in (0x0b, 0x0c) else 0
        bs = self.rd(self.base, 512)
        _, self.spc, rsv, self.nfat = struct.unpack_from('<HBHB', bs, 11)
        self.fatsz, = struct.unpack_from('<I', bs, 0x24); self.root, = struct.unpack_from('<I', bs, 0x2c)
        self.fat_off = self.base + rsv * 512; self.data = self.fat_off + self.nfat * self.fatsz * 512
        self.cb = self.spc * 512
        self.fat = bytearray(self.rd(self.fat_off, self.fatsz * 512)); self.nclus = self.fatsz * 128
        self.dirs = {'': self.root}; self.n = 0; self.hint = 3
    def rd(self, off, n): self.f.seek(off); return self.f.read(n)
    def wr(self, off, b): self.f.seek(off); self.f.write(b)
    def get(self, c): return struct.unpack_from('<I', self.fat, 4 * c)[0] & 0x0fffffff
    def put(self, c, v): struct.pack_into('<I', self.fat, 4 * c, v)
    def alloc(self, n):
        out, c = [], self.hint
        while len(out) < n:
            if self.get(c) == 0: out.append(c)
            c += 1
        self.hint = c
        for a, b in zip(out, out[1:] + [0x0fffffff]): self.put(a, b)
        return out
    def chain(self, c):
        out = []
        while 2 <= c < 0x0ffffff8: out.append(c); c = self.get(c)
        return out
    def coff(self, c): return self.data + (c - 2) * self.cb
    def entries_add(self, dirc, ents):
        cl = self.chain(dirc); raw = bytearray(b''.join(self.rd(self.coff(c), self.cb) for c in cl))
        i = 0
        while i < len(raw) and raw[i] != 0: i += 32          # entries are only ever appended: the end marker
        while i + 32 * len(ents) >= len(raw):
            nc = self.alloc(1)[0]; self.put(cl[-1], nc); cl.append(nc); raw += bytes(self.cb)
        for k, e in enumerate(ents): raw[i + 32 * k:i + 32 * k + 32] = e
        for k, c in enumerate(cl): self.wr(self.coff(c), bytes(raw[k * self.cb:(k + 1) * self.cb]))
    def short(self, name, d):
        if d and name == name.upper() and len(name) <= 8 and '.' not in name: return name.ljust(11).encode()     # MORPHEUS, BOOT: lk looks these up by 8.3 name
        self.n += 1
        ext = name.rsplit('.', 1)[1].upper()[:3] if '.' in name and not d else ''
        return ('F%06d' % self.n).ljust(8).encode() + ext.ljust(3).encode()
    def dent(self, n83, attr, clus, size):
        e = bytearray(32); e[:11] = n83; e[11] = attr
        struct.pack_into('<H', e, 20, clus >> 16); struct.pack_into('<H', e, 26, clus & 0xffff); struct.pack_into('<I', e, 28, size)
        return bytes(e)
    def lfn(self, name, n83):
        s = 0
        for b in n83: s = (((s & 1) << 7) + (s >> 1) + b) & 0xff
        u = [ord(c) for c in name] + [0]; u += [0xffff] * (-len(u) % 13)
        parts = [u[i:i + 13] for i in range(0, len(u), 13)]; out = []
        for k in range(len(parts) - 1, -1, -1):
            e = bytearray(32); e[0] = (k + 1) | (0x40 if k == len(parts) - 1 else 0); e[11] = 0x0f; e[13] = s
            p = parts[k]
            for j, at in enumerate((1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30)): struct.pack_into('<H', e, at, p[j])
            out.append(bytes(e))
        return out
    def mkdir(self, path):
        parent, _, name = path.rpartition('/')
        c = self.alloc(1)[0]; self.wr(self.coff(c), bytes(self.cb))
        n83 = self.short(name, True)
        self.entries_add(self.dirs[parent], self.lfn(name, n83) + [self.dent(n83, 0x10, c, 0)])
        self.entries_add(c, [self.dent(b'.          ', 0x10, c, 0), self.dent(b'..         ', 0x10, 0 if not parent else self.dirs[parent], 0)])
        self.dirs[path] = c
    def add(self, folder, name, data, n83=None):
        cl = self.alloc(max(1, -(-len(data) // self.cb))) if data else [0]
        for k, c in enumerate(cl):
            if c: self.wr(self.coff(c), data[k * self.cb:(k + 1) * self.cb].ljust(self.cb, b'\0'))
        n83 = n83 or self.short(name, False)
        self.entries_add(self.dirs[folder], self.lfn(name, n83) + [self.dent(n83, 0x20, cl[0], len(data))])
    def close(self):
        for i in range(self.nfat): self.wr(self.fat_off + i * self.fatsz * 512, bytes(self.fat))
        self.f.close()

def sparse(raw, bs=4096):
    """Android sparse image of raw: zero blocks -> don't care, 0x55555555 blocks -> fill, rest raw"""
    ch = []; i = 0; nb = len(raw) // bs
    while i < nb:
        b = raw[i * bs:(i + 1) * bs]
        kind = 'z' if b == bytes(bs) else 'f' if b == b'\x55' * bs else 'r'
        j = i
        while j < nb and ('z' if raw[j * bs:(j + 1) * bs] == bytes(bs) else 'f' if raw[j * bs:(j + 1) * bs] == b'\x55' * bs else 'r') == kind: j += 1
        if kind == 'r': ch.append(struct.pack('<HHII', 0xcac1, 0, j - i, 12 + (j - i) * bs) + raw[i * bs:j * bs])
        elif kind == 'f': ch.append(struct.pack('<HHIII', 0xcac2, 0, j - i, 16, 0x55555555))
        else: ch.append(struct.pack('<HHII', 0xcac3, 0, j - i, 12))
        i = j
    return struct.pack('<IHHHHIIII', 0xed26ff3a, 1, 0, 28, 12, bs, nb, len(ch), 0) + b''.join(ch)

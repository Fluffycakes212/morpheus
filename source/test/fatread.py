# Independent FAT32 reader for the tests (not the lk code): files in a folder with their long names, and fsck.fat.
import os, struct, subprocess

def fat_files(path, folder='MORPHEUS'):
    b = open(path, 'rb').read() if os.path.getsize(path) < (512 << 20) else None
    f = open(path, 'rb')
    def rd(off, n): f.seek(off); return f.read(n)
    s0 = rd(0, 512); base = 0
    if s0[0x1c2] in (0x0b, 0x0c): base = struct.unpack_from('<I', s0, 0x1c6)[0] * 512
    bs = rd(base, 512)
    bps, spc, rsv, nfat = struct.unpack_from('<HBHB', bs, 11); fatsz, = struct.unpack_from('<I', bs, 0x24); root, = struct.unpack_from('<I', bs, 0x2c)
    fat_off = base + rsv * 512; data = fat_off + nfat * fatsz * 512; cb = spc * 512
    fat = rd(fat_off, fatsz * 512); fat2 = rd(fat_off + fatsz * 512, fatsz * 512)
    nxt = lambda c: struct.unpack_from('<I', fat, 4 * c)[0] & 0x0fffffff
    def chain(c):
        out = []
        while 2 <= c < 0x0ffffff8: out.append(c); c = nxt(c)
        return out
    def read_chain(c, size): return b''.join(rd(data + (x - 2) * cb, cb) for x in chain(c))[:size]
    def entries(c):
        raw = b''.join(rd(data + (x - 2) * cb, cb) for x in chain(c)); out = []; lfn = {}
        for i in range(0, len(raw), 32):
            d = raw[i:i + 32]
            if d[0] == 0: break
            if d[0] == 0xe5: lfn = {}; continue
            if d[11] == 0x0f:
                seq = d[0] & 0x1f
                ch = d[1:11] + d[14:26] + d[28:32]
                lfn[seq] = ''.join(chr(struct.unpack_from('<H', ch, k)[0]) for k in range(0, 26, 2))
                continue
            long = ''.join(lfn[k] for k in sorted(lfn)).split('\0')[0] if lfn else None; lfn = {}
            cl = struct.unpack_from('<H', d, 20)[0] << 16 | struct.unpack_from('<H', d, 26)[0]
            out.append(dict(short=d[:11].decode(), long=long, attr=d[11], clus=cl, size=struct.unpack_from('<I', d, 28)[0], when=(struct.unpack_from('<H', d, 16)[0], struct.unpack_from('<H', d, 22)[0])))   # write date, time
        return out
    c = root
    for comp in folder.split('/'):
        top = {e['short']: e for e in entries(c)}
        if comp.ljust(11) not in top: return None, fat == fat2
        c = top[comp.ljust(11)]['clus']
    files = {}
    for e in entries(c):
        if e['short'].startswith('.'): continue
        files[e['long'] or e['short']] = dict(e, data=read_chain(e['clus'], e['size']))
    return files, fat == fat2

def fsck(path):
    r = subprocess.run(['fsck.fat', '-n', path], capture_output=True, text=True)
    return r.returncode == 0, (r.stdout + r.stderr).strip().splitlines()[-3:]



def geometry(path):
    f = open(path, 'rb'); s0 = f.read(512); base = 0
    if s0[0x1c2] in (0x0b, 0x0c): base = struct.unpack_from('<I', s0, 0x1c6)[0] * 512
    f.seek(base); bs = f.read(512)
    bps, spc, rsv, nfat = struct.unpack_from('<HBHB', bs, 11); fatsz, = struct.unpack_from('<I', bs, 0x24)
    root, = struct.unpack_from('<I', bs, 0x2c)
    fat_off = base + rsv * 512
    return dict(base=base, spc=spc, nfat=nfat, fatsz=fatsz, root=root, fat_off=fat_off,
                data=fat_off + nfat * fatsz * 512, cb=spc * 512)

def to_old_layout(path):
    """MORPHEUS/BACKUP01 -> files right in MORPHEUS/ (the layout of the first engine), for the migration test"""
    g = geometry(path)
    with open(path, 'r+b') as f:
        def clus_off(c): return g['data'] + (c - 2) * g['cb']
        def find(dirc, name):
            f.seek(clus_off(dirc)); raw = f.read(g['cb'])
            for i in range(0, len(raw), 32):
                if raw[i] == 0: break
                if raw[i:i + 11] == name.ljust(11).encode() and raw[i + 11] != 0x0f:
                    return clus_off(dirc) + i, struct.unpack_from('<H', raw, i + 20)[0] << 16 | struct.unpack_from('<H', raw, i + 26)[0]
        mo, mc = find(g['root'], 'MORPHEUS'); bo, bc = find(mc, 'BACKUP01')
        f.seek(mo + 20); f.write(struct.pack('<H', bc >> 16)); f.seek(mo + 26); f.write(struct.pack('<H', bc & 0xffff))
        f.seek(clus_off(bc) + 32 + 20); f.write(b'\0\0'); f.seek(clus_off(bc) + 32 + 26); f.write(b'\0\0')   # ".." = root
        for k in range(g['nfat']):            # free the old MORPHEUS cluster (one cluster)
            f.seek(g['fat_off'] + k * g['fatsz'] * 512 + 4 * mc); f.write(b'\0\0\0\0')

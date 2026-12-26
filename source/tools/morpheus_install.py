#!/usr/bin/env python3
"""morpheus-install: put a ROM zip into an extra ROM of a phone with Morpheus multi-boot (2.0 or newer).
Phones: Infinix Note 30 (X6833B), Note 30 Pro (X678B), TECNO POVA 5 (LH7n); tablet: TECNO MegaPad 11 (T1101, experimental).

  morpheus_install.py ROM.zip                 prepare the images and flash them into ROM 2 (asks before writing)
  morpheus_install.py ROM.zip --rom 3         ... into ROM 3
  morpheus_install.py ROM.zip --prepare-only  only build the images (no phone needed; X6833B, or the phone in fastboot)
  morpheus_install.py ROM.zip --rom 1 --keep-data   update Main (must be the active ROM); its data is never erased
  --keep-data        don't clear that ROM's data (update of the same ROM)
  --no-firmware-check  skip the comparison of the zip's firmware with the phone's

Only these partitions are ever written, under the name r<N>_... (Main: the slot a ones and super, never its metadata / userdata): boot init_boot vendor_boot dtbo vbmeta
vbmeta_system vbmeta_vendor super (metadata and userdata are cleared). lk, preloader, modem, tee, logo and everything
else in the zip is listed as skipped. Zips: full OTA (payload.bin), a package of *.img files with super.img, or a recovery
zip with system.img.zst, vendor.img.zst ... (its script is never run; a missing dtbo / vbmeta is copied from the running ROM).
Needs Python 3.8+, fastboot (platform-tools 34 or newer), pyusb, and for .zst files the program zstd or the Python package zstandard.
Windows: pip install pyusb libusb-package zstandard"""
import threading, sys, os, struct, hashlib, zipfile, bz2, lzma, argparse, subprocess, shutil, re, tempfile
if os.path.dirname(os.path.abspath(__file__)) not in sys.path: sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))      # python -I leaves it out
from morpheus_lang import L, P, T, shown

sys.path.insert(1, os.path.join(os.path.dirname(os.path.abspath(__file__)), '_tools', 'lib'))     # packages fetched by morpheus_menu.py

BOOT = ['init_boot', 'vendor_boot', 'dtbo', 'vbmeta', 'vbmeta_system', 'vbmeta_vendor', 'boot']     # boot last: it marks the ROM as installed
MAGIC = {'boot': b'ANDROID!', 'init_boot': b'ANDROID!', 'vendor_boot': b'VNDRBOOT', 'vbmeta': b'AVB0', 'vbmeta_system': b'AVB0',
         'vbmeta_vendor': b'AVB0', 'dtbo': b'\xd7\xb7\xab\x1e'}
DYN = ['system', 'system_ext', 'product', 'vendor', 'vendor_dlkm', 'odm', 'odm_dlkm']
BORROW = ['dtbo', 'vbmeta', 'vbmeta_system', 'vbmeta_vendor']       # a recovery zip leaves these as they are on the phone
GROUP_MAX = 10173579264                     # 'main' group of the stock super (X6833B; read from the phone when it is connected)
NEED = ['boot', 'vendor_boot', 'vbmeta', 'super']
CLEAR = ['metadata', 'userdata']
SUPER_SIZE = 10175676416                    # X6833B; read from the phone when it is connected
SIZES = {'boot': 64 << 20, 'vendor_boot': 64 << 20, 'init_boot': 8 << 20, 'dtbo': 8 << 20, 'vbmeta': 8 << 20,
         'vbmeta_system': 8 << 20, 'vbmeta_vendor': 8 << 20}
PHONES = {'x6833b': 'Infinix Note 30 (X6833B)', 'x678b': 'Infinix Note 30 Pro (X678B)', 'lh7n': 'TECNO POVA 5 (LH7n)', 't1101': 'TECNO MegaPad 11 (T1101)'}
PRODUCT = 'x6833b'                          # the connected phone (Phone.check), else --phone

def which(product):
    """fastboot product -> PHONES key, or None"""
    return next((k for k in PHONES if k in product.lower()), None)
FIRMWARE = ['tee', 'scp', 'sspm', 'spmfw', 'mcupm', 'gz', 'dpm', 'pi_img', 'tkv', 'md1img', 'connsys_bt', 'connsys_gnss', 'connsys_wifi']

class Stop(Exception): pass

# ---------- payload.bin (update_engine, full OTA) ----------
def varint(b, i):
    v = s = 0
    while True:
        c = b[i]; i += 1; v |= (c & 127) << s; s += 7
        if c < 128: return v, i
def fields(b):
    i = 0
    while i < len(b):
        k, i = varint(b, i); t = k & 7
        if t == 0: v, i = varint(b, i)
        elif t == 2: n, i = varint(b, i); v = b[i:i+n]; i += n
        elif t == 1: v = b[i:i+8]; i += 8
        elif t == 5: v = b[i:i+4]; i += 4
        else: raise Stop(T('payload.bin: unknown field type %d', t))
        yield k >> 3, v
def info(b):
    d = dict(fields(b)); return d.get(1, 0), d.get(2, b'')
def extents(l):
    out = []
    for b in l: d = dict(fields(b)); out.append((d.get(1, 0), d.get(2, 0)))
    return out

class Payload:
    def __init__(s, f):
        s.f = f; h = f.read(24)
        if h[:4] != b'CrAU' or struct.unpack('>Q', h[4:12])[0] != 2: raise Stop(T('payload.bin: not a version 2 payload'))
        ml, sl = struct.unpack('>QI', h[12:24]); m = f.read(ml); s.base = 24 + ml + sl
        s.bs, s.parts, s.groups, s.minor = 4096, {}, [], 0
        for k, v in fields(m):
            if k == 3: s.bs = v
            elif k == 12: s.minor = v
            elif k == 13:
                p = dict(name='', ops=[], old=False)
                for a, b in fields(v):
                    if a == 1: p['name'] = b.decode()
                    elif a == 6: p['old'] = True
                    elif a == 7: p['size'], p['sha'] = info(b)
                    elif a == 8:
                        o = dict(type=0, off=0, len=0, dst=[], src=0, sha=b'')
                        for c, d in fields(b):
                            if c == 1: o['type'] = d
                            elif c == 2: o['off'] = d
                            elif c == 3: o['len'] = d
                            elif c == 6: o['dst'].append(d)
                            elif c == 4: o['src'] += 1
                            elif c == 8: o['sha'] = d
                        o['dst'] = extents(o['dst']); p['ops'].append(o)
                s.parts[p['name']] = p
            elif k == 15:
                for a, b in fields(v):
                    if a == 1:
                        g = dict(name='', size=0, parts=[])
                        for c, d in fields(b):
                            if c == 1: g['name'] = d.decode()
                            elif c == 2: g['size'] = d
                            elif c == 3: g['parts'].append(d.decode())
                        s.groups.append(g)
        bad = [p['name'] for p in s.parts.values() if p['old'] or any(o['type'] not in (0, 1, 6, 7, 8) or o['src'] for o in p['ops'])]
        if s.minor or bad: raise Stop(T('this is an incremental update, not a full ROM'))
    def extract(s, name, path):
        p = s.parts[name]
        with open(path, 'wb') as o:
            o.truncate(p['size'])
            for op in p['ops']:
                if op['type'] in (6, 7): continue
                s.f.seek(s.base + op['off']); d = s.f.read(op['len'])
                if op['sha'] and hashlib.sha256(d).digest() != op['sha']: raise Stop(T('%s: the zip is damaged (checksum)', name))
                d = bz2.decompress(d) if op['type'] == 1 else lzma.decompress(d) if op['type'] == 8 else d
                for a, n in op['dst']: o.seek(a*s.bs); o.write(d[:n*s.bs]); d = d[n*s.bs:]
            o.truncate(p['size'])
        if p['sha'] and sha(path) != p['sha'].hex(): raise Stop(T('%s: checksum of the unpacked image is wrong', name))

def sha(path, n=None):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        left = os.path.getsize(path) if n is None else n
        while left: b = f.read(min(left, 4 << 20)); h.update(b); left -= len(b)
    return h.hexdigest()

# ---------- super image (liblp metadata) ----------
def lp_meta(parts, groups, size, virtual_ab, slots=3, maxsz=65536):
    """parts: [(name, group name, attributes, [(sector, count)])], groups: [(name, max)] without 'default' -> (geometry, metadata)"""
    nm = lambda s: s.encode().ljust(36, b'\0')
    gl = [('default', 0)] + groups; pt = et = gt = b''; ne = 0
    for n, g, at, ex in parts:
        pt += struct.pack('<36sIIII', nm(n), at, ne, len(ex), [x[0] for x in gl].index(g)); ne += len(ex)
        for a, c in ex: et += struct.pack('<QIQI', c, 0, a, 0)
    for n, m in gl: gt += struct.pack('<36sIQ', nm(n), 0, m)
    first = -(-(4096 + 2*4096 + 2*slots*maxsz) // (1 << 20)) * 2048
    bt = struct.pack('<QIIQ36sI', first, 512 << 10, 0, size, nm('super'), 0)
    tab = pt + et + gt + bt; hs = 256 if virtual_ab else 128; off = 0; desc = b''
    for t, n, z in ((pt, len(parts), 52), (et, ne, 24), (gt, len(gl), 48), (bt, 1, 64)):
        desc += struct.pack('<III', off, n, z); off += len(t)
    def hdr(c): return (struct.pack('<IHHI32sI32s', 0x414C5030, 10, 2 if virtual_ab else 0, hs, c, len(tab), hashlib.sha256(tab).digest()) + desc
                        + (struct.pack('<I', 1) if virtual_ab else b'')).ljust(hs, b'\0')
    meta = hdr(hashlib.sha256(hdr(bytes(32))).digest()) + tab
    if len(meta) > maxsz: raise Stop(T('super metadata too big'))
    def geo(c): return struct.pack('<II32sIII', 0x616C4467, 52, c, maxsz, slots, 4096)
    return geo(hashlib.sha256(geo(bytes(32))).digest()).ljust(4096, b'\0'), meta.ljust(maxsz, b'\0')

def lp_read(f):
    """metadata slot 0 of a raw super image -> dict; every checksum checked"""
    f.seek(4096); g = f.read(4096); mg, sz, c, maxsz, slots, bs = struct.unpack_from('<II32sIII', g)
    if mg != 0x616C4467 or hashlib.sha256(g[:8] + bytes(32) + g[40:sz]).digest() != c: raise Stop(T('super.img: not a super image'))
    f.seek(12288); m = f.read(maxsz); mg, ma, mi, hs, hc, ts, tc = struct.unpack_from('<IHHI32sI32s', m)
    if mg != 0x414C5030 or hashlib.sha256(m[:12] + bytes(32) + m[44:hs]).digest() != hc or hashlib.sha256(m[hs:hs+ts]).digest() != tc:
        raise Stop(T('super.img: metadata damaged'))
    d = [struct.unpack_from('<III', m, 80 + 12*i) for i in range(4)]; t = m[hs:hs+ts]; cs = lambda b: b.split(b'\0')[0].decode()
    ext = [struct.unpack_from('<QIQI', t, d[1][0] + i*24) for i in range(d[1][1])]
    grp = [(cs(t[d[2][0]+i*48:][:36]), struct.unpack_from('<Q', t, d[2][0] + i*48 + 40)[0]) for i in range(d[2][1])]
    parts = []
    for i in range(d[0][1]):
        n, at, fe, c, gi = struct.unpack_from('<36sIIII', t, d[0][0] + i*52)
        parts.append((cs(n), grp[gi][0], at, [(e[2], e[0]) for e in ext[fe:fe+c]]))
    flags = struct.unpack_from('<I', m, 128)[0] if hs >= 132 else 0
    return dict(parts=parts, groups=grp[1:], size=struct.unpack_from('<Q', t, d[3][0] + 16)[0], vab=bool(flags & 1), slots=slots, minor=mi, first=struct.unpack_from('<Q', t, d[3][0])[0], maxsz=maxsz)

def build_super(path, imgs, groups, snapshot):
    """imgs {name: image file}; groups [(name, max size, [partitions])]"""
    pos = 2048; parts = []; gl = []
    for g, mx, names in groups:
        gl += [(g + '_a', mx), (g + '_b', mx)]
        for n in names:
            sz = os.path.getsize(imgs[n]); c = -(-sz // 4096)*8
            parts += [(n + '_a', g + '_a', 1, [(pos, c)] if c else []), (n + '_b', g + '_b', 1, [])]; pos += -(-c // 2048)*2048
        used = sum(os.path.getsize(imgs[n]) for n in names)
        if mx and used > mx: raise Stop(T('group %s: images are bigger than the ROM allows', g))
    if pos*512 > SUPER_SIZE: raise Stop(T('the ROM needs a super partition of %.1f GB, the phone has %.1f GB', pos*512/1e9, SUPER_SIZE/1e9))
    geo, meta = lp_meta(parts, gl, SUPER_SIZE, snapshot)
    with open(path, 'wb') as o:
        o.truncate(pos*512); o.seek(4096); o.write(geo*2 + meta*6)
        for n, g, a, ex in parts:
            if ex:
                o.seek(ex[0][0]*512)
                with open(imgs[n[:-2]], 'rb') as i:
                    while (b := i.read(4 << 20)): o.seek(len(b), 1) if not any(b) else o.write(b)

# ---------- zip -> images ----------
def zst_size(z, name):
    """unpacked size from the .zst header; the Python package does not report a file that ends too early"""
    import zstandard
    with z.open(name) as f: n = zstandard.frame_content_size(f.read(64))
    return n if n >= 0 else None

def copy_out(src, o, name):
    """stream -> file with holes for zeros; an Android sparse image (simg) is expanded to the plain image on the way"""
    def rd(n):
        b = b''
        while len(b) < n and (c := src.read(n - len(b))): b += c
        return b
    h = rd(28)
    if h[:4] != b'\x3a\xff\x26\xed':
        b = h
        while b: o.seek(len(b), 1) if not any(b) else o.write(b); b = src.read(4 << 20)
        return
    major, _, fhs, chs, bs, blocks, chunks = struct.unpack_from('<HHHHIII', h, 4)
    if major != 1 or fhs < 28 or chs < 12 or not bs or bs % 4: raise Stop(T('%s: unknown sparse image version', name))
    rd(fhs - 28); at = 0
    for _ in range(chunks):
        c = rd(chs)
        if len(c) < 12: raise Stop(T('%s: the sparse image ends too early', name))
        typ, _, nblk, total = struct.unpack_from('<HHII', c); rd(chs - 12); body = total - chs; size = nblk * bs
        if typ == 0xcac1:                               # raw
            if body != size: raise Stop(T('%s: damaged sparse image', name))
            left = size
            while left:
                b = rd(min(left, 4 << 20))
                if not b: raise Stop(T('%s: the sparse image ends too early', name))
                o.seek(len(b), 1) if not any(b) else o.write(b); left -= len(b)
        elif typ == 0xcac2:                             # fill with a 4-byte value
            v = rd(4)
            if body != 4 or len(v) < 4: raise Stop(T('%s: damaged sparse image', name))
            if not any(v): o.seek(size, 1)
            else:
                piece = v * ((1 << 20) // 4); left = size
                while left: k = min(left, len(piece)); o.write(piece[:k]); left -= k
        elif typ == 0xcac3: rd(body); o.seek(size, 1)   # don't care
        elif typ == 0xcac4: rd(body); continue          # crc32: no data
        else: raise Stop(T('%s: damaged sparse image (chunk type %#x)', name, typ))
        at += nblk
    if at != blocks: raise Stop(T('%s: damaged sparse image (%d of %d blocks)', name, at, blocks))
    o.truncate(blocks * bs)

def unpack(z, name, path):
    """one zip entry -> file with holes for zeros; .zst is decompressed"""
    with z.open(name) as i, open(path, 'wb') as o:
        p = None
        if name.endswith('.zst') and not shutil.which('zstd'):
            try: import zstandard
            except ImportError: raise Stop(T('install the program "zstd" or the Python package "zstandard" first'))
            src = zstandard.ZstdDecompressor().stream_reader(i, read_across_frames=True); check_end = zst_size(z, name)
        elif name.endswith('.zst'):
            p = subprocess.Popen(['zstd', '-dcq'], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
            def feed():
                try: shutil.copyfileobj(i, p.stdin, 1 << 20)
                except Exception: p.kill()      # damaged zip: the exit code below tells
                finally:
                    try: p.stdin.close()
                    except OSError: pass
            t = threading.Thread(target=feed); t.start(); src = p.stdout
        else: src = i
        try: copy_out(src, o, name)
        except Stop: raise
        except Exception as e:
            if p or type(e).__name__ != 'ZstdError': raise
            raise Stop(T('%s: the zip is damaged', name))
        o.truncate()
        if name.endswith('.zst') and not p and check_end not in (None, o.tell()): raise Stop(T('%s: the zip is damaged', name))
        if p:
            t.join()
            if p.wait(): raise Stop(T('%s: the zip is damaged', name))

def prepare_recovery(z, files, work):
    out, imgs = {}, {}
    for n in DYN + BOOT:
        src = files.get(n)
        if n == 'vendor_boot' and not src and 'recovery' in files:
            with z.open(files['recovery']) as f: src = files['recovery'] if f.read(8) == MAGIC[n] else None    # recovery lives in vendor_boot
        if not src: continue
        t = os.path.join(work, n + '.img'); unpack(z, src, t); (imgs if n in DYN else out)[n] = t
        P('  unpacked %-16s %8.1f MB', n, os.path.getsize(t)/1e6)
        files = {k: v for k, v in files.items() if v != src}
    for n in ('system', 'vendor'):
        if n not in imgs: raise Stop(T('the ROM zip has no %s', n))
    for n, t in imgs.items():
        with open(t, 'rb') as f: f.seek(1024); h = f.read(64)
        if h[:4] != b'\xe2\xe1\xf5\xe0' and h[56:58] != b'\x53\xef': raise Stop(T('%s.img is neither an erofs nor an ext4 image', n))
    out['super'] = os.path.join(work, 'super.img'); P('  building super.img')
    build_super(out['super'], imgs, [('main', GROUP_MAX, list(imgs))], True)
    for t in imgs.values(): os.remove(t)
    return out, sorted(files)

def borrow_main(ph, out, work):
    """update of Main from a zip without vbmeta: Main keeps its own dtbo and vbmeta_*; vbmeta only gets verity / verification off"""
    if 'vbmeta' in out: return
    t = os.path.join(work, 'vbmeta.img'); ph.fetch('vbmeta_a', t)
    with open(t, 'r+b') as f:
        f.seek(120); v = struct.unpack('>I', f.read(4))[0]
        if v & 3 != 3: f.seek(120); f.write(struct.pack('>I', v | 3)); out['vbmeta'] = t

def borrow(ph, out, work):
    """dtbo + vbmeta of the running ROM for a zip without them; verity / verification off, as such a zip's own script does"""
    for n in BORROW:
        if n in out: continue
        t = os.path.join(work, n + '.img'); ph.fetch(n + '_a', t); out[n] = t
        if n == 'vbmeta':
            with open(t, 'r+b') as f: f.seek(120); v = struct.unpack('>I', f.read(4))[0]; f.seek(120); f.write(struct.pack('>I', v | 3))
        P('  copied from the running ROM: %s', n)

def prepare(zp, work):
    """-> ({partition: file}, skipped names, {firmware name: (size, sha256)})"""
    z = zipfile.ZipFile(zp); names = z.namelist(); out, skip, fw = {}, [], {}; lent = []
    meta = next((n for n in names if n.endswith('META-INF/com/android/metadata')), None)
    if meta:
        m = dict(l.split('=', 1) for l in z.read(meta).decode('utf-8', 'replace').splitlines() if '=' in l)
        if m.get('pre-device') and PRODUCT not in m['pre-device'].lower(): raise Stop(T('this ROM is for %s, not for the %s', m['pre-device'], PRODUCT.upper()))
    elif PRODUCT not in os.path.basename(zp).lower(): P('NOTE: the zip does not say which phone it is for. Make sure it is an %s ROM.', PRODUCT.upper())
    pay = next((n for n in names if os.path.basename(n) == 'payload.bin'), None)
    if pay:
        f = z.open(pay)
        if z.getinfo(pay).compress_type != zipfile.ZIP_STORED:      # seeking in a compressed entry is too slow
            P('unpacking payload.bin ...'); t = os.path.join(work, 'payload.bin')
            with open(t, 'wb') as o: shutil.copyfileobj(f, o, 4 << 20)
            f = open(t, 'rb')
        p = Payload(f); dyn = [n for g in p.groups for n in g['parts']]
        if not dyn: raise Stop(T('payload.bin names no dynamic partitions'))
        miss = [n for n in dyn if n not in p.parts]
        if miss: raise Stop(T('payload.bin: missing %s', ', '.join(miss)))
        skip = [n for n in p.parts if n not in dyn and n not in BOOT]; imgs = {}
        fw = {n: (p.parts[n]['size'], p.parts[n]['sha'].hex()) for n in skip if n in FIRMWARE}
        for n in [n for n in BOOT if n in p.parts] + dyn:
            P('  unpacking %-16s %8.1f MB', n, p.parts[n]['size']/1e6); t = os.path.join(work, n + '.img'); p.extract(n, t); (imgs if n in dyn else out)[n] = t
        out['super'] = os.path.join(work, 'super.img'); P('  building super.img')
        build_super(out['super'], imgs, [(g['name'], g['size'], g['parts']) for g in p.groups], True)
        for t in imgs.values(): os.remove(t)
    else:
        files = {}
        for n in names:
            b, e = os.path.splitext(os.path.basename(n))
            if e.lower() in ('.img', '.bin') and b: files[b] = n
        zf = {}
        for n in names:
            m = re.match(r'(.+)\.(?:img|bin)(?:\.zst)?$', os.path.basename(n))
            if m: zf[m.group(1)] = n
        if 'super' not in files and 'system' in zf:
            out, skip = prepare_recovery(z, zf, work); lent = [n for n in BORROW if n not in out]
            check(out, lent); return out, skip, fw
        if 'super' not in files: raise Stop(T('no payload.bin and no super.img in this zip: this kind of ROM zip is not supported'))
        for n in BOOT + ['super']:
            src = files.get(n + '_a') or files.get(n)
            if not src: continue
            P('  unpacking %-16s %8.1f MB', n, z.getinfo(src).file_size/1e6); out[n] = os.path.join(work, n + '.img')
            with z.open(src) as i, open(out[n], 'wb') as o:
                copy_out(i, o, n + '.img'); o.truncate()
        skip = sorted({re.sub('_[ab]$', '', n) for n in files} - set(out) - {'super'})
        for n in FIRMWARE:
            src = files.get(n + '_a') or files.get(n)
            if src:
                h = hashlib.sha256(); sparse = False
                with z.open(src) as i:
                    while (b := i.read(4 << 20)):
                        if i.tell() == len(b) and b[:4] == b'\x3a\xff\x26\xed': sparse = True; break   # can't be compared as it is
                        h.update(b)
                if not sparse: fw[n] = (z.getinfo(src).file_size, h.hexdigest())
    check(out); return out, skip, fw

def check(out, lent=()):
    miss = [n for n in NEED if n not in out and n not in lent]
    if miss: raise Stop(T('the ROM zip has no %s', ', '.join(miss)))
    for n, t in out.items():
        sz = os.path.getsize(t)
        if n == 'super':
            with open(t, 'rb') as f:
                if f.read(4) == b'\x3a\xff\x26\xed': raise Stop(T('super.img is still in the sparse format'))
                f.seek(0)
                m = lp_read(f)
            if sz > SUPER_SIZE or m['size'] > SUPER_SIZE: raise Stop(T('super.img is too big for this phone'))
            if any(p[0].endswith('-cow') for p in m['parts']): P('NOTE: this super.img was read from a phone in the middle of an update. Such a ROM may not start.')
            if not any(p[0] == 'system_a' and p[3] for p in m['parts']): raise Stop(T('super.img has no system for slot a'))
            continue
        with open(t, 'rb') as f: h = f.read(8); blank = n == 'init_boot' and not any(h) and not any(f.read())     # unused on this phone: all zero in the stock ROM
        if not blank and not h.startswith(MAGIC[n]): raise Stop(T('%s.img does not look like a %s image', n, n))
        if sz > SIZES[n]: raise Stop(T('%s.img is too big', n))

# ---------- phone ----------
def target(rom, part):
    """the only place that makes partition names for writing"""
    if rom == 1:                                # Main, while it is the active ROM: never its data
        assert part in BOOT or part == 'super', part
        return part if part == 'super' else part + '_a'
    assert rom in range(2, 8) and (part in BOOT or part in CLEAR or part == 'super'), part
    return 'r%d_%s' % (rom, part)

class Phone:
    def __init__(s, serial=None): s.base = ['fastboot'] + (['-s', serial] if serial else [])
    def run(s, *a, show=False):
        r = subprocess.run(s.base + list(a), capture_output=not show, text=True)
        if r.returncode:
            l = (r.stderr or '').strip().splitlines()      # the phone's reason is in "FAILED (remote: '...')", not the last line
            why = next((m.group(1) for m in map(re.compile(r"FAILED \(remote: '?(.*?)'?\)").search, l) if m), l[-1] if l else '?')
            raise Stop(T('fastboot %s failed', ' '.join(a[:2])) if show else T('fastboot %s failed: %s', ' '.join(a[:2]), why))
        return '' if show else r.stdout + r.stderr
    def check(s, rom):
        dev = [l for l in subprocess.run(['fastboot', 'devices'], capture_output=True, text=True).stdout.splitlines() if l.strip()]
        if len(dev) != 1 and len(s.base) == 1: raise Stop(T('connect one phone in fastboot mode (found %d)', len(dev)))
        global PRODUCT
        pr = s.run('getvar', 'product'); k = which(pr)
        if not k: raise Stop(T('this phone is not supported (%s): only %s', pr.splitlines()[0], ', '.join(PHONES.values())))
        PRODUCT = k
        if 'current-slot: a' not in s.run('getvar', 'current-slot'): raise Stop(T('the phone must run from slot a'))
        try: l = s.run('oem', 'rom', 'list')
        except Stop: raise Stop(T('this Morpheus has no multi-boot (2.0 or newer is needed)'))
        roms = {int(m.group(1)): m.group(2) for m in re.finditer(r'(\d): .+?, (active|ready|empty|incomplete)\b', l)}
        if 'tables: ok' not in l: raise Stop(T('the partition table needs a repair: restart the phone once'))
        if rom not in roms: raise Stop(T('there is no ROM %d on the phone: make it in Morpheus (ROMs > Add a ROM)', rom))
        if rom == 1:
            if roms[1] != 'active': raise Stop(T('Main must be the active ROM: choose it in Morpheus (ROMs) first'))
            return 'active'
        if roms[rom] == 'active': raise Stop(T('ROM %d is active: switch to another ROM first', rom))
        if roms[rom] == 'incomplete': raise Stop(T('ROM %d has missing partitions', rom))
        return roms[rom]
    def super_size(s, rom, work):
        """every ROM's super is as big as Main's: read the running ROM's super header (size, group) and check it against
        the size Morpheus lists for the target ROM"""
        global SUPER_SIZE, GROUP_MAX
        t = os.path.join(work, 'super_head.img'); s.fetch('super', t, 12288 + 65536)
        with open(t, 'rb') as f: m = lp_read(f)
        os.remove(t); g = [x for n, x in m['groups'] if n.startswith('main')]
        listed = re.search(r'%d: .+?, (?:active|ready|empty|incomplete), system ([\d.]+) GB' % rom, s.run('oem', 'rom', 'list'))
        if not listed or abs(float(listed.group(1)) - m['size'] / 1e9) > 0.051:
            raise Stop(T('the super size of the phone (%.2f GB) does not match ROM %d (%s)', m['size'] / 1e9, rom, listed.group(1) + ' GB' if listed else T('no size listed')))
        SUPER_SIZE = m['size']; GROUP_MAX = g[0] if g and g[0] else SUPER_SIZE - (2 << 20)
    def raw(s):
        here = os.path.dirname(os.path.abspath(__file__)); py = os.path.join(here, '..', '.venv', 'bin', 'python')
        return os.environ.get('MORPHEUS_FBFETCH', '').split() or ([py, '-I'] if os.path.exists(py) else [sys.executable]) + [os.path.join(here, 'fbfetch.py')]
    def check_reader(s):
        """before anything is written: does reading back work on this PC?"""
        r = subprocess.run(s.raw() + ['--cmd', 'getvar:product'], capture_output=True, text=True)
        if r.returncode or which(r.stdout) != PRODUCT:
            raise Stop(T('the USB reader (fbfetch.py) does not work on this PC: %s\nInstall its packages: pip install pyusb libusb-package', ((r.stderr or r.stdout).strip().splitlines() or ['?'])[-1]))
    def fetch(s, part, path, size=None):
        """whole partition, or its first `size` bytes. lk publishes sizes for a few partitions only and the fastboot program
        refuses the others, so those go through fbfetch.py (needs pyusb), as do parts of a partition"""
        for i in range(3):              # lk's fetch sometimes breaks off
            try:
                if size is None: s.run('fetch', part, path); return
                break
            except Stop as e:
                if 'Invalid partition size' in str(e):
                    size = SIZES.get(re.sub('^r[2-7]_|_[ab]$', '', part))
                    if not size: raise
                    break
                if i == 2: raise
        for i in range(3):
            r = subprocess.run(s.raw() + [part, '0', str(size), path], capture_output=True, text=True)
            if not r.returncode and os.path.exists(path) and os.path.getsize(path) == size: return
        raise Stop(T('reading %s failed: %s', part, ((r.stderr or r.stdout).strip().splitlines() or ['?'])[-1]))
    def flash(s, rom, part, path): s.run('flash', target(rom, part), path, show=True)

def install(ph, rom, out, fw, work, keep, yes):
    state = ph.check(rom); diff = []
    if rom == 1: borrow_main(ph, out, work); check(out, BORROW)
    else: borrow(ph, out, work); check(out)
    for n, (sz, h) in fw.items():
        t = os.path.join(work, 'fw.img')
        try: ph.fetch(n + '_a', t, sz)
        except Stop: continue
        if os.path.getsize(t) < sz or sha(t, sz) != h: diff.append(n)
    if diff: P('\nWARNING: this ROM was made for other firmware than the phone has: %s.\nThe phone keeps its own. The ROM may not start, or have no signal / sound / Bluetooth.', ', '.join(diff))
    if rom == 1: P('\nMain will be updated. Its apps and files are not erased, the other ROMs are not touched.\n'
                       'The zip must be a newer version of the same ROM. Back up your files first.')
    elif keep: P('\nROM %d (%s now) will be overwritten, its data kept. Main is not touched.', rom, T(state))
    else: P('\nROM %d (%s now) will be overwritten and its data ERASED. Main is not touched.', rom, T(state))
    P('Writes: %s', ', '.join(target(rom, n) for n in ['super'] + [n for n in BOOT if n in out] + ([] if keep or rom == 1 else CLEAR)))
    if not yes and input(L('Type "yes" to go on: ')).strip().lower() != 'yes': raise Stop(T('nothing was written'))
    zero = os.path.join(work, 'zero.img')
    with open(zero, 'wb') as f: f.write(bytes(1 << 20))
    ph.flash(rom, 'boot', zero)                     # from here until boot is written the ROM can't start half updated
    with open(zero, 'wb') as f: f.write(bytes(32 << 20))
    if not keep and rom != 1:
        for n in CLEAR: ph.flash(rom, n, zero)
    for n in BOOT[:-1]:                             # nothing of the previous ROM stays behind
        if n not in out and rom != 1: ph.flash(rom, n, zero if SIZES[n] > 32 << 20 else shrink(zero, work))
    for n in ['super'] + [n for n in BOOT if n in out]:
        ph.flash(rom, n, out[n])
        P('  reading %s back ...', target(rom, n)); z = os.path.getsize(out[n])
        t = os.path.join(work, 'back.img'); ph.fetch(target(rom, n), t, z if n == 'super' else None); same = sha(t, z) == sha(out[n]); os.remove(t)
        if not same: raise Stop(T('%s: read back differs. %s can\'t start now; run this again', n, name(rom)))
    if rom == 1: P('\nDone. Main is updated: restart the phone (fastboot reboot).')
    else: P('\nDone. ROM %d is installed: restart and choose it under ROMs (2.1: Select ROM).', rom)

def name(rom): return 'Main' if rom == 1 else 'ROM %d' % rom

def shrink(zero, work):
    t = os.path.join(work, 'zero1.img')
    with open(t, 'wb') as f: f.write(bytes(1 << 20))
    return t

def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument('zip'); a.add_argument('--rom', type=int, default=2, choices=range(1, 8), help='1 = Main (update only), 2..7 = extra ROMs; default 2'); a.add_argument('--prepare-only', action='store_true')
    a.add_argument('--keep-data', action='store_true'); a.add_argument('--no-firmware-check', action='store_true'); a.add_argument('--yes', action='store_true', help="don't ask")
    a.add_argument('--phone', choices=sorted(PHONES), default='x6833b', help='with --prepare-only and no phone connected: which phone (only x6833b; the others need the device connected)')
    a.add_argument('--work', help='folder for the unpacked images (default: next to the zip)'); a.add_argument('-s', '--serial'); o = a.parse_args()
    work = None
    try:
        if o.rom == 1 and not o.keep_data and not o.prepare_only: raise Stop(T('Main can only be updated: add --keep-data'))
        ph = Phone(o.serial)
        if not o.prepare_only:                      # before the long unpacking
            if not shutil.which('fastboot'): raise Stop(T('fastboot was not found: install the Android platform-tools and add their folder to PATH'))
            ph.check(o.rom); ph.check_reader()
        elif o.phone != 'x6833b': raise Stop(T('the %s super size is read from the phone: connect it in fastboot and leave out --prepare-only', o.phone.upper()))
        work = o.work or tempfile.mkdtemp(prefix='morpheus-rom-', dir=os.path.dirname(os.path.abspath(o.zip))); os.makedirs(work, exist_ok=True)
        if not o.prepare_only: ph.super_size(o.rom, work)
        if shutil.disk_usage(work).free < 2*SUPER_SIZE + (1 << 30): P('NOTE: little free space on this disk, up to 21 GB may be needed')
        out, skip, fw = prepare(o.zip, work); miss = [n for n in BORROW if n not in out]
        if miss: P('\nNot in the zip, Main keeps its own: %s' if o.rom == 1 else '\nNot in the zip, the copy of the running ROM will be used: %s', ', '.join(miss))
        P('\nUsed: %s', ', '.join(out)); P('Skipped: %s', ', '.join(skip) or T('nothing'))
        if o.prepare_only: P('Images are in %s', work); work = None; return 0
        install(ph, o.rom, out, {} if o.no_firmware_check else fw, work, o.keep_data, o.yes); return 0
    except (Stop, zipfile.BadZipFile, OSError) as e: P('STOPPED: %s', shown(e), file=sys.stderr); return 1
    finally:
        if work and not o.work: shutil.rmtree(work, ignore_errors=True)
if __name__ == '__main__': sys.exit(main())

# Test ROM zips for the developer build's "Update from a ROM zip" (build/sd/ovl/upd.c), made the way real ones are:
#   payload_zip(): full OTA, payload.bin version 2 (stored), ops REPLACE / REPLACE_BZ / REPLACE_XZ / ZSTD / ZERO / DISCARD,
#                  META-INF/com/android/metadata (pre-device, post-build, patch level)
#   recovery_zip(): boot.img, vendor_boot.img, system.img.zst (erofs), vendor.img (Android sparse, ext4), product.img,
#                  firmware the menu must leave alone, updater-script with the device assert
#   super_zip():   super.img (liblp metadata from tools/morpheus_install.lp_meta) + boot.img + vendor_boot.img
# Small images (the emulator runs every decoder and hash in emulated arm64).
import io, os, struct, zipfile, hashlib, lzma, bz2, random, sys
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, os.path.join(HERE, '..', 'tools'))
from compression import zstd

BS = 4096
def rnd(seed, n): return random.Random(seed).randbytes(n)
def text_like(seed, n):          # compressible
    r = random.Random(seed); w = [bytes(r.choice(b'abcdefgh') for _ in range(r.randint(2, 9))) for _ in range(64)]
    o = bytearray()
    while len(o) < n: o += r.choice(w) + b' '
    return bytes(o[:n])
def erofs(seed, n):              # erofs super block magic at 1024
    d = bytearray(text_like(seed, n)); d[1024:1028] = struct.pack('<I', 0xe0f5e1e2); return bytes(d)
def ext4(seed, n):
    d = bytearray(text_like(seed, n)); d[1024 + 56:1024 + 58] = struct.pack('<H', 0xef53); return bytes(d)

# ---------- protobuf ----------
def var(v):
    o = b''
    while True:
        b = v & 127; v >>= 7
        if v: o += bytes([b | 128])
        else: return o + bytes([b])
def fv(f, v): return var(f << 3) + var(v)
def fb(f, b): return var(f << 3 | 2) + var(len(b)) + b

TYPES = dict(REPLACE=0, REPLACE_BZ=1, ZERO=6, DISCARD=7, REPLACE_XZ=8, ZSTD=14)
def payload(parts, groups, minor=0, bad=None):
    """parts: [(name, data, [(op, nblocks), ...])] ops cover the image in order (data padded to 4 KB);
    groups: [(name, size, [names])]; bad = (part, op index): one byte of that op's data changed after hashing"""
    blob, pus = bytearray(), b''
    for name, data, ops in parts:
        data = data.ljust(-(-len(data) // BS) * BS, b'\0'); at = 0; ob = b''
        for i, (op, nb) in enumerate(ops):
            piece = data[at * BS:(at + nb) * BS]
            ext = fb(6, fv(1, at) + fv(2, nb)); at += nb
            if op in ('ZERO', 'DISCARD'):
                assert not any(piece); ob += fb(8, fv(1, TYPES[op]) + ext); continue
            enc = dict(REPLACE=lambda b: b, REPLACE_BZ=bz2.compress, REPLACE_XZ=lambda b: lzma.compress(b, check=lzma.CHECK_NONE),
                       ZSTD=lambda b: zstd.compress(b))[op](piece)
            h = hashlib.sha256(enc).digest()
            if bad == (name, i): enc = bytearray(enc); enc[len(enc) // 2] ^= 0x40; enc = bytes(enc)
            ob += fb(8, fv(1, TYPES[op]) + fv(2, len(blob)) + fv(3, len(enc)) + ext + fb(8, h)); blob += enc
        assert at * BS == len(data), name
        pus += fb(13, fb(1, name.encode()) + fb(7, fv(1, len(data)) + fb(2, hashlib.sha256(data).digest())) + ob)
    dm = b''.join(fb(1, fb(1, g.encode()) + fv(2, sz) + b''.join(fb(3, n.encode()) for n in ns)) for g, sz, ns in groups)
    man = fv(3, BS) + (fv(12, minor) if minor else b'') + pus + fb(15, dm)
    return b'CrAU' + struct.pack('>QQI', 2, len(man), 0) + man + bytes(blob)

OWN = __import__('os').environ.get('MORPHEUS_DEVICE', 'x6833b').upper()      # the zips are for the device under test
def zbytes(files):
    """files: [(name, data, method)] -> zip bytes"""
    b = io.BytesIO()
    with zipfile.ZipFile(b, 'w') as z:
        for n, d, m in files:
            i = zipfile.ZipInfo(n, (2026, 12, 18, 12, 0, 0)); i.compress_type = m; z.writestr(i, d)
    return b.getvalue()

def metadata(dev=OWN):
    return ('ota-type=AB\npre-device=%s\npost-build=Infinix/X6833B-GL/Infinix-X6833B:16/BP2A.250605.031/1:user/release-keys\n'
            'post-security-patch-level=2026-11-05\n' % dev).encode()

IMG = {}
def images():
    """the images every test zip carries: boot, vendor_boot, system, vendor, product (boot / vendor_boot makers: set IMG first)"""
    boot_img, vendor_img = IMG['boot'], IMG['vendor']
    return dict(boot=boot_img(260000, seed=21), vendor_boot=vendor_img(22), system=erofs(23, 96 * BS), vendor=ext4(24, 40 * BS),
                product=ext4(25, 24 * BS))

def payload_zip(dev=OWN, minor=0, bad=None, big=0):          # big: product of so many MB, in plain operations of 2 MB
    im = dict(images())
    if big: im['product'] = im['product'] + rnd(31, (big << 20) - len(im['product']))
    s = bytearray(im['system']); s[60 * BS:72 * BS] = bytes(12 * BS); s = bytes(s)       # a run of zeros: ZERO op
    v = bytearray(im['vendor']); v[32 * BS:] = bytes(8 * BS); v = bytes(v)
    nb = lambda d: -(-len(d) // BS)
    parts = [('boot', im['boot'], [('REPLACE_XZ', nb(im['boot']))]),
             ('vendor_boot', im['vendor_boot'], [('REPLACE_BZ', nb(im['vendor_boot']))]),
             ('system', s, [('ZSTD', 40), ('REPLACE', 20), ('ZERO', 12), ('REPLACE_XZ', 24)]),
             ('vendor', v, [('REPLACE_BZ', 16), ('ZSTD', 16), ('DISCARD', 8)]),
             ('product', im['product'], [('REPLACE', nb(im['product']))] if not big else [('REPLACE', (2 << 20) // BS)] * (big // 2)),
             ('preloader', rnd(26, 2 * BS), [('REPLACE', 2)]), ('lk', rnd(27, 2 * BS), [('REPLACE', 2)])]
    pl = payload(parts, [('main', 900 << 20, ['system', 'vendor', 'product'])], minor, bad)
    want = dict(boot=im['boot'], vendor_boot=im['vendor_boot'], system=s, vendor=v, product=im['product'])
    return zbytes([('META-INF/com/android/metadata', metadata(dev), zipfile.ZIP_DEFLATED), ('payload.bin', pl, zipfile.ZIP_STORED),
                   ('payload_properties.txt', b'FILE_HASH=x\n', zipfile.ZIP_STORED)]), want

def sparse(data, bs=BS):
    """raw / fill / don't care / crc chunks; don't care = zero blocks (the menu leaves those as they are)"""
    nb = len(data) // bs; ch = []; i = 0
    while i < nb:
        b = data[i * bs:(i + 1) * bs]; j = i + 1
        if not any(b):
            while j < nb and not any(data[j * bs:(j + 1) * bs]): j += 1
            ch.append(struct.pack('<HHII', 0xcac3, 0, j - i, 12))
        elif b == b[:4] * (bs // 4):
            while j < nb and data[j * bs:(j + 1) * bs] == b: j += 1
            ch.append(struct.pack('<HHII', 0xcac2, 0, j - i, 16) + b[:4])
        else:
            while j < nb and any(data[j * bs:(j + 1) * bs]) and data[j * bs:(j + 1) * bs] != data[j * bs:j * bs + 4] * (bs // 4): j += 1
            ch.append(struct.pack('<HHII', 0xcac1, 0, j - i, 12 + (j - i) * bs) + data[i * bs:j * bs])
        i = j
    ch.append(struct.pack('<HHII', 0xcac4, 0, 0, 16) + bytes(4))
    return struct.pack('<IHHHHIIII', 0xed26ff3a, 1, 0, 28, 12, bs, nb, len(ch), 0) + b''.join(ch)

def recovery_zip(dev=OWN):
    im = images(); v = bytearray(im['vendor']); v[20 * BS:28 * BS] = bytes(8 * BS); v[30 * BS:34 * BS] = b'\x5a\xa5\x00\x01' * BS; v = bytes(v)
    script = ('assert(getprop("ro.product.device") == "%s" || getprop("ro.build.product") == "%s" || abort("E3004: wrong device"));\n'
              'package_extract_file("boot.img", "/dev/block/by-name/boot_a");\n' % (dev, dev)).encode()
    files = [('META-INF/com/google/android/updater-script', script, zipfile.ZIP_DEFLATED),
             ('boot.img', im['boot'], zipfile.ZIP_DEFLATED), ('vendor_boot.img', im['vendor_boot'], zipfile.ZIP_DEFLATED),
             ('system.img.zst', zstd.compress(im['system'][:40 * BS]) + zstd.compress(im['system'][40 * BS:]), zipfile.ZIP_STORED),
             ('vendor.img', sparse(v), zipfile.ZIP_DEFLATED), ('product.img', im['product'], zipfile.ZIP_STORED),
             ('firmware-update/preloader_x6833b.bin', rnd(28, 8192), zipfile.ZIP_DEFLATED), ('fenrir.bin', rnd(29, 8192), zipfile.ZIP_DEFLATED)]
    return zbytes(files), dict(boot=im['boot'], vendor_boot=im['vendor_boot'], system=im['system'], vendor=v, product=im['product'])

def super_zip(dev=OWN, size=64 << 20):
    import morpheus_install as mi
    im = images(); pos = 2048; parts = []; body = {}
    for n in ('system', 'vendor'):
        c = -(-len(im[n]) // BS) * 8; parts += [(n + '_a', 'main_a', 1, [(pos, c)]), (n + '_b', 'main_b', 1, [])]; body[pos] = im[n]; pos += -(-c // 2048) * 2048
    geo, meta = mi.lp_meta(parts, [('main_a', size - (2 << 20)), ('main_b', size - (2 << 20))], size, True)
    sup = bytearray(pos * 512); sup[4096:4096 + 2 * 4096 + 6 * 65536] = geo * 2 + meta * 6
    for p, d in body.items(): sup[p * 512:p * 512 + len(d)] = d
    sup = bytes(sup)
    return zbytes([('META-INF/com/android/metadata', metadata(dev), zipfile.ZIP_DEFLATED), ('super.img', sparse(sup), zipfile.ZIP_DEFLATED),
                   ('boot.img', im['boot'], zipfile.ZIP_DEFLATED), ('vendor_boot.img', im['vendor_boot'], zipfile.ZIP_DEFLATED)]), \
        dict(boot=im['boot'], vendor_boot=im['vendor_boot'], super=sup)

if __name__ == '__main__':          # write them for a look: test/updzip.py OUTDIR
    IMG.update(boot=lambda n, seed: b'ANDROID!' + rnd(seed, n - 8),
               vendor=lambda seed: b'VNDRBOOT' + rnd(seed, 4088))
    o = sys.argv[1]; os.makedirs(o, exist_ok=True)
    for n, (z, _) in dict(payload=payload_zip(), recovery=recovery_zip(), super=super_zip()).items():
        open(os.path.join(o, n + '.zip'), 'wb').write(z); print(n, len(z))

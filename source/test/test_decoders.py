#!/usr/bin/env python3
"""Decoders of the storage code (build/sd/ovl/dec.c: the kernel's xz, bzip2, zstd, inflate), built for this PC and run on
data made by Python's own compressors: right output, damaged data refused, output never past the given room.
  .venv/bin/python -I test/test_decoders.py"""
import ctypes, os, sys, subprocess, tempfile, random, lzma, bz2, zlib, shutil
from compression import zstd

HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(HERE)
tmp = tempfile.mkdtemp(prefix='morpheus-dec-'); so = os.path.join(tmp, 'dec.so')
subprocess.run(['gcc', '-std=gnu11', '-O1', '-shared', '-fPIC', '-Wl,-Bsymbolic', '-ffreestanding', '-fno-builtin', '-w', '-I', os.path.join(ROOT, 'build/sd/dec/inc'),
                os.path.join(ROOT, 'build/sd/ovl/dec.c'), '-o', so], check=True)
L = ctypes.CDLL(so); shutil.rmtree(tmp)
for f in ('dec_xz', 'dec_bz2', 'dec_zstd'):
    getattr(L, f).restype = ctypes.c_long; getattr(L, f).argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t]
L.ds_open.restype = ctypes.c_void_p; L.ds_open.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_size_t]
L.ds_run.argtypes = [ctypes.c_void_p] + [ctypes.c_void_p] * 4; L.ds_close.argtypes = [ctypes.c_void_p]
L.dec_crc32.restype = ctypes.c_uint32; L.dec_crc32.argtypes = [ctypes.c_uint32, ctypes.c_char_p, ctypes.c_size_t]

fails = 0
def t(what, ok):
    global fails; print(('ok    ' if ok else 'FAIL  ') + what); fails += not ok

rnd = random.Random(7)
def data(n):            # half random, half text-like, some zero runs: like partition blocks
    out = bytearray()
    while len(out) < n:
        k = rnd.choice((0, 1, 2)); m = rnd.randint(1, 65536)
        out += rnd.randbytes(m) if k == 0 else bytes(m) if k == 1 else (b'Morpheus %d ' % rnd.randint(0, 99)) * (m // 12)
    return bytes(out[:n])

def one(f, comp, raw, cap=None, pad=64):
    cap = len(raw) if cap is None else cap
    out = ctypes.create_string_buffer(cap + pad); ctypes.memset(out, 0xa5, cap + pad)
    r = f(comp, len(comp), out, cap)
    return r, out.raw[:max(r, 0)], out.raw[cap:] == b'\xa5' * pad

def stream(kind, comp, raw, inc=777, outc=1000):
    """feed `inc` bytes at a time into `outc` bytes of room until the end, an error, or no progress"""
    s = L.ds_open(kind, comp, len(comp))
    if not s: return None
    got = bytearray(); pos = 0; r = 0; ob = ctypes.create_string_buffer(outc)
    while r == 0:
        chunk = comp[pos:pos + inc]; ib = ctypes.create_string_buffer(chunk, max(len(chunk), 1))
        ip = ctypes.c_void_p(ctypes.addressof(ib)); il = ctypes.c_size_t(len(chunk))
        op = ctypes.c_void_p(ctypes.addressof(ob)); ol = ctypes.c_size_t(outc)
        r = L.ds_run(s, ctypes.byref(ip), ctypes.byref(il), ctypes.byref(op), ctypes.byref(ol))
        used, made = len(chunk) - il.value, outc - ol.value
        got += ob.raw[:made]; pos += used
        if not used and not made: break
    L.ds_close(s)
    return r, bytes(got)

raw = data(2 << 20)
# xz: the payload's REPLACE_XZ; Android's encoder makes no check, Python's default is CRC64
for chk in (lzma.CHECK_NONE, lzma.CHECK_CRC32, lzma.CHECK_CRC64, lzma.CHECK_SHA256):
    c = lzma.compress(raw, check=chk, preset=6)
    r, o, fence = one(L.dec_xz, c, raw); t('xz check %d: %d bytes right' % (chk, r), r == len(raw) and o == raw and fence)
c = lzma.compress(raw, check=lzma.CHECK_CRC32); bad = bytearray(c); bad[len(c) // 2] ^= 0x40
t('xz damaged: refused', one(L.dec_xz, bytes(bad), raw)[0] < 0)
r, o, fence = one(L.dec_xz, c, raw, cap=len(raw) - 4096); t('xz into too little room: refused, nothing past it', r < 0 and fence)
t('xz cut short: refused', one(L.dec_xz, c[:-30], raw)[0] < 0)
# bzip2: REPLACE_BZ
for lv in (1, 9):
    c = bz2.compress(raw, lv); r, o, fence = one(L.dec_bz2, c, raw); t('bzip2 level %d: %d bytes right' % (lv, r), r == len(raw) and o == raw and fence)
bad = bytearray(c); bad[len(c) // 3] ^= 0x01; t('bzip2 damaged: refused', one(L.dec_bz2, bytes(bad), raw)[0] < 0)
r, o, fence = one(L.dec_bz2, c, raw, cap=len(raw) - 1); t('bzip2 into too little room: refused, nothing past it', r < 0 and fence)
t('bzip2 cut short: refused', one(L.dec_bz2, c[:-50], raw)[0] < 0)
t('bzip2 empty input: refused', one(L.dec_bz2, b'', raw)[0] < 0)
# zstd: payload ZSTD op and *.img.zst
for lv, opts in ((1, {}), (19, {}), (3, {zstd.CompressionParameter.checksum_flag: 1}), (19, {zstd.CompressionParameter.window_log: 27, zstd.CompressionParameter.enable_long_distance_matching: 1})):
    c = zstd.compress(raw, options={zstd.CompressionParameter.compression_level: lv, **opts})
    r, o, fence = one(L.dec_zstd, c, raw); t('zstd level %d %s: %d bytes right' % (lv, sorted(k.name for k in opts), r), r == len(raw) and o == raw and fence)
c = zstd.compress(raw, options={zstd.CompressionParameter.checksum_flag: 1})
bad = bytearray(c); bad[len(c) // 2] ^= 0x10; t('zstd damaged: refused', one(L.dec_zstd, bytes(bad), raw)[0] < 0)
bad = bytearray(c); bad[-2] ^= 1; t('zstd wrong checksum: refused', one(L.dec_zstd, bytes(bad), raw)[0] < 0)
r, o, fence = one(L.dec_zstd, c, raw, cap=len(raw) - 1); t('zstd into too little room: refused, nothing past it', r < 0 and fence)
t('zstd cut short: refused', one(L.dec_zstd, c[:-10], raw)[0] < 0)
two = zstd.compress(raw[:1000]) + zstd.compress(raw[1000:5000])
r, o, _ = one(L.dec_zstd, two, raw[:5000]); t('zstd two frames: %d bytes' % r, r == 5000 and o == raw[:5000])
co = zstd.ZstdCompressor(options={zstd.CompressionParameter.window_log: 28, zstd.CompressionParameter.enable_long_distance_matching: 1}); big = co.compress(raw) + co.flush()   # streamed: the header keeps the 256 MB window
t('zstd window over 128 MB: refused', one(L.dec_zstd, big, raw)[0] < 0)
# streams
rawb = data(5 << 20)
co = zlib.compressobj(6, zlib.DEFLATED, -15); d = co.compress(rawb) + co.flush()
r, o = stream(1, d, rawb); t('deflate stream, small pieces: %d bytes' % len(o), r == 1 and o == rawb)
r, o = stream(1, d, rawb, inc=1 << 20, outc=4 << 20); t('deflate stream, big pieces', r == 1 and o == rawb)
bad = bytearray(d); bad[1000] ^= 0xff; r, o = stream(1, bytes(bad), rawb); t('deflate damaged: stops (%d) or differs' % r, r < 0 or o != rawb)
z = zstd.compress(rawb, options={zstd.CompressionParameter.checksum_flag: 1, zstd.CompressionParameter.compression_level: 9})
r, o = stream(2, z, rawb); t('zstd stream, small pieces: %d bytes' % len(o), r == 1 and o == rawb)
r, o = stream(2, z, rawb, inc=1 << 20, outc=4 << 20); t('zstd stream, big pieces', r == 1 and o == rawb)
bad = bytearray(z); bad[-3] ^= 1; r, o = stream(2, bytes(bad), rawb); t('zstd stream wrong checksum: refused (%d)' % r, r < 0)
t('zstd stream of non-zstd data: not opened', not L.ds_open(2, b'PK\3\4' + bytes(60), 64))
# CRC-32 = zip's
import bz2 as _bz
K = ctypes.c_int.in_dll(L, 'dec_kicks')          # one 64 MB operation takes many seconds on the phone: the watchdog is fed on the way
big = raw * 4
for nm, f_, c_ in (('xz', L.dec_xz, lzma.compress(big, check=lzma.CHECK_NONE, preset=0)), ('bzip2', L.dec_bz2, _bz.compress(big, 1))):
    k0 = K.value; r_ = one(f_, c_, big); n_ = K.value - k0; t('%s: watchdog fed %d times in 8 MB' % (nm, n_), r_[1] == big and n_ >= 4)
t('crc32 = zlib.crc32', L.dec_crc32(0, rawb, len(rawb)) == zlib.crc32(rawb) and L.dec_crc32(L.dec_crc32(0, rawb[:7], 7), rawb[7:], len(rawb) - 7) == zlib.crc32(rawb))
print('%s: %d failed' % ('FAIL' if fails else 'all good', fails)); sys.exit(1 if fails else 0)

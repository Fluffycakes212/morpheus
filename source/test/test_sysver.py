# The Android version read out of a ROM's super (ovl/sysver.c), compiled for the PC: LP metadata + mkfs.erofs / mkfs.ext4 images made here.
# PHONE=1: also reads the two ROMs of the connected phone (root, reading only) and prints the result. Usage: test/test_sysver.py
import os, struct, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__)); O = os.path.join(HERE, '..', 'build', 'sd', 'ovl')
STUB = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
static int neq(const void *a, const void *b, u32 n) { return memcmp(a, b, n); }
static u32 slen(const char *s) { return strlen(s); }
static void *bio_open_by_label(const char *n) { return fopen(n, "rb"); }
static void bio_close(void *f) { fclose(f); }
static long reads;
static long bio_read(void *f, void *o, u64 off, u32 n) {
	const char *p = getenv("PHONE_DEV"); reads += n;
	if (p) {
		char c[300]; u64 a = off & ~4095ull, e = (off + n + 4095) & ~4095ull; u8 *b = malloc(e - a); FILE *q; long r;
		snprintf(c, 300, "adb exec-out su -c 'dd if=%s bs=4096 skip=%llu count=%llu 2>/dev/null'", p, (unsigned long long)a / 4096, (unsigned long long)(e - a) / 4096);
		q = popen(c, "r"); r = fread(b, 1, e - a, q); pclose(q); if (r != (long)(e - a)) return -5; memcpy(o, b + (off - a), n); free(b); return n; }
	fseek(f, off, SEEK_SET); return fread(o, 1, n, f); }
#include "sysver.c"
int main(int c, char **v) { u32 r = sys_ver(v[1], v[2][0]); printf("%u %u %u %ld\n", r >> 25, r ? (r >> 4 & 0x7f) + 2000 : 0, r & 15, reads); return 0; }
'''
tmp = tempfile.TemporaryDirectory(); T = tmp.name; X = T + '/sv'; open(T + '/m.c', 'w').write(STUB)
subprocess.run(['gcc', '-g', '-fsanitize=address,undefined', '-I', O, T + '/m.c', '-o', X], check=True)
bad = 0
def t(n, got, want):
    global bad; ok = got == want; bad += not ok; print('PASS' if ok else 'FAIL', n, '' if ok else (got, want))
def ask(f, slot='a', **e):
    r = subprocess.run([X, f, slot], capture_output=True, text=True, env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=1', **e}); assert r.returncode == 0, r.stderr[-1500:]; return tuple(map(int, r.stdout.split()))
def super_(img, name='system_a', at=2048, split=0, out=T + '/super'):
    n = (len(img) + 511) // 512; ex = [(n, 0, at, 0)] if not split else [(split, 0, at, 0), (n - split, 0, at + 40000, 0)]
    parts = [(b'vendor_a', 0, 0), (name.encode(), 0, len(ex))]
    tp = b''.join(struct.pack('<36sIIII', a, 0, f, k, 0) for a, f, k in parts); te = b''.join(struct.pack('<QIQI', a, b, c, d) for a, b, c, d in ex)
    h = bytearray(256); struct.pack_into('<IHHI', h, 0, 0x414c5030, 10, 2, 256); struct.pack_into('<III', h, 80, 0, len(parts), 52); struct.pack_into('<III', h, 92, len(tp), len(ex), 24)
    with open(out, 'wb') as f:
        f.seek(12288); f.write(h + tp + te); a = 0
        for s, _, p, _ in ex: f.seek(p*512); f.write(img[a:a + s*512]); a += s*512
        f.truncate(max(f.tell(), 12288 + 65536) + 1 << 20 if False else max(p*512 + s*512 for s, _, p, _ in ex) + 65536)
    return out
def prop(ver, date, first='ro.build.id=AAA\n', size=9000, key='ro.build.version.release'):
    s = '# begin build properties\n%s%s_or_codename=99\n%s=%s\nro.build.version.security_patch=%s\n' % (first, key, key, ver, date)
    return (s + ''.join('ro.pad.%04d=%s\n' % (i, chr(97 + i % 26) * 9) for i in range(500)))[:max(size, len(s))]
def tree(text, n=60):
    d = tempfile.mkdtemp(dir=T); os.makedirs(d + '/system/app'); open(d + '/system/build.prop', 'w').write(text)
    for i in range(n): open(d + '/system/lib%03d_%s.so' % (i, 'x' * 40), 'wb').write(os.urandom(100) * 90)
    open(d + '/init.rc', 'w').write('x' * 5000); return d
def erofs(d, *a):
    f = T + '/fs.img'; subprocess.run(['mkfs.erofs', *a, f, d], check=True, capture_output=True); return open(f, 'rb').read()
def ext4(d, *a):
    f = T + '/fs.img'
    if os.path.exists(f): os.unlink(f)
    subprocess.run(['/usr/sbin/mkfs.ext4', '-q', '-d', d, *a, f, '40M'], check=True, capture_output=True); return open(f, 'rb').read()
d = tree(prop(17, '2026-11-05')); v = (17, 2026, 11)
for n, a in (('plain', ()), ('lz4', ('-zlz4',)), ('lz4hc', ('-zlz4hc,9',)), ('lz4 0padding off compact', ('-zlz4', '-Elegacy-compress')), ('forced long inodes', ('-zlz4hc', '-Eforce-inode-extended')), ('short inodes', ('-zlz4hc', '-Eforce-inode-compact'))):
    t('erofs ' + n, ask(super_(erofs(d, *a)))[:3], v)
t('erofs in two pieces of super', ask(super_(erofs(d, '-zlz4hc'), split=80))[:3], v)
img = erofs(d, '-zlz4hc')
t('slot b asked, only a there', ask(super_(img), 'b')[:3], (0, 0, 0)); t('slot b', ask(super_(img, 'system_b'), 'b')[:3], v)
for sz in (300, 3000, 5000, 200000):
    for z in ((), ('-zlz4hc',)): t('build.prop of %d bytes %s' % (sz, z and 'lz4' or 'plain'), ask(super_(erofs(tree(prop(12, '2023-01-05', size=sz)), *z)))[:3], (12, 2023, 1))
t('only ro.system.build...', ask(super_(erofs(tree(prop(15, '2025-02-01', key='ro.system.build.version.release')), '-zlz4hc')))[:3], (15, 2025, 2))
t('300 files in the folder', ask(super_(erofs(tree(prop(16, '2025-12-01'), 300), '-zlz4hc')))[:3], (16, 2025, 12))
for n, a in (('4 KB', ()), ('1 KB', ('-b', '1024')), ('no 64bit', ('-O', '^64bit'))): t('ext4 ' + n, ask(super_(ext4(d, *a)))[:3], v)
t('nothing there', ask(super_(bytes(2 << 20)))[:3], (0, 0, 0)); open(T + '/z', 'wb').write(bytes(1 << 20)); t('empty super', ask(T + '/z')[:3], (0, 0, 0))
import random
r = random.Random(1); n = 0
for k in range(int(os.environ.get("N", 250))):                    # damaged: any answer, but no bad access (address sanitizer) and an end
    b = bytearray(img if k % 2 else ext4(d) if k == 0 else img); m = min(len(b), 300000)
    for _ in range(r.choice((1, 20, 400))): b[r.randrange(1024, m) if r.random() < .5 else r.randrange(1024, 12000)] = r.randrange(256)
    ask(super_(bytes(b))); n += 1
t('%d damaged images: no crash' % n, 1, 1)
if os.environ.get('PHONE'):
    for p in ('super', 'r2_super'): print('phone', p, ask('/dev/null', PHONE_DEV='/dev/block/by-name/' + p))
sys.exit(1 if bad else 0)

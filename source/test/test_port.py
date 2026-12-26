#!/usr/bin/env python3
# What protects a new port: fusecheck.py (no unknown way to burn a fuse), tools/portmap.py (draft device file), SD support off until it is checked.
#   test_port.py X6833B_LK [NAME=LK ...]      the original Fenrir lk files; NAME = a finished device (x678b, lh7n), to compare the draft with
import ast, importlib.util, os, shutil, struct, subprocess, sys, tempfile
H = os.path.dirname(os.path.abspath(__file__)); B = os.path.join(H, '..', 'build'); sys.path[:0] = [B, os.path.join(H, '..', 'tools')]
import fusecheck, portmap
bad = 0
def check(what, ok, info=''):
    global bad
    bad += not ok; print(('ok   ' if ok else 'FAIL ') + what + ('' if ok else '  %s' % (info,)))
def dev(n):
    s = importlib.util.spec_from_file_location('d_' + n, os.path.join(B, 'devices', n, 'device.py')); m = importlib.util.module_from_spec(s); s.loader.exec_module(m); return m
REF = os.path.realpath(sys.argv[1]); PHONES = dict([a.split('=', 1) for a in sys.argv[2:]]); T = tempfile.mkdtemp(prefix='morpheus-port-')
quiet = lambda *a: None
def blocked(D, img, site=True, extra=True):
    img = bytearray(img)
    for a, w in ([(D.NOBLOW_SITE, 0xd503201f)] if site else []) + ([(a, new) for a, _, new in getattr(D, 'NOBLOW_EXTRA', [])] if extra else []): struct.pack_into('<I', img, D.LK_OFF + a, w)
    return img
# ---- fuses ----
for n, f in {'x6833b': REF, **PHONES}.items():
    D, img = dev(n), open(f, 'rb').read(); lk = lambda r: [x for x in r if x.startswith('lk')]
    check('%s: known burners blocked: nothing open' % n, fusecheck.check(blocked(D, img), D, quiet) == [])
    r = fusecheck.check(blocked(D, img, site=False), D, quiet); check('%s: first burner forgotten: found' % n, len(r) == 1 and lk(r), r)
    if hasattr(D, 'NOBLOW_EXTRA'): r = fusecheck.check(blocked(D, img, extra=False), D, quiet); check('%s: second burner forgotten: found' % n, len(r) >= 1 and lk(r) == r, r)
    r = fusecheck.check(blocked(D, img), None, quiet); check('%s: without the device file the rollback counters of both programs are named too' % n, len(r) == 2, r)
D, img = dev('x6833b'), blocked(dev('x6833b'), open(REF, 'rb').read()); W = 0x3b044
def with_word(a, w, fmt='<I'): i = bytearray(img); struct.pack_into(fmt, i, D.LK_OFF + a, w); return fusecheck.check(i, D, quiet)
check('a new call of the burner in code that runs: found', with_word(D.NOBLOW_SITE, 0x94000000 | (W - D.NOBLOW_SITE)//4 & 0x3ffffff) != [])
check('a pointer to the burner in the data: found', with_word(0xc0b60, D.VA + W, '<Q') != [])
i = bytearray(img); key = next(a for a in range(0, D.TEXT_END, 4) if struct.unpack_from('<I', i, D.LK_OFF + a)[0] & 0x7fffffe0 == 0x72a00000 | 0x6b32 << 5)
class Other: EFUSE_IO, EFUSE_KEY = 0x12340000, 0x11112222
check('another chip (no burner found): stops too, never "all fine"', len(fusecheck.check(img, Other, quiet)) == 2)
# the builder itself: a forgotten second burner must leave no file behind
if 'x678b' in PHONES:
    t = os.path.join(T, 'src', 'build'); shutil.copytree(B, t); shutil.copytree(os.path.join(H, '..', 'fonts'), os.path.join(T, 'src', 'fonts')); p = os.path.join(t, 'devices', 'x678b', 'device.py'); s = open(p).read(); base = os.path.realpath(PHONES['x678b'])
    env = dict(os.environ, MORPHEUS_DEVICE='x678b', MORPHEUS_BASE=base); run = lambda *a: subprocess.run([sys.executable, '-I', os.path.join(t, a[0])] + [os.path.join(T, x) if not x.startswith('/') else x for x in a[1:]], env=env, capture_output=True, text=True)
    run('build_bootmenu_v6.py', base, 'v6'); run('add_fastboot_boot.py', 'v6', 'v8'); run('add_fastboot_fetch.py', 'v8', 'v11')
    r = run('add_noblow.py', 'v11', 'good'); check('build: X678B as it is: goes on', r.returncode == 0 and os.path.exists(T + '/good'), r.stderr[-300:])
    open(p, 'w').write(s.replace('NOBLOW_EXTRA =', 'FORGOTTEN =')); r = run('add_noblow.py', 'v11', 'evil')
    check('build: second burner missing in the device file: STOP, no file', r.returncode != 0 and 'STOP' in r.stderr and not os.path.exists(T + '/evil'), (r.returncode, r.stderr[-300:]))
    open(p, 'w').write('DRAFT = "3 entries"\n' + s); r = run('add_noblow.py', 'v11', 'evil'); check('build: a draft device file: refused', r.returncode != 0 and 'draft' in r.stderr and not os.path.exists(T + '/evil'), r.stderr[-300:])
# ---- portmap ----
for n, f in PHONES.items():
    d, K = portmap.Draft(REF, f, n), dev(n); t = d.text(); ast.parse(t); wrong, sure, missing = [], 0, 0
    for k, (v, s) in d.values.items():
        want = getattr(K, k, None) if not k.startswith('sym:') else K.LK_SYMS.get(k[4:])
        if want is None: continue
        sure += s
        if v != want: missing += 1; wrong += [(k, v, want)] if s else []
    check('%s: draft: no wrong address is called sure (%d sure, %d wrong ones marked CHECK)' % (n, sure, missing), not wrong and sure > 80, wrong)
    check('%s: draft: facts of the file are right' % n, all('\n%s = %s ' % (k, v) in t for k, v in (('LK_SIZE', '%#x' % K.LK_SIZE), ('TEXT_END', '%#x' % K.TEXT_END), ('BASE_SHA', '"%s"' % K.BASE_SHA))))
    check('%s: draft: SD off, fuses listed, does not build' % n, '\nSD_ON = None' in t and '\nDRAFT = ' in t and t.count('can still reach the eFuse burner') == len(d.fuses) > 1)
# ---- SD off ----
CL = os.environ.get('CLANG_DIR')
if CL:
    for o, flags in (('ovl', []), ('ovl_rel', [])):
        for off in (0, 1):
            r = subprocess.run([os.path.join(CL, 'clang'), '-target', 'aarch64-none-elf', '-Os', '-ffreestanding', '-ffunction-sections', '-I', os.path.join(B, 'devices', 'x6833b'), '-I', os.path.join(B, 'sd'), '-I', os.path.join(B, 'sd', o),
                                '-DOVL_OFF=0x300000u', '-DOVL_VA=0xffff00004e000000UL', '-DOVL_MAX=0x40000u', '-DSD_OFF=%d' % off, '-S', '-o', '-', os.path.join(B, 'sd', o, 'sdhw.c')], capture_output=True, text=True)
            touches = 'pwrap' in r.stdout or 'msdc_init' in r.stdout
            check('SD %s (%s): %s' % ('off' if off else 'on', o, 'no register, no power chip, no card code left' if off else 'the card code is there'), r.returncode == 0 and touches == (not off), r.stderr[-300:])
else: print('skip SD off: CLANG_DIR is not set')
shutil.rmtree(T); print('port: ' + ('%d FAILED' % bad if bad else 'all passed')); sys.exit(bool(bad))

#!/usr/bin/env python3
# Test of tools/morpheus_install.py: payload.bin reader, super image builder (against the header of the stock super.img),
# zip checks, and what it sends to the phone (a fake `fastboot` that records every command). No phone needed.
import shutil, sys, os, io, struct, zipfile, hashlib, bz2, lzma, gzip, random, tempfile, json, stat, subprocess, zlib
HERE = os.path.dirname(os.path.abspath(__file__)); TOOL = os.path.join(HERE, '..', 'tools', 'morpheus_install.py')
sys.path.insert(0, os.path.dirname(TOOL)); import morpheus_install as M
fails = 0
def check(n, c, d=''):
    global fails; fails += not c; print('%s  %-70s %s' % ('PASS' if c else 'FAIL', n, d if not c else ''))
stock = gzip.open(HERE + '/fixtures/stock_super_head.bin.gz').read(); m = M.lp_read(io.BytesIO(stock))
g, t = M.lp_meta(m['parts'], m['groups'], m['size'], m['vab'], m['slots'], m['maxsz'])
check('super metadata rebuilt from stock values: byte-identical', g == stock[4096:8192] and t == stock[12288:12288 + 65536])

rnd = random.Random(1); blob = lambda n, mg=b'': (mg + rnd.randbytes(n))[:n]
def vi(v):
    o = b''
    while v > 127: o += bytes([v & 127 | 128]); v >>= 7
    return o + bytes([v])
def F(k, v): return vi(k << 3) + vi(v) if isinstance(v, int) else vi(k << 3 | 2) + vi(len(v)) + v
def payload(parts, groups, minor=0, optype=None):
    data = b''; man = F(3, 4096) + (F(12, minor) if minor else b'')
    for n, d in parts.items():
        ops = b''
        for i in range(0, len(d), 8192):
            c = d[i:i + 8192]; k = (i // 8192) % 3; ty, e = ((0, c), (1, bz2.compress(c)), (8, lzma.compress(c)))[k]
            if not any(c): ty, e = 6, b''
            ops += F(8, F(1, optype or ty) + (F(2, len(data)) + F(3, len(e)) if e else b'') + F(6, F(1, i // 4096) + F(2, len(c) // 4096)) + (F(8, hashlib.sha256(e).digest()) if e else b'')); data += e
        man += F(13, F(1, n.encode()) + F(7, F(1, len(d)) + F(2, hashlib.sha256(d).digest())) + ops)
    man += F(15, b''.join(F(1, F(1, gn.encode()) + F(2, gs) + b''.join(F(3, p.encode()) for p in gp)) for gn, gs, gp in groups) + F(2, 1))
    return b'CrAU' + struct.pack('>QQI', 2, len(man), 4) + man + b'SIGN' + data
P = {'boot': blob(65536, b'ANDROID!'), 'init_boot': blob(32768, b'ANDROID!'), 'vendor_boot': blob(65536, b'VNDRBOOT'), 'dtbo': blob(8192, b'\xd7\xb7\xab\x1e'),
     'vbmeta': blob(4096, b'AVB0'), 'vbmeta_system': blob(4096, b'AVB0'), 'vbmeta_vendor': blob(4096, b'AVB0'), 'lk': blob(8192), 'preloader_raw': blob(8192), 'tee': blob(8192), 'logo': blob(4096),
     'system': blob(1 << 20) + bytes(1 << 20) + blob(8192), 'vendor': blob(900*1024), 'product': blob(4096)}
GR = [('main', 9 << 30, ['system', 'vendor', 'product'])]; META = 'ota-type=AB\npre-device=X6833B,Infinix-X6833B\n'
T = tempfile.mkdtemp(prefix='morpheus-inst-')
def mkzip(name, files):
    p = os.path.join(T, name)
    with zipfile.ZipFile(p, 'w') as z: [z.writestr(n, d) for n, d in files.items()]
    return p
def prep(zp):
    w = tempfile.mkdtemp(dir=T)
    try: return M.prepare(zp, w), None
    except M.Stop as e: return None, str(e)
ota = mkzip('rom.zip', {'payload.bin': payload(P, GR), 'META-INF/com/android/metadata': META})
(r, e) = prep(ota); check('full OTA accepted', r, e)
out, skip, fw = r
check('boot images unpacked exactly', all(open(out[n], 'rb').read() == P[n] for n in M.BOOT))
check('lk, preloader, tee, logo are skipped', set(skip) == {'lk', 'preloader_raw', 'tee', 'logo'} and set(out) == set(M.BOOT) | {'super'} and fw == {'tee': (8192, hashlib.sha256(P['tee']).hexdigest())}, (skip, fw))
f = open(out['super'], 'rb'); m = M.lp_read(f); d = {}
for n, gr, at, ex in m['parts']: f.seek(0); d[n] = b''.join((f.seek(a*512), f.read(c*512))[1] for a, c in ex)
check('super.img: slot a partitions hold the images, slot b is empty', all(d[n + '_a'] == P[n] and d[n + '_b'] == b'' for n in GR[0][2]) and m['size'] == M.SUPER_SIZE and m['vab'])
for what, zp, want in (
    ('incremental update', mkzip('i.zip', {'payload.bin': payload(P, GR, optype=4)}), 'incremental'),
    ('other phone', mkzip('o.zip', {'payload.bin': payload(P, GR), 'META-INF/com/android/metadata': 'pre-device=X678B\n'}), 'X678B'),
    ('no super, no payload', mkzip('n.zip', {'boot.img': P['boot']}), 'not supported'),
    ('damaged payload', mkzip('d.zip', {'payload.bin': payload(P, GR)[:-900] + bytes(900)}), 'checksum'),
    ('wrong boot image', mkzip('w.zip', {'payload.bin': payload(dict(P, boot=blob(4096)), GR)}), 'does not look like'),
    ('no vbmeta', mkzip('v.zip', {'payload.bin': payload({k: v for k, v in P.items() if k != 'vbmeta'}, GR)}), 'no vbmeta')):
    r, e = prep(zp); check('refused: ' + what, r is None and want in e, e)
sup = open(out['super'], 'rb').read(); flat = mkzip('flat.zip', dict({'X/%s_a.img' % n: P[n] for n in M.BOOT}, **{'X/super.img': sup, 'X/lk_a.img': P['lk'], 'X/preloader.bin': P['lk'], 'X/nvram.img': P['lk'], 'X/metadata.img': P['lk']}))
r, e = prep(flat); check('image package accepted; nvram, metadata, lk, preloader skipped', r and open(r[0]['super'], 'rb').read() == sup and set(r[1]) == {'lk', 'preloader', 'nvram', 'metadata'}, e or r[1])
def simg(d, bs=4096, crc=True):             # Android sparse image (like img2simg): raw, fill and don't-care chunks
    assert len(d) % bs == 0; ch = []; i = 0
    while i < len(d) // bs:
        b = d[i*bs:(i + 1)*bs]; j = i + 1
        if not any(b):
            while j < len(d) // bs and not any(d[j*bs:(j + 1)*bs]): j += 1
            ch.append(struct.pack('<HHII', 0xcac3, 0, j - i, 12))
        elif b == b[:4] * (bs // 4):
            while j < len(d) // bs and d[j*bs:(j + 1)*bs] == b: j += 1
            ch.append(struct.pack('<HHII', 0xcac2, 0, j - i, 16) + b[:4])
        else:
            while j < len(d) // bs and any(d[j*bs:(j + 1)*bs]) and d[j*bs:(j + 1)*bs] != d[j*bs:j*bs + 4] * (bs // 4): j += 1
            ch.append(struct.pack('<HHII', 0xcac1, 0, j - i, 12 + (j - i)*bs) + d[i*bs:j*bs])
        i = j
    if crc: ch.append(struct.pack('<HHII', 0xcac4, 0, 0, 16) + struct.pack('<I', zlib.crc32(d)))
    return struct.pack('<IHHHHIIII', 0xed26ff3a, 1, 0, 28, 12, bs, len(d) // bs, len(ch), 0) + b''.join(ch)
sup2 = sup + b'\x5a\xa5\x5a\xa5' * 4096 + bytes(3 * 4096) + blob(8192)     # a fill run and a hole as well
for tag, zf in (('super.img', {'X/super.img': simg(sup2)}), ('super.img without crc chunk, 512 B blocks', {'X/super.img': simg(sup2, 512, False)})):
    r, e = prep(mkzip('sp.zip', dict({'X/%s_a.img' % n: P[n] for n in M.BOOT}, **zf)))
    check('sparse %s: expanded == the plain image' % tag, r and open(r[0]['super'], 'rb').read() == sup2, e)
r, e = prep(mkzip('sp.zip', dict({'X/%s_a.img' % n: P[n] for n in M.BOOT}, **{'X/super.img': simg(sup2)[:-40000]})))
check('sparse super.img cut short: refused', r is None and 'ends too early' in e, e)
r, e = prep(mkzip('sp.zip', dict({'X/%s_a.img' % n: P[n] for n in M.BOOT}, **{'X/super.img': simg(sup2)[:4] + b'\2' + simg(sup2)[5:]})))
check('sparse super.img of an unknown version: refused', r is None and 'unknown sparse' in e, e)
r, e = prep(mkzip('sp.zip', dict({'X/%s_a.img' % n: P[n] for n in M.BOOT}, **{'X/super.img': simg(sup2), 'X/tee_a.img': simg(P['tee'])})))
check('sparse firmware (tee): not compared, no false warning later', r and 'tee' not in r[2] and 'tee' in r[1], e or r[2])
r, e = prep(mkzip('z.zip', {'payload.bin': payload(dict(P, init_boot=bytes(32768)), GR)})); check('blank init_boot (stock ROM) accepted', r and not any(open(r[0]['init_boot'], 'rb').read()), e)
for n, d in (('init_boot', bytes(16) + blob(32752)), ('boot', bytes(65536))):
    r, e = prep(mkzip('y.zip', {'payload.bin': payload(dict(P, **{n: d}), GR)})); check('%s without its magic refused' % n, r is None and 'does not look like' in e, e)
ero = lambda n: bytes(1024) + b'\xe2\xe1\xf5\xe0' + blob(n - 1028); 
def zs(d):
    if shutil.which('zstd'): return subprocess.run(['zstd', '-qc', '--stream-size=%d' % len(d)], input=d, capture_output=True, check=True).stdout
    import zstandard; return zstandard.ZstdCompressor().compress(d)
E = {'system': ero(1 << 20) + bytes(1 << 20), 'vendor': ero(300 << 10), 'product': ero(8192), 'odm_dlkm': ero(4096)}
RF = dict({n + '.img.zst': zs(d) for n, d in E.items()}, **{'boot.img.zst': zs(P['boot']), 'recovery.img': P['vendor_boot'], 'fenrir.bin': P['lk'], 'avbctl': b'x', 'META-INF/com/google/android/update-binary': b'#!/sbin/sh\n'})
rec = mkzip('X6833B-rec.zip', RF); r, e = prep(rec)
check('recovery zip: boot + vendor_boot (from recovery.img) + super; fenrir.bin skipped', r and set(r[0]) == {'boot', 'vendor_boot', 'super'} and open(r[0]['vendor_boot'], 'rb').read() == P['vendor_boot'] and r[1] == ['fenrir'], e or r[1])
f = open(r[0]['super'], 'rb'); m = M.lp_read(f); d = {}
for n, gr, at, ex in m['parts']: f.seek(0); d[n] = b''.join((f.seek(a*512), f.read(c*512))[1] for a, c in ex)
check('recovery zip: super holds the images', all(d[n + '_a'] == x for n, x in E.items()) and {g for _, g, _, _ in m['parts']} == {'main_a', 'main_b'})
r, e = prep(mkzip('X6833B-rec-sparse.zip', dict(RF, **{'system.img.zst': zs(simg(E['system']))}))); d = {}
if r:
    f = open(r[0]['super'], 'rb'); m = M.lp_read(f)
    for n, gr, at, ex in m['parts']: d[n] = b''.join((f.seek(a*512), f.read(c*512))[1] for a, c in ex)
check('recovery zip with a sparse system.img.zst: expanded into super', r and d.get('system_a') == E['system'], e)
for what, x, want in (('damaged .zst', {'vendor.img.zst': RF['vendor.img.zst'][:5000]}, 'damaged'), ('system not a file system', {'system.img.zst': zs(blob(9000))}, 'neither'), ('no boot', {'boot.img.zst': None}, 'no boot')):
    r, e = prep(mkzip('X6833B-bad.zip', {k: v for k, v in dict(RF, **x).items() if v is not None})); check('recovery zip refused: ' + what, r is None and want in e, e)
for bad in ((1, 'userdata'), (1, 'metadata'), (1, 'lk'), (0, 'boot'), (8, 'boot'), (2, 'lk'), (2, 'nvram')):
    try: M.target(*bad); ok = False
    except AssertionError: ok = True
    check('target%s refused' % (bad,), ok)

# ---- fake fastboot ----
B = os.path.join(T, 'bin'); os.mkdir(B); LOG, STATE = os.path.join(T, 'log'), os.path.join(T, 'state')
FB = '''#!%s
import sys, json, os, shutil, re
a = sys.argv[1:]; st = json.load(open(%r)); d = %r
if a == ['devices']: print('123 fastboot')
elif a[:2] == ['RAW', '--cmd']: sys.exit('No backend available') if st.get('noreader') else print('OKAY ' + st['product'])
elif a[0] == 'getvar': print(a[1] + ': ' + {'product': st['product'], 'current-slot': 'a'}[a[1]], file=sys.stderr)
elif a == ['oem', 'rom', 'list']:
    for l in st['roms']: print('(bootloader) ' + l, file=sys.stderr)
elif a[0] == 'flash': open(%r, 'a').write(a[1] + '\\n'); shutil.copy(a[2], os.path.join(d, 'P_' + a[1])); 
elif a[0] == 'fetch' or (a[0] == 'RAW' and a.pop(0)):
    if a[0] == 'fetch' and not re.fullmatch('(boot|vendor_boot|dtbo|vbmeta|tee)_[ab]', a[1]): sys.exit('fastboot: error: Invalid partition size for partition %%s: 0' %% a[1])
    if a[0] != 'fetch': a = ['', a[0], a[3], int(a[2])]
    s = os.path.join(d, 'P_' + a[1])
    if not os.path.exists(s): sys.exit('no such partition')
    b = bytearray(open(s, 'rb').read()); b[0] ^= st.get('corrupt') == a[1]; open(a[2], 'wb').write(b[:a[3]].ljust(a[3], bytes(1)) if len(a) > 3 else b)
else: sys.exit('?')
''' % (sys.executable, STATE, T, LOG)
if os.name == 'nt':                         # a real .exe: pip's script launcher + the script as a zip
    b = io.BytesIO(); z = zipfile.ZipFile(b, 'w'); z.writestr('__main__.py', FB.split('\n', 1)[1]); z.close()
    open(B + '/fastboot.exe', 'wb').write(open(os.environ['LAUNCHER'], 'rb').read() + b'#!' + sys.executable.encode() + b'\r\n' + b.getvalue())
else: open(B + '/fastboot', 'w').write(FB); os.chmod(B + '/fastboot', 0o755)
def tool(*a, **st):
    json.dump(dict(dict(product='x6833b_h894', roms=['1: Main, active, system 10.2 GB, data 150 GB', '2: ROM 2, empty, system 10.2 GB, data 36.8 GB', 'empty space: 0 GB; tables: ok']), **st), open(STATE, 'w'))
    open(LOG, 'w').close(); r = subprocess.run([sys.executable, TOOL, *a], capture_output=True, text=True, env=dict(os.environ, PATH=B + os.pathsep + os.environ['PATH'], MORPHEUS_FBFETCH=B + '/fastboot RAW'), input='no\n')
    return r, open(LOG).read().split()
open(T + '/P_tee_a', 'wb').write(P['tee'] + bytes(4096)); open(T + '/P_super', 'wb').write(stock)     # Main's super header (X6833B)
r, l = tool(ota, '--yes'); ok = r.returncode == 0
check('install: done, boot blanked first and written last', ok and l[0] == 'r2_boot' and l[-1] == 'r2_boot' and l.index('r2_super') > 0 and l.count('r2_boot') == 2, (r.stderr, l))
check('install: only r2_ partitions written', l and all(x.startswith('r2_') for x in l) and {'r2_metadata', 'r2_userdata'} <= set(l), l)
check('install: images arrived, firmware matches (no warning)', all(open(T + '/P_r2_' + n, 'rb').read() == P[n] for n in M.BOOT) and 'WARNING' not in r.stdout)
BV = P['vbmeta'][:120] + bytes(4) + P['vbmeta'][124:]
for n in M.BORROW: open(T + '/P_%s_a' % n, 'wb').write(BV if n == 'vbmeta' else P[n])
r, l = tool(rec, '--yes'); g = lambda n: open(T + '/P_r2_' + n, 'rb').read()
check('recovery zip installed: dtbo + vbmeta from the running ROM, verity off, only r2_ written', r.returncode == 0 and all(x.startswith('r2_') for x in l) and g('dtbo') == P['dtbo'] and g('vbmeta') == BV[:120] + b'\0\0\0\3' + BV[124:] and l[-1] == 'r2_boot', (r.stderr, l))
open(T + '/P_tee_a', 'wb').write(bytes(9000)); r, l = tool(ota, '--yes', '--keep-data')
check('--keep-data: data untouched; other firmware gives a warning', r.returncode == 0 and 'r2_userdata' not in l and 'r2_metadata' not in l and 'WARNING' in r.stdout and 'tee' in r.stdout, r.stdout)
# ---- Main ----
A2 = dict(roms=['1: Main, ready, x', '2: ROM 2, active, x', 'tables: ok']); R1 = ['--rom', '1', '--keep-data', '--yes']
def keepsafe():                             # partitions an update of Main must never change
    for n in ('userdata', 'metadata', 'lk_a', 'r2_boot', 'r2_super', 'r2_userdata'): open(T + '/P_' + n, 'wb').write(b'KEEP ' + n.encode())
safe = lambda: all(open(T + '/P_' + n, 'rb').read() == b'KEEP ' + n.encode() for n in ('userdata', 'metadata', 'lk_a', 'r2_boot', 'r2_super', 'r2_userdata'))
W1 = {'super'} | {n + '_a' for n in M.BOOT}; open(T + '/P_tee_a', 'wb').write(P['tee'] + bytes(4096)); pm = lambda n: open(T + '/P_' + n, 'rb').read()
keepsafe(); r, l = tool(ota, *R1)
check('Main: full OTA updates slot a, boot blanked first and written last', r.returncode == 0 and set(l) == W1 and l[0] == l[-1] == 'boot_a' and l.count('boot_a') == 2 and all(pm(n + '_a') == P[n] for n in M.BOOT), (r.stderr, l))
check('Main: data, metadata, lk and ROM 2 untouched', safe())
for n in M.BORROW: open(T + '/P_%s_a' % n, 'wb').write(BV if n == 'vbmeta' else P[n])
r, l = tool(rec, *R1); check('Main: recovery zip writes boot, vendor_boot, super, vbmeta (verity off) only', r.returncode == 0 and set(l) == {'boot_a', 'vendor_boot_a', 'super', 'vbmeta_a'} and pm('vbmeta_a') == BV[:120] + b'\0\0\0\3' + BV[124:] and safe(), (r.stderr, l))
r, l = tool(rec, *R1); check('Main: vbmeta that is already right is not written again', r.returncode == 0 and set(l) == {'boot_a', 'vendor_boot_a', 'super'} and safe(), (r.stderr, l))
for what, a, st, want in (('Main without --keep-data', [ota, '--rom', '1', '--yes'], {}, 'add --keep-data'), ('Main not active', [ota] + R1, A2, 'must be the active'), ('Main, answer "no"', [ota] + R1[:-1], {}, 'nothing was written')):
    r, l = tool(*a, **st); check('%s: stops, nothing written' % what, r.returncode == 1 and want in r.stderr and not l and safe(), (r.stderr, l))
r, l = tool(ota, *R1, corrupt='super'); check('Main: super read back differs: stops before boot is written', r.returncode == 1 and "Main can't start now" in r.stderr and l.count('boot_a') == 1 and safe(), (r.stderr, l))
r, l = tool(ota, *R1); check('Main: running it again finishes the update', r.returncode == 0 and l[-1] == 'boot_a' and pm('boot_a') == P['boot'] and safe(), (r.stderr, l))
for what, a, st, want in (('USB reader missing', [ota, '--yes'], dict(noreader=1), 'No backend'), ('answer "no"', [ota], {}, 'nothing was written'), ('ROM not on the phone', [ota, '--rom', '3', '--yes'], {}, 'no ROM 3'), ('other phone', [ota, '--yes'], dict(product='x6812b_h6117'), 'not supported'),
    ('super size differs from the ROM list', [ota, '--yes'], dict(roms=['1: Main, active, system 9.1 GB, data 150 GB', '2: ROM 2, empty, system 9.1 GB, data 36.8 GB', 'tables: ok']), 'does not match'),
    ('ROM 2 active', [ota, '--yes'], dict(roms=['2: ROM 2, active, x', 'tables: ok']), 'active'), ('table not ok', [ota, '--yes'], dict(roms=['2: ROM 2, ready, x', 'tables: NOT ok']), 'repair')):
    r, l = tool(*a, **st); check('%s: stops, nothing written' % what, r.returncode == 1 and want in r.stderr and not l, (r.stderr, l))
r, l = tool(ota, '--yes', corrupt='r2_dtbo'); check('read back differs: stops before boot is written', r.returncode == 1 and 'read back differs' in r.stderr and l.count('r2_boot') == 1, (r.stderr, l))
r, l = tool(ota, '--yes', corrupt='r2_super'); check('super read back differs: stops before boot is written', r.returncode == 1 and 'read back differs' in r.stderr and l.count('r2_boot') == 1, (r.stderr, l))
# ---- X678B: product + super size come from the phone ----
XS = 9663676416; xg, xm = M.lp_meta([('system_a', 'main_a', 1, [])], [('main_a', XS - (2 << 20)), ('cow', 0)], XS, True)
open(T + '/P_super', 'wb').write(bytes(4096) + xg + xg + xm)
x678 = mkzip('x678.zip', {'payload.bin': payload(P, GR), 'META-INF/com/android/metadata': META.replace('X6833B', 'X678B').encode()})
XR = dict(product='x678b_h894', roms=['1: Main, active, system 9.7 GB, data 150 GB', '2: ROM 2, empty, system 9.7 GB, data 36.8 GB', 'tables: ok'])
r, l = tool(x678, '--yes', **XR); m2 = M.lp_read(open(T + '/P_r2_super', 'rb')) if r.returncode == 0 else {}
check('X678B: installed, super built for its size (from the phone)', r.returncode == 0 and m2.get('size') == XS and l[-1] == 'r2_boot', (r.stderr[-300:], m2.get('groups'), l[-3:]))
r, l = tool(ota, '--yes', **XR); check('X678B: an X6833B ROM is refused, nothing written', r.returncode == 1 and 'not for the X678B' in r.stderr and not l, (r.stderr, l))
r, l = tool(x678, '--prepare-only', '--phone', 'x678b'); check('X678B: --prepare-only without the phone is refused', r.returncode == 1 and 'read from the phone' in r.stderr, r.stderr)
# ---- T1101 (MegaPad 11 tablet, product t1101_m1101): same as the X678B, super size from the tablet ----
TS = 9126805504; tg, tm = M.lp_meta([('system_a', 'main_a', 1, [])], [('main_a', TS - (2 << 20)), ('cow', 0)], TS, True)
open(T + '/P_super', 'wb').write(bytes(4096) + tg + tg + tm)
t11 = mkzip('t1101.zip', {'payload.bin': payload(P, GR), 'META-INF/com/android/metadata': META.replace('X6833B,Infinix-X6833B', 'T1101,TECNO-T1101').encode()})
TR = dict(product='t1101_m1101', roms=['1: Main, active, system 9.1 GB, data 80 GB', '2: ROM 2, empty, system 9.1 GB, data 30 GB', 'tables: ok'])
r, l = tool(t11, '--yes', **TR); m3 = M.lp_read(open(T + '/P_r2_super', 'rb')) if r.returncode == 0 else {}
check('T1101: installed, super built for its size (from the tablet)', r.returncode == 0 and m3.get('size') == TS and l[0] == l[-1] == 'r2_boot' and all(x.startswith('r2_') for x in l), (r.stderr[-300:], m3.get('groups'), l[-3:]))
r, l = tool(ota, '--yes', **TR); check('T1101: an X6833B ROM is refused, nothing written', r.returncode == 1 and 'not for the T1101' in r.stderr and not l, (r.stderr, l))
open(T + '/P_super', 'wb').write(bytes(4096) + xg + xg + xm); r, l = tool(t11, '--yes', **XR); check('X678B: a T1101 ROM is refused, nothing written', r.returncode == 1 and 'not for the X678B' in r.stderr and not l, (r.stderr, l))
r, l = tool(t11, '--prepare-only', '--phone', 't1101'); check('T1101: --prepare-only without the tablet is refused', r.returncode == 1 and 'read from the phone' in r.stderr, r.stderr)
# ---- LH7n (POVA 5, product lh7n_h894): same as the X678B ----
open(T + '/P_super', 'wb').write(bytes(4096) + xg + xg + xm)
lh7 = mkzip('lh7n.zip', {'payload.bin': payload(P, GR), 'META-INF/com/android/metadata': META.replace('X6833B,Infinix-X6833B', 'LH7n,TECNO-LH7n').encode()}); LR = dict(XR, product='lh7n_h894')
r, l = tool(lh7, '--yes', **LR); m4 = M.lp_read(open(T + '/P_r2_super', 'rb')) if r.returncode == 0 else {}
check('LH7n: installed, super built for its size (from the phone)', r.returncode == 0 and m4.get('size') == XS and l[-1] == 'r2_boot' and all(x.startswith('r2_') for x in l), (r.stderr[-300:], l[-3:]))
r, l = tool(ota, '--yes', **LR); check('LH7n: an X6833B ROM is refused, nothing written', r.returncode == 1 and 'not for the LH7N' in r.stderr and not l, (r.stderr, l))
r, l = tool(lh7, '--yes', **XR); check('X678B: an LH7n ROM is refused, nothing written', r.returncode == 1 and 'not for the X678B' in r.stderr and not l, (r.stderr, l))
r, l = tool(lh7, '--prepare-only', '--phone', 'lh7n'); check('LH7n: --prepare-only without the phone is refused', r.returncode == 1 and 'read from the phone' in r.stderr, r.stderr)
# ---- the phone's own reason is shown ----
old = M.subprocess.run; M.subprocess.run = lambda *a, **k: subprocess.CompletedProcess(a, 1, '', "FAILED (remote: 'battery too low')\nfastboot: error: Command failed\n")
try: M.Phone().run('oem', 'rom', 'list'); e = ''
except M.Stop as x: e = str(x)
finally: M.subprocess.run = old
check('refused command: the reason of the phone is shown', 'battery too low' in e, e)
check('no leftovers next to the zip', not [x for x in os.listdir(T) if x.startswith('morpheus-rom-')])
shutil.rmtree(T, ignore_errors=True); print('install: %s' % ('all passed' if not fails else '%d FAILED' % fails)); sys.exit(1 if fails else 0)

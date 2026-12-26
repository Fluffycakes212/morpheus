#!/usr/bin/env python3
# Unit test of the SD backup / restore engine (build/sd/ovl/backup.c, fat.c) on the real image: runs `fastboot oem sd
# backup / list / restore` through lk's OEM table under unicorn with fake hardware, a real FAT32 card image made by
# mkfs.fat (a file, written by the emulated code) and fake phone partitions. Checks the card with fsck.fat and with an
# independent FAT32 reader below (files, long names, contents, BACKUP.TXT hashes), and the restore rules.
# Usage: test/test_backup.py <v18/v19 image>
import tempfile as _tf, atexit as _ae, shutil as _su, os as _os
_tf.tempdir = _tf.mkdtemp(prefix='morpheus-run-')     # every temporary file of this run; removed at exit (KEEP=1 keeps it)
if not _os.environ.get('KEEP'): _ae.register(_su.rmtree, _tf.tempdir, True)
import shutil
import sys, os, struct, hashlib, mmap, random, subprocess, tempfile
sys.path.insert(0, __import__('os').path.join(__import__('os').path.dirname(__import__('os').path.abspath(__file__)), '..', 'build'))
import device as DEV                    # build/devices/<MORPHEUS_DEVICE>/device.py
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE, UC_PROT_ALL
from unicorn.arm64_const import *

IMG = bytearray(open(sys.argv[1], 'rb').read())
VA, IOVA, HEAP, DEVS = DEV.VA, 0xffff000010000000, 0xffff000060000000, 0xffff00005f000000
OVL = 0x300000
PIECE = 128 << 10                       # test value patched into the storage code (real: 2 GiB)

def patch_piece(img, v):
    size = struct.unpack_from('<I', img, OVL + 8)[0]
    blob = img[OVL + 64:OVL + 64 + size]
    i = blob.find(b'PIECESZ:')
    assert i >= 0 and blob.find(b'PIECESZ:', i + 1) < 0
    struct.pack_into('<Q', img, OVL + 64 + i + 8, v)
    fnv = 0x811c9dc5
    for x in img[OVL + 64:OVL + 64 + size]: fnv = ((fnv ^ x) * 0x01000193) & 0xffffffff
    struct.pack_into('<I', img, OVL + 24, fnv)
patch_piece(IMG, PIECE)
L = bytes(IMG[DEV.LK_OFF:DEV.LK_OFF + DEV.LK_SIZE])

def oem_table():
    t = {}
    for k in range(13):
        _, n, h = struct.unpack_from('<QQQ', L, DEV.OEM_TABLE + 0x18*k)
        t[L[n-VA:L.index(b'\0', n-VA)].decode()] = h
    return t
CMD_SD = oem_table()['oem sd']

TMP = tempfile.mkdtemp(prefix='morpheus-bk-')
def make_card(name, mb, spc, mbr):
    p = os.path.join(TMP, name)
    with open(p, 'wb') as f: f.truncate(mb << 20)
    off = 2048 if mbr else 0
    r = subprocess.run(['mkfs.fat', '-F', '32', '-s', str(spc), '-S', '512', '-n', 'SD32G', '--offset', str(off), p],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    if mbr:
        with open(p, 'r+b') as f:
            m = bytearray(512); m[0x1be + 4] = 0x0c
            struct.pack_into('<II', m, 0x1be + 8, off, (mb << 11) - off); m[510:] = b'\x55\xaa'
            f.write(m)
    return p

MULTI = b'\0oem rom\0' in L                # v21+: backups note which ROM they are from
if MULTI:
    from fakedisk import Disk, NB, BS, PRI, BAK, ENT
    DISK = [Disk()]
    def rename(dk, pairs):               # both table copies, valid checksums
        import zlib
        for at in (1, NB - 1):
            h = bytearray(dk.get(at)); e, n = struct.unpack_from('<QI', h, 0x48); r = bytearray(dk.read(e*BS, ENT*BS))
            for a, b in pairs:
                for i in range(0, n*128, 128):
                    if r[i+56:i+128].decode('utf-16le').split('\0')[0] == a: r[i+56:i+128] = b.encode('utf-16le').ljust(72, b'\0'); break
            for i in range(ENT): dk.put(e + i, bytes(r[i*BS:i*BS + BS]))
            struct.pack_into('<I', h, 0x58, zlib.crc32(r[:n*128])); struct.pack_into('<I', h, 16, 0)
            struct.pack_into('<I', h, 16, zlib.crc32(h[:92])); dk.put(at, bytes(h))
        return dk

rnd = random.Random(7)
def blob(n): return bytearray(rnd.getrandbits(8) for _ in range(n))
PARTS = {'boot_a': blob(96 << 10), 'dtbo_a': blob(64 << 10), 'super': blob(300 << 10), 'metadata': blob(32 << 10),
         'vbmeta_a': blob(4096), 'vbmeta_b': blob(4096), 'vbmeta_system_a': blob(4096), 'vbmeta_system_b': blob(4096),
         'vbmeta_vendor_a': blob(4096), 'vbmeta_vendor_b': blob(4096), 'nvram': blob(16 << 10), 'lk_a': None}
SERIAL = ['0123456789ABCDEF']

CARD_IN, VBAT = [True], [3900]
EXTRA = []                             # more stubs: fn(mu, X, ret) -> {lk address: handler} (test_wp.py)
CW, CARD_FAIL = [], [None]            # writes to the card; fail from this one on
SOC = [65]                              # Android's saved battery level (the only one that counts in 2.2)
def run(arg, card_path, cmd=None):
    CW.clear()
    f = open(card_path, 'r+b'); card = mmap.mmap(f.fileno(), 0)
    mu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    mu.mem_map(VA, 0x200000); mu.mem_write(VA, L)
    mu.mem_map(IOVA, 0x2000000); mu.mem_map(0x7f000000, 0x100000); mu.mem_map(HEAP, 64 << 20); mu.mem_map(DEVS, 0x10000)
    mu.mem_map(0, 0x10000)
    mu.mem_write(IOVA + 0x5200, struct.pack('<I', 0x80 if CARD_IN[0] else 0))
    st = dict(info=[], reply=None, heap=HEAP, devs=[], mapped=False, pmic={0x5aa: SOC[0] << 8}, writes=[])
    names = {}
    for i, n in enumerate(PARTS):
        h = DEVS + 0x100 * (i + 1); names[h] = n
        size = len(IMG) if n == 'lk_a' else len(PARTS[n])
        mu.mem_write(h + 0x20, struct.pack('<Q', size))
    CARDH, DISKH = DEVS, DEVS + 0xf000
    if MULTI: mu.mem_write(DISKH + 0x20, struct.pack('<QQ', NB*BS, BS))
    R = lambda r: mu.reg_read(r)
    X = lambda n: R(getattr(sys.modules['unicorn.arm64_const'], 'UC_ARM64_REG_X%d' % n))
    def cstr(a):
        s = bytearray()
        while True:
            c = mu.mem_read(a + len(s), 1)[0]
            if not c: return s.decode()
            s.append(c)
    def ret(v=0): mu.reg_write(UC_ARM64_REG_X0, v & 0xffffffffffffffff); mu.reg_write(UC_ARM64_REG_PC, X(30))
    def fmt(f, args):
        import re
        out, i, ai = '', 0, 0
        while i < len(f):
            if f[i] != '%': out += f[i]; i += 1; continue
            if f[i+1] == '%': out += '%'; i += 2; continue
            m = re.match(r'%(#?)(0?)(\d*)(?:\.(\d+))?(ll|l)?([a-z])', f[i:])
            alt, zero, width, prec, ln, c = m.groups(); v = args[ai]; ai += 1
            v = v & (0xffffffffffffffff if ln == 'll' else 0xffffffff) if c != 's' else v
            t = cstr(v)[:int(prec)] if c == 's' and prec else cstr(v) if c == 's' else \
                ('0x%x' % v if alt else '%x' % v) if c in 'xp' else str(v)
            out += t.rjust(int(width), '0' if zero else ' ') if width else t
            i += m.end()
        return out
    def snprintf():
        stk = list(struct.unpack('<8Q', bytes(mu.mem_read(R(UC_ARM64_REG_SP), 64))))
        s = fmt(cstr(X(2)), [X(i) for i in range(3, 8)] + stk).encode()[:X(1) - 1] + b'\0'
        mu.mem_write(X(0), s); ret(len(s) - 1)
    def pwrap():
        w, reg, val, o = X(0) & 1, X(1) & 0xffff, X(2) & 0xffff, X(3)
        if w:
            st['pmic'][reg] = val
            st['pmic'][0x1ce6] = (st['pmic'].get(0x1cd8, 0) & 1) << 15; st['pmic'][0x1cd2] = (st['pmic'].get(0x1cc4, 0) & 1) << 15
        else: mu.mem_write(o, struct.pack('<H', st['pmic'].get(reg, 0)))
        ret(0)
    def malloc():
        a = st['heap']; st['heap'] += (X(0) + 15) & ~15
        assert st['heap'] < HEAP + (64 << 20), 'fake heap full'
        ret(a)
    def stage1(): mu.mem_write(X(1) + 8, struct.pack('<II', len(card) // 512, 512)); mu.mem_write(X(1) + 0x1c, struct.pack('<I', 1)); ret(0)
    def bio_open():
        if MULTI and cstr(X(0)) == 'bootdevice': ret(DISKH); return
        ret(CARDH if cstr(X(0)) in st['devs'] else 0)
    def bio_label():
        n = cstr(X(0))
        for h, nm in names.items():
            if nm == n: ret(h); return
        ret(0)
    def bio_read():
        d, buf, off, n = X(0), X(1), X(2), X(3)
        if d == CARDH: data = card[off:off + n]
        elif d == DISKH: data = DISK[0].read(off, n)
        elif names[d] == 'lk_a': data = bytes(IMG[off:off + n]).ljust(n, b'\0')
        else: data = bytes(PARTS[names[d]][off:off + n])
        mu.mem_write(buf, bytes(data)); ret(len(data))
    def bio_write():
        d, buf, off, n = X(0), X(1), X(2), X(3)
        data = bytes(mu.mem_read(buf, n))
        if d == CARDH:
            assert off + n <= len(card), 'write outside the card: %#x + %#x' % (off, n)
            if off < 512: assert off == 0 and n == 512 and card[3:11] == b'EXFAT   ' and all(card[i] == data[i] or i in (106, 112) for i in range(512)), 'write to sector 0: %#x + %#x' % (off, n)
            CW.append((off, n))
            if CARD_FAIL[0] is not None and len(CW) > CARD_FAIL[0]: ret(-5); return
            card[off:off + n] = data
        else: PARTS[names[d]][off:off + n] = data; st['writes'].append((names[d], off, n))
        ret(n)
    def vmm():
        va = struct.unpack('<Q', mu.mem_read(X(3), 8))[0]
        mu.mem_map(va, X(2)); mu.mem_write(va, bytes(mu.mem_read(X(5) | 0xffff000000000000, X(2)))); ret(0)
    def mmc_cmd():
        if struct.unpack('<I', mu.mem_read(X(1), 4))[0] == 10:
            mu.mem_write(X(1) + 12, struct.pack('<4I', 0x9f544953, 0x44333247, 0x6199f001, 0x1b015305))
        ret(0)
    def serial(): mu.mem_write(0x8000, SERIAL[0].encode() + b'\0'); ret(0x8000)
    clock = [0]
    def ms(): clock[0] += 7; ret(clock[0])
    stubs = {DEV.PWRAP: pwrap, DEV.UDELAY: lambda: ret(), DEV.MUTEX_INIT: lambda: ret(), DEV.MSDC_INIT: lambda: ret(0), DEV.MMC_INIT_STAGE1: stage1,
             DEV.MMC_INIT_STAGE2_CORE: lambda: ret(0), DEV.MMC_BIO_REGISTER: lambda: (st['devs'].append(cstr(X(0))), ret(0x1234)),
             DEV.BIO_OPEN: bio_open, DEV.BIO_CLOSE: lambda: ret(), DEV.GET_SUFFIX: lambda: (mu.mem_write(0x8100, b'_a\0'), ret(0x8100)),
             DEV.BIO_OPEN_LABEL: bio_label, DEV.BIO_READ: bio_read, DEV.BIO_WRITE: bio_write, DEV.MALLOC: malloc, DEV.FREE: lambda: ret(),
             DEV.VMM_ALLOC_PHYSICAL: vmm, DEV.SNPRINTF: snprintf, DEV.PRINTF: lambda: ret(), DEV.FB_INFO: lambda: (st['info'].append(cstr(X(0))), ret()),
             DEV.FB_OKAY: lambda: (st.__setitem__('reply', ('OKAY', cstr(X(0)))), ret()),
             DEV.FB_FAIL: lambda: (st.__setitem__('reply', ('FAIL', cstr(X(0)))), ret()),
             DEV.MMC_CMD: mmc_cmd, DEV.GET_SERIAL: serial, DEV.CURTIME: ms, DEV.WDT_KICK: lambda: ret(), DEV.GET_VBAT: lambda: ret(VBAT[0])}
    for x in EXTRA: stubs.update(x(mu, X, ret))
    for a, fn in stubs.items():
        mu.hook_add(UC_HOOK_CODE, lambda mu, ad, sz, u, fn=fn: fn(), begin=VA + a, end=VA + a)
    mu.hook_add(UC_HOOK_CODE, lambda mu, ad, sz, u: mu.emu_stop(), begin=0xdead0, end=0xdead0)
    mu.mem_map(0xd0000, 0x10000)
    mu.reg_write(UC_ARM64_REG_SP, 0x7f0ff000); mu.reg_write(UC_ARM64_REG_X30, 0xdead0)
    mu.mem_write(0x100, (' ' + arg).encode() + b'\0'); mu.reg_write(UC_ARM64_REG_X0, 0x100)
    try:
        mu.emu_start(cmd or CMD_SD, 0, count=2_000_000_000)
    except Exception as ex:
        raise SystemExit("emu error %s at pc %#x lr %#x" % (ex, R(UC_ARM64_REG_PC), X(30)))
    assert R(UC_ARM64_REG_PC) == 0xdead0, 'did not return: pc %#x' % R(UC_ARM64_REG_PC)
    card.flush(); card.close(); f.close()
    return st

from fatread import fat_files, fsck, to_old_layout

fails = 0
def check(name, cond, detail=''):
    global fails
    fails += not cond
    print('%s  %-62s %s' % ('PASS' if cond else 'FAIL', name, detail if not cond else ''))

ORIG = {k: bytes(v) for k, v in PARTS.items() if v is not None}
SEL = 'boot_a,dtbo_a,super,metadata,vbmeta_a,vbmeta_b,vbmeta_system_a,vbmeta_system_b,vbmeta_vendor_a,vbmeta_vendor_b,nvram'
DEVB = os.environ.get('MORPHEUS_DEV') == '1'
import exfat as XF
CARDS = [("card_512B_mbr.img", 100, 1, True, None), ("card_32K_whole.img", 2100, 64, False, None)]
if DEVB: CARDS += [("ex_4K_mbr.img", 100, 8, True, 'mbr'), ("ex_128K_gpt.img", 4096, 256, True, 'gpt'), ("ex_32M_whole.img", 12288, 65536, False, 'whole'), ("ex_512B.img", 64, 1, True, 'mbr')]
if os.environ.get('ONLY_EX'): CARDS = CARDS[2:]
if __name__ != '__main__': CARDS = []          # test_exfat.py uses run() and the fake phone
_fat_files, _fsck = fat_files, fsck
for cname, mb, spc, mbr, EX in CARDS:
    if EX:
        c = XF.make(os.path.join(TMP, cname), mb, spc * 512, None if EX == 'whole' else EX); fat_files = XF.files; fsck = XF.fsck; p2 = c + '.part'
    else: c = make_card(cname, mb, spc, mbr); fat_files, fsck = _fat_files, _fsck
    tag = '%s%s clusters %d B' % ('exFAT ' if EX else '', EX or ('MBR' if mbr else 'no MBR'), spc * 512)
    if EX: mbr = False          # XF.fsck finds the partition itself
    s = run('backup ' + SEL, c)
    check('[%s] backup: OKAY, number 01' % tag, s['reply'] == ('OKAY', '') and 'backup 01 done' in s['info'][-1],
          (s['reply'], s['info'][-3:]))
    if os.environ.get('STOP1'): print(c); sys.exit()
    files, same = fat_files(c, 'MORPHEUS/BACKUP01')
    ok, out = fsck(c) if not mbr else (True, [])
    if mbr:   # fsck.fat has no offset: check a copy of the partition
        p2 = c + '.part'
        with open(c, 'rb') as a, open(p2, 'wb') as b2: a.seek(2048 * 512); b2.write(a.read())
        ok, out = fsck(p2)
    check('[%s] fsck.fat: no errors' % tag, ok, out)
    check('[%s] both FAT copies identical' % tag, same)
    want = {'BACKUP.TXT'} | {n + '.img' for n in ORIG if n != 'super'} | {'super.img.%03d' % i for i in range(3)}
    check('[%s] files with long names, super in 3 pieces' % tag, files is not None and set(files) == want,
          sorted(files or {}))
    if files:
        sup = b''.join(files['super.img.%03d' % i]['data'] for i in range(3))
        check('[%s] file contents == partitions' % tag, all(files[n + '.img']['data'] == ORIG[n] for n in ORIG if n != 'super')
              and sup == ORIG['super'])
        toc = files['BACKUP.TXT']['data'].decode().splitlines()
        if MULTI: check('[%s] BACKUP.TXT: "rom 1" (Main)' % tag, toc.pop(2) == 'rom 1')
        rows = {l.split()[0]: l.split()[1:] for l in toc[2:-1]}
        check('[%s] BACKUP.TXT: serial, sizes, sha256, pieces' % tag, toc[0] == 'MORPHEUS-BACKUP 1' and
              toc[1] == 'serial ' + SERIAL[0] and toc[-1] == 'end' and set(rows) == set(ORIG) and
              all(rows[n] == [str(len(ORIG[n])), hashlib.sha256(ORIG[n]).hexdigest(), '3' if n == 'super' else '1']
                  for n in ORIG), toc[:4])
        check('[%s] BACKUP.TXT is the last file written' % tag, files['BACKUP.TXT']['clus'] > max(
            v['clus'] for k, v in files.items() if k != 'BACKUP.TXT'))
    s = run('list', c)
    check('[%s] list: one backup, 11 partitions, this phone' % tag, s['reply'] == ('OKAY', '') and
          s['info'] == ['backup 01: 11 partitions, 0 MB, this phone'], s['info'])
    s = run('list 1', c)
    check('[%s] list 1: this phone, 11 partitions' % tag, s['reply'] == ('OKAY', '') and 'this phone' in s['info'][0]
          and len(s['info']) == 12, s['info'][:2])
    # restore one partition after damaging it on the "phone"
    PARTS['dtbo_a'][100:200] = bytes(100)
    s = run('restore dtbo_a', c)
    check('[%s] restore dtbo_a: OKAY, partition back to the backup' % tag, s['reply'] == ('OKAY', '') and
          bytes(PARTS['dtbo_a']) == ORIG['dtbo_a'], (s['reply'], s['info'][-2:]))
    # rules
    s = run('restore super', c)
    check('[%s] super alone refused, nothing written' % tag, s['reply'][0] == 'FAIL' and 'metadata' in s['reply'][1]
          and not s['writes'], s['reply'])
    SERIAL[0] = '9999999999'
    s = run('restore nvram', c)
    check('[%s] radio from another phone refused' % tag, s['reply'][0] == 'FAIL' and 'another phone' in s['reply'][1]
          and not s['writes'], s['reply'])
    SERIAL[0] = '0123456789ABCDEF'
    s = run('restore super,metadata,vbmeta_a,vbmeta_b,vbmeta_system_a,vbmeta_system_b,vbmeta_vendor_a,vbmeta_vendor_b', c)
    check('[%s] super + metadata + vbmeta: OKAY, all equal' % tag, s['reply'] == ('OKAY', '') and
          all(bytes(PARTS[n]) == ORIG[n] for n in ORIG), s['reply'])
    if MULTI:    # another ROM is running: its boot_a, super ... must not get Main's backup; radio partitions are shared
        b7 = ['boot', 'init_boot', 'vendor_boot', 'dtbo', 'vbmeta', 'vbmeta_system', 'vbmeta_vendor']; al = b7 + ['metadata', 'super', 'userdata']
        d2 = DISK[0].copy(); real = lambda b: b + '_a' if b in b7 else b
        own = [n for n, _, _ in d2.entries() if n.endswith('_b') or n in ('logo_a', 'tranfs', 'flashinfo')]
        assert len(own) >= 10
        rename(d2, [(real(b), 'm2_' + b) for b in al] + [(o, real(b)) for o, b in zip(own, al)])      # any 10 partitions play ROM 2
        main_disk, DISK[0] = DISK[0], d2
        s = run('restore boot_a', c)
        check('[%s] Main\'s backup while ROM 2 runs: refused' % tag, s['reply'] == ('FAIL', 'backup of Main: select Main first') and not s['writes'], s['reply'])
        s = run('restore nvram', c); check('[%s] ... nvram is shared: allowed' % tag, s['reply'] == ('OKAY', ''), s['reply'])
        s = run('backup dtbo_a', c); DISK[0] = main_disk
        s2 = run('restore 2:dtbo_a', c); check('[%s] ROM 2\'s backup on Main: refused' % tag, s['reply'] == ('OKAY', '') and
              s2['reply'] == ('FAIL', 'backup of ROM 2: select that ROM first') and not s2['writes'], (s['reply'], s2['reply']))
        run('delete 2', c)
    if b'oem morpheus\0' in L:          # release 2.1: oem rom check / savetable
        ROM = oem_table()['oem rom']; DISK[0].log = []
        s = run('check', c, ROM); check('[%s] rom check: ready' % tag, s['reply'] == ('OKAY', '') and s['info'] == ['tables + slot: ok', 'battery: 65 %, 3.90 V, ok' if DEVB else 'battery: 3.90 V, ok', 'SD card: ok', "split: possible (erases Main's data)"], s['info'])
        VBAT[0] = 3700; SOC[0] = 24; s = run('check', c, ROM); VBAT[0] = 3900; SOC[0] = 65
        check('[%s] rom check: low battery' % tag, s['info'][1] == ('battery: 24 %, 3.70 V, low: better charge first' if DEVB else 'battery: 3.70 V, below 30%, charge first') and (DEVB or s['info'][3] == 'split: NOT possible now'), s['info'])
        CARD_IN[0] = False; s = run('check', c, ROM); t = run('savetable', c, ROM); CARD_IN[0] = True
        check('[%s] no card: check says so, savetable fails' % tag, s['reply'] == ('OKAY', '') and s['info'][2] != 'SD card: ok' and s['info'][3] == 'split: NOT possible now' and t['reply'][0] == 'FAIL' and t['reply'][1], (s['info'], t['reply']))
        c2 = c + '.tab'; subprocess.run(['cp', '--sparse=always', c, c2], check=True); s = run('savetable', c2, ROM); s2 = run('savetable', c2, ROM); fm, _ = fat_files(c2, 'MORPHEUS')
        want = DISK[0].read(0, PRI*BS) + DISK[0].read((NB - BAK)*BS, BAK*BS)
        pt = c2
        if mbr and not EX: pt = c2 + '.part'; subprocess.run(['dd', 'if=' + c2, 'of=' + pt, 'bs=1M', 'skip=1', 'conv=sparse', 'status=none'], check=True)
        ok, out = fsck(pt); [os.remove(x) for x in {c2, pt}]
        check('[%s] savetable: GPT01 + GPT02 hold the table, fsck clean, phone not written' % tag, s['info'] == ['saved as MORPHEUS/GPT01.BIN'] and s2['info'] == ['saved as MORPHEUS/GPT02.BIN']
              and all(fm[n]['data'] == want for n in ('GPT01.BIN', 'GPT02.BIN')) and ok and not DISK[0].log, (s['info'], s['reply'], sorted(fm), out))
        check('[%s] commands answer within 59 characters' % tag, all(len(x) <= 59 for x in s['info'] + t['info']))
    # damaged backup: nothing may be written
    with open(c, 'r+b') as f:
        e = files['boot_a.img']; files2, _ = fat_files(c)
        if EX:
            v = XF.Vol(c); f.seek(v.coff(e['clus']) + 10); x = f.read(1); f.seek(v.coff(e['clus']) + 10); f.write(bytes([x[0] ^ 1]))
        f.seek(0); s0 = f.read(512); base = struct.unpack_from('<I', s0, 0x1c6)[0] * 512 if s0[0x1c2] == 0x0c else 0
        f.seek(base); bs = f.read(512)
        bps, spcx, rsv, nfat = struct.unpack_from('<HBHB', bs, 11); fatsz, = struct.unpack_from('<I', bs, 0x24)
        doff = base + (rsv + nfat * fatsz) * 512 + (e['clus'] - 2) * spcx * 512
        if not EX: f.seek(doff + 10); x = f.read(1); f.seek(doff + 10); f.write(bytes([x[0] ^ 1]))
    PARTS['boot_a'][0:4] = b'XXXX'
    s = run('restore boot_a', c)
    check('[%s] damaged backup: FAIL, partition untouched' % tag, s['reply'][0] == 'FAIL' and 'nothing written' in
          s['reply'][1] and not s['writes'] and PARTS['boot_a'][0:4] == b'XXXX', s['reply'])
    PARTS['boot_a'][:] = ORIG['boot_a']
    def fsck_card():
        if mbr:
            with open(c, 'rb') as a, open(p2, 'wb') as b2: a.seek(2048 * 512); b2.write(a.read())
        return fsck(p2 if mbr else c)
    # a second backup goes next to the first
    s = run('backup boot_a,nvram', c)
    f2, same = fat_files(c, 'MORPHEUS/BACKUP02'); f1, _ = fat_files(c, 'MORPHEUS/BACKUP01')
    ok, out = fsck_card()
    check('[%s] second backup = BACKUP02, BACKUP01 kept, fsck clean' % tag, s['reply'] == ('OKAY', '') and ok and
          f2 and set(f2) == {'BACKUP.TXT', 'boot_a.img', 'nvram.img'} and f1 and len(f1) == len(files),
          (s['reply'], out, sorted(f2 or {})))
    s = run('list', c)
    check('[%s] list: 02 then 01' % tag, s['info'] == ['backup 02: 2 partitions, 0 MB, this phone',
                                                     'backup 01: 11 partitions, 0 MB, this phone'], s['info'])
    PARTS['dtbo_a'][0:8] = bytes(8)
    s = run('restore dtbo_a', c)
    check('[%s] restore without a number: newest (02 has no dtbo_a) refused' % tag, s['reply'][0] == 'FAIL' and
          not s['writes'], s['reply'])
    s = run('restore 1:dtbo_a', c)
    check('[%s] restore 1:dtbo_a from the older backup' % tag, s['reply'] == ('OKAY', '') and
          bytes(PARTS['dtbo_a']) == ORIG['dtbo_a'], s['reply'])
    s = run('delete 1', c)
    f1, _ = fat_files(c, 'MORPHEUS/BACKUP01'); f2, _ = fat_files(c, 'MORPHEUS/BACKUP02')
    ok, out = fsck_card()
    check('[%s] delete 1: folder gone, 02 intact, fsck clean' % tag, s['reply'] == ('OKAY', '') and f1 is None and
          f2 and f2['boot_a.img']['data'] == ORIG['boot_a'] and ok, (s['reply'], out))
    s = run('list', c)
    check('[%s] list after delete: only 02' % tag, s['info'] == ['backup 02: 2 partitions, 0 MB, this phone'], s['info'])
    s = run('delete 7', c)
    check('[%s] delete of a missing backup: FAIL' % tag, s['reply'][0] == 'FAIL', s['reply'])
    s = run('delete 2', c); s2 = run('list', c)
    ok, out = fsck_card()
    check('[%s] delete the last one: "no backup", fsck clean' % tag, s['reply'] == ('OKAY', '') and
          s2['reply'] == ('FAIL', 'no backup on the card') and ok, (s2['reply'], out))
    if EX:
        if not os.environ.get("KEEP"): os.remove(c)
        continue
    # the first engine's layout (files right in MORPHEUS/) becomes BACKUP01
    s = run('backup dtbo_a,vbmeta_a', c)
    to_old_layout(c)
    fo, _ = fat_files(c, 'MORPHEUS'); ok, out = fsck_card()
    check('[%s] old layout made (test setup), fsck clean' % tag, fo and 'BACKUP.TXT' in fo and ok, (sorted(fo or {}), out))
    s = run('list', c)
    check('[%s] old layout listed as backup 01' % tag, s['info'] == ['backup 01: 2 partitions, 0 MB, this phone'], s['info'])
    s = run('backup nvram', c)
    f1, _ = fat_files(c, 'MORPHEUS/BACKUP01'); f2, _ = fat_files(c, 'MORPHEUS/BACKUP02'); ok, out = fsck_card()
    check('[%s] next backup moves it to BACKUP01, new = 02, fsck clean' % tag, s['reply'] == ('OKAY', '') and f1 and
          f1['dtbo_a.img']['data'] == ORIG['dtbo_a'] and f2 and 'nvram.img' in f2 and ok, (s['reply'], out))
    if not os.environ.get("KEEP"): os.remove(c)
    if mbr and not os.environ.get("KEEP"): os.remove(p2)
if __name__ == '__main__':
    print('backup: %s' % ('all passed' if not fails else '%d FAILED' % fails))
    sys.exit(1 if fails else 0)

#!/usr/bin/env python3
# exFAT (build/sd/ovl/exfat.c, card.c) beyond test_backup.py: cards as Windows / Android write them (files in one piece, FAT
# entries full of rubbish), growing folders, which partition is taken, full / failing / damaged cards, unfinished files.
# Usage: MORPHEUS_DEV=1 ... test/test_exfat.py <dev image>
import os, sys, random, struct, subprocess
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_backup as B, exfat as XF
from test_backup import run, PARTS, ORIG, check, TMP, CW, CARD_FAIL
P = lambda n: os.path.join(TMP, n)
OK = ('OKAY', '')
def info(c): return run('info', c)['info']
def copy(a, b): subprocess.run(['cp', '--sparse=always', a, b], check=True); return b

# ---- a card written by Windows: everything in one piece
for cl in (4096, 131072):
    c = XF.make(P('win.img'), 600, cl); w = XF.Card(c); tag = '[one piece, %d KB] ' % (cl >> 10)
    for i in range(9): w.add('', 'holiday photo number %d.jpg' % i, os.urandom(3000))
    w.mkdir('System Volume Information'); w.mkdir('MORPHEUS'); w.mkdir('MORPHEUS/BACKUP04')
    src = XF.make(P('src.img'), 600, 4096); s = run('backup boot_a,super,metadata,vbmeta_a,vbmeta_b,vbmeta_system_a,vbmeta_system_b,vbmeta_vendor_a,vbmeta_vendor_b,dtbo_a', src); assert s['reply'] == OK
    for n, f in XF.files(src, 'MORPHEUS/BACKUP01')[0].items(): w.add('MORPHEUS/BACKUP04', n, f['data'])     # a backup copied over by a PC
    w.close(); ok, out = XF.fsck(c); check(tag + 'test card is clean for fsck.exfat', ok, out)
    h = open(c, 'rb').read() if cl == 4096 else None
    s = run('list', c); check(tag + 'the copied backup is listed', s['info'] == ['backup 04: 10 partitions, 0 MB, this phone'], s)
    info(c); check(tag + 'reading writes nothing to the card', not CW and (h is None or open(c, 'rb').read() == h), CW[:3])
    for n in ('boot_a', 'dtbo_a', 'super', 'metadata'): PARTS[n][100:200] = bytes(100)
    s = run('restore 4:boot_a,dtbo_a,super,metadata,vbmeta_a,vbmeta_b,vbmeta_system_a,vbmeta_system_b,vbmeta_vendor_a,vbmeta_vendor_b', c)
    check(tag + 'restore: all equal', s['reply'] == OK and all(bytes(PARTS[n]) == ORIG[n] for n in ORIG), s['reply'])
    s = run('backup nvram', c); ok, out = XF.fsck(c); f = XF.files(c, 'MORPHEUS/BACKUP05')[0]
    check(tag + 'new backup = 05, fsck clean, photos kept', s['reply'] == OK and ok and f and f['nvram.img']['data'] == ORIG['nvram'] and len(XF.files(c, '')[0]) == 11, (s['reply'], out))
    s = run('delete 4', c); ok, out = XF.fsck(c); check(tag + 'delete the copied backup: fsck clean', s['reply'] == OK and ok and XF.files(c, 'MORPHEUS/BACKUP04')[0] is None, out)
    if cl == 4096:              # MORPHEUS (one piece, one cluster = 128 entries, 3 per backup) has to grow
        ROM = B.oem_table()['oem rom']; B.PIECE
        for i in range(44): s = run('savetable', c, ROM); assert s['reply'] == OK, s['reply']
        e = [x for x in XF.Vol(c).ls(XF.Vol(c).chain(XF.Vol(c).root)) if x['name'] == 'MORPHEUS'][0]; ok, out = XF.fsck(c)
        check(tag + 'folder in one piece grew, linked through the FAT, fsck clean', len(e['cl']) == 2 and not e['one'] and ok and len(XF.files(c)[0]) == 45, (len(e['cl']), e['one'], out))
        s = run('backup nvram', c); ok, out = XF.fsck(c); check(tag + 'backup into the grown folder', s['reply'] == OK and ok and XF.files(c, 'MORPHEUS/BACKUP06')[0], (s, out))

# ---- which partition is taken
def two(a, b, na, nb):
    c = P('two.img'); MB = 2048; A, Bb = MB, MB + na * MB
    with open(c, 'wb') as f: f.truncate((1 + na + nb) * MB * 512)
    for kind, at, n in ((a, A, na), (b, Bb, nb)):
        if kind == 'exfat': XF.mkfs(c, at, n * MB, 32768)
        elif kind == 'fat32':
            t = P('fat'); open(t, 'wb').truncate(n * MB * 512); subprocess.run(['mkfs.fat', '-F', '32', '-s', '1', '-n', 'SMALL', t], check=True, capture_output=True)
            subprocess.run(['dd', 'if=' + t, 'of=' + c, 'bs=512', 'seek=%d' % at, 'conv=sparse,notrunc', 'status=none'], check=True)
        elif kind == 'ntfs':
            with open(c, 'r+b') as f: f.seek(at * 512); f.write(b'\xeb\x52\x90NTFS    ' + bytes(499) + b'\x55\xaa')
    with open(c, 'r+b') as f: f.write(XF.mbr([({'exfat': 7, 'fat32': 12, 'ntfs': 7, 'raw': 0x83}[k], at, n * MB) for k, at, n in ((a, A, na), (b, Bb, nb))]))
    return c
for a, b, want in (('fat32', 'exfat', 'FAT32 at LBA 2048,'), ('exfat', 'fat32', 'exFAT at LBA 2048,'), ('raw', 'exfat', 'exFAT at LBA 124928,'), ('ntfs', 'fat32', 'FAT32 at LBA 124928,')):
    c = two(a, b, 60, 60); i = info(c); s = run('backup nvram', c); l = run('list', c)
    check('partitions %s + %s -> %s backup works' % (a, b, want), want in i[0] and s['reply'] == OK and len(l['info']) == 1 and l['info'][0].startswith('backup 01: 1 partition'), (i, s['reply'], l['info']))
c = two('ntfs', 'raw', 8, 8); i = info(c); s = run('backup nvram', c); check('only NTFS / unknown: refused, nothing written', 'not FAT32 or exFAT' in i[0] and s['reply'][0] == 'FAIL' and not CW, (i, s['reply']))

# ---- free space shown == fsck / bitmap
c = XF.make(P('free.img'), 300, 4096); v = XF.Vol(c); fr = sum(1 - v.used(x) for x in range(2, v.nclus + 2)); i = info(c)
check('free space and label', 'free %d MB' % (fr * 4096 >> 20) in i[0] and i[0].endswith('label BIGCARD'), i)
c = XF.make(P('pack.img'), 300, 4096, extra=('--pack-bitmap',)); s = run('backup nvram', c); ok, out = XF.fsck(c); check('bitmap packed into the FAT area (mkfs --pack-bitmap)', s['reply'] == OK and ok, (s['reply'], out))

# ---- a file whose end was never written
c = XF.make(P('vdl.img'), 64, 4096); w = XF.Card(c); w.mkdir('MORPHEUS'); w.mkdir('MORPHEUS/BACKUP01')
for n, f in XF.files(src, 'MORPHEUS/BACKUP01')[0].items(): w.add('MORPHEUS/BACKUP01', n, f['data'], valid=5000 if n == 'dtbo_a.img' else None)
w.close(); s = run('restore 1:dtbo_a', c); check('unfinished file: not restored', s['reply'][0] == 'FAIL' and not s['writes'], s['reply'])
s = run('delete 1', c); ok, out = XF.fsck(c); check('... and deleting it frees everything', s['reply'] == OK and ok, out)

# ---- full card, failing card
c = XF.make(P('full.img'), 8, 4096); w = XF.Card(c); v = sum(1 - w.used(x) for x in range(2, w.nclus + 2)); w.add('', 'big.bin', bytes(1), size=(v - 40) * 4096, valid=1); w.close()
s = run('backup super,metadata', c); ok, out = XF.fsck(c); check('full card: refused, fsck clean', s['reply'][0] == 'FAIL' and 'too full' in s['reply'][1] and ok, (s['reply'], out))
base = XF.make(P('base.img'), 64, 4096); CW.clear(); s = run('backup nvram,vbmeta_a', copy(base, P('cut.img'))); total = len(CW); bad = []; vol = XF.Vol(base)
for k in range(0, total):
    c = copy(base, P('cut.img')); CW.clear(); CARD_FAIL[0] = k; s = run('backup nvram,vbmeta_a', c); CARD_FAIL[0] = None
    if s['reply'][0] != 'FAIL' and k < total - 1: bad.append((k, s['reply']))
    v = XF.Vol(c)
    try:
        fs = XF.files(c, '')[0]; m = XF.files(c)[0] or {}
        if any(x.startswith('BACKUP') and 'BACKUP.TXT' in (XF.files(c, 'MORPHEUS/' + x)[0] or {}) for x in m) and k < total - 1 and run('list', c)['info'] and s['reply'][0] == 'FAIL': pass
    except AssertionError as ex: bad.append((k, 'damaged: %s' % ex))
    CW.clear(); r = run('list', c)
    if v.flags & 2 == 0 and k > 1 and k < total - 1: bad.append((k, 'not marked for a check'))
check('card stops taking writes after 0..%d: FAIL, no damaged entries, marked for a check' % (total - 1), not bad, bad[:6])

# ---- damaged cards: every command must come back (the emulator stops a run that never ends)
rnd = random.Random(11); good = P('good.img'); copy(base, good); run('backup nvram,vbmeta_a,boot_a', good); v = XF.Vol(good); n = 0
spots = [(v.base, 512)] * 3 + [(v.coff(c), 600) for c in v.chain(v.root)] * 2 + [(v.coff(v.find('MORPHEUS')[0]), 400), (v.coff(v.find('MORPHEUS/BACKUP01')[0]), 600), (v.fat_off, 400), (v.bm_at, 64)]
for k in range(int(os.environ.get('FUZZ', 150))):
    c = copy(good, P('fz.img')); at, ln = rnd.choice(spots)
    with open(c, 'r+b') as f:
        for _ in range(rnd.choice((1, 1, 2, 8))): f.seek(at + rnd.randrange(ln)); f.write(bytes([rnd.choice((0, 1, 2, 0xff, 0x80, rnd.randrange(256)))]))
    CW.clear()
    for cmd in ('info', 'list', 'restore 1:boot_a', 'backup nvram', 'delete 1'):
        try: s = run(cmd, c)
        except (SystemExit, AssertionError) as ex: check('damaged card %d: "%s"' % (k, cmd), False, ex); break
        if cmd.startswith('restore') and s['reply'] == OK and bytes(PARTS['boot_a']) != ORIG['boot_a']: check('damaged card %d: wrong data restored' % k, False)
        PARTS['boot_a'][:] = ORIG['boot_a']
    else: n += 1
check('%d damaged cards: every command answered' % n, n == int(os.environ.get('FUZZ', 150)))
print('exfat: %s' % ('all passed' if not B.fails else '%d FAILED' % B.fails)); sys.exit(1 if B.fails else 0)

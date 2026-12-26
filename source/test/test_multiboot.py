#!/usr/bin/env python3
# Unit test of the multi-boot engine (build/sd/ovl/gpt.c + fastboot oem rom) on the real image under unicorn, with a copy
# of the phone's real partition table. Every resulting table is checked by three independent readers (Python, the
# phone's preloader code, the kernel's GPT parser); every power-cut state of a switch / split / delete is repaired.
# Usage: test/test_multiboot.py <v21 image> <v21sd image>.ovl.json
import os, tempfile as _tf, atexit as _ae, shutil as _su, os as _os
_tf.tempdir = _tf.mkdtemp(prefix='morpheus-run-')     # every temporary file of this run; removed at exit (KEEP=1 keeps it)
if not _os.environ.get('KEEP'): _ae.register(_su.rmtree, _tf.tempdir, True)
import sys, os, struct, json, itertools, random
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'build')); sys.path.insert(0, HERE)
import device as DEV
from fakedisk import Disk, NB, BS, Z, S1, PRI, BAK, ENT, BE, L0, L1, kernel, preloader        # block numbers for 4096 B (phones) or 512 B blocks (tablet)
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import *
import unicorn.arm64_const as AC
IMG = open(sys.argv[1], 'rb').read(); SYM = json.load(open(sys.argv[2])); L = IMG[DEV.LK_OFF:DEV.LK_OFF + DEV.LK_SIZE]
VA, HEAP = DEV.VA, 0xffff000060000000
BASES = ['boot', 'init_boot', 'vendor_boot', 'dtbo', 'vbmeta', 'vbmeta_system', 'vbmeta_vendor', 'metadata', 'super', 'userdata']
real = lambda b: b + ('_a' if BASES.index(b) < 7 else '')
def oem(name):
    for k in range(DEV.OEM_ENTRIES):
        _, n, h = struct.unpack_from('<QQQ', L, DEV.OEM_TABLE + 0x18*k)
        if L[n - VA:L.index(b'\0', n - VA)] == name.encode(): return h
    raise KeyError(name)

class Halt(Exception): pass
class M:
    """lk + storage code on a Disk"""
    def __init__(s, dk, suffix=b'_a'):
        s.dk, s.info, s.reply, s.halt, s.heap, s.ms = dk, [], None, None, HEAP, 0
        mu = s.mu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        mu.mem_map(VA, 0x200000); mu.mem_write(VA, L); mu.mem_map(HEAP, 64 << 20); mu.mem_map(0x7f000000, 0x100000); mu.mem_map(0, 0x10000); mu.mem_map(0xd0000, 0x10000)
        DEVH = 0x5000; mu.mem_write(DEVH + 0x20, struct.pack('<QQ', NB*BS, BS)); mu.mem_write(DEVH + 0x38, struct.pack('<I', NB)); mu.mem_write(0x8100, suffix + b'\0')
        X = s.X = lambda n: mu.reg_read(getattr(AC, 'UC_ARM64_REG_X%d' % n))
        def ret(v=0): mu.reg_write(UC_ARM64_REG_X0, v & 0xffffffffffffffff); mu.reg_write(UC_ARM64_REG_PC, X(30))
        def cstr(a):
            b = bytearray()
            while (c := mu.mem_read(a + len(b), 1)[0]): b.append(c)
            return b.decode()
        def snprintf():
            import re
            args = [X(i) for i in range(3, 8)] + list(struct.unpack('<8Q', bytes(mu.mem_read(mu.reg_read(UC_ARM64_REG_SP), 64))))
            def f(m):
                if m.group(0) == '%%': return '%'
                v = args.pop(0); return cstr(v) if m.group(0)[-1] == 's' else (('%' + m.group(1) + 'd') % (v & 0xffffffff))
            t = re.sub(r'%%|%(0?\d*)(?:ll)?[dus]', f, cstr(X(2))).encode()[:X(1) - 1] + b'\0'
            mu.mem_write(X(0), t); ret(len(t) - 1)
        def malloc(): a = s.heap; s.heap += (X(0) + 15) & ~15; mu.mem_write(a, b'\xa5'*min(X(0), 1 << 16)); ret(a)
        def vmm():
            va, = struct.unpack('<Q', mu.mem_read(X(3), 8))
            if va in getattr(s, 'mapped', ()): ret(-5); return
            s.mapped = getattr(s, 'mapped', ()) + (va,); mu.mem_map(va, X(2)); mu.mem_write(va, bytes(mu.mem_read(X(5) | 0xffff000000000000, X(2)))); ret(0)
        def rd():
            d, b, o, n = X(0), X(1), X(2), X(3)
            if d in LKH: ret(s.lkpart(LKH[d], o, n, b, 0)); return
            mu.mem_write(b, IMG[o:o + n].ljust(n, b'\0') if d == 0x6000 else dk.read(o, n)); ret(n)
        def wr():
            if s.cut is not None and s.w >= s.cut: s.off = True; mu.emu_stop(); return       # power off
            s.w += 1
            if X(0) in LKH: ret(s.lkpart(LKH[X(0)], X(2), X(3), X(1), 1)); return
            assert X(0) == DEVH; ret(X(3) if dk.write(X(2), bytes(mu.mem_read(X(1), X(3)))) else -5)
        LKH = {0x6100: 'a', 0x6200: 'b'}                  # lk_a / lk_b as the storage code opens them (s.lkpart: self-healing tests)
        s.lkpart, s.cut, s.w, s.off = None, None, 0, False
        def label():
            n = cstr(X(0))
            if s.lkpart and n in ('lk_a', 'lk_b') and DEV.OVL_VA <= X(30) < DEV.OVL_VA + 0x100000: ret(0x6100 if n == 'lk_a' else 0x6200)
            else: ret(0x6000 if n == 'lk' + suffix.decode() else 0)
        def halt(): s.halt = (X(0), X(1)); mu.emu_stop()
        def ms(): s.ms += 50; ret(s.ms)
        st = {DEV.SNPRINTF: snprintf, DEV.MALLOC: malloc, DEV.FREE: ret, DEV.VMM_ALLOC_PHYSICAL: vmm, DEV.BIO_READ: rd, DEV.BIO_WRITE: wr,
              DEV.BIO_OPEN: lambda: ret(DEVH if cstr(X(0)) == 'bootdevice' else 0), DEV.BIO_OPEN_LABEL: label, DEV.GET_SERIAL: lambda: ret(0x8200),
              DEV.BIO_CLOSE: ret, DEV.GET_SUFFIX: lambda: ret(0x8100), DEV.WDT_KICK: ret, DEV.UDELAY: ret, DEV.CURTIME: ms, DEV.PRINTF: ret, DEV.HALT: halt,
              DEV.DETECT_KEY: ret, DEV.V_INIT: ret, DEV.FB_INFO: lambda: (s.info.append(cstr(X(0))), ret()),
              DEV.FB_OKAY: lambda: (setattr(s, 'reply', ('OKAY', cstr(X(0)))), ret()), DEV.FB_FAIL: lambda: (setattr(s, 'reply', ('FAIL', cstr(X(0)))), ret())}
        for a, f in st.items(): mu.hook_add(UC_HOOK_CODE, lambda mu, ad, sz, u, f=f: f(), begin=VA + a, end=VA + a)
        mu.hook_add(UC_HOOK_CODE, lambda mu, ad, sz, u: s.steps.append(X(1) & 0xffffffff) or ret(), begin=0xd0100, end=0xd0100)
        s.steps = []; s.cstr = cstr
    def call(s, fn, *a):
        mu = s.mu; s.halt = None
        mu.reg_write(UC_ARM64_REG_SP, 0x7f0f0000); mu.reg_write(UC_ARM64_REG_X30, 0xdead0)
        for i, v in enumerate(a): mu.reg_write(getattr(AC, 'UC_ARM64_REG_X%d' % i), v)
        mu.emu_start(fn, 0xdead0, count=3_000_000_000)
        return s.X(0)
    def rom(s, arg):
        s.info, s.reply = [], None; s.mu.mem_write(0x100, (' ' + arg).encode() + b'\0'); s.call(oem('oem rom'), 0x100); return s.reply
    def eng(s, fn, *a):
        """fn(g, a.., step, ctx) after gpt_open; returns the error text or None"""
        s.rom('list'); G, P = 0xa000, 0xb000
        if a and isinstance(a[0], tuple): s.mu.mem_write(P, struct.pack('<3I', *a[0])); a = (P,)
        e = s.call(SYM['gpt_open'], G)
        if not e: e = s.call(SYM[fn], G, *a, 0xd0100, 0)
        return s.cstr(e) if e else None
    def early(s):
        s.rom('list'); s.call(SYM['rom_early'], 0x9000)
        if PUB and not s.halt and not s.off:            # the public build only asks: nothing written to the table before the answer; then "Repair it now"
            s.asked = not s.dk.log; s.call(SYM['gpt_open'], 0xa000)
            if s.call(SYM['heal_start'], 0xa000, 0xb000, 1) & 0xffffffff == 1 and not s.off: s.halt = (1, 1)
        return s.halt

PUB = os.environ.get('MORPHEUS_PUB') == '1'
fails = 0
def check(n, c, d=''):
    global fails; fails += not c; print('%s  %-78s %s' % ('PASS' if c else 'FAIL', n, d if not c else ''))
def good(n, dk, expect=None):
    e = dk.sound(); pl = preloader(dk); k = kernel(dk); names = [x[0] for x in dk.entries()]
    check(n + ': table sound, preloader + kernel accept it', not e and pl == (True, 'primary', len(names)) and k == names, (e, pl, k and len(k)))
    if expect is not None: check(n + ': table as expected', dk.raw() == expect)
def install(dk, n):
    t = dk.table()
    for b, m, o in (('boot', b'ANDROID!', 0), ('vendor_boot', b'VNDRBOOT', 0), ('super', b'gDla', S1), ('userdata', b'data of rom', 0)):
        dk.put(t['r%d_%s' % (n, b)][0] + o, m + b'%d' % n + bytes(BS - len(m) - 1))
def sets(dk): return sorted({n[:2] for n in dk.table() if n[:1] in 'rm' and n[1:2].isdigit() and n[2:3] == '_'})

orig = Disk(); good('phone table', orig); O = orig.table(); D0, DE = O['userdata']
m = M(orig.copy()); r = m.rom('list')
check('list on the phone as it is', r == ('OKAY', '') and m.info == ['1: Main, active, system 10.2 GB, data 244.3 GB', 'empty space: 0 GB; tables: ok'], (r, m.info))
check('list + early: nothing written, no restart', m.early() is None and not m.dk.log)
check('select 2 without a ROM 2: refused', m.rom('select 2') == ('FAIL', 'no such ROM') and not m.dk.log, m.reply)
check('bad arguments: usage', m.rom('select x')[0] == 'FAIL' and m.rom('foo')[0] == 'FAIL' and not m.dk.log)
m = M(orig.copy(), b'_b'); check('from slot b: refused', m.eng('rom_split', (15, 2, 0)) == 'only works from slot a' and not m.dk.log)

# ---- split ----
def split(main, n, empty, dk=None):
    m = M((dk or orig).copy()); e = m.eng('rom_split', (main, n, empty)); return m, e
for p in ((15, 2, 0), (15, 1, 5), (5, 6, 0), (21, 1, 0), (10, 3, 1)):
    m, e = split(*p); t = m.dk.table(); tag = 'split main %d0 GB, %d ROMs, %d0 GB empty' % p
    check(tag + ': done, steps 1..4', e is None and m.steps == [1, 2, 3, 4], (e, m.steps)); good(tag, m.dk)
    if e: continue
    old, new = orig.raw(), m.dk.raw(); u = [i for i, x in enumerate(orig.entries()) if x[0] == 'userdata'][0]
    check(tag + ': the 66 old entries unchanged except the end of userdata', new[:u*128 + 40] == old[:u*128 + 40] and new[u*128 + 48:len(old)] == old[u*128 + 48:])
    mainb = (t['userdata'][1] - D0 + 1)*BS; last = max(b for n, a, b in m.dk.entries() if n[:1] == 'r' and n[1:2].isdigit())
    check(tag + ': sizes right', 0 <= mainb - p[0]*10**10 < 9e6 and all((t['r%d_userdata' % k][1] - t['r%d_userdata' % k][0] + 1)*BS >= 20e9 for k in range(2, 2 + p[1]))
          and all(t['r%d_%s' % (k, b)][1] - t['r%d_%s' % (k, b)][0] == O[real(b)][1] - O[real(b)][0] for k in range(2, 2 + p[1]) for b in BASES[:9])
          and all(t['r%d_%s' % (k, b)][0] % ((8 << 20) // BS) == 0 for k in range(2, 2 + p[1]) for b in BASES)
          and (abs((DE - last)*BS - p[2]*10**10) < 1e6), (mainb, (DE - last)*BS))
    ok = lambda l, n: (l >= D0 and l + n - 1 <= DE) or (l >= O['metadata'][0] and l + n - 1 <= O['metadata'][1]) or l in (1, 2, BE, NB - 1)
    check(tag + ': only the pool, metadata and the two tables written', all(ok(l, n) for l, n, _ in m.dk.log))
    fi = [l for l, n, d in m.dk.log if l in (1, 2, BE, NB - 1)]
    check(tag + ': order = clearing, backup entries, header, main entries, header', fi == [BE, NB - 1, 2, 1] and [x[0] for x in m.dk.log[-4:]] == fi, fi)
    check(tag + ': userdata + metadata of everybody start empty', all(m.dk.get(t[n][0]) == Z for n in t if n.endswith('userdata') or n.endswith('metadata')))
for p in ((4, 1, 0), (22, 1, 0), (15, 4, 0), (15, 2, 4), (5, 7, 0), (15, 0, 3)):
    m, e = split(*p); check('split %s: refused, nothing written' % (p,), e == 'these sizes do not fit' and not m.dk.log, e)

# ---- switch ----
m, e = split(15, 2, 0); two = m.dk; two.log = []
m = M(two.copy()); check('list after a split', m.rom('list')[0] == 'OKAY' and 'empty' in m.info[1] and 'Main, active' in m.info[0], m.info)
check('select an empty ROM: refused, nothing written', m.rom('select 2') == ('FAIL', 'nothing is installed in this ROM') and not m.dk.log, m.reply)
m = M(two.copy()); check('split again: refused', m.eng('rom_split', (15, 1, 0)) == 'delete the extra ROMs first' and not m.dk.log)
install(two, 2); install(two, 3)
def select(dk, n):
    m = M(dk.copy()); m.dk.log = []; r = m.rom('select %d' % n); return m, r
state, hist = two, []
for n in (2, 3, 2, 1, 3, 1):
    before = state.table(); m, r = select(state, n); t = m.dk.table()
    check('select %d: OKAY, then restart' % n, r == ('OKAY', '') and m.halt == (1, 1), (r, m.halt)); good('select %d' % n, m.dk)
    home = {1: {b: two.table()[real(b)] for b in BASES}, **{k: {b: two.table()['r%d_%s' % (k, b)] for b in BASES} for k in (2, 3)}}
    parked = ([] if n == 1 else [('m%d_' % n, 1)]) + [('r%d_' % k, k) for k in (2, 3) if k != n]
    check('select %d: every ROM keeps its own blocks' % n, all(t[real(b)] == home[n][b] for b in BASES) and
          all(t[p + b] == home[k][b] for p, k in parked for b in BASES) and len(t) == len(before))
    check('select %d: only the tables written' % n, all(l in (1, 2, BE, NB - 1) for l, _, _ in m.dk.log))
    check('select %d again: "already active"' % n, M(m.dk.copy()).rom('select %d' % n)[1] == 'this ROM is already active')
    state = m.dk; state.log = []
check('back on Main: table byte-identical to before', state.raw() == two.raw() and all(state.get(i) == two.get(i) for i in range(PRI)))

# ---- power cuts: every order the blocks of one write can land in ----
def cuts(a, log):
    yield 'start', a.copy()
    d = a.copy()
    for w, (l, n, data) in enumerate(log):
        blk = [(l + i, data[i*BS:i*BS + BS]) for i in range(n)] if data else [(l, Z)]
        blk = [b for b in blk if d.get(b[0]) != b[1]]
        if len(blk) > 9:                 # 512 B blocks: too many states for all of them: every single block, all but one, 400 random ones
            q = random.Random(w); cs = [(b,) for b in blk] + [tuple(b for b in blk if b is not o) for o in blk] + [tuple(b for b in blk if q.random() < .5) for _ in range(400)] + [tuple(blk)]
            for c in cs:
                x = d.copy(); [x.put(*b) for b in c]; yield 'write %d %s' % (w, [b[0] for b in c]), x
        for k in range(1, len(blk) + 1) if len(blk) <= 9 else ():
            for c in itertools.combinations(blk, k):
                x = d.copy(); [x.put(*b) for b in c]; yield 'write %d %s' % (w, [b[0] for b in c]), x
        for b in blk: d.put(*b)
rnd = random.Random(5)
def cut_test(tag, a, done, log):
    A, B = a.raw(), done.raw(); n = bad = rest = plbad = 0; st = list(cuts(a, log))
    x = a.copy()
    for l, c, d in log:
        if l == 1: break
        for i in range(c): x.put(l + i, d[i*BS:i*BS + BS] if d else Z)
    g = x.copy(); g.put(1, bytes(rnd.getrandbits(8) for _ in range(BS))); st.append(('main header garbage', g))
    for t, d in st:
        n += 1; plbad += not preloader(d)[0]
        m = M(d); d.log = []; h = m.early(); rest += h == (1, 1)
        was = bool(d.log)
        if d.sound() or d.raw() not in (A, B) or kernel(d) is None or not preloader(d)[0] or (h is not None and h != (1, 1)): bad += 1; print('   ', t, h, d.sound())
        d.log = []
        if M(d).early() is not None or d.log: bad += 1; print('    second start writes again', t)
    check('%s: %d cut states, all repaired to the old or the new table (%d with a restart)' % (tag, n, rest), not bad and n > 5 and rest > 0)
    check('%s: the preloader starts from every cut state' % tag, plbad == 0, plbad)
for a, n in ((two, 2), (select(two, 2)[0].dk, 1), (select(two, 2)[0].dk, 3)):
    a = a.copy(); m, r = select(a, n); cut_test('cut while selecting %d' % n, a, m.dk, m.dk.log)
m, e = split(15, 2, 0); cut_test('cut while splitting', orig, m.dk, [w for w in m.dk.log if w[0] in (1, 2, BE, NB - 1)])

# ---- damage ----
for tag, l in (('main header', 1), ('main entries', 3), ('backup header', NB - 1), ('backup entries', BE)):
    d = two.copy(); b = bytearray(d.get(l)); b[60] ^= 4; d.put(l, bytes(b)); m = M(d); h = m.early()
    check('damaged %s: repaired%s' % (tag, ' + restart' if l < 9 else ', no restart'), d.sound() == '' and d.raw() == two.raw() and h == ((1, 1) if l < 9 else None), (d.sound(), h))
d = two.copy(); d.put(1, Z); d.put(NB - 1, Z); m = M(d); d.log = []
check('both damaged: nothing written, no restart, select refused', m.early() is None and m.rom('select 2') == ('FAIL', 'both partition tables are damaged') and not d.log, m.reply)
import zlib
def edit(dk, f):         # change entries in both copies, valid checksums
    x = dk.copy()
    for at in (1, NB - 1):
        h = bytearray(x.get(at)); e, n = struct.unpack_from('<QI', h, 0x48); r = bytearray(x.read(e*BS, ENT*BS)); f(r)
        for i in range(ENT): x.put(e + i, bytes(r[i*BS:i*BS + BS]))
        struct.pack_into('<I', h, 0x58, zlib.crc32(r[:n*128])); struct.pack_into('<I', h, 16, 0); struct.pack_into('<I', h, 16, zlib.crc32(h[:92])); x.put(at, bytes(h))
    x.log = []; return x
def ren(a, b):
    def f(r):
        for i in range(0, len(r), 128):
            if r[i+56:i+128].decode('utf-16le').split('\0')[0] == a: r[i+56:i+128] = b.encode('utf-16le').ljust(72, b'\0'); return
        raise KeyError(a)
    return f
d = edit(two, ren('r2_super', 'other')); m = M(d); m.rom('list')
check('r2_super missing: ROM 2 incomplete, not selectable, ROM 3 still is', 'incomplete' in m.info[1] and m.rom('select 2')[1] == 'this ROM is incomplete' and not d.log and m.rom('select 3')[0] == 'OKAY', m.info)
for a, b, why in (('metadata', 'metaxata', 'metadata is missing'), ('r2_boot', 'm2_boot', 'names of two ROMs are mixed'), ('r2_super', 'super', 'super is there twice')):
    d = edit(two, ren(a, b)); m = M(d); check('%s -> %s: refused, nothing written' % (a, b), m.rom('select 3') == ('FAIL', why) and not d.log and m.early() is None and not d.log, m.reply)
# tables other phones bring (tester report 2026-12-17): an unused entry in the middle, a missing partition
def blank(name):
    def f(r):
        for i in range(0, len(r), 128):
            if r[i+56:i+128].decode('utf-16le').split('\0')[0] == name: r[i:i+128] = bytes(128); return
        raise KeyError(name)
    return f
import os as _o
DEV_ = _o.environ.get('MORPHEUS_DEV') == '1'
if DEV_ or _o.environ.get('MORPHEUS_REL') == '2.2':        # fixed in the developer build and in 2.2
    spare = [n for n in two.table() if n not in ('userdata',) and 'boot' not in n and 'vbmeta' not in n and 'dtbo' not in n and n[:1] not in 'rm' and n[:5] != 'super'][5]
    d = edit(two, blank(spare)); m = M(d); r = m.rom('list'); check('unused entry in the middle (%s): table accepted' % spare, r == ('OKAY', '') and len(m.info) == 4, (r, m.info))
    before = {k: v for k, v in d.table().items() if k}; r = m.rom('select 2'); t = {k: v for k, v in d.table().items() if k}
    check('... and ROM switching works on it', m.halt == (1, 1) and t['userdata'] == before['r2_userdata'] and t['m2_userdata' if 'm2_userdata' in t else 'r1_userdata' if 'r1_userdata' in t else 'userdata'] and len(t) == len(before), (r, m.halt))
    for what, dk, want in () if not DEV_ else (('one partition missing, no extra ROMs', edit(orig, ren('metadata', 'metaxata')), 1), ('the same with extra ROMs', edit(two, ren('metadata', 'metaxata')), 0), ('normal table', orig, 1)):
        m = M(dk.copy()); m.rom('list'); check('%s: running ROM for backups = %d' % (what, want), m.call(SYM['rom_active']) & 0xffffffff == want and not m.dk.log)
for k in range(4):
    d = two.copy(); m = M(d); d.log = []; d.fail_at = k; r = m.rom('select 2'); d.fail_at = None; d.log = []
    m2 = M(d); m2.early(); check('write %d fails: FAIL, next start repairs' % (k + 1), r[0] == 'FAIL' and 'failed' in r[1] and d.sound() == '' and d.raw() in (two.raw(), select(two, 2)[0].dk.raw()), r)

# ---- delete / add ----
m = M(two.copy()); e = m.eng('rom_delete', 2); t = m.dk.table(); one = m.dk
check('delete 2: gone, ROM 3 + everything else in place', e is None and sets(one) == ['r3'] and all(t[n] == v for n, v in two.table().items() if n[:3] != 'r2_'), e); good('delete 2', one)
A2 = two.table(); check('delete 2: only ROM 2 and the tables written', all((A2['r2_boot'][0] <= l and l + n - 1 <= A2['r2_userdata'][1]) or l in (1, 2, BE, NB - 1) for l, n, _ in one.log))
check('delete 2: its data start is empty', one.get(A2['r2_userdata'][0]) == Z and one.get(A2['r2_boot'][0]) == Z and one.get(A2['r3_userdata'][0]) != Z)
cut_test('cut while deleting', two, one, [w for w in one.log if w[0] in (1, 2, BE, NB - 1)])
m = M(one.copy()); m.dk.log = []; e = m.eng('rom_add'); t = m.dk.table()
check('add: ROM 2 is back in the gap, ROM 3 untouched', e is None and sets(m.dk) == ['r2', 'r3'] and t['r2_boot'][0] == A2['r2_boot'][0] and t['r2_userdata'][1] == A2['r2_userdata'][1] and t['r3_super'] == A2['r3_super'], e); good('add', m.dk)
check('add without space: refused', M(m.dk.copy()).eng('rom_add') == 'not enough empty space')
d3 = select(one, 3)[0].dk; good('select 3 with ROM 2 deleted', d3)
m = M(d3.copy()); m.rom('list'); check('... and 3 is shown as the active one', m.info[1].startswith('3: ROM 3, active') and m.info[0].startswith('1: Main, ready'), m.info)
d3.log = []; m = M(d3); check('delete the active ROM / Main: refused', 'active' in m.eng('rom_delete', 3) and m.eng('rom_delete', 1) == 'no such ROM' and not d3.log)
m = M(d3.copy()); e = m.eng('rom_add'); check('add while ROM 3 runs', e is None and sets(m.dk) == ['m3', 'r2'], e); good('add while ROM 3 runs', m.dk)
m = M(one.copy()); m.eng('rom_delete', 3); none = m.dk; check('all extra ROMs deleted', sets(none) == [] and len(none.table()) == 66)
m = M(none.copy()); e = m.eng('rom_split', (15, 0, 0)); check('"0 extra ROMs" gives everything back to Main', e is None and m.dk.raw() == orig.raw(), e)
good('undo: the table is the phone\'s original one', m.dk, orig.raw()); check('undo: main copy byte-identical', all(m.dk.get(i) == orig.get(i) for i in range(PRI)) and all(m.dk.get(NB - BAK + i) == orig.get(NB - BAK + i) for i in range(BAK)))
# ---- release 2.1: more oem rom commands, oem morpheus ----
if b'oem morpheus\0' in L:
    short = lambda m: all(len(x) <= 59 for x in m.info) and len(m.reply[1]) <= 59          # lk cuts longer answers
    two.log = []; m = M(two.copy())
    nh = 9 if os.environ.get('MORPHEUS_DEV') else 7      # + repair in the developer build
    r = m.rom('help'); check('help: %d commands, nothing cut' % nh, r == ('OKAY', '') and len(m.info) == nh and short(m), m.info)
    r = m.rom('info 2'); check('info 2: 10 partitions, names, sizes, content', r[0] == 'OKAY' and len(m.info) == 11 and m.info[0] == '2: ROM 2, ready' and m.info[1] == '   r2_boot: 64 MB, has content'
          and '   r2_dtbo: 8 MB, empty' in m.info and '   r2_super: 10.2 GB, has content' in m.info and short(m), m.info)
    r = m.rom('info 1'); check('info 1: Main with its normal names', m.info[0] == '1: Main, active' and m.info[1] == '   boot_a: 64 MB, has content', m.info)
    r = m.rom('info'); check('info: all 3 ROMs', len(m.info) == 33 and m.info[22] == '3: ROM 3, ready', m.info)
    for a, w in (('info 5', 'no such ROM'), ('wipe 2', 'add yes'), ('erase 2', 'add yes'), ('wipe', 'unknown'), ('wipe x yes', 'usage'), ('erase 22 yes', 'usage'), ('erase 2 yess', 'usage'), ('erase 2 no', 'usage'),
                 ('wipe 1 yes', 'Main'), ('erase 1 yes', 'Main'), ('erase 0 yes', 'usage'), ('erase 5 yes', 'no such ROM'), ('info 2 x', 'unknown')):
        r = m.rom(a); check('"%s": refused' % a, r[0] == 'FAIL' and w in r[1] and short(m), r)
    check('reads and refusals wrote nothing', not m.dk.log)
    T2 = two.table(); inside = lambda dk, names: all(any(T2[x][0] <= l and l + n - 1 <= T2[x][1] for x in names) for l, n, _ in dk.log)
    w = M(two.copy()); w.dk.put(T2['r2_metadata'][0], b'k'*BS); r = w.rom('wipe 2 yes')
    check('wipe 2: only its userdata + metadata cleared, still ready', r == ('OKAY', '') and w.dk.log and inside(w.dk, ['r2_userdata', 'r2_metadata']) and w.dk.get(T2['r2_userdata'][0]) == Z
          and w.dk.get(T2['r2_metadata'][0]) == Z and w.halt is None and w.rom('info 2')[0] == 'OKAY' and w.info[0] == '2: ROM 2, ready', (r, w.info))
    x = M(two.copy()); r = x.rom('erase 2 yes'); x.rom('list')
    check('erase 2: only ROM 2 written, boot first, now empty; table + ROM 3 unchanged', r == ('OKAY', '') and inside(x.dk, [n for n in T2 if n[:3] == 'r2_']) and x.dk.log[0][0] == T2['r2_boot'][0]
          and 'empty' in x.info[1] and 'ready' in x.info[2] and x.dk.raw() == two.raw(), (r, x.info))
    check('erase 2 leaves it not selectable', x.rom('select 2') == ('FAIL', 'nothing is installed in this ROM'))
    a3 = select(two, 3)[0].dk; a3.log = []; y = M(a3)
    check('ROM 3 running: wipe / erase 3 and Main refused', all('active' in y.rom(c)[1] for c in ('wipe 3 yes', 'erase 3 yes')) and all('Main' in y.rom(c)[1] for c in ('wipe 1 yes', 'erase 1 yes')) and not a3.log, y.reply)
    z = M(two.copy(), b'_b'); check('slot b: erase refused', z.rom('erase 2 yes') == ('FAIL', 'only works from slot a') and not z.dk.log, z.reply)
    z = M(d := edit(two, ren('r2_super', 'other'))); check('incomplete ROM: info says MISSING, erase refused', z.rom('info 2')[0] == 'OKAY' and '   super: MISSING' in z.info and 'incomplete' in z.rom('erase 2 yes')[1] and not d.log, (z.info, z.reply))
    def mo(a): m.info, m.reply = [], None; m.mu.mem_write(0x100, a.encode() + b'\0'); m.call(oem('oem morpheus'), 0x100); return m.reply, m.info
    ver = 'Morpheus ' + os.environ.get('MORPHEUS_REL', '2.1') + ('-dev' if os.environ.get('MORPHEUS_DEV') and not PUB else '')     # the developer build says so
    check('oem morpheus version', mo(' version') == (('OKAY', ''), [ver]) and mo('') == (('OKAY', ''), [ver]) and mo(' x')[0][0] == 'FAIL', m.info)
# ---- oem rom repair (developer build): flashinfo past the table end, as on tester Itsuka's phone 2026-12-19 ----
if os.environ.get('MORPHEUS_DEV'):
    def shift(k, names=('userdata', 'flashinfo')):     # userdata's end and flashinfo k blocks later
        def f(r):
            for i in range(0, len(r), 128):
                nm = r[i+56:i+128].decode('utf-16le').split('\0')[0]
                if nm in names:
                    a, z = struct.unpack_from('<2Q', r, i + 32); struct.pack_into('<2Q', r, i + 32, a + (k if nm == 'flashinfo' else 0), z + k)
        return f
    _M = M
    def M(dk, suffix=b'_a'):                          # no SD card hardware here: sd_start says "no card" (the card is in emu.py's case)
        m = _M(dk, suffix); mu = m.mu
        def nocard(): mu.reg_write(UC_ARM64_REG_X0, SYM['gpt_open']); mu.reg_write(UC_ARM64_REG_PC, m.X(30))
        mu.hook_add(UC_HOOK_CODE, lambda mu, a, sz, u: nocard(), begin=SYM['sd_start'], end=SYM['sd_start'])
        mu.hook_add(UC_HOOK_CODE, lambda mu, a, sz, u: mu.reg_write(UC_ARM64_REG_PC, m.X(30)), begin=SYM['sd_hw_off'], end=SYM['sd_hw_off'])
        return m
    LU = struct.unpack_from('<Q', orig.get(1), 48)[0]
    F0, U1 = L0(62572536) + 3, L1(62572535) + 3; F1 = LU + 3; assert LU == L1(62576631); TOP = NB - 1 - LU      # TOP blocks past: the backup header
    T = edit(orig, shift(3)); TT = T.table()
    check('tester table: flashinfo %d..%d, last usable %d' % (F0, F1, LU), TT['flashinfo'] == (F0, F1) and TT['userdata'][1] == U1, (TT['flashinfo'], LU))
    m = M(T.copy()); r = m.rom('list')
    check('tester table: list refused with the reason', r == ('FAIL', 'flashinfo has a wrong range') and not m.dk.log, r)
    m = M(T.copy()); r = m.rom('repair')
    check('repair (no yes): says what, writes nothing', r == ('OKAY', '') and m.info[0] == 'flashinfo end %d -> %d (-3)' % (F1, LU) and 'oem rom repair yes' in m.info[-1]
          and not m.dk.log and m.halt is None and all(len(i) <= 59 for i in m.info), (r, m.info))
    m = M(T.copy()); r = m.rom('repair yes'); d = m.dk
    check('repair yes: OKAY, restarts', r == ('OKAY', '') and m.halt == (1, 1) and m.info[-2:] == ['flashinfo now ends at %d' % LU, 'repaired, restarting']
          and any('no SD card' in i for i in m.info) and all(len(i) <= 59 for i in m.info), (r, m.halt, m.info))
    good('repaired table', d)
    after, before = d.entries(), T.entries()
    check('repair: only flashinfo\'s end changed', [x for x in after if x[0] != 'flashinfo'] == [x for x in before if x[0] != 'flashinfo']
          and d.table()['flashinfo'] == (F0, LU) and d.raw()[:0] != None, d.table()['flashinfo'])
    fi = [l for l, n, _ in d.log]
    check('repair: only the two tables written, backup first', fi == [BE, NB - 1, 2, 1], fi)
    check('repair: headers keep MediaTek\'s numbers', all(struct.unpack_from('<QQ', d.get(at), 40) == (34, LU) for at in (1, NB - 1)))
    m2 = M(d.copy()); r = m2.rom('list')
    check('after the repair: list works, tables ok', r == ('OKAY', '') and m2.info[-1].endswith('tables: ok'), (r, m2.info))
    r = m2.rom('repair'); check('repair again: nothing to do, nothing written', r == ('OKAY', '') and 'nothing to repair' in m2.info[0] and not m2.dk.log, (r, m2.info))
    m = M(orig.copy()); r = m.rom('repair yes'); check('stock table: nothing to repair', r == ('OKAY', '') and 'nothing to repair' in m.info[0] and not m.dk.log and m.halt is None, (r, m.info))
    def refused(tag, dk, want):
        m = M(dk); r = m.rom('repair yes')
        check('refused, nothing written: ' + tag, r[0] == 'FAIL' and want in r[1] and not m.dk.log and m.halt is None, r)
    refused('300 blocks past the end', edit(orig, shift(300)), 'not the known case')
    for k in (1, TOP - 1):                                    # any amount up to the backup header (7 blocks here), not only the tester's 3
        x = edit(orig, shift(k)); m = M(x); r = m.rom('repair yes')
        check('%d blocks past the end: repaired, says -%d' % (k, k), r == ('OKAY', '') and m.halt == (1, 1) and m.info[0].endswith('(-%d)' % k)
              and x.table()['flashinfo'] == (O['flashinfo'][0] + k, LU), (r, m.info))
        good('%d blocks past, repaired' % k, x)
    refused('%d blocks past: would cover the backup header' % TOP, edit(orig, shift(TOP)), 'not the known case')
    refused('256 blocks past: beyond the disk', edit(orig, shift(256)), 'not the known case')
    refused('another partition past the end', edit(T, ren('flashinfo', 'otherpart')), 'otherpart ends past')
    refused('something else wrong too', edit(T, ren('metadata', 'metaxata')), 'after the repair: metadata is missing')
    x = T.copy(); x.put(1, x.get(1)[:16] + b'\0\0\0\0' + x.get(1)[20:]); x.log = []
    refused('main copy damaged', x, 'restart first')
    y = edit(T, shift(3)); y.put(NB - 1, T.get(NB - 1)); y.put(BE, T.get(BE)); y.log = []
    refused('copies different', y, 'restart first')
    for k in range(4):                                  # power cut / write error after k of the 4 writes, then the next start
        x = T.copy(); x.fail_at = k; m = M(x); r = m.rom('repair yes'); x.fail_at = None; x.log = []; h = M(x).early()
        res = x.raw(1) == x.raw(NB - 1) and x.ok(1) and x.ok(NB - 1) and x.raw() in (T.raw(), d.raw())
        check('repair, write %d fails: FAIL, next start leaves the old or the new table' % (k + 1), r[0] == 'FAIL' and res and preloader(x)[0] and kernel(x), (r, h))
    # a split phone (Main + ROM 2 + ROM 3): the partition in front of flashinfo is then the last ROM's userdata
    S = two.copy(); St = S.table(); prev = [n for n, (a, z) in St.items() if z == St['flashinfo'][0] - 1][0]
    S3 = edit(S, shift(3, (prev, 'flashinfo'))); m = M(S3.copy()); r = m.rom('list')
    check('split phone, end shifted: %s + flashinfo +3, list refused' % prev, prev.startswith('r') and r[0] == 'FAIL' and 'flashinfo' in r[1], (prev, r))
    m = M(S3.copy()); r = m.rom('repair yes'); x = m.dk
    check('split phone: repaired, only flashinfo\'s end changed', r == ('OKAY', '') and m.halt == (1, 1) and x.table()['flashinfo'][1] == LU
          and [e for e in x.entries() if e[0] != 'flashinfo'] == [e for e in S3.entries() if e[0] != 'flashinfo'], (r, m.info))
    good('split phone repaired', x)
    m = M(x.copy()); m.rom('list'); check('split phone after the repair: all 3 ROMs listed, tables ok', len(m.info) == 4 and m.info[-1].endswith('tables: ok'), m.info)
    m = M(T.copy(), b'_b'); r = m.rom('repair'); check('from slot b: works the same (says what)', r == ('OKAY', '') and 'flashinfo end' in m.info[0] and not m.dk.log, (r, m.info))
# ---- self-healing (developer build): the last good table in lk_a / lk_b +0x3f0000, the table before a repair at +0x3f8000 ----
if os.environ.get('MORPHEUS_DEV') and 'heal_start' in SYM:
    REC, OLD, RL = 0x3f0000, 0x3f8000, (2 + ENT)*BS
    class LK:                                           # both lk partitions behind the image: {(slot, block)}
        def __init__(s): s.d, s.log, s.fail_at = {}, [], None
        def copy(s): x = LK(); x.d = dict(s.d); return x
        def rec(s, slot, off): return b''.join(s.d.get((slot, off // BS + i), Z) for i in range(2 + ENT))
    def H(dk, lk, serial=b'PHONE1', cut=None):          # cut = power off before write number cut (lk and table writes together)
        m = M(dk); mu = m.mu; m.cut = cut
        for h in (0x6100, 0x6200): mu.mem_write(h + 0x20, struct.pack('<QQ', 0x400000, BS))
        mu.mem_write(0x8200, serial + b'\0')
        def part(sl, o, n, buf, write):
            assert (o, n) in ((REC, RL), (OLD, RL)), 'lk access at %#x + %#x' % (o, n)
            if not write: mu.mem_write(buf, lk.rec(sl, o)); return n
            if lk.fail_at is not None: return -5
            b = bytes(mu.mem_read(buf, n)); lk.log.append((sl, o))
            for i in range(2 + ENT): lk.d[(sl, o // BS + i)] = b[i*BS:i*BS + BS]
            return n
        m.lkpart = part; return m
    def start(dk, lk, **k):
        m = H(dk, lk, **k); m.dk.log = []; lk.log = []; m.early(); return m
    def stat(dk, lk, c='heal', **k): m = H(dk, lk, **k); m.rom(c); return m
    ents = lambda lk, sl, off=REC: lk.rec(sl, off)[2*BS:]
    raw128 = lambda dk: dk.raw().ljust(128*128, b'\0')
    d, lk = orig.copy(), LK(); m = start(d, lk)
    check('heal: first start records the table in lk_b and lk_a, table untouched', lk.log == [('b', REC), ('a', REC)] and not d.log and m.halt is None and ents(lk, 'a') == ents(lk, 'b') == raw128(d), (lk.log, m.halt))
    m = start(d, lk); check('heal: nothing changed: nothing written', not lk.log and not d.log and m.halt is None, lk.log)
    m = stat(d, lk); check('oem rom heal: as recorded', m.info == ['table: as recorded', 'records: lk_a ok, lk_b ok'], m.info)
    # the tester's case, with and without a record, plain and split phone
    for tag, bad_, base_ in (('stock', T, orig), ('split', S3, S)):
        for known in (0, 1):
            d, lk = bad_.copy(), LK()
            if known: start(base_.copy(), lk)
            m = start(d, lk)
            check('heal: %s, end moved, %s record: repaired at the start, restarts' % (tag, 'with a' if known else 'no'), m.halt == (1, 1) and d.table()['flashinfo'][1] == LU and
                  [e for e in d.entries() if e[0] != 'flashinfo'] == [e for e in bad_.entries() if e[0] != 'flashinfo'] and [l for l, n, _ in d.log] == [BE, NB - 1, 2, 1], (m.halt, d.log and [x[0] for x in d.log]))
            check('heal: ... the old table is kept in both lk partitions', ents(lk, 'a', OLD) == ents(lk, 'b', OLD) == raw128(bad_)); good('heal: ' + tag, d)
            m = start(d, lk); check('heal: ... next start fine, table recorded, no restart', m.halt is None and not d.log and ents(lk, 'a') == ents(lk, 'b') == raw128(d) and stat(d, lk).info[0] == 'table: as recorded', (m.halt, lk.log))
            m = start(bad_.copy(), lk); check('heal: ... moved again later: repaired again', m.halt == (1, 1), m.halt)
    lk = LK(); m = start(T.copy(), lk); d2 = T.copy(); m = start(d2, lk)
    check('heal: repair did not hold: not tried twice in a row (no restart loop)', m.halt is None and not d2.log, m.halt)
    lk = LK(); lk.fail_at = 0; d = T.copy(); m = start(d, lk); check('heal: old table can not be kept: no repair', m.halt is None and not d.log, m.halt)
    if PUB: m = start(T.copy(), LK()); check('heal: public build: nothing written to the table before the answer', m.asked and m.halt == (1, 1), m.halt)
    # what is not the known case stays as it is
    for tag, x in (('300 blocks', edit(orig, shift(300))), ('other partition past the end', edit(T, ren('flashinfo', 'otherpart'))), ('metadata missing too', edit(T, ren('metadata', 'metaxata')))):
        lk = LK(); start(orig.copy(), lk); keep = dict(lk.d); m = start(x, lk); check('heal: %s: nothing written, record kept' % tag, m.halt is None and not x.log and lk.d == keep, (m.halt, lk.log))
    def move(r):                                        # a sound table whose super starts elsewhere
        for i in range(0, len(r), 128):
            if r[i+56:i+128].decode('utf-16le').split('\0')[0] == 'super': a, z = struct.unpack_from('<2Q', r, i + 32); struct.pack_into('<2Q', r, i + 32, a + 256, z)
    x = edit(orig, move); lk = LK(); start(orig.copy(), lk); keep = dict(lk.d); m = start(x, lk)
    check('heal: a partition moved: nothing written, record kept', m.halt is None and not x.log and lk.d == keep, (m.halt, lk.log))
    m = stat(x, lk); check('oem rom heal: says 1 moved', m.info[0] == 'table: 1 partitions moved, not by Morpheus' and 'keep' in m.info[-1] and all(len(i) <= 59 for i in m.info), m.info)
    m = stat(x, lk, 'heal keep'); check('oem rom heal keep: recorded', m.reply == ('OKAY', '') and m.info == ['table: as recorded', 'records: lk_a ok, lk_b ok'] and not x.log, (m.reply, m.info))
    m = H(x, lk); r = m.rom('heal undo'); check('oem rom heal undo after keep: the old table is back, restarts', r == ('OKAY', '') and m.halt == (1, 1) and x.raw() == orig.raw(), (r, m.halt)); good('heal undo', x)
    check('heal: ... recorded as the good one, the other one is kept', stat(x, lk).info[0] == 'table: as recorded' and ents(lk, 'a', OLD) == ents(lk, 'b', OLD) == raw128(edit(orig, move)))
    m = H(x, lk); r = m.rom('heal undo'); check('heal: undo of the undo', r == ('OKAY', '') and x.raw() == edit(orig, move).raw(), r)
    m = stat(orig.copy(), LK(), 'heal undo'); check('oem rom heal undo: nothing kept: refused', m.reply == ('FAIL', 'no other table is kept') and not m.dk.log, m.reply)
    x = edit(orig, move); lk = LK(); start(orig.copy(), lk); m = H(x, lk); e = m.eng('heal_back', 0)
    check('heal: put the old table back: both copies = the old table, the new one kept', e is None and x.raw() == x.raw(NB - 1) == orig.raw() and ents(lk, 'a', OLD) == raw128(edit(orig, move)) and
          [l for l, n, _ in x.log] == [BE, NB - 1, 2, 1], (e, [l[0] for l in x.log])); good('heal: put back', x)
    x = edit(orig, move); lk.fail_at = 0; m = H(x, lk); e = m.eng('heal_back', 0); check('heal: the present table can not be kept: not changed', e and not x.log, e)
    # start.c Partition table: the copy from the card (table_load is checked in the emulator) becomes the table, also with the power off in between
    def put(dk, lk, want, suffix=b'_a', cut=None):
        m = H(dk, lk, cut=cut); m.rom('list'); mu = m.mu
        if suffix != b'_a': mu.mem_write(0x8100, suffix + b'\0')
        m.call(SYM['gpt_open'], 0xa000); mu.mem_write(HEAP + (48 << 20), want.get(1) + want.raw().ljust(128*128, b'\0')); mu.mem_write(0xb000, struct.pack('<QII', HEAP + (48 << 20), len(want.entries()), 0))
        m.dk.log = []; e = m.call(SYM['table_put'], 0xa000, 0xb000); m.err = None if m.off or not e else m.cstr(e); return m
    x = edit(orig, move); lk = LK(); start(orig.copy(), lk); m = put(x, lk, orig)
    check('table from the card: both copies = the saved table, the one before it is kept', m.err is None and x.raw() == x.raw(NB - 1) == orig.raw() and ents(lk, 'a', OLD) == raw128(edit(orig, move)), m.err); good('table from the card', x)
    m = start(x, lk); check('table from the card: next start fine', m.halt is None and not x.log and stat(x, lk).info[0] == 'table: as recorded', m.halt)
    x = edit(orig, move); m = put(x, LK(), orig, suffix=b'_b'); check('table from the card: from slot b refused', m.err == 'only works from slot a' and not x.log, m.err)
    x = orig.copy(); m = put(x, LK(), T); check('table from the card: a copy that is not sound is refused', m.err and not x.log, m.err)
    n = 0; bad_ = []
    while True:
        d, lk = edit(orig, move), LK(); start(orig.copy(), lk); m = put(d, lk, orig, cut=n)
        if not m.off: break
        for _ in range(4):
            h = start(d, lk).halt
            if h is None: break
        if h is not None or d.sound() or not preloader(d)[0] or d.raw() not in (orig.raw(), edit(orig, move).raw()): bad_.append((n, h, d.sound()))
        n += 1
    check('table from the card: power off at each of the %d writes: sound, old or new table' % n, n >= 6 and not bad_, bad_)
    # what stands at the places of a table: boot set + super, and data whose file system fits
    def marks(dk):
        m = H(dk, LK()); m.rom('list'); m.call(SYM['gpt_open'], 0xa000); ent, n = struct.unpack('<QI', m.mu.mem_read(0xa000 + 64, 12)); return m.call(SYM['heal_marks'], 0xa000, ent, n) & 0xffffffff
    def fs(kind, blocks):
        b = bytearray(4096)
        if kind == 'f2fs': struct.pack_into('<I', b, 1024, 0xf2f52010); struct.pack_into('<I', b, 1040, 12); struct.pack_into('<Q', b, 1060, blocks)
        else: struct.pack_into('<H', b, 1080, 0xef53); struct.pack_into('<I', b, 1048, 2); struct.pack_into('<I', b, 1028, blocks)
        return bytes(b)
    sz = (DE - D0 + 1) // S1; q = {}
    for k, blk in (('f2fs', sz), ('f2fs', sz + 1), ('ext4', sz), ('ext4', sz + 1)): d = orig.copy(); d.put(D0, fs(k, blk)); q[(k, blk - sz)] = marks(d)
    d = orig.copy(); d.put(O['super'][0] + S1, Z); e = orig.copy()
    for n in ('boot_a', 'vendor_boot_a'): e.put(O[n][0], Z)
    e.put(O['super'][0] + S1, Z)
    check('heal: what was found: data fits / too big / encrypted / a part / nothing', q == {('f2fs', 0): 4, ('f2fs', 1): 2, ('ext4', 0): 4, ('ext4', 1): 2} and (marks(orig.copy()), marks(d), marks(e)) == (3, 1, 0), (q, marks(orig.copy()), marks(d), marks(e)))
    n = 0; bad_ = []
    while True:                                         # power off before every write of putting the old table back
        d, lk = edit(orig, move), LK(); start(orig.copy(), lk); m = H(d, lk, cut=n); m.eng('heal_back', 0)
        if not m.off: break
        for _ in range(4):
            h = start(d, lk).halt
            if h is None: break
        if h is not None or d.sound() or not preloader(d)[0] or d.raw() not in (orig.raw(), edit(orig, move).raw()) or ents(lk, 'a') != ents(lk, 'b') and d.raw() == orig.raw(): bad_.append((n, h, d.sound()))
        n += 1
    check('heal: power off at each of the %d writes of putting it back: sound, old or new table' % n, n >= 8 and not bad_, bad_)
    m = stat(T.copy(), lk, 'heal keep'); check('oem rom heal keep: a bad table is refused', m.reply[0] == 'FAIL' and 'flashinfo' in m.reply[1], m.reply)
    lk = LK(); start(orig.copy(), lk); m = stat(orig.copy(), lk, serial=b'PHONE2'); check('heal: a record of another phone does not count', m.info[0] == 'no good table recorded yet', m.info)
    lk.d[('a', REC // BS + 2)] = b'\xff'*BS; m = stat(orig.copy(), lk); check('heal: damaged record in lk_a: lk_b\'s is used', m.info == ['table: as recorded', 'records: lk_a no, lk_b ok'], m.info)
    m = start(orig.copy(), lk); check('heal: ... and written again', lk.log == [('a', REC)] and stat(orig.copy(), lk).info[1] == 'records: lk_a ok, lk_b ok', lk.log)
    # power off before every single write of a ROM switch and of a repair: the next starts end with a sound table, never "moved by something else"
    for tag, d0, cmd in (('switch to ROM 2', two, 'select 2'), ('repair', T, None)):
        n = 0; bad_ = []
        while True:
            d, lk = d0.copy(), LK()
            if cmd: start(d, lk)
            m = H(d, lk, cut=n)
            if cmd: m.rom(cmd)
            else: m.early()
            if not m.off: break
            for _ in range(4):
                h = start(d, lk).halt
                if h is None: break
            q = stat(d, lk)
            if h is not None or d.sound() or not preloader(d)[0] or q.info[0] != 'table: as recorded': bad_.append((n, h, d.sound(), q.info))
            n += 1
        check('heal: power off at each of the %d writes of a %s: next starts put it right' % (n, tag), n >= 6 and not bad_, bad_)
print('multiboot: %s' % ('all passed' if not fails else '%d FAILED' % fails)); sys.exit(1 if fails else 0)

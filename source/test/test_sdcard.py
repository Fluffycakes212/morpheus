# Unit test for v18-font8 (build/add_sdcard.py): runs the real compiled SD layer (fastboot "oem sdinit" /
# "oem sdoff" from the OEM table) under unicorn with fake hardware: the io window 0x10000000.. is plain RAM, the
# PMIC is a dict behind a fake pwrap, and lk's MMC functions are replaced by recorders. Checks pins, pads (lk's
# reference-board pad writes undone), clocks, PMIC, the clock-table patch/restore, the host struct handed to
# msdc_init, the bio registration and the replies; plus the failure paths (no card, power, msdc, card setup).
# Usage: test/test_sdcard.py <v18-font8 image>
import os, sys, struct
sys.path.insert(0, __import__('os').path.join(__import__('os').path.dirname(__import__('os').path.abspath(__file__)), '..', 'build'))
import device as DEV                    # build/devices/<MORPHEUS_DEVICE>/device.py
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import *
FULL = open(sys.argv[1], 'rb').read()
L = FULL[DEV.LK_OFF:DEV.LK_OFF + DEV.LK_SIZE]
OVL_VA = DEV.OVL_VA
HEAP = 0xffff000060000000
VA = DEV.VA
IOVA = 0xffff000010000000

def table():
    t = {}
    for k in range(13):
        _, n, h = struct.unpack_from('<QQQ', L, DEV.OEM_TABLE + 0x18*k)
        t[L[n-VA:L.index(b'\0', n-VA)].decode()] = h
    return t

LK_PAD_REGS = [0x100053a0, 0x11d40000, 0x11d40010, 0x11d40060, 0x11d40090,
               0x11d400b0, 0x11d400c0, 0x11d400d0, 0x11d40100, 0x11d40120]

EMMC = getattr(DEV, 'STORAGE_BLOCK', 4096) == 512      # the tablet: lk uses emmc_host / emmc_card for its own storage, the card must get other ones
def run(arg, card=True, power_ok=True, msdc_ret=0, stage1_ret=0, stage2_ret=0, registered=False, mapped=False, label='lk_a', image=None):
    arg = arg.encode() if isinstance(arg, str) else arg
    FULL = image or globals()['FULL']
    mu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    mu.mem_map(VA, 0x200000); mu.mem_write(VA, L)                    # lk at its real VA
    mu.mem_map(IOVA, 0x2000000)                                       # 0x10000000..0x12000000
    mu.mem_map(0x7f000000, 0x100000)                                  # stack
    mu.mem_map(HEAP, 0x200000)                                        # fake heap (malloc)
    mu.reg_write(UC_ARM64_REG_SP, 0x7f0ff000)
    io = lambda a: IOVA + (a - 0x10000000)
    w32 = lambda a, v: mu.mem_write(io(a), struct.pack('<I', v))
    r32 = lambda a: struct.unpack('<I', mu.mem_read(io(a), 4))[0]
    w32(0x10005200, 0x80 if card else 0)                              # GPIO 7 DIN = card present
    for i, a in enumerate(LK_PAD_REGS): w32(a, 0x1000 + i)            # what Android/preloader left there
    w32(0x10005380, 0x0abcdef0); w32(0x10005390, 0xfff00000)
    tbl_ptr = struct.unpack('<Q', bytes(mu.mem_read(VA + DEV.MSDC_SRC_HZ_TBL, 8)))[0]
    tbl_e4 = struct.unpack('<I', bytes(mu.mem_read(tbl_ptr + 16, 4)))[0]
    pmic = {0x1e48: 0x0200, 0x1e4c: 0x0405, 0x1cd8: 0, 0x1cc4: 0, 0x1ce6: 0, 0x1cd2: 0}
    st = dict(calls=[], reply=None, info=[], log=[], pmic_trace=[], delays=[], devs=(['sdmmc1'] if registered else []),
              heap=HEAP, maps={OVL_VA} if mapped else set(), vmm=[])
    if mapped:   # an earlier load in this boot: the same code already at OVL_VA
        n = (64 + struct.unpack_from('<I', FULL, 0x300008)[0] + 0xfff) & ~0xfff
        mu.mem_map(OVL_VA, n); mu.mem_write(OVL_VA, FULL[0x300000:0x300000 + n])
    R = lambda r: mu.reg_read(r)
    if EMMC and registered: mu.mem_write(HEAP + 0x1e0000 + 0xa8, struct.pack('<QQ', HEAP + 0x1d0000, HEAP + 0x1d0100))
    def cstr(a):
        s = bytearray()
        while True:
            c = mu.mem_read(a + len(s), 1)[0]
            if not c: return s.decode()
            s.append(c)
    def ret(v=0):
        mu.reg_write(UC_ARM64_REG_X0, v & 0xffffffffffffffff); mu.reg_write(UC_ARM64_REG_PC, R(UC_ARM64_REG_X30))
    def fmt(f, args):
        out, i, ai = '', 0, 0
        while i < len(f):
            if f[i] == '%':
                j = i + 1
                while f[j] in '#0123456789l': j += 1
                spec = f[i:j+1]; v = args[ai]; ai += 1
                out += (('%#x' if '#' in spec else '%x') % v) if spec[-1] in 'xp' else cstr(v) if spec[-1] == 's' else str(v & 0xffffffff)
                i = j + 1
            else: out += f[i]; i += 1
        return out
    def hook(mu, addr, size, _):
        if addr >= OVL_VA and addr < OVL_VA + 0x100000 or addr in quiet: return          # storage code; lk code that is no stand-in
        a = addr - VA
        x = [R(getattr(__import__('unicorn.arm64_const', fromlist=['x']), 'UC_ARM64_REG_X%d' % i)) for i in range(8)]
        if a == DEV.PWRAP:                                              # pwrap
            write, reg, val, out = x[0] & 1, x[1] & 0xffff, x[2] & 0xffff, x[3]
            if write:
                pmic[reg] = val; st['pmic_trace'].append((reg, val))
                if power_ok:
                    pmic[0x1ce6] = (pmic.get(0x1cd8, 0) & 1) << 15; pmic[0x1cd2] = (pmic.get(0x1cc4, 0) & 1) << 15
            else: mu.mem_write(out, struct.pack('<H', pmic.get(reg, 0)))
            ret(0)
        elif a == DEV.UDELAY: st['delays'].append(x[0] & 0xffffffff); ret()   # udelay
        elif a == DEV.MEMSET:                                            # memset
            mu.mem_write(x[0], bytes([x[1] & 0xff]) * x[2]); ret(x[0])
        elif a == DEV.MUTEX_INIT: st['calls'].append(('mutex_init', x[0] - VA)); ret()
        elif a == DEV.MSDC_INIT:                                            # msdc_init: record state, scribble the pads
            host = bytes(mu.mem_read(x[0], 0xb0))
            st['calls'].append(('msdc_init', x[0] - VA, host[0], struct.unpack_from('<I', host, 0x58)[0],
                                struct.unpack('<I', bytes(mu.mem_read(tbl_ptr + 16, 4)))[0],
                                r32(0x1000108c), r32(0x10000088)))
            for ra in LK_PAD_REGS: w32(ra, 0xdead)
            mu.mem_write(x[0] + 0x28, struct.pack('<I', 0x7b))           # caps as lk sets them: UHS bit 0x40 on
            ret(msdc_ret)
        elif a == DEV.MMC_INIT_STAGE1:
            st['calls'].append(('stage1', x[0] - VA, x[1] - VA))
            st['caps'] = struct.unpack('<I', bytes(mu.mem_read(x[0] + 0x28, 4)))[0]
            mu.mem_write(x[1] + 8, struct.pack('<II', 62333952, 512))  # 29.7 GB card, 512 B blocks
            ret(stage1_ret)
        elif a == DEV.MMC_INIT_STAGE2_CORE: st['calls'].append(('stage2', x[0] - VA, x[1] - VA, x[2] & 1)); ret(stage2_ret)
        elif a == DEV.MMC_BIO_REGISTER:
            st['calls'].append(('bio_register', cstr(x[0]), x[1], x[2] & 0xffffffff, x[3] - VA, x[4] - VA))
            if EMMC: mu.mem_write(HEAP + 0x1e0000 + 0xa8, struct.pack('<QQ', x[3], x[4]))      # lk's device keeps both
            st['devs'].append(cstr(x[0])); ret(0x1234)
        elif a == DEV.BIO_OPEN: ret((HEAP + 0x1e0000 if EMMC else 0x5000) if cstr(x[0]) in st['devs'] else 0)   # bio_open
        elif a == DEV.BIO_CLOSE: ret()
        elif a == DEV.GET_SUFFIX: mu.mem_write(HEAP + 0x1f0000, b'_a\0'); ret(HEAP + 0x1f0000)     # slot suffix
        elif a == DEV.BIO_OPEN_LABEL: ret(0x7000 if cstr(x[0]) == label else 0)                        # bio_open_by_label
        elif a == DEV.BIO_READ:                                                                  # bio_read(dev, buf, off, len)
            st['calls'].append(('bio_read', x[0], x[2], x[3])); mu.mem_write(x[1], FULL[x[2]:x[2] + x[3]].ljust(x[3], b'\0')); ret(x[3])
        elif a == DEV.MALLOC:                                                                  # malloc: bump
            r = st['heap']; st['heap'] += (x[0] + 15) & ~15; ret(r)
        elif a == DEV.FREE: st['calls'].append(('free', x[0])); ret()
        elif a == DEV.VMM_ALLOC_PHYSICAL:                                                                  # vmm_alloc_physical
            va = struct.unpack('<Q', bytes(mu.mem_read(x[3], 8)))[0]
            st['vmm'].append((va, x[2], x[4] & 0xff, x[5], x[6] & 0xffffffff, x[7] & 0xffffffff))
            if va in st['maps']: ret(-5); return                     # one mapping per address (code, RAM page), like lk
            mu.mem_map(va, x[2]); mu.mem_write(va, bytes(mu.mem_read(x[5] + 0xffff000000000000, x[2]))); st['maps'].add(va); ret(0)
        elif a == DEV.SNPRINTF:                                            # snprintf(buf, n, fmt, ...)
            stk = list(struct.unpack('<8Q', bytes(mu.mem_read(R(UC_ARM64_REG_SP), 64))))   # varargs past x7
            s = fmt(cstr(x[2]), x[3:8] + stk).encode()[:x[1]-1] + b'\0'; mu.mem_write(x[0], s); ret(len(s) - 1)
        elif a == DEV.PRINTF: st['log'].append(fmt(cstr(x[0]), x[1:8])); ret()
        elif a == DEV.FB_INFO: st['info'].append(cstr(x[0])); ret()
        elif a in (DEV.FB_OKAY, DEV.FB_FAIL):
            st['reply'] = ('OKAY' if a == DEV.FB_OKAY else 'FAIL', cstr(x[0])); ret()
        elif addr == 0xdead0: mu.emu_stop()
    t = open(__file__).read(); known = {v + VA for k, v in vars(DEV).items() if isinstance(v, int) and 'DEV.' + k in t} | {0xdead0}
    quiet = type('', (), {'__contains__': lambda s, a: a not in known})()
    for a in known: mu.hook_add(UC_HOOK_CODE, hook, begin=a, end=a)
    mu.reg_write(UC_ARM64_REG_X30, 0xdead0); mu.mem_map(0, 0x100000)
    mu.mem_write(0x100, arg + b'\0'); mu.reg_write(UC_ARM64_REG_X0, 0x100)
    mu.emu_start(table()['oem sd'], 0, count=30000000)
    st.update(pmic=pmic, pads=[r32(a) for a in LK_PAD_REGS], m380=r32(0x10005380), m390=r32(0x10005390),
              rt=[r32(0x11ea0000 + o) for o in (0x30, 0x140, 0x80, 0xb0, 0xe0, 0xf0)],
              cgclr=r32(0x1000108c), io={0x112400b8: r32(0x112400b8), 0x11240228: r32(0x11240228)}, cgset=r32(0x10001088), muxclr=r32(0x10000088), muxset=r32(0x10000084),
              upd=r32(0x10000004), tbl_after=struct.unpack('<I', bytes(mu.mem_read(tbl_ptr + 16, 4)))[0], tbl_before=tbl_e4)
    return st

fails = 0
def check(name, cond, detail=''):
    global fails
    fails += not cond
    print('%s  %-58s %s' % ('PASS' if cond else 'FAIL', name, detail if not cond else ''))

t = table()
check('stage 2: second CMD2 skipped (0x26ae0 -> b 0x26b5c)', L[DEV.SD_CMD2_SITE:DEV.SD_CMD2_SITE + 4] == struct.pack('<I', 0x1400001f), L[DEV.SD_CMD2_SITE:DEV.SD_CMD2_SITE + 4].hex())
check('FlashID line skipped (0x26a24 cbz -> b 0x26ae0)', L[DEV.SD_FLASHID_SITE:DEV.SD_FLASHID_SITE + 4] == struct.pack('<I', 0x14000000 | ((DEV.SD_CMD2_SITE - DEV.SD_FLASHID_SITE) >> 2)), L[DEV.SD_FLASHID_SITE:DEV.SD_FLASHID_SITE + 4].hex())
_ST = getattr(DEV, 'SD_SEND_TAIL', 0x237b4)
check('lk send tail %#x untouched (no hook)' % _ST, L[_ST:_ST + 20] == struct.pack('<5I', 0xb9400429, 0xb9003909, 0xb900350b, 0xb900243f, 0xd65f03c0))
check('OEM table: "oem sd" present, dump_pllk_log still the removed stub (v20: its slot is "oem vendor_boot")',
      'oem sd' in t and ('oem dump_pllk_log' in t or 'oem vendor_boot' in t), list(t))
check('OEM table: unlock commands kept', all(n in t for n in (getattr(DEV, 'FREESPACE_KEEP', None) or ('oem get_socid', 'flashing unlock', 'oem tran_skip_confirm_key'))))

s = run(' init')
c = dict((k[0], k) for k in s['calls'])
check('sdinit: replies OKAY', s['reply'] == ('OKAY', ''), s['reply'])
check('sdinit: INFO line with size', s['info'] == ['sdmmc1: 30436 MB, block 512'], s['info'])
check('sdinit: pins 71-76 mode 1, others kept', s['m380'] == 0x1abcdef0 and s['m390'] == 0xfff11111, (hex(s['m380']), hex(s['m390'])))
check('sdinit: iocfg_rt drv/smt/ies/pupd/r0/r1', s['rt'] == [sum(3 << (9+3*i) for i in range(6)), 0x3f << 16, 0x3f << 1, 1, 0x3e, 1],
      [hex(v) for v in s['rt']])
check('sdinit: lk pad writes (pins 82-87) undone', s['pads'] == [0x1000 + i for i in range(10)], [hex(v) for v in s['pads']])
check('sdinit: clocks on before msdc_init (CG clr bits 4,16; mux clr)', c['msdc_init'][5] == 0x10010 and c['msdc_init'][6] == 0x8700,
      c['msdc_init'])
# dev: the card's fast clock here too (the storage code always has its RAM page now, so it can read Automatic / Safe); releases: the crystal
HZ = 192000000 if __import__('os').environ.get('MORPHEUS_DEV') == '1' else 26000000
H_, C_ = DEV.EMMC_HOST, DEV.EMMC_CARD
if EMMC:
    H_, C_ = c['stage1'][1:3]; own = lambda a, n: HEAP <= a + VA and a + VA + n <= HEAP + 0x1d0000
    check('sdinit: the card has a host and a card structure of its own, on the heap, apart', own(H_, 0xb0) and own(C_, 0x298) and C_ >= H_ + 0xb0 and H_ != DEV.EMMC_HOST, (hex(H_), hex(C_)))
check('sdinit: msdc_init got host 0x1360f0, id 1, 3000 mV, %d MHz source' % (HZ // 1000000), c['msdc_init'][1:5] == (H_, 1, 3000, HZ), c['msdc_init'])
check('sdinit: clock table entry restored', s['tbl_after'] == s['tbl_before'] == 192000000, (s['tbl_before'], s['tbl_after']))
check('sdinit: UHS cap (0x40) cleared before card setup', s.get('caps') == 0x3b, hex(s.get('caps', 0)))
check('sdinit: card power-cycled (off, 50 ms, on)', s['pmic_trace'][:2] == [(0x1cd8, 0), (0x1cc4, 0)] and 50000 in s['delays'],
      (s['pmic_trace'][:4], s['delays']))
check('sdinit: mutex at host+0x68', c['mutex_init'] == ('mutex_init', H_ + 0x68))
check('sdinit: stage1(host, card), stage2(host, card, 0)', c['stage1'] == ('stage1', H_, C_) and
      c['stage2'] == ('stage2', H_, C_, 0), s['calls'])
check('sdinit: registers sdmmc1, user area, all blocks', c['bio_register'] == ('bio_register', 'sdmmc1', 0, 62333952, H_, C_),
      c.get('bio_register'))
check('sdinit: PMIC VMCH 3.0 V on, VMC 3.0 V on', s['pmic'][0x1e48] == 0x0300 and s['pmic'][0x1e4c] == 0x0b05 and
      s['pmic'][0x1cd8] == 1 and s['pmic'][0x1cc4] == 1, {hex(k): hex(v) for k, v in s['pmic'].items()})

s = run(' init', registered=True)
check('sdinit again: no second registration', not any(k[0] == 'bio_register' for k in s['calls']) and s['reply'] == ('OKAY', ''), s['calls'])
s = run(' init', stage1_ret=0xf)
check('sdinit: stage1 0xf -> stage2 finishes OCR (flag 1)', any(k[0] == 'stage2' and k[3] == 1 and (EMMC or k[1:3] == (H_, C_)) for k in s['calls']) and s['reply'][0] == 'OKAY')
s = run(' init', card=False)
check('no card: FAIL, nothing powered', s['reply'] == ('FAIL', 'no card in the slot') and s['pmic'][0x1cd8] == 0 and not any(k[0] in ('msdc_init', 'stage1', 'mutex_init') for k in s['calls']), s['reply'])
s = run(' init', power_ok=False)
check('power fails: FAIL, powered off again', s['reply'] == ('FAIL', 'card power did not come up') and s['pmic'][0x1cd8] == 0
      and s['pmic'][0x1cc4] == 0 and not any(k[0] in ('msdc_init', 'stage1', 'mutex_init') for k in s['calls']), s['reply'])
s = run(' init', msdc_ret=3)
check('msdc_init fails: FAIL 0x203, off, pads + table restored', s['reply'] == ('FAIL', 'card setup failed (0x203)') and
      s['pmic'][0x1cd8] == 0 and s['pads'] == [0x1000 + i for i in range(10)] and s['tbl_after'] == 192000000 and
      s['cgset'] == 0x10010, (s['reply'], s['log']))
s = run(' init', stage1_ret=4)
check('stage1 fails: FAIL 0x104, no stage2, off', s['reply'] == ('FAIL', 'card setup failed (0x104)') and
      not any(k[0] == 'stage2' for k in s['calls']) and s['pmic'][0x1cc4] == 0, s['reply'])
s = run(' init', stage2_ret=5)
check('stage2 fails: FAIL 0x5, not registered', s['reply'] == ('FAIL', 'card setup failed (0x5)') and
      not any(k[0] == 'bio_register' for k in s['calls']), s['reply'])
s = run(' hello')
v = s['vmm'][0] if s['vmm'] else None
check('loader: reads lk_a tail 0x300000, maps RO+X at OVL_VA (specific, 4 KB)', v is not None and v[0] == OVL_VA and v[2] == 12 and
      v[4] == 1 and v[5] == 8 and v[3] % 0x1000 == 0 and ('bio_read', 0x7000, 0x300000, 64) in s['calls'], (s['vmm'], s['calls'][:3]))
PUB = os.environ.get('MORPHEUS_PUB') == '1'; NO_HELLO = ('FAIL', 'unknown: oem sd hello (try: oem sd help)')      # public build: no test commands; this answer comes from the storage code too
check('storage code runs: hello + sha256 self-test ok', s['reply'] == NO_HELLO if PUB else s['reply'] == ('OKAY', '') and len(s['info']) == 1 and
      s['info'][0].endswith('self-test ok') and ('%x' % (OVL_VA + 64)) in s['info'][0], (s['reply'], s['info']))
s = run(' hello', mapped=True)
check('loader: second call reuses the mapping (-5), frees its buffer', s['reply'] == (NO_HELLO if PUB else ('OKAY', '')) and
      any(k[0] == 'free' for k in s['calls']), (s['reply'], s['info']))
bad = bytearray(FULL); bad[0x300040 + 100] ^= 1
s = run(' hello', image=bytes(bad))
# the developer build uses shorter loader texts (lk rodata is tight there)
check('loader: corrupted storage code -> FAIL checksum, not mapped', s['reply'] in (('FAIL', 'storage code checksum mismatch'), ('FAIL', 'storage code damaged')) and
      not s['vmm'], s['reply'])
s = run(' bogus')
check('storage code: unknown subcommand -> FAIL', s['reply'][0] == 'FAIL' and 'unknown' in s['reply'][1], s['reply'])
s = run(' hello', label='lk_x')
check('loader: no lk partition -> FAIL, nothing mapped', s['reply'] in (('FAIL', 'lk partition not found'), ('FAIL', 'no lk partition')) and not s['vmm'], s['reply'])
s = run(' off')
check('sdoff: OKAY, VMCH/VMC off, clocks gated, mux back to 4 + gated', s['reply'] == ('OKAY', '') and s['pmic'][0x1cd8] == 0 and
      s['pmic'][0x1cc4] == 0 and s['cgset'] == 0x10010 and s['muxclr'] == 0x700 and s['muxset'] == 0x8400 and s['upd'] == 1 << 29,
      (s['reply'], hex(s['muxclr']), hex(s['muxset'])))
print('sdcard: %s' % ('all passed' if not fails else '%d FAILED' % fails))
sys.exit(1 if fails else 0)

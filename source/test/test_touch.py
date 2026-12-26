# Unit test for the touch research build (build/build_touch.sh, X6833B): runs the real compiled `oem sd touch [rst]`
# under unicorn with a fake SPI1 controller (FIFO, busy bit) and a fake ILI7807S that answers ICE-mode reads of 0x4009C.
# Checks pins, clocks on and off again, controller setup, the exact bytes sent, the reset pulse and the replies.
# Usage: test/test_touch.py out/touch/morpheus-2.1-touch1-x6833b.bin
import sys, struct, os
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'build'))
import device as DEV
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_WRITE, UC_HOOK_MEM_READ
from unicorn.arm64_const import *
FULL = open(sys.argv[1], 'rb').read()
L = FULL[DEV.LK_OFF:DEV.LK_OFF + DEV.LK_SIZE]
VA, OVL_VA, HEAP, IOVA = DEV.VA, DEV.OVL_VA, 0xffff000060000000, 0xffff000010000000
SPI = 0x11010000
PID = 0x78071c03


def table():
    t = {}
    for k in range(13):
        _, n, h = struct.unpack_from('<QQQ', L, DEV.OEM_TABLE + 0x18*k)
        t[L[n-VA:L.index(b'\0', n-VA)].decode()] = h
    return t


def run(arg, chip=True, stuck=False, lk_clocks=False):
    mu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    mu.mem_map(VA, 0x200000); mu.mem_write(VA, L)
    mu.mem_map(IOVA, 0x2000000); mu.mem_map(0x7f000000, 0x100000); mu.mem_map(HEAP, 0x200000)
    mu.reg_write(UC_ARM64_REG_SP, 0x7f0ff000)
    io = lambda a: IOVA + (a - 0x10000000)
    w32 = lambda a, v: mu.mem_write(io(a), struct.pack('<I', v))
    r32 = lambda a: struct.unpack('<I', mu.mem_read(io(a), 4))[0]
    w32(0x10005340, 0x22000011)                  # pins 34..37 not yet SPI
    w32(0x10000070, 0x01040001 if lk_clocks else 0x81848081)   # spi_sel as lk has it / as Android leaves it (gated)
    w32(0x10001000 + 0xac, 0x100 if lk_clocks else 0x16003f54)
    w32(0x10005430, 0x7)                         # GPIO152 some other mode
    st = dict(info=[], reply=None, xfers=[], txf=[], rxf=[], ice=False, gpio=[], heap=HEAP, delays=0, clk_on=None)
    R = lambda r: mu.reg_read(r)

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
                if spec[-1] in 'xp':
                    w = ''.join(c for c in spec if c.isdigit())
                    out += ('0x' if '#' in spec else '') + (('%0' + w.lstrip('0') + 'x') % (v & 0xffffffff) if w else '%x' % v)
                else: out += cstr(v) if spec[-1] == 's' else str(v & 0xffffffff)
                i = j + 1
            else: out += f[i]; i += 1
        return out

    def chip_answer(tx):
        """fake ILI7807S: ICE on/off, ICE address set, ICE read"""
        rx = [0] * len(tx)
        if not chip: return rx
        if tx[0] == 0x82 and tx[1:5] == [0x25, 0x62, 0x10, 0x18]: st['ice'] = True
        elif tx[0] == 0x82 and tx[1:5] == [0x1b, 0x62, 0x10, 0x18]: st['ice'] = False
        elif tx[0] == 0x82 and tx[1] == 0x25 and len(tx) == 5: st['addr'] = tx[2] | tx[3] << 8 | tx[4] << 16
        elif tx[0] == 0x83 and st['ice'] and st.get('addr') == 0x4009c:
            rx[1:5] = list(struct.pack('<I', PID))
        return rx

    def mem(mu, access, addr, size, value, _):
        a = addr - IOVA + 0x10000000
        if access == UC_HOOK_MEM_WRITE or access == 17:   # UC_MEM_WRITE
            if a == SPI + 0x10: st['txf'].append(value & 0xffffffff)
            elif a == SPI + 0x18 and value & 1:            # ACT: run the transfer
                n = ((r32(SPI + 0x04) >> 16) & 0x1fff) + 1
                tx = b''.join(struct.pack('<I', w) for w in st['txf'])[:n]
                st['xfers'].append(list(tx)); st['txf'] = []
                rx = bytes(chip_answer(list(tx))).ljust((n + 3) & ~3, b'\0')
                st['rxf'] = list(struct.unpack('<%dI' % (len(rx) // 4), rx))
                if not stuck: st['st0'] = 1                      # finish
                st['clear_act'] = True
                st['clk_on'] = st['clk_on'] if st['clk_on'] is not None else (r32(0x10001000 + 0xa8), r32(0x10000078))
            elif a in (0x10005144, 0x10005148): st['gpio'].append(('hi' if a == 0x10005144 else 'lo', value))
        else:
            if a == SPI + 0x1c:                                  # STATUS0: read to clear
                mu.mem_write(io(SPI + 0x1c), struct.pack('<I', st.pop('st0', 0)))
            elif a == SPI + 0x14:
                mu.mem_write(io(SPI + 0x14), struct.pack('<I', st['rxf'].pop(0) if st['rxf'] else 0xeeeeeeee))

    def act_clear(mu, addr, size, _):                  # real hardware: ACT is a self-clearing pulse
        if st.pop('clear_act', False): w32(SPI + 0x18, r32(SPI + 0x18) & ~1)
    mu.hook_add(UC_HOOK_CODE, act_clear)

    def hook(mu, addr, size, _):
        a = addr - VA
        x = [R(getattr(__import__('unicorn.arm64_const', fromlist=['x']), 'UC_ARM64_REG_X%d' % i)) for i in range(8)]
        if a == DEV.UDELAY: st['delays'] += x[0] & 0xffffffff; ret()
        elif a == DEV.MEMSET: mu.mem_write(x[0], bytes([x[1] & 0xff]) * x[2]); ret(x[0])
        elif a == DEV.MEMCPY: mu.mem_write(x[0], bytes(mu.mem_read(x[1], x[2]))); ret(x[0])
        elif a == DEV.GET_SUFFIX: mu.mem_write(HEAP + 0x1f0000, b'_a\0'); ret(HEAP + 0x1f0000)
        elif a == DEV.BIO_OPEN_LABEL: ret(0x7000 if cstr(x[0]) == 'lk_a' else 0)
        elif a == DEV.BIO_CLOSE: ret()
        elif a == DEV.BIO_READ: mu.mem_write(x[1], FULL[x[2]:x[2] + x[3]].ljust(x[3], b'\0')); ret(x[3])
        elif a == DEV.MALLOC: r = st['heap']; st['heap'] += (x[0] + 15) & ~15; ret(r)
        elif a == DEV.FREE: ret()
        elif a == DEV.VMM_ALLOC_PHYSICAL:
            va = struct.unpack('<Q', bytes(mu.mem_read(x[3], 8)))[0]
            mu.mem_map(va, x[2]); mu.mem_write(va, bytes(mu.mem_read(x[5] + 0xffff000000000000, x[2]))); ret(0)
        elif a == DEV.SNPRINTF:
            stk = list(struct.unpack('<8Q', bytes(mu.mem_read(R(UC_ARM64_REG_SP), 64))))
            s = fmt(cstr(x[2]), x[3:8] + stk).encode()[:x[1]-1] + b'\0'; mu.mem_write(x[0], s); ret(len(s) - 1)
        elif a == DEV.PRINTF: ret()
        elif a == DEV.FB_INFO: st['info'].append(cstr(x[0])); ret()
        elif a in (DEV.FB_OKAY, DEV.FB_FAIL): st['reply'] = ('OKAY' if a == DEV.FB_OKAY else 'FAIL', cstr(x[0])); ret()
        elif addr == 0xdead0: mu.emu_stop()
    mu.hook_add(UC_HOOK_CODE, hook)
    mu.hook_add(UC_HOOK_MEM_WRITE | UC_HOOK_MEM_READ, mem, begin=IOVA, end=IOVA + 0x2000000)
    mu.reg_write(UC_ARM64_REG_X30, 0xdead0); mu.mem_map(0, 0x100000)
    mu.mem_write(0x100, arg.encode() + b'\0'); mu.reg_write(UC_ARM64_REG_X0, 0x100)
    mu.emu_start(table()['oem sd'], 0, count=5000000)
    st.update(pins=r32(0x10005340), cg_set=r32(0x10001000 + 0xa4), mux_set=r32(0x10000074), mux_clr=r32(0x10000078), cfg1=r32(SPI + 4),
              cfg2=r32(SPI + 0x28), cfg0=r32(SPI + 0), cmd=r32(SPI + 0x18), m430=r32(0x10005430))
    return st


fails = 0
def check(name, cond, detail=''):
    global fails
    print(('PASS ' if cond else 'FAIL ') + name + ('' if cond else '  ' + str(detail)))
    fails += not cond

ICE_ON, ICE_OFF = [0x82, 0x25, 0x62, 0x10, 0x18], [0x82, 0x1b, 0x62, 0x10, 0x18]
SET = [0x82, 0x25, 0x9c, 0x00, 0x04]
s = run('touch')
check('reply: ILI7807 found on the first try, raw bytes shown', s['info'][1:] == ['1 plain: id 78071c03/78071c03 raw 00 03 1c 07 78 ILI7807 found', 'ILI7807 found'], s['info'])
check('first line reports pins/clock state', s['info'][0].startswith('pins 0x22000011'), s['info'])
check('exact bytes: ICE on, set addr, read, set addr, read, ICE off',
      s['xfers'] == [ICE_ON, SET, [0x83, 0, 0, 0, 0], SET, [0x83, 0, 0, 0, 0], ICE_OFF], s['xfers'])
check('pins 34..37 set to mode 1, 32/33/38/39 kept', s['pins'] == 0x22111111, hex(s['pins']))
check('clocks on during transfers (infra clr bit 6, spi_sel only ungated, source kept)',
      s['clk_on'] == (1 << 6, 1 << 23), s['clk_on'])
check('clocks back as they were (infra gate set, spi_sel gated again)',
      s['cg_set'] == 1 << 6 and s['mux_set'] == 1 << 23, (hex(s['cg_set']), hex(s['mux_set'])))
check('timing: 192 MHz source -> sck 16+16 = 6 MHz, cs 2 sck', s['cfg2'] == 0xf000f and s['cfg0'] == 0x1f001f, (hex(s['cfg2']), hex(s['cfg0'])))
check('mode 0, MSB first, finish status on, no DMA/pause', s['cmd'] & 0x3ff7f0 == (1 << 12) | (1 << 13) | (1 << 16), hex(s['cmd']))
check('no reset pulse without "rst"', s['gpio'] == [], s['gpio'])
check('reply OKAY', s['reply'] is None or s['reply'][0] == 'OKAY', s['reply'])

s = run('touch rst')
check('rst: GPIO152 high, low, high', [g[0] for g in s['gpio']] == ['hi', 'lo', 'hi'] and all(g[1] == 1 << 24 for g in s['gpio']), s['gpio'])
check('rst: GPIO152 mode 0', s['m430'] & 0xf == 0, hex(s['m430']))
check('rst: id read', s['info'][-1].endswith('ILI7807 found'), s['info'])

s = run('touch', chip=False)
check('no chip: three tries (plain, wakeup, reset+wakeup), says so, ICE off last', s['info'][-1] == 'no ILI7807 answer'
      and [l.split(':')[0] for l in s['info'][1:4]] == ['1 plain', '2 wakeup', '3 reset+wakeup'] and s['xfers'][-1] == ICE_OFF, s['info'])
check('wakeup = 0x82 00 09 + nine 0xA3', [0x82, 0, 9] + [0xa3] * 9 in s['xfers'], s['xfers'])
s = run('touch', stuck=True)
check('controller never finishes: FAIL "spi error" with registers, clocks back', s['reply'] and s['reply'][0] == 'FAIL'
      and 'spi error' in s['reply'][1] and ': cmd ' in s['reply'][1] and s['mux_set'] == 1 << 23, s['reply'])
s = run('touch', lk_clocks=True)
check('lk clocks already running: id read, mux and gate left alone', s['info'][-1].endswith('ILI7807 found')
      and s['mux_set'] == 0 and s['mux_clr'] == 0 and s['cg_set'] == 0, (s['info'], hex(s['mux_set']), hex(s['mux_clr']), hex(s['cg_set'])))
s = run('touch now')
check('bad argument: usage, no SPI at all', s['reply'] and 'usage' in s['reply'][1] and s['xfers'] == [], s['reply'])
s = run('touch x d32 l8 g500')
check('x mode: one raw read of 8 bytes, all bytes shown', s['info'] == ['d32 l8 g500 a4009c: 00 03 1c 07 78 00 00 00'], s['info'])
check('x mode: ICE on, set addr, read 8, ICE off; sck 32', s['xfers'] == [ICE_ON, SET, [0x83] + [0] * 7, ICE_OFF]
      and s['cfg2'] == 0x1f001f, (s['xfers'], hex(s['cfg2'])))
s = run('touch x m w a4009c')
check('x mode: m = 0x1F ICE on, w = wakeup first', s['xfers'][0] == [0x82, 0, 9] + [0xa3] * 9
      and s['xfers'][1] == [0x82, 0x1f, 0x62, 0x10, 0x18], s['xfers'])
s = run('touch x l99')
check('x mode: bad length -> usage, no SPI', s['reply'] and 'usage' in s['reply'][1] and s['xfers'] == [], s['reply'])
print('touch: all passed' if not fails else 'touch: %d FAILED' % fails)
sys.exit(1 if fails else 0)

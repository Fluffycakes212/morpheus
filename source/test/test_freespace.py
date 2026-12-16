# Unit test for v17-font8 (build/add_freespace.py): runs every OEM-table handler of the image under unicorn.
# The six deprecated commands must answer fail("command removed") via lk's fail() 0x5004; the kept (unlock)
# commands must still point at their original v16-font8 handlers; the freed ranges must be zero.
# Usage: test/test_freespace.py <v17-font8 image> <v16-font8 image>
import sys, struct
sys.path.insert(0, __import__('os').path.join(__import__('os').path.dirname(__import__('os').path.abspath(__file__)), '..', 'build'))
import device as DEV                    # build/devices/<MORPHEUS_DEVICE>/device.py
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_X30, UC_ARM64_REG_PC, UC_ARM64_REG_SP
new = open(sys.argv[1], 'rb').read()[DEV.LK_OFF:DEV.LK_OFF + DEV.LK_SIZE]
old = open(sys.argv[2], 'rb').read()[DEV.LK_OFF:DEV.LK_OFF + DEV.LK_SIZE]
VA = DEV.VA
DEPRECATED = getattr(DEV, "FREESPACE_DEPRECATE", None) or ["oem p2u", "oem dump_pllk_log", "oem printk-ratelimit", "oem usb2jtag", "oem off-mode-charge", "oem cdms"]

def table(L):
    t = {}
    for k in range(13):
        _, n, h = struct.unpack_from('<QQQ', L, DEV.OEM_TABLE + 0x18*k)
        t[L[n-VA:L.index(b'\0', n-VA)].decode()] = h - VA
    return t

def call(handler):
    mu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    mu.mem_map(0, 0x200000); mu.mem_write(0, new)
    mu.mem_map(0x30000000 - 0x10000, 0x10000)
    mu.reg_write(UC_ARM64_REG_SP, 0x30000000 - 0x100)
    res = []
    def hook(mu, addr, size, _):
        if addr in (DEV.FB_FAIL, DEV.FB_OKAY):              # fail(reason) / okay(text)
            x0 = mu.reg_read(UC_ARM64_REG_X0); s = bytearray()
            while True:
                c = mu.mem_read(x0 + len(s), 1)[0]
                if not c: break
                s.append(c)
            res.append(('FAIL' if addr == DEV.FB_FAIL else 'OKAY', s.decode())); mu.emu_stop()
        elif addr == 0xdead0:
            res.append(('RETURNED', '')); mu.emu_stop()
    mu.hook_add(UC_HOOK_CODE, hook)
    mu.reg_write(UC_ARM64_REG_X30, 0xdead0)
    mu.mem_write(0x1f0000, b'\0'); mu.reg_write(UC_ARM64_REG_X0, 0x1f0000)
    mu.emu_start(handler, 0, count=2000)
    return res

tn, to = table(new), table(old)
fails = 0
for n in DEPRECATED:
    r = call(tn[n])
    ok = r == [('FAIL', 'command removed')]
    fails += not ok
    print('%s  %-28s -> %s' % ('PASS' if ok else 'FAIL', n, r))
for n in sorted(set(to) - set(DEPRECATED)):
    ok = tn[n] == to[n]
    fails += not ok
    print('%s  %-28s handler %#x %s' % ('PASS' if ok else 'FAIL', n, tn[n], 'unchanged' if ok else 'CHANGED'))
for s, e in [((s + 0x20) if s == DEV.FREESPACE_STUB else s, e) for s, e, _ in DEV.FREESPACE]:   # stub range: after the 32 B stub
    ok = new[s:e] == bytes(e - s)
    fails += not ok
    print('%s  freed %#x..%#x is zero' % ('PASS' if ok else 'FAIL', s, e))
print('freespace: %s' % ('all passed' if not fails else '%d FAILED' % fails))
sys.exit(1 if fails else 0)

# Unicorn test of the fastboot-boot patch (fbb_reg / fbb_cmd / fbb_free / fbb_load) on the real image bytes.
import sys, struct
sys.path.insert(0, __import__('os').path.join(__import__('os').path.dirname(__import__('os').path.abspath(__file__)), '..', 'build'))
import device as DEV                    # build/devices/<MORPHEUS_DEVICE>/device.py
from unicorn import *
from unicorn.arm64_const import *
img = open(sys.argv[1], 'rb').read(); lk = img[DEV.LK_OFF:DEV.LK_OFF + DEV.LK_SIZE]
G = DEV.pg(DEV.FB_DL_BASE); MAGIC = 0x7B00B007; DL = 0x40000000; STACK = 0x30000000; SD = 0x1c0000
STOPS = {DEV.FB_REGISTER: 'REG', DEV.FB_FAIL: 'FAIL', DEV.FB_CONTINUE: 'CONTINUE', DEV.FREE: 'FREE', DEV.PRINTF: 'PRINTF', DEV.FB_PUBLISH: 'PUBLISH', 0xFFF0: 'RET'}
def mk():
    mu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    mu.mem_map(0, 0x200000); mu.mem_write(0, lk); mu.mem_write(G, bytes(0x1000))
    mu.mem_map(DL, 0x100000); mu.mem_map(STACK - 0x10000, 0x10000)
    mu.reg_write(UC_ARM64_REG_SP, STACK - 0x100); mu.reg_write(UC_ARM64_REG_X30, 0xFFF0)
    return mu
def call(mu, pc, keep_going=('REG', 'PRINTF', 'PUBLISH')):
    log = []
    def hook(mu, addr, size, _):
        n = STOPS[addr]
        regs = [mu.reg_read(r) for r in (UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_X3)]
        log.append((n, regs, mu.reg_read(UC_ARM64_REG_X30)))
        if n in keep_going: mu.reg_write(UC_ARM64_REG_PC, mu.reg_read(UC_ARM64_REG_X30))
        else: mu.emu_stop()
    for a in STOPS: mu.hook_add(UC_HOOK_CODE, hook, begin=a, end=a)
    mu.emu_start(pc, 0x10000000, count=500)
    return log
def cstr(mu, a): return bytes(mu.mem_read(a, 64)).split(b'\0')[0]
ok = True
def check(cond, msg):
    global ok; ok &= bool(cond); print(('PASS ' if cond else 'FAIL ') + msg)

# 1. registration: set_active args passed through, then "boot" -> fbb_cmd (1, 0)
mu = mk(); mu.reg_write(UC_ARM64_REG_X0, 0x8df52); mu.reg_write(UC_ARM64_REG_X1, 0x5ebc)
mu.reg_write(UC_ARM64_REG_X2, 1); mu.reg_write(UC_ARM64_REG_X3, 0)
log = call(mu, 0xd00)
names = [l[0] for l in log]   # v9+ continues into fbf_more (fetch: + max-fetch-size)
check(names[:2] == ['REG', 'REG'] and names[-1] == 'RET' and set(names[2:-1]) <= {'REG', 'PUBLISH'}, "reg: set_active + boot registered, then return (%s)" % names)
check(log[0][1][:2] == [0x8df52, 0x5ebc], "reg: set_active args intact")
check(cstr(mu, log[1][1][0]) == b'boot' and log[1][1][1] == 0xd24 and log[1][1][2:] == [1, 0], "reg: 'boot' -> 0xd24, 1, 0")
check(mu.reg_read(UC_ARM64_REG_SP) == STACK - 0x100, "reg: stack balanced")

# 2. boot command
def boot(hdr, size):
    mu = mk(); mu.mem_write(DL, hdr)
    mu.reg_write(UC_ARM64_REG_X0, 0); mu.reg_write(UC_ARM64_REG_X1, DL); mu.reg_write(UC_ARM64_REG_X2, size)
    return mu, call(mu, 0xd24)
good = b'ANDROID!' + bytes(0x20) + struct.pack('<I', 4)
mu, log = boot(good, 0x4000000)
check([l[0] for l in log] == ['PRINTF', 'CONTINUE'], "boot v4: log then continue (%s)" % [l[0] for l in log])
check(log[0][1][1:3] == [DL, 0x4000000], "boot v4: printf gets data ptr + size")
check(struct.unpack('<I', mu.mem_read(G + 0x78, 4))[0] == MAGIC, "boot v4: pending flag set")
check(log[-1][2] == 0xFFF0 and mu.reg_read(UC_ARM64_REG_SP) == STACK - 0x100, "boot v4: tail-call with caller LR, stack balanced")
for name, hdr, size in [("bad magic", b'ANDROIX!' + bytes(0x24), 0x4000000),
                        ("header v2", b'ANDROID!' + bytes(0x20) + struct.pack('<I', 2), 0x4000000),
                        ("header v5", b'ANDROID!' + bytes(0x20) + struct.pack('<I', 5), 0x4000000),
                        ("too small", good, 0x800), ("no download", good, 0)]:
    mu, log = boot(hdr, size)
    check([l[0] for l in log] == ['FAIL'] and cstr(mu, log[0][1][0]).startswith(b'not a v3/v4')
          and struct.unpack('<I', mu.mem_read(G + 0x78, 4))[0] == 0, "boot %s: FAIL, no flag" % name)
mu, log = boot(b'ANDROID!' + bytes(0x20) + struct.pack('<I', 3), 0x2000)
check([l[0] for l in log] == ['PRINTF', 'CONTINUE'], "boot v3: accepted")

# 3. free hook
for flag, want in [(0, ['FREE']), (MAGIC, ['RET']), (0x4000000, ['FREE'])]:
    mu = mk(); mu.mem_write(G + 0x78, struct.pack('<I', flag)); mu.reg_write(UC_ARM64_REG_X0, DL)
    log = call(mu, 0xd88)
    check([l[0] for l in log] == want and (want != ['FREE'] or log[0][1][0] == DL), "free flag=%#x -> %s" % (flag, want))

# 4. load hook: slot_data x23 (+0x18 loaded_partitions), 3 entries, current index = w25-1 = 1
def load(flag):
    mu = mk()
    mu.mem_write(G + 0x70, struct.pack('<Q', DL)); mu.mem_write(G + 0x78, struct.pack('<I', flag))
    mu.mem_write(G + 0xb0, struct.pack('<I', 0x3456000))
    ents = SD + 0x100
    mu.mem_write(SD + 0x18, struct.pack('<Q', ents))
    for i in range(3): mu.mem_write(ents + 0x20*i, struct.pack('<QQQQ', 0x1000+i, 0x50000000+i*0x10000000, 0x4000000, 0))
    mu.reg_write(UC_ARM64_REG_X23, SD); mu.reg_write(UC_ARM64_REG_X25, 2); mu.reg_write(UC_ARM64_REG_X28, 0x60000000)
    for r in (UC_ARM64_REG_X19, UC_ARM64_REG_X20, UC_ARM64_REG_X21, UC_ARM64_REG_X22, UC_ARM64_REG_X24, UC_ARM64_REG_X26, UC_ARM64_REG_X27):
        mu.reg_write(r, 0xabcd0000 + r)
    log = call(mu, 0xda4)
    e = [struct.unpack('<QQQQ', mu.mem_read(ents + 0x20*i, 32)) for i in range(3)]
    return mu, log, e
mu, log, e = load(MAGIC)
check([l[0] for l in log] == ['RET'], "load pending: returns")
check(mu.reg_read(UC_ARM64_REG_X28) == DL and mu.reg_read(UC_ARM64_REG_X0) == DL, "load pending: x28 = x0 = download buffer")
check(e[1][1:3] == (DL, 0x3456000) and e[1][3] & 0xff == 1, "load pending: entry[1] data/size/preloaded updated")
check(e[0][1] == 0x50000000 and e[2][1] == 0x70000000, "load pending: other entries untouched")
check(struct.unpack('<I', mu.mem_read(G + 0x78, 4))[0] == 0, "load pending: flag cleared")
check(all(mu.reg_read(r) == 0xabcd0000 + r for r in (UC_ARM64_REG_X19, UC_ARM64_REG_X20, UC_ARM64_REG_X21, UC_ARM64_REG_X22, UC_ARM64_REG_X24, UC_ARM64_REG_X26, UC_ARM64_REG_X27)) and mu.reg_read(UC_ARM64_REG_X23) == SD and mu.reg_read(UC_ARM64_REG_X25) == 2, "load: callee-saved regs untouched")
mu, log, e = load(0)
check(mu.reg_read(UC_ARM64_REG_X0) == 0x60000000 and mu.reg_read(UC_ARM64_REG_X28) == 0x60000000 and e[1][1] == 0x60000000, "load normal: x0 = x28 = flash image, nothing changed")
print("ALL PASS" if ok else "SOME FAILED"); sys.exit(0 if ok else 1)

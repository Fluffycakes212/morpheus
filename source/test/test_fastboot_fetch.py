import os
# Unicorn test of the fastboot fetch patch (fbf_more / fbf_cmd / parse) on the real image bytes.
# lk's bio/usb/fastboot routines are faked; partitions are byte patterns held in Python.
import sys, struct, os
sys.path.insert(0, __import__('os').path.join(__import__('os').path.dirname(__import__('os').path.abspath(__file__)), '..', 'build'))
import device as DEV                    # build/devices/<MORPHEUS_DEVICE>/device.py
from unicorn import *
from unicorn.arm64_const import *
img = open(sys.argv[1], 'rb').read(); lk = img[DEV.LK_OFF:DEV.LK_OFF + DEV.LK_SIZE]
G = DEV.pg(DEV.FB_DL_BASE); EP = 0x1cf000; QCR = 0xffff000011200000; QCR2_INIT = 0x01000003; DL = 0x40000000; STACK = 0x30000000; ARG = 0x1c0000; DEVS = 0x1c8000
FBF_MORE, FBF_CMD = DEV.FETCH_CODE, DEV.FETCH_CODE + 0x34
R = {n: getattr(arm64_const, 'UC_ARM64_REG_X%d' % n) for n in range(31)}
def cstr(mu, a):
    b = bytearray()
    while True:
        c = mu.mem_read(a, 1)[0]
        if not c: return bytes(b)
        b.append(c); a += 1
def run(pc, arg=b'', parts=None, short_read=False, regs=None, fail_at=None):
    parts = parts or {}
    mu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    mu.mem_map(0, 0x200000); mu.mem_write(0, lk); mu.mem_write(G, bytes(0x1000))
    mu.mem_map(DL, 0x4000000); mu.mem_map(STACK - 0x10000, 0x10000)
    mu.mem_write(G + 0x70, struct.pack('<Q', DL))
    mu.mem_write(G + 0x2b8, struct.pack('<Q', EP)); mu.mem_write(EP + 0x2d, bytes([2]))   # bulk IN ep, ZLP on
    mu.mem_write(EP + 0x1c, bytes([1]))                                                    # ep number 1
    mu.mem_map(QCR, 0x1000); mu.mem_write(QCR + 0x808, struct.pack('<I', QCR2_INIT))       # TX HW-ZLP bit 24 on
    mu.mem_write(ARG, arg + b'\0')
    devs = {}
    for i, (name, data) in enumerate(parts.items()):
        d = DEVS + 0x100*i; devs[d] = (name, data)
        mu.mem_write(d + 0x20, struct.pack('<Q', len(data)))
    st = dict(usb=bytearray(), writes=[], zlp=[], fail_at=fail_at, res=None, closed=[], opened=[], reads=[], reg=[], pub=[])
    x = lambda n: mu.reg_read(R[n])
    def ret(v=None):
        if v is not None: mu.reg_write(R[0], v & (2**64-1))
        mu.reg_write(UC_ARM64_REG_PC, x(30))
    def open_by(kind):
        name = cstr(mu, x(0)); st['opened'].append((kind, name))
        hit = [d for d, (n, _) in devs.items() if n == name and kind == 'label']
        ret(hit[0] if hit else 0)
    def bio_read():
        d, buf, off, ln = x(0), x(1), x(2), x(3)
        data = devs[d][1]; n = max(0, min(ln, len(data) - off))
        if short_read: n -= 1
        st['reads'].append((off, ln)); mu.mem_write(buf, data[off:off+n]); ret(n)
    def usb_write():
        buf, ln = x(0), x(1) & 0xffffffff
        hwz = struct.unpack('<I', mu.mem_read(QCR + 0x808, 4))[0]
        zlp = mu.mem_read(EP + 0x2d, 1)[0] != 1 or bool(hwz & 0x1000000)   # GPD flag or QMU HW mode
        assert hwz | 0x1000000 == QCR2_INIT | 0x1000000, hex(hwz)         # other QCR2 bits untouched
        st['zlp'].append((ln, zlp))
        if st.get('fail_at') == len(st['writes']): st['writes'].append(ln); ret(-1); return
        st['writes'].append(ln); st['usb'] += mu.mem_read(buf, ln); ret(ln)
    def snprintf():
        buf, n, fmt, a = x(0), x(1), cstr(mu, x(2)), x(3) & 0xffffffff
        assert fmt == b'DATA%08x'; s = b'DATA%08x' % a; mu.mem_write(buf, s + b'\0'); ret(len(s))
    def fin(kind): st['res'] = (kind, cstr(mu, x(0))); ret(0)
    stubs = {DEV.BIO_OPEN_LABEL: lambda: open_by('label'), DEV.BIO_OPEN: lambda: open_by('name'),
             DEV.BIO_CLOSE: lambda: (st['closed'].append(x(0)), ret(0)), DEV.BIO_READ: bio_read, DEV.USB_WRITE: usb_write,
             DEV.SNPRINTF: snprintf, DEV.FB_OKAY: lambda: fin('OKAY'), DEV.FB_FAIL: lambda: fin('FAIL'),
             DEV.FB_REGISTER: lambda: (st['reg'].append((x(0), x(1), x(2), x(3))), ret(0)),
             DEV.FB_PUBLISH: lambda: (st['pub'].append((cstr(mu, x(0)), cstr(mu, x(1)))), ret(0))}
    def hook(mu, addr, size, _):
        if addr == 0xFFF0: mu.emu_stop(); return
        stubs[addr]()
    for a in list(stubs) + [0xFFF0]: mu.hook_add(UC_HOOK_CODE, hook, begin=a, end=a)
    keep = {n: 0x5a5a0000 + n for n in range(19, 29)}
    for n, v in keep.items(): mu.reg_write(R[n], v)
    for n, v in (regs or {}).items(): mu.reg_write(R[n], v)
    if pc == FBF_CMD: mu.reg_write(R[0], ARG)
    mu.reg_write(UC_ARM64_REG_SP, STACK - 0x100); mu.reg_write(R[30], 0xFFF0)
    mu.emu_start(pc, 0x10000000, count=2_000_000)
    st['saved_ok'] = all(x(n) == v for n, v in keep.items()) and mu.reg_read(UC_ARM64_REG_SP) == STACK - 0x100
    st['pc'] = mu.reg_read(UC_ARM64_REG_PC)
    st['ep_after'] = mu.mem_read(EP + 0x2d, 1)[0]
    st['qcr2_after'] = struct.unpack('<I', mu.mem_read(QCR + 0x808, 4))[0]
    return st
ok = True
def check(c, m):
    global ok; ok &= bool(c); print(('PASS ' if c else 'FAIL ') + m)

boot = os.urandom(0x30000); big = bytes(0x5000000)
P = {b'boot_a': boot}

st = run(FBF_MORE, regs={0: 0x1111, 1: 0x2222, 2: 1, 3: 0})
check(len(st['reg']) == 2 and st['reg'][0] == (0x1111, 0x2222, 1, 0), "reg: 'boot' registration args passed through")
fetch_reg = st['reg'][1]
check(lk[fetch_reg[0]:fetch_reg[0]+7] == b'fetch:\0' and (fetch_reg[1] == FBF_CMD or os.environ.get('MORPHEUS_DEV') and 0x400 <= fetch_reg[1] < 0x8d000) and fetch_reg[2:] == (1, 0), "reg: 'fetch:' -> fbf_cmd, 1, 0")
check(st['pub'] == [(b'max-fetch-size', b'0x4000000')], "reg: publishes max-fetch-size=0x4000000")
check(st['saved_ok'] and st['pc'] == 0xFFF0, "reg: returns to caller, regs/stack intact")

def fetch(arg, parts=P, **kw):
    st = run(FBF_CMD, arg, parts, **kw)
    assert st['pc'] == 0xFFF0, hex(st['pc'])
    return st
def data_ok(st, exp):
    return st['usb'] == b'DATA%08x' % len(exp) + exp and st['res'] == ('OKAY', b'')

st = fetch(b'boot_a:0x00000000:0x00010000')
check(data_ok(st, boot[:0x10000]), "host-style chunk: DATA00010000 + exact bytes + OKAY")
check(st['writes'] == [12, 0x4000, 0x4000, 0x4000, 0x4000], "sent as 12-byte header + 4 x 16 KB")
check(st['opened'] == [('label', b'boot_a')] and len(st['closed']) == 1 and st['saved_ok'], "opened by label, closed once, regs/stack intact")
st = fetch(b'boot_a:0x00012345:0x00004321')
check(data_ok(st, boot[0x12345:0x12345+0x4321]) and st['writes'] == [12, 0x4000, 0x321], "odd offset/size, partial last chunk")
st = fetch(b'boot_a')
check(data_ok(st, boot), "no offset/size -> whole partition")
st = fetch(b'boot_a:0x20000')
check(data_ok(st, boot[0x20000:]), "offset only -> rest of partition")
st = fetch(b'boot_a:0x2f000:0x8000')
check(data_ok(st, boot[0x2f000:]), "size past end -> clamped to partition end")
st = fetch(b'boot_a:4096:100')
check(data_ok(st, boot[4096:4196]), "decimal offset/size")
st = fetch(b'boot_a:0X10:0XaF')
check(data_ok(st, boot[0x10:0x10+0xaf]), "uppercase 0X / mixed-case hex")
for name, arg, parts, msg, closes in [
        ("unknown partition", b'nosuch:0:0x10', P, b'no such partition', 0),
        ("offset == size", b'boot_a:0x30000:0x10', P, b'offset beyond partition end', 1),
        ("offset > size", b'boot_a:0x99999999:0x10', P, b'offset beyond partition end', 1),
        ("size > 64 MB", b'super:0:0x4000001', {b'super': big}, b'size > max-fetch-size', 1),
        ("empty name", b':0:0x10', P, b'usage: fetch:<partition>[:offset[:size]]', 0),
        ("empty arg", b'', P, b'usage: fetch:<partition>[:offset[:size]]', 0),
        ("name too long", b'a'*63 + b':0:1', P, b'usage: fetch:<partition>[:offset[:size]]', 0)]:
    st = fetch(arg, parts)
    check(st['res'] == ('FAIL', msg) and st['usb'] == b'' and len(st['closed']) == closes and st['saved_ok'],
          "%s -> FAIL '%s', nothing sent, %d close" % (name, msg.decode(), closes))
st = fetch(b'super:0:0x4000000', {b'super': big})
check(st['res'] == ('OKAY', b'') and len(st['usb']) == 12 + 0x4000000 and st['writes'].count(0x4000) == 4096, "exactly 64 MB accepted (4096 x 16 KB)")
st = fetch(b'boot_a:0:0x1000', short_read=True)
check(st['res'] == ('FAIL', b'partition read failed') and st['usb'] == b'' and len(st['closed']) == 1, "short bio_read -> FAIL, nothing sent")
st = fetch(b'a'*62 + b':0:1', {b'a'*62: b'Z'})
check(data_ok(st, b'Z'), "62-char name accepted")
st = fetch(b'boot_a:0:0x10000')
check(st['zlp'][0] == (12, True) and all(not z for _, z in st['zlp'][1:]) and st['ep_after'] == 2,
      "ZLP: header normal, all data writes without ZLP (GPD flag and QCR2), endpoint byte restored (%s)" % st['zlp'])
check(st['qcr2_after'] == QCR2_INIT, "QCR2 restored to its original value after success")
st = fetch(b'boot_a:0:0x10000', fail_at=2)
check(st['res'] is None and st['ep_after'] == 2 and st['qcr2_after'] == QCR2_INIT and st['saved_ok'], "usb error mid-data: stops, no OKAY, endpoint byte + QCR2 restored")
st = fetch(b'nosuch:0:1')
check(st['ep_after'] == 2 and st['qcr2_after'] == QCR2_INIT and st['zlp'] == [], "error before data: endpoint and QCR2 untouched")
print("ALL PASS" if ok else "SOME FAILED"); sys.exit(0 if ok else 1)

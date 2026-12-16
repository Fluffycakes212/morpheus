#!/usr/bin/env python3
# v17-font8: free code space for the SD backup work (docs/SD_BACKUP_CHECKLIST.md, step 0). No visible change.
#  1. Six unused OEM fastboot commands are deprecated: their OEM-table handler pointers (0xc0740 table, runtime
#     VAs) now point to a 12-byte stub that answers "FAIL command removed". The unlock commands (get_socid,
#     get_key, set_enckey, tran_skip_confirm_key, tran_unlock, flashing *) are untouched.
#  2. The code only those six commands used, and the TRAN Blowing eFuse routine (its only call, 0xd0b8, is a nop
#     since v16) plus its private helpers, are zeroed (zero = udf #0, so a stray jump traps instead of running).
# Safety: before zeroing, every branch / adr / adrp+add target in lk text and every 8-byte VA in the lk image is
# checked: nothing outside the freed ranges (except the six table entries being replaced) may point into them.
# Usage: add_freespace.py <v16-font8> <out>
import sys, os, hashlib, struct
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import device as D
SRC, DST = sys.argv[1], sys.argv[2]
OK_SRC = D.IN_FREESPACE
LK_OFF, LK_SIZE, TEXT = D.LK_OFF, D.LK_SIZE, D.TEXT_END
VA = D.VA
lk = lambda a: LK_OFF + a

OEM_TABLE = D.OEM_TABLE                     # {u64 flags, u64 name VA, u64 handler VA}, stride 0x18, 13 entries
DEPRECATE = getattr(D, "FREESPACE_DEPRECATE", None) or ["oem p2u", "oem dump_pllk_log", "oem printk-ratelimit", "oem usb2jtag", "oem off-mode-charge", "oem cdms"]
KEEP = getattr(D, "FREESPACE_KEEP", None) or ["oem get_socid", "flashing unlock", "flashing lock", "flashing get_unlock_ability", "oem set_enckey",
        "oem get_key", "oem tran_skip_confirm_key"]
# Ranges freed (lk offsets, end exclusive). Not 0x65938: the eFuse routine shares it with vbat 0x16cc0,
# which Morpheus uses (battery chip). Found with a reachability scan (functions whose only callers are the
# six handlers / the eFuse routine) and checked below.
FREE = D.FREESPACE                      # (start, end exclusive, what) - see the device file
STUB = D.FREESPACE_STUB                           # the stub lives at the start of the first freed range
STUB_MSG = b"command removed\0"

src = open(SRC, 'rb').read()
h = hashlib.sha256(src).hexdigest()
assert h[:8] in OK_SRC, "source is not v16-font8 / v16s-font8 (%s)" % h[:8]
img = bytearray(src)
L = src[LK_OFF:LK_OFF + LK_SIZE]

def cstr(a):
    return L[a:L.index(b'\0', a)].decode()

# --- the OEM table ---
entries = {}
for k in range(D.OEM_ENTRIES):
    flags, name, handler = struct.unpack_from('<QQQ', L, OEM_TABLE + 0x18*k)
    entries[cstr(name - VA)] = (OEM_TABLE + 0x18*k + 0x10, handler - VA)
for n in DEPRECATE + KEEP:
    assert n in entries, n
cut_slots = {entries[n][0] for n in DEPRECATE}

# --- reference check ---
inside = lambda a: any(s <= a < e for s, e, _ in FREE)
md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
ins, off = [], 0
while off < TEXT:
    for i in md.disasm(L[off:TEXT], off):
        ins.append(i); off = i.address + 4
    if off < TEXT: off += 4
refs, adrp = [], {}
for i in ins:
    m, o = i.mnemonic, i.op_str
    if m in ('bl', 'b', 'cbz', 'cbnz', 'tbz', 'tbnz', 'adr') or m.startswith('b.'):
        try: refs.append((i.address, int(o.split('#')[-1], 16)))
        except ValueError: pass
    elif m == 'adrp':
        adrp[o.split(',')[0]] = int(o.split('#')[-1], 16)
    elif m == 'add' and o.count(',') == 2 and '#' in o:
        r = o.split(', ')
        if r[1] in adrp:
            try: refs.append((i.address, adrp[r[1]] + int(r[2][1:], 16)))
            except ValueError: pass
bad = [(hex(f), hex(t)) for f, t in refs if inside(t) and not inside(f)]
for a in range(0, LK_SIZE - 7, 4):
    v = struct.unpack_from('<Q', L, a)[0]
    if VA <= v < VA + TEXT and inside(v - VA) and a not in cut_slots and not inside(a):
        bad.append(('data@' + hex(a), hex(v - VA)))
assert not bad, "something still points into the freed ranges: %s" % bad[:10]
# nothing may fall through into a freed range from live code
byaddr = {i.address: i for i in ins}
for s, e, what in FREE:
    p = byaddr.get(s - 4)
    assert p is None or inside(s - 4) or p.mnemonic in ('ret', 'b', 'br') or p.bytes == b'\0'*4, \
        "live code falls through into %#x (%s): %s %s" % (s, what, p.mnemonic, p.op_str)

# --- patch ---
for s, e, _ in FREE:
    img[lk(s):lk(e)] = bytes(e - s)
# stub: adr x0, msg ; b fail(0x5004) ; msg
def b_to(src_a, dst):
    return (0x14000000 | (((dst - src_a) >> 2) & 0x3ffffff)).to_bytes(4, 'little')
def adr_x0(src_a, dst):
    d = dst - src_a
    return (0x10000000 | ((d & 3) << 29) | (((d >> 2) & 0x7ffff) << 5)).to_bytes(4, 'little')
stub = adr_x0(STUB, STUB + 8) + b_to(STUB + 4, D.FB_FAIL) + STUB_MSG
img[lk(STUB):lk(STUB) + len(stub)] = stub
for slot in sorted(cut_slots):
    struct.pack_into('<Q', img, lk(slot), VA + STUB)
STUB_END = (STUB + len(stub) + 15) // 16 * 16

# --- cert2 ---
pos = D.fix_cert2(src, img)
diff = [i for i in range(len(src)) if src[i] != img[i]]
assert all(any(lk(s) <= i < lk(e) for s, e, _ in FREE) or pos <= i < pos+32 or
           any(lk(c) <= i < lk(c)+8 for c in cut_slots) for i in diff)
open(DST, 'wb').write(img)
freed = sum(e - s for s, e, _ in FREE) - (STUB_END - STUB)
print("freespace: v16-font8, %d commands -> stub %#x, %d B freed in %d ranges (first free byte of the stub range %#x)"
      % (len(DEPRECATE), STUB, freed, len(FREE), STUB_END))
print("sha256", hashlib.sha256(img).hexdigest())

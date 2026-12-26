#!/usr/bin/env python3
# Is there a way left to burn an eFuse? A blown fuse can never be undone, so add_noblow.py runs this and stops the build when the answer is not a clear no.
#   python3 fusecheck.py <lk image>          prints every way that is left (MORPHEUS_DEVICE=<name>: without those its device file names)
# How: 1. the burner = a function that holds the unlock key of the eFuse block (EFUSE_KEY), or stores to the block (EFUSE_IO).
#      2. everything that can run is followed from the start code, the exception vectors and every function whose address is used somewhere.
#      3. each call of a burner that is still reached must be named in the device file, FUSE_CHECKED = {(part, call site): why it may stay}.
# Both programs of the image that run on the phone's start are looked at: "lk" and "bl2_ext" (it starts before lk and holds the same fuse code).
# Not seen: a burn asked for from other firmware (SMC call), calls through an address that is only known while running, and the "aee" part.
import bisect, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

def sx(v, bits): return v - (1 << bits) if v >> (bits - 1) & 1 else v
def is_ret(w): return w & 0xfffffc1f == 0xd65f0000
def is_br(w): return w & 0xfffffc1f == 0xd61f0000

def branch(w, a):
    """(kind, target): 'b' goes there, 'bl' comes back, 'c' may go there"""
    if w >> 26 == 0x05: return 'b', a + 4*sx(w & 0x3ffffff, 26)
    if w >> 26 == 0x25: return 'bl', a + 4*sx(w & 0x3ffffff, 26)
    if w & 0xff000010 == 0x54000000 or w & 0x7e000000 == 0x34000000: return 'c', a + 4*sx(w >> 5 & 0x7ffff, 19)
    if w & 0x7e000000 == 0x36000000: return 'c', a + 4*sx(w >> 5 & 0x3fff, 14)
    return None, None

def is_store(w):
    """(base register) of str / strb / strh / stp / stur, else None"""
    if w & 0x3b000000 == 0x39000000 and w >> 22 & 3 == 0: return w >> 5 & 31            # str [xn, #imm]
    if w & 0x3b200000 == 0x38000000 and w >> 22 & 3 == 0: return w >> 5 & 31            # stur, str post / pre
    if w & 0x3b200c00 == 0x38200800 and w >> 22 & 3 == 0: return w >> 5 & 31            # str [xn, xm]
    if w & 0x3a400000 == 0x28000000: return w >> 5 & 31                                 # stp
    if w & 0x3f400000 == 0x08000000: return w >> 5 & 31                                 # stlr / stxr
    return None

class Fuses:
    def __init__(s, code, va, text_end, io, key):
        s.lk, s.end, s.va, s.io, s.key = code, text_end, va, io, key
        s.w = struct.unpack('<%dI' % (text_end // 4), code[:text_end])
        s.br = [branch(w, i*4) for i, w in enumerate(s.w)]
        s.taken = s.addresses()
        ends = lambda w, k: k == 'b' or is_ret(w) or is_br(w) or w in (0, 0xd503201f)
        first = {0} | s.taken | {t for k, t in s.br if k == 'bl' and 0 <= t < s.end}
        first |= {i*4 for i in range(1, len(s.w)) if ends(s.w[i - 1], s.br[i - 1][0]) and (s.w[i] & 0xff8003ff == 0xd10003ff or s.w[i] & 0xffc07fff == 0xa9807bfd)}
        s.entries = sorted(first)
        jumps = {t for i, (k, t) in enumerate(s.br) if k == 'b' and 0 <= t < s.end and s.owner(i*4) != s.owner(t)}      # a jump into another function starts one
        s.entries = sorted(first | jumps)
        s.burners = s.find_burners()
        s.family = s.wrappers()
        s.reached = s.follow()

    def addresses(s):
        """code addresses that something keeps or computes: function pointers in data, adr, adrp + add"""
        out = set()
        for o in range(0, len(s.lk) - 7, 8):
            v = struct.unpack_from('<Q', s.lk, o)[0] - s.va
            if 0 <= v < s.end: out.add(v)
        for i, w in enumerate(s.w):
            imm = sx((w >> 5 & 0x7ffff) << 2 | w >> 29 & 3, 21); rd = w & 31
            if w & 0x9f000000 == 0x10000000: out.add(i*4 + imm)
            elif w & 0x9f000000 == 0x90000000:
                page = (i*4 & ~0xfff) + (imm << 12)
                for x in s.w[i + 1:i + 9]:
                    if x & 0xff800000 == 0x91000000 and x >> 5 & 31 == rd: out.add(page + ((x >> 10 & 0xfff) << (12 if x >> 22 & 1 else 0)))
        return {a for a in out if 0 <= a < s.end and a % 4 == 0}

    def owner(s, a): return s.entries[bisect.bisect_right(s.entries, a) - 1]
    def after(s, a): i = bisect.bisect_right(s.entries, a); return s.entries[i] if i < len(s.entries) else s.end

    def find_burners(s):
        out = set()
        for i, w in enumerate(s.w):
            if w & 0x1f800000 != 0x12800000: continue                                    # movn / movz / movk
            half = w >> 5 & 0xffff; regs = {w & 31}; stop = s.after(i*4)//4
            if half == s.key >> 16 and any(x & 0x1f800000 == 0x12800000 and x >> 5 & 0xffff == s.key & 0xffff for x in s.w[max(0, i - 12):i + 12]): out.add(s.owner(i*4))
            if half != s.io >> 16: continue
            for x in s.w[i + 1:stop]:
                if x & 0x3f800000 == 0x11000000 and x >> 5 & 31 in regs and x & 31 != 31: regs.add(x & 31)            # add / sub rd, rn, #imm: the same block
                elif x & 0x7fe0ffe0 == 0x2a0003e0 and x >> 16 & 31 in regs: regs.add(x & 31)                           # mov
                elif is_store(x) in regs: out.add(s.owner(i*4)); break
                elif x & 0x1f800000 == 0x12800000 and x & 31 in regs and x >> 29 & 3 == 2: regs.discard(x & 31)       # movz: another value from here on
        return out

    def wrappers(s):
        """burners + functions that only set an argument and jump to one"""
        fam, more = set(s.burners), True
        while more:
            more = False
            for e in s.entries:
                for a in range(e, min(e + 16, s.end), 4):
                    k, t = s.br[a//4]
                    if k is None and not is_ret(s.w[a//4]) and not is_br(s.w[a//4]): continue
                    if k == 'b' and t in fam and e not in fam: fam.add(e); more = True
                    break
        return fam

    def follow(s):
        seen, todo = set(), [0] + list(range(0x800, 0x2000, 0x80)) + sorted(s.taken)
        while todo:
            a = todo.pop()
            while 0 <= a < s.end and a not in seen:
                seen.add(a); w = s.w[a//4]; k, t = s.br[a//4]
                if k: todo.append(t)
                if k == 'b' or is_ret(w): break
                if is_br(w): todo += range(a + 4, s.after(a), 4); break                  # a jump table: the rest of the function may run
                a += 4
        return seen

    def live(s):
        """[(call site, burner, calling function)]: calls of a burner that can still run; a burner whose address is used counts as called"""
        out = [(i*4, t, s.owner(i*4)) for i, (k, t) in enumerate(s.br) if k and t in s.family and i*4 in s.reached and s.owner(i*4) not in s.family]
        return out + [(f, f, f) for f in sorted(s.family & s.taken)]

def parts(img):
    """{name: (code, address it runs at, end of its code)} of the two programs; address and end come from their own start code"""
    out, p = {}, 0
    while p + 0x200 <= len(img) and struct.unpack_from('<I', img, p)[0] == 0x58881688:
        n = struct.unpack_from('<I', img, p + 4)[0]; name = bytes(img[p + 8:p + 40]).split(b'\0')[0].decode('latin1'); code = bytes(img[p + 0x200:p + 0x200 + n])
        if name in ('lk', 'bl2_ext'):
            va, end = struct.unpack_from('<Q', code, 0x2c8)[0], struct.unpack_from('<Q', code, 0x2d8)[0]
            assert va >> 48 == 0xffff and 0x1000 < end - va <= n, 'start code of %s not understood (%#x, %#x)' % (name, va, end)
            out[name] = code, va, end - va
        p += 0x200 + (n + 15)//16*16
    return out

def check(img, D, out=print):
    """list of problems (empty = no unknown way to burn a fuse)"""
    io, key = getattr(D, 'EFUSE_IO', 0x11c10000), getattr(D, 'EFUSE_KEY', 0x6b32970a); ok, none = getattr(D, 'FUSE_CHECKED', {}), getattr(D, 'FUSE_NONE', {})
    bad, P = [], parts(img)
    if 'lk' not in P: return ['no lk part in this file']
    for name, (code, va, end) in P.items():
        f = Fuses(code, va, end, io, key)
        if not f.burners:
            if name not in none: bad.append('%s: no eFuse burner found (block %#x, key %#x). Other addresses on this chip? If there really is none: FUSE_NONE = {"%s": "how you checked"}' % (name, io, key, name))
            continue
        out('%s: eFuse burner at %s' % (name, ', '.join('%#x' % b for b in sorted(f.burners))))
        L = f.live()
        for a, t, e in L:
            if (name, a) in ok: out('  %#x: checked: %s' % (a, ok[name, a]))
            else: bad.append('%s: %#x (in the function at %#x) can still reach the eFuse burner %#x' % (name, a, e, t))
        if not L: out('  nothing that runs reaches it')
    return bad

if __name__ == '__main__':
    if os.environ.get('MORPHEUS_DEVICE'): import device as D
    else: D = None
    bad = check(open(sys.argv[1], 'rb').read(), D)
    print('\n'.join('  OPEN: ' + b for b in bad) or 'no unknown way to burn a fuse'); sys.exit(1 if bad else 0)

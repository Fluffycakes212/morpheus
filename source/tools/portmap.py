#!/usr/bin/env python3
# Start a port: find the addresses of the X6833B's device file in another phone's Fenrir lk and write a draft device.py.
#   python3 tools/portmap.py REF_LK NEW_LK NAME [--out FILE]     REF_LK = the X6833B Fenrir lk; default FILE: build/devices/NAME/device.py
# The draft does not build: it holds DRAFT = ... until a person has checked every line marked CHECK, NOT FOUND or BY HAND (docs/PORTING.md).
# Code: the instructions around an address are compared without their branch / page numbers; sure = almost all the same and no second place like it.
# Data: the places that use it are found in the new lk and asked which address they use there; sure = two or more of them agree and none objects.
import ast, hashlib, os, re, struct, sys
import numpy as np
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM

def body(path):
    d = open(path, 'rb').read()
    size = struct.unpack_from('<I', d, 4)[0]
    return d[0x200:0x200 + size]

def mask(w):
    w = w.astype(np.uint32).copy()
    op = w & 0xfc000000
    m = (op == 0x14000000) | (op == 0x94000000)                    # b / bl
    w[m] &= 0xfc000000
    m = (w & 0x9f000000) == 0x90000000                               # adrp
    w[m] &= 0x9f00001f
    m = (w & 0x9f000000) == 0x10000000                               # adr
    w[m] &= 0x9f00001f
    m = ((w & 0xff000010) == 0x54000000) | ((w & 0x7e000000) == 0x34000000)   # b.cond / cbz / cbnz
    w[m] &= 0xff00001f
    m = (w & 0x7e000000) == 0x36000000                               # tbz / tbnz
    w[m] &= 0xfff8001f
    m = (w & 0x3b000000) == 0x18000000                               # ldr literal
    w[m] &= 0xff00001f
    m = (w & 0xff800000) == 0x91000000                               # add x, x, #imm (adrp lo12)
    w[m] &= 0xffc003ff
    return w

class Port:
    def __init__(self, ref, tgt, text_end_ref=None, text_end_tgt=None):
        self.r, self.t = body(ref), body(tgt)
        er = text_end_ref or len(self.r) // 4 * 4
        et = text_end_tgt or len(self.t) // 4 * 4
        self.rw = mask(np.frombuffer(self.r[:er], '<u4'))
        self.tw = mask(np.frombuffer(self.t[:et], '<u4'))
        self.md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)

    def map_code(self, addr, before=8, after=24):
        """Return (target addr, score, second best) for code at addr."""
        i = addr // 4; lo = max(0, i - before); pat = self.rw[lo:i + after]
        n = len(pat); tw = self.tw
        L = len(tw) - n
        score = np.zeros(L + 1, np.int32)
        for k in range(n):
            score += (tw[k:k + L + 1] == pat[k])
        best = int(score.argmax()); s1 = int(score[best])
        score[max(0, best - 4):best + 5] = 0
        s2 = int(score.max())
        return (best + (i - lo)) * 4, s1 / n, s2 / n

    def refs(self, data):
        """Places in the reference that use this data address (adrp + add / load / store)."""
        if not hasattr(self, 'reftab'):
            self.reftab, w = {}, np.frombuffer(self.r[:self.te_r], '<u4').tolist()
            for i, x in enumerate(w):
                if x & 0x9f000000 != 0x90000000: continue
                imm = (x >> 5 & 0x7ffff) << 2 | x >> 29 & 3; page = (i*4 & ~0xfff) + ((imm - (1 << 21) if imm >> 20 else imm) << 12)
                for k, y in enumerate(w[i + 1:i + 8]):
                    if y >> 5 & 31 != x & 31: continue
                    if y & 0xffc00000 == 0x91000000: off = y >> 10 & 0xfff
                    elif y & 0x3b000000 == 0x39000000: off = (y >> 10 & 0xfff) << (y >> 30)
                    else: continue
                    self.reftab.setdefault(page + off, []).append((i + 1 + k)*4)
        return self.reftab.get(data, [])

    def text_end(self, img):
        return getattr(self, 'te_r' if img is self.r else 'te_t')

    def decode_at(self, site):
        """In target: the data address the insn at site computes (walk back to its adrp)."""
        ins = next(self.md.disasm(self.t[site:site + 4], site))
        ops = ins.op_str
        for back in range(1, 8):
            p = site - 4 * back
            a = next(self.md.disasm(self.t[p:p + 4], p))
            if a.mnemonic != 'adrp': continue
            reg, pg = a.op_str.split(', ')[0], int(a.op_str.split(', #')[1], 16)
            if ins.mnemonic == 'add' and ops.split(', ')[1] == reg: return pg + int(ops.split('#')[1], 16)
            if f'[{reg}, #' in ops: return pg + int(ops.split(f'[{reg}, #')[1].split(']')[0], 16)
            if f'[{reg}]' in ops: return pg
        return None

    def map_data(self, data, maxrefs=6):
        """Return (target data addr, votes, total) via the reference's code refs."""
        votes, self.against = {}, 0
        sites = self.refs(data)[:maxrefs]
        for s in sites:
            t, sc, s2 = self.map_code(s, 12, 12)
            if sc < 0.85 or s2 > sc - 0.1: continue
            v = self.decode_at(t)
            if v is not None: votes[v] = votes.get(v, 0) + 1
        if not votes: return None, 0, len(sites)
        v = max(votes, key=votes.get)
        self.against = sum(votes.values()) - votes[v]
        return v, votes[v], len(sites)


# ---------------- the draft ----------------
BY_HAND = {'NAME', 'MODEL', 'SOC', 'SCREEN_W', 'SCREEN_H', 'LK_ARENA_SIZE', 'V6_CAVE', 'V6_CAVE_END', 'V6_END', 'FONT10', 'CAVE2_END', 'FBB_CODE', 'FETCH_HOOK', 'FETCH_CODE',
           'FETCH_CODE_END', 'MORPHEUS_A', 'MORPHEUS_B', 'MORPHEUS_C', 'MORPHEUS_D', 'MORPHEUS_D3', 'MORPHEUS_E', 'MORPHEUS_D_STORAGE_END', 'FREESPACE', 'FREESPACE_STUB', 'SD_CODE',
           'SD_RODATA', 'VB_CODE', 'VB_NAMES', 'IO_PAGES', 'SD_CARD_DETECT', 'FUSE_CHECKED', 'OVL_OFF', 'OVL_VA', 'OVL_MAX'}
CHIP = {'CRASH_REASON_MASK', 'USB_QCR2', 'SD_CMD2_ORIG', 'OEM_ENTRIES'}      # not addresses in lk: the X6833B's value, to be compared

class Draft:
    def __init__(self, ref, new, name):
        here = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, os.path.join(here, '..', 'build'))
        import fusecheck
        self.name, self.img = name, open(new, 'rb').read(); self.src = open(os.path.join(here, '..', 'build', 'devices', 'x6833b', 'device.py')).read()
        (_, va, end), (_, rva, rend) = fusecheck.parts(self.img)['lk'], fusecheck.parts(open(ref, 'rb').read())['lk']
        assert hashlib.sha256(open(ref, 'rb').read()).hexdigest().startswith('b36e49a8'), 'the first file is not the X6833B Fenrir lk'
        self.P = Port(ref, new, rend, end); self.P.te_r, self.P.te_t, self.va, self.rend, self.end = rend, end, va, rend, end
        self.fuses, self.open, self.values = fusecheck.check(self.img, None, lambda *a: 0), 0, {}

    def find(self, v):
        """(address or None, sure, note)"""
        if v < self.rend:
            t, a, b = self.P.map_code(v); sure = a >= 0.96 and a - b >= 0.15
            return t, sure, 'match %.2f, next best %.2f' % (a, b)
        t, a, b = self.P.map_data(v)
        return t, a >= 2 and not self.P.against, 'no use of it found again' if t is None else '%d of %d uses agree%s' % (a, b, ', %d say something else' % self.P.against if self.P.against else '')

    def value(self, key, v):
        t, sure, note = self.find(v); self.values[key] = t, sure
        if not sure: self.open += 1
        return ('%#x' % t if t is not None else 'None'), ('ok' if sure else 'CHECK' if t is not None else 'NOT FOUND') + ': ' + note

    def text(self):
        L, lines = [], self.src.split('\n'); body = ast.parse(self.src).body; n = struct.unpack_from('<I', self.img, 4)[0]; pad = (n + 15)//16*16
        h = hashlib.sha256(self.img[0x200:0x200 + pad]).digest(); at = self.img.find(h)
        known = {'LK_OFF': '0x200', 'LK_SIZE': '%#x' % n, 'VA': '%#x' % self.va, 'TEXT_END': '%#x' % self.end, 'BASE_SHA': '"%s"' % hashlib.sha256(self.img).hexdigest()[:8]}
        for d in body:
            if not isinstance(d, ast.Assign): continue
            names = [x.id for t in d.targets for x in (t.elts if isinstance(t, ast.Tuple) else [t])]; com = re.search(r'\s#\s?(.*)$', lines[d.end_lineno - 1]); com = ' | ' + com.group(1) if com else ''
            vals = d.value.elts if isinstance(d.value, ast.Tuple) and len(names) > 1 else [d.value]
            if names[0] == 'LK_SYMS':
                src = '\n'.join(lines[d.lineno - 1:d.end_lineno]); notes = []
                for kw in d.value.keywords:
                    for c in ast.walk(kw.value):
                        if isinstance(c, ast.Constant) and isinstance(c.value, int) and c.value >= 0x1000:
                            v, note = self.value('sym:' + kw.arg, c.value); src = src.replace('%s=%#x' % (kw.arg, c.value), '%s=%s' % (kw.arg, v)); notes.append('#   %s = %s  %s' % (kw.arg, v, note))
                L += ['', '# addresses that are only in LK_SYMS:'] + notes + [src]; continue
            if names[0] == 'CERT2_MIN':
                if at < 0: self.open += 1
                L.append('CERT2_MIN, CERT2_MAX = ' + ('%#x, %#x   # ok: the hash of lk is at file %#x' % (at - 0x40, at + 0x60, at) if at >= 0 else 'None, None   # NOT FOUND: hash of the lk body')); continue
            if names[0] in ('NAME', 'SD_ON', 'IN_V6') or names[0].startswith('IN_'):
                if names[0] == 'NAME': L.append('NAME = "%s"' % self.name)
                elif names[0] == 'SD_ON': L.append('SD_ON = None                   # SD card support stays off until board.h is checked on this phone; then write here how it was checked')
                elif names[0] == 'IN_V6': L.append('IN_V6 = BASE_SHA')
                else: L.append('%s = %s' % (names[0], '{}' if isinstance(d.value, ast.Dict) else '""') + '   # filled while building (docs/PORTING.md "Build")')
                continue
            if names[0] in known: L.append('%s = %s   # ok: read from the file%s' % (names[0], known[names[0]], com)); continue
            if names[0] in BY_HAND:
                self.open += 1
                if names[0] == 'FUSE_CHECKED': L += ['# still able to burn a fuse in this lk (block each one, or name it here with the reason why it may stay):'] + ['#   ' + f for f in self.fuses] + ['FUSE_CHECKED = {}   # BY HAND']; continue
                L.append('%s = %s   # BY HAND%s' % (', '.join(names), ', '.join(['None']*len(names)), com)); continue
            out, notes = [], []
            for k, v in zip(names, vals):
                v = ast.literal_eval(v)
                if k in CHIP: self.open += 1; out.append('%#x' % v if v > 99 else str(v)); notes.append('CHECK: copied from the X6833B')
                else: v, note = self.value(k, v); out.append(v); notes.append(note)
            L.append('%s = %s   # %s%s' % (', '.join(names), ', '.join(out), '; '.join(notes), com))
        head = ['# Morpheus device file: %s. DRAFT written by tools/portmap.py from the X6833B\'s addresses. NOT CHECKED BY A PERSON YET.' % self.name,
                '# A wrong address can brick the phone. Look at every line, first at CHECK / NOT FOUND / BY HAND. "ok" = the tool is sure, still look at the hook sites.',
                'DRAFT = "%d entries to check or fill in"      # take this line out when everything is checked: nothing builds before' % self.open, '']
        return '\n'.join(head + L) + '\n'

if __name__ == '__main__':
    a = sys.argv[1:]; out = a.pop(a.index('--out') + 1) if '--out' in a else None; a = [x for x in a if x != '--out']
    if len(a) != 3 or not re.fullmatch(r'[a-z0-9_]+', a[2]): sys.exit('usage: portmap.py REF_LK NEW_LK NAME [--out FILE]      NAME: small letters, digits, _')
    out = out or os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'build', 'devices', a[2], 'device.py')
    if os.path.exists(out): sys.exit('%s exists already: not overwritten' % out)
    d = Draft(*a); t = d.text(); os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True); open(out, 'w').write(t)
    ok = sum(s for _, s in d.values.values()); print('%s\n  %d addresses found for sure, %d to check or fill in' % (os.path.relpath(out), ok, d.open))
    print('  ways to burn a fuse in this lk: %d (they are listed in the file)' % len(d.fuses))

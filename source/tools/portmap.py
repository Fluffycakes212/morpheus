# Map lk addresses from the reference lk (x6833b Fenrir) into another lk build of the same source.
# Code addresses: masked-instruction window match (branch/adrp/literal immediates ignored), unique best hit.
# Data addresses: find adrp+add/ldr/str refs in the reference, map each ref site, decode the same ref in the target.
# Usage: python -I tools/portmap.py REF_LK TARGET_LK   (prints a table; import map_code/map_data for scripts)
import sys, struct, numpy as np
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

    def refs(self, data, img, start=0x1000, end=None):
        """Code sites in img that compute data (adrp+add / adrp+ldr/str off)."""
        end = end or self.text_end(img)
        out = []
        code = list(self.md.disasm(img[start:end], start))
        for k, ins in enumerate(code):
            if ins.mnemonic != 'adrp': continue
            reg, pg = ins.op_str.split(', ')[0], int(ins.op_str.split(', #')[1], 16)
            for j in code[k + 1:k + 8]:
                ops = j.op_str
                if j.mnemonic == 'add' and ops.split(', ')[1:2] == [reg] and '#' in ops:
                    if pg + int(ops.split('#')[1], 16) == data: out.append(j.address)
                elif f'[{reg}, #' in ops:
                    off = int(ops.split(f'[{reg}, #')[1].split(']')[0], 16)
                    if pg + off == data: out.append(j.address)
                elif f'[{reg}]' in ops and pg == data: out.append(j.address)
        return out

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
        votes = {}
        sites = self.refs(data, self.r)[:maxrefs]
        for s in sites:
            t, sc, s2 = self.map_code(s, 12, 12)
            if sc < 0.85 or s2 > sc - 0.1: continue
            v = self.decode_at(t)
            if v is not None: votes[v] = votes.get(v, 0) + 1
        if not votes: return None, 0, len(sites)
        v = max(votes, key=votes.get)
        return v, votes[v], len(sites)

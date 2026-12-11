# Usage: .venv/bin/python -I tools/deadscan.py base/x6833b-fenrir.bin   (static reachability scan; see LK_INTERNALS "Dead code")
# Dead-code scan of the stock Fenrir lk: function = bl target or prologue start; referenced if any bl/b/adr/adrp+add
# points into it, or an 8-byte runtime VA / 4-byte offset in the image points at its start.
import struct, sys, bisect
from capstone import *
from capstone.arm64 import *
d=open(sys.argv[1],'rb').read()[0x200:0x200+0xe0ec8]
TEXT=0x8d000; VA=0xffff000050f00000
md=Cs(CS_ARCH_ARM64, CS_MODE_ARM); md.detail=False
ins=[]
off=0
while off<TEXT:
    got=False
    for i in md.disasm(d[off:TEXT],off):
        ins.append(i); got=True; off=i.address+4
    if off<TEXT: off+=4   # skip undecodable word
starts=set(); refs={}   # target -> list of from
def ref(t,f):
    refs.setdefault(t,[]).append(f)
adrp={}
for i in ins:
    m=i.mnemonic; o=i.op_str
    if m in('bl','b') or m.startswith('b.') or m in('cbz','cbnz','tbz','tbnz'):
        t=o.split('#')[-1]
        try: t=int(t,16)
        except: continue
        ref(t,i.address)
        if m=='bl': starts.add(t)
    elif m=='adr':
        ref(int(o.split('#')[-1],16),i.address)
    elif m=='adrp':
        adrp[o.split(',')[0]]=int(o.split('#')[-1],16)
    elif m=='add' and o.count(',')==2 and '#' in o:
        r=o.split(', ')
        if r[1] in adrp:
            try: ref(adrp[r[1]]+int(r[2][1:],16), i.address)
            except: pass
    if m=='stp' and o.startswith('x29, x30, [sp, #-'): starts.add(i.address)
    if m=='sub' and o.startswith('sp, sp, #') : pass
# data pointers
for a in range(0,len(d)-7,4):
    v=struct.unpack('<Q',d[a:a+8])[0]
    if VA<=v<VA+TEXT: ref(v-VA, -a)
# function boundaries: start .. next start
S=sorted(s for s in starts if s<TEXT)
def fend(k): return S[k+1] if k+1<len(S) else TEXT
# a start referenced only from inside itself (recursion/loops) still dead
dead=[]
for k,s in enumerate(S):
    e=fend(k)
    rs=[f for f in refs.get(s,[]) if not (s<=f<e)]
    # any ref into the body from outside (tail-call into middle / jump tables)?
    inner=any((s<t<e) and any(not(s<=f<e) for f in fr) for t,fr in [(t,refs[t]) for t in range(s+4,e,4) if t in refs])
    if not rs and not inner: dead.append((s,e))
# merge adjacent dead functions
tot=sum(e-s for s,e in dead)
print("functions:",len(S),"unreferenced:",len(dead),"bytes:",tot)
big=sorted(dead,key=lambda x:x[0]-x[1])[:25]
for s,e in big: print(hex(s),hex(e),e-s)
pro=[s for s in S if s not in refs]
print("starts with no refs at all:", len(pro), [hex(x) for x in pro[:10]])
import collections
kinds=collections.Counter()
for s in S:
    fr=refs.get(s,[])
    kinds['data' if fr and all(f<0 for f in fr) else 'code' if fr else 'none']+=1
print(kinds)
print()
idx={s:k for k,s in enumerate(S)}
for s in pro:
    e=fend(idx[s])
    pre=[hex(t) for t in (s-4,s-8,s-12) if t in refs]
    inner=[(hex(t),[hex(f) for f in refs[t] if not(s<=f<e)][:3]) for t in range(s+4,e,4) if t in refs and any(not(s<=f<e) for f in refs[t])]
    # first 3 instructions
    first=[f"{i.mnemonic} {i.op_str}" for i in md.disasm(d[s-8:s+8], s-8)]
    print(hex(s), e-s, 'B', 'pre-refs', pre, 'outside-into', inner[:3], '|', ' ; '.join(first))
print()
H={'oem p2u':0x5f70,'oem dump_pllk_log':0x5ff8,'oem printk-ratelimit':0x6098,'oem usb2jtag':0x612c,'oem off-mode-charge':0x6204,
   'oem get_socid':0x6298,'oem get_key':0x683c,'oem set_enckey':0x6868,'oem tran_skip_confirm_key':0x695c,
   'flashing unlock':0x6988,'flashing lock':0x6c20,'flashing get_unlock_ability':0x6e78,'oem cdms':0x4ccdc}
allstarts=sorted(set(S)|set(H.values()))
for n,s in H.items():
    e=allstarts[allstarts.index(s)+1]
    ext=[]
    for t in range(s,e,4):
        for f in refs.get(t,[]):
            if not (s<=f<e): ext.append((hex(t), hex(f) if f>=0 else 'data@%#x'%-f))
    # does the function call out? (fine) ; last instruction
    last=[f"{i.mnemonic} {i.op_str}" for i in md.disasm(d[e-4:e],e-4)]
    print(f"{n:30s} {s:#7x}..{e:#7x} {e-s:4d} B  refs from outside: {ext}  last: {last}")

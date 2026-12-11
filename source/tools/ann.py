# Annotated disassembly (resolves adrp+add string refs). Usage: python -I ann.py <hex addr> <count>
import sys,re; sys.path.insert(0,__import__('os').path.dirname(__import__('os').path.abspath(__file__))); from lkdis import *
a=int(sys.argv[1],16); n=int(sys.argv[2])
regs={}
for i in md.disasm(lk[a:a+4*n],a):
    o=i.op_str.split(', '); note=''
    if i.mnemonic=='adrp': regs[o[0]]=int(o[1][1:],16)
    elif i.mnemonic=='add' and len(o)==3 and o[1] in regs and o[2].startswith('#'):
        v=regs[o[1]]+int(o[2][1:],16); regs[o[0]]=v
        if 0x8c000<=v<0xc0000:
            try:
                t=s(v)
                if len(t)>=2 and t.isprintable(): note='  "%s"'%t[:70]
            except: pass
    print("%6x: %-8s %s%s"%(i.address,i.mnemonic,i.op_str,note))

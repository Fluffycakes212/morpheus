# Find code that references the given addresses (adrp+add / adr). Usage: python -I xref.py <hex addr>...
import sys; sys.path.insert(0,__import__('os').path.dirname(__import__('os').path.abspath(__file__))); from lkdis import *
code=list(md.disasm(lk[0x1000:0x8c000],0x1000))
import bisect
targets=[int(x,16) for x in sys.argv[1:]]
for k,i in enumerate(code):
    if i.mnemonic=='adrp':
        o=i.op_str.split(', '); pg=int(o[1][1:],16)
        for j in code[k+1:k+6]:
            oo=j.op_str.split(', ')
            if j.mnemonic=='add' and len(oo)==3 and oo[1]==o[0] and oo[2].startswith('#'):
                a=pg+int(oo[2][1:],16)
                if a in targets: print(hex(a),'@',hex(j.address))
    elif i.mnemonic=='adr':
        a=int(i.op_str.split(', ')[1][1:],16)
        if a in targets: print(hex(a),'@',hex(i.address))

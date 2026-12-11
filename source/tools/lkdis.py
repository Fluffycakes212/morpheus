# lk disassembly helper. Usage: python -I lkdis.py <hex addr> <count>   (LK_IMAGE=<file> to use another image)
import sys, capstone, re
import os
img=open(os.environ.get('LK_IMAGE', os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','base','x6833b-fenrir.bin')),'rb').read(); lk=img[0x200:0x200+0xe0ec8]
md=capstone.Cs(capstone.CS_ARCH_ARM64,capstone.CS_MODE_ARM)
def dis(a,n):
    for i in md.disasm(lk[a:a+4*n],a): print("%6x: %-8s %s"%(i.address,i.mnemonic,i.op_str))
def s(a):
    e=lk.index(b'\0',a); return lk[a:e].decode('latin1')
if __name__=='__main__':
    dis(int(sys.argv[1],16),int(sys.argv[2]))

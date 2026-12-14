import struct,sys
def symbols(path):
    d=open(path,'rb').read()
    assert d[4]==1  # 32-bit
    shoff=struct.unpack_from('<I',d,0x20)[0]; shentsize,shnum,shstrndx=struct.unpack_from('<HHH',d,0x2E)
    secs=[struct.unpack_from('<IIIIIIIIII',d,shoff+i*shentsize) for i in range(shnum)]
    out={}
    for s in secs:
        if s[1] in (2,11):  # SYMTAB, DYNSYM
            strtab=secs[s[6]]; so=strtab[4]
            for i in range(s[5]//16):
                nm,val,size,info,oth,shn=struct.unpack_from('<IIIBBH',d,s[4]+i*16)
                if not nm: continue
                e=d.index(b'\0',so+nm); out[d[so+nm:e].decode()]=(val,size)
    return out
if __name__=='__main__':
    syms=symbols(sys.argv[1])
    for k,(v,sz) in syms.items():
        if any(p in k for p in sys.argv[2:]): print(hex(v),sz,k)

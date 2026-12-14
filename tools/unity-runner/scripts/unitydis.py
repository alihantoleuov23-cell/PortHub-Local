import struct,sys,capstone
from elfsym import symbols
U=sys.argv[1]; lib=U+'/Variations/mono/Release/Libs/armeabi-v7a/libunity.so'; sym=U+'/Variations/mono/Release/Symbols/armeabi-v7a/libunity.sym.so'
d=open(lib,'rb').read()
phoff=struct.unpack_from('<I',d,0x1C)[0]; phnum=struct.unpack_from('<H',d,0x2C)[0]
segs=[struct.unpack_from('<IIIIIIII',d,phoff+i*32) for i in range(phnum)]
def off(va):
    for t,o,v,p,fs,ms,fl,al in segs:
        if t==1 and v<=va<v+fs: return o+va-v
syms=symbols(sym); byaddr={}
for k,(v,s) in syms.items(): byaddr.setdefault(v&~1,k)
def dis(name_or_addr,size=None,thumb=None):
    if isinstance(name_or_addr,str):
        v,s=[(v,s) for k,(v,s) in syms.items() if k==name_or_addr][0]
    else: v,s=name_or_addr,size
    th = bool(v&1) if thumb is None else thumb
    md=capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB if th else capstone.CS_MODE_ARM)
    a=v&~1; code=d[off(a):off(a)+(size or s)]
    for i in md.disasm(code,a):
        c=''
        if i.mnemonic in ('bl','blx','b') and i.op_str.startswith('#'):
            t=int(i.op_str[1:],16); c='  ; '+byaddr.get(t,'')
        print(f'{i.address:08x}: {i.mnemonic:8} {i.op_str}{c}')
for n in sys.argv[2:]: print('==',n); dis(n)

import struct,sys
from elfsym import symbols
U=sys.argv[1]; d=open(U+'/Variations/mono/Release/Libs/armeabi-v7a/libunity.so','rb').read()
phoff=struct.unpack_from('<I',d,0x1C)[0]; phnum=struct.unpack_from('<H',d,0x2C)[0]
segs=[struct.unpack_from('<IIIIIIII',d,phoff+i*32) for i in range(phnum)]
print([(hex(o),hex(v),hex(fs)) for t,o,v,p,fs,ms,fl,al in segs if t==1])
def va2off(va):
    for t,o,v,p,fs,ms,fl,al in segs:
        if t==1 and v<=va<v+fs: return o+va-v
def off2va(of):
    for t,o,v,p,fs,ms,fl,al in segs:
        if t==1 and o<=of<o+fs: return v+of-o
syms=symbols(U+'/Variations/mono/Release/Symbols/armeabi-v7a/libunity.sym.so')
funcs=sorted((v&~1,s,k) for k,(v,s) in syms.items() if s>0)
import bisect
def fn(a):
    i=bisect.bisect([f[0] for f in funcs],a)-1
    return funcs[i][2] if i>=0 and a<funcs[i][0]+funcs[i][1] else '?'
for tgt_off in [int(x,16) for x in sys.argv[2:]]:
    tgt=off2va(tgt_off)
    text_end=0xf00000
    for p in range(0,text_end,4):
        w=struct.unpack_from('<I',d,p)[0]
        L=(tgt-w-8)&0xffffffff
        pv=off2va(p)
        if pv is None or not (pv-4096<=L<pv): continue
        lo=va2off(L)
        if lo is None: continue
        ins=struct.unpack_from('<I',d,lo)[0]
        if (ins & 0x0FFF0FF0)==0x008F0000 or (ins&0x0FFF0FF0)==0x0080000F:
            print(hex(tgt), 'used at', hex(L), fn(L))

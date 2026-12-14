import struct,sys,bisect
from elfsym import symbols
U=sys.argv[1]; d=open(U+'/Variations/mono/Release/Libs/armeabi-v7a/libunity.so','rb').read()
s=symbols(U+'/Variations/mono/Release/Symbols/armeabi-v7a/libunity.sym.so')
f=sorted((v&~1,z,k) for k,(v,z) in s.items() if z>0); a=[x[0] for x in f]
def fn(x):
    i=bisect.bisect(a,x)-1
    return f[i][2][:110] if i>=0 and x<f[i][0]+f[i][1] else '?'
names=sys.argv[2:]
targets={(v&~1):k for k,(v,z) in s.items() if any(n in k for n in names)}
for p in range(0,0xf00000,4):
    w=struct.unpack_from('<I',d,p)[0]
    if (w>>24)&0xf in (0xb,0xa) and (w>>28)!=0xf:
        off=w&0xffffff
        if off&0x800000: off-=0x1000000
        t=p+8+off*4
        if t in targets: print(hex(p), 'b' if (w>>24)&0xf==0xa else 'bl', targets[t][:60], '<-', fn(p))
# also look for function pointers stored as data (vtables etc.)
for p in range(0,len(d)-4,4):
    w=struct.unpack_from('<I',d,p)[0]
    if (w&~1) in targets and w>0x1000: print('ptr at',hex(p),'->',targets[w&~1][:60])

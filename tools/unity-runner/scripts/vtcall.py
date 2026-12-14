# finds "ldr rX,[rY,#OFF]" (ARM, immediate) in the .text range and names the containing function
import struct,sys
sys.path.insert(0,'.')
from elfsym import symbols
U=sys.argv[1]; off=int(sys.argv[2],16)
lib=U+'/Variations/mono/Release/Libs/armeabi-v7a/libunity.so'; sym=U+'/Variations/mono/Release/Symbols/armeabi-v7a/libunity.sym.so'
d=open(lib,'rb').read()
funcs=sorted((v,sz,k) for k,(v,sz) in symbols(sym).items() if sz>0 and v>0)
import bisect
starts=[f[0] for f in funcs]
for a in range(0x50000,0xe00000,4):
    w=struct.unpack_from('<I',d,a)[0]
    # LDR imm, P=1,U=1,W=0, B=0, L=1: cond 0101 1001 ...
    if (w & 0x0ff00000)==0x05900000 and (w&0xfff)==off:
        i=bisect.bisect_right(starts,a)-1
        f=funcs[i] if i>=0 and a<funcs[i][0]+funcs[i][1] else None
        print(hex(a), f[2] if f else '?')

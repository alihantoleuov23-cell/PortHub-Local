import struct,sys
d=open(sys.argv[1],'rb').read()
phoff=struct.unpack_from('<I',d,0x1C)[0]; phnum=struct.unpack_from('<H',d,0x2C)[0]
segs=[struct.unpack_from('<IIIIIIII',d,phoff+i*32) for i in range(phnum)]
def off(va):
    for t,o,v,p,fs,ms,fl,al in segs:
        if t==1 and v<=va<v+fs: return o+va-v
W=lambda va: struct.unpack_from('<I',d,off(va))[0]
def lit(ldr_addr):  # ldr Rm,[pc,#imm] (cond=E, U bit)
    ins=W(ldr_addr); imm=ins&0xfff; up=(ins>>23)&1
    return W(ldr_addr+8+(imm if up else -imm)), (ins>>12)&15
# global from InitializeGfxDevice: 0x4f9b54 ldr r2,[pc,#..]; 0x4f9b5c ldr r0,[pc,r2]
val,_=lit(0x4f9b54); G=(0x4f9b5c+8+val)&0xffffffff
print('global',hex(G))
text=[s for s in segs if s[0]==1 and s[6]&1][0]
t,o,v,p,fs,ms,fl,al=text
hits=[]
for a in range(v, v+fs, 4):
    ins=struct.unpack_from('<I',d,o+a-v)[0]
    if ins>>28!=0xE: continue
    # LDR/STR Rt,[PC,Rm] register offset, no shift: cond 011 P U 0 W L 1111 Rt 00000000 Rm  (P=1,U=1,W=0)
    if (ins & 0x0FFF0FF0)==0x079F0000 or (ins & 0x0FFF0FF0)==0x078F0000:
        rm=ins&15; L=(ins>>20)&1
        for back in range(4,64,4):
            pins=struct.unpack_from('<I',d,o+a-back-v)[0]
            if (pins & 0x0F7F0000)==0x051F0000 and ((pins>>12)&15)==rm:
                lv,_=lit(a-back)
                if (a+8+lv)&0xffffffff==G: hits.append((a,'LDR' if L else 'STR',(ins>>12)&15))
                break
for h in hits: print(hex(h[0]),h[1],'r%d'%h[2])

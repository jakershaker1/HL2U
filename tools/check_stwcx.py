#!/usr/bin/env python3
"""Lists the stwcx. instructions of a linked image that have no dcbst right
before them (Espresso erratum, engine_port/platform/wiiu/espresso_stwcx.s).

    python tools/check_stwcx.py build/engine_port/hl2u.elf

Exit 1 if any is in our own code. The few in the toolchain's prebuilt
libstdc++ (exception classes, set_terminate) are listed but allowed.
"""
import re,subprocess,sys,struct,collections,bisect
B='C:/devkitPro/devkitPPC/bin/powerpc-eabi-'; E=sys.argv[1]
sec=[]
for l in subprocess.run([B+'readelf','-SW',E],capture_output=True,text=True).stdout.split('\n'):
    m=re.match(r'\s*\[\s*\d+\] (\S+)\s+PROGBITS\s+(\w+) (\w+) (\w+) \w+\s+(\S*X\S*)',l)
    if m: sec.append((m[1],int(m[2],16),int(m[3],16),int(m[4],16)))
sy=[]
for l in subprocess.run([B+'nm','-Cn',E],capture_output=True,text=True).stdout.split('\n'):
    p=l.split(' ',2)
    if len(p)==3 and p[1] in 'tTwWVu': sy.append((int(p[0],16),p[2]))
ad=[a for a,_ in sy]; f=open(E,'rb'); C=collections.Counter(); tot=bad=0
for n,va,off,sz in sec:
    f.seek(off); d=f.read(sz); w=struct.unpack('>%dI'%(len(d)//4),d[:len(d)//4*4]); print(n,hex(va),sz)
    for i,x in enumerate(w):
        if x>>26==31 and x&0x7ff==(150<<1|1):
            tot+=1
            if not any(y>>26==31 and (y>>1)&0x3ff==54 for y in w[max(0,i-3):i]):
                bad+=1; C[sy[bisect.bisect_right(ad,va+i*4)-1][1][:110]]+=1
print('stwcx.',tot,'unprotected',bad)
for k,v in C.most_common(): print(v,k)
sys.exit(1 if any(not re.match(r'std::|__gxx_',k) for k in C) else 0)

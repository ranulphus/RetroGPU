#!/usr/bin/env python3
"""pngdiff.py A.PNG B.PNG [TOL]: how many pixels of two frames of the same size (8-bit paletted or RGB(A) PNGs, as
the engine saves them) differ by more than TOL (default 0) in any channel, the share in parentheses, the largest
difference and the mean. Standard library only."""
import sys, zlib, struct
def load(p):
    d=open(p,'rb').read(); i=8; idat=b''; pal=None
    while i < len(d):
        n,t=struct.unpack('>I4s',d[i:i+8]); c=d[i+8:i+8+n]
        if t==b'IHDR': w,h,bd,ct=struct.unpack('>IIBB',c[:10])
        if t==b'PLTE': pal=c
        if t==b'IDAT': idat+=c
        i+=12+n
    raw=zlib.decompress(idat); bpp={2:3,6:4,3:1,0:1}[ct]; stride=w*bpp
    out=bytearray(); prev=bytearray(stride); p=0
    for y in range(h):
        f=raw[p]; line=bytearray(raw[p+1:p+1+stride]); p+=1+stride
        for x in range(stride):
            a=line[x-bpp] if x>=bpp else 0; b=prev[x]; c=prev[x-bpp] if x>=bpp else 0
            if f==1: line[x]=(line[x]+a)&255
            elif f==2: line[x]=(line[x]+b)&255
            elif f==3: line[x]=(line[x]+((a+b)>>1))&255
            elif f==4:
                pa=abs(b-c); pb=abs(a-c); pc=abs(a+b-2*c)
                pr=a if pa<=pb and pa<=pc else (b if pb<=pc else c)
                line[x]=(line[x]+pr)&255
        out+=line; prev=line
    rgb=bytearray()
    if ct==3:
        for v in out: rgb+=pal[v*3:v*3+3]
    else:
        for k in range(0,len(out),bpp): rgb+=out[k:k+3]
    return w,h,rgb
tol=int(sys.argv[3]) if len(sys.argv) > 3 else 0
w1,h1,a=load(sys.argv[1]); w2,h2,b=load(sys.argv[2])
assert (w1,h1)==(w2,h2), ((w1,h1),(w2,h2))
diffpx=0; mx=0; tot=0
for i in range(0,len(a),3):
    d=max(abs(a[i]-b[i]),abs(a[i+1]-b[i+1]),abs(a[i+2]-b[i+2]))
    if d > tol: diffpx+=1
    mx=max(mx,d); tot+=d
print("%dx%d: %d of %d pixels differ by more than %d (%.2f%%), max %d, mean %.3f"
      % (w1,h1,diffpx,w1*h1,tol,100.0*diffpx/(w1*h1),mx,tot/(w1*h1)))

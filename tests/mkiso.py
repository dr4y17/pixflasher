
import struct, sys, os
S=2048
def both16(v): return struct.pack('<H',v)+struct.pack('>H',v)
def both32(v): return struct.pack('<I',v)+struct.pack('>I',v)
def dt(): return bytes(7)
def rec(name, lba, size, isdir):
    n = name if isinstance(name,bytes) else name.encode()
    l = 33+len(n); l += l&1
    return bytes([l,0])+both32(lba)+both32(size)+dt()+bytes([2 if isdir else 0,0,0])+both16(1)+bytes([len(n)])+n+(b'\0' if (33+len(n))&1 else b'')
def build(tree, out, label):

    dirs=[]
    q=[(tree,[],0)]
    while q:
        node,path,parent=q.pop(0)
        idx=len(dirs); dirs.append([path,node,parent,0])
        for k in sorted(node):
            if isinstance(node[k],dict): q.append((node[k], path+[k], idx))
    lba=20
    for d in dirs: d[3]=lba; lba+=1
    files=[]
    for d in dirs:
        for k in sorted(d[1]):
            v=d[1][k]
            if not isinstance(v,dict): files.append((d,k,v,lba)); lba+=(len(v)+S-1)//S or 1
    total=lba
    img=bytearray(total*S)
    def dirlba(node):
        for d in dirs:
            if d[1] is node: return d[3]

    for i,d in enumerate(dirs):
        par=dirs[d[2]]
        b=rec(b'\0',d[3],S,1)+rec(b'\1',par[3],S,1)
        for k in sorted(d[1]):
            v=d[1][k]
            if isinstance(v,dict): b+=rec(k.upper(),dirlba(v),S,1)
            else:
                f=[x for x in files if x[0] is d and x[1]==k][0]
                b+=rec(k.upper()+';1',f[3],len(v),0)
        img[d[3]*S:d[3]*S+len(b)]=b
    for d,k,v,l in files: img[l*S:l*S+len(v)]=v

    def pt(big):
        b=b''
        for i,d in enumerate(dirs):
            n=(d[0][-1].upper().encode() if d[0] else b'\0')
            b+=bytes([len(n),0])+(struct.pack('>I' if big else '<I',d[3]))+(struct.pack('>H' if big else '<H',d[2]+1))+n+(b'\0' if len(n)&1 else b'')
        return b
    ptl=pt(0); img[18*S:18*S+len(ptl)]=ptl; img[19*S:19*S+len(ptl)]=pt(1)
    p=bytearray(S); p[0]=1; p[1:6]=b'CD001'; p[6]=1
    p[8:40]=b' '*32; p[40:72]=label.ljust(32).encode()
    p[80:88]=both32(total); p[120:124]=both16(1); p[124:128]=both16(1); p[128:132]=both16(S)
    p[132:140]=both32(len(ptl)); p[140:144]=struct.pack('<I',18); p[148:152]=struct.pack('>I',19)
    p[156:190]=rec(b'\0',dirs[0][3],S,1)
    for o in (190,318,446,574,702,739,776): p[o:o+(128 if o<702 else 37)]=b' '*(128 if o<702 else 37)
    for o in (813,830,847,864): p[o:o+17]=b'0'*16+b'\0'
    p[881]=1
    img[16*S:17*S]=p
    t=bytearray(S); t[0]=255; t[1:6]=b'CD001'; t[6]=1; img[17*S:18*S]=t
    open(out,'wb').write(img)
rnd=os.urandom
tree={'EFI':{'BOOT':{'BOOTX64.EFI':rnd(300000)}},'SOURCES':{'BOOT.WIM':rnd(9_000_000),'INSTALL.ESD':rnd(30_000_000)},'README.TXT':b'pixflash test iso\r\n'*100,'SETUP.EXE':rnd(500000)}
build(tree, sys.argv[1], 'PIXTEST_ISO')

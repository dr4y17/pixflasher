import os, sys, struct, gzip, lzma, zipfile, hashlib, subprocess
out = sys.argv[1]
os.makedirs(out, exist_ok=True)
here = os.path.dirname(os.path.abspath(__file__))
mbr = bytearray(os.urandom(512))
mbr[446:462] = bytes([0x80, 0, 0, 0, 0x0C, 0, 0, 0]) + struct.pack('<II', 2048, (160 << 20) // 512 - 2048)
mbr[510], mbr[511] = 0x55, 0xAA
body = b''.join(os.urandom(1 << 20) if i % 3 == 0 else bytes(1 << 20) for i in range(160))
img = bytes(mbr) + body[512:]
p = lambda n: os.path.join(out, n)
open(p('t.img'), 'wb').write(img)
open(p('t.img.xz'), 'wb').write(lzma.compress(img, preset=3))
open(p('t.img.gz'), 'wb').write(gzip.compress(img, 3))
with zipfile.ZipFile(p('t.zip'), 'w', zipfile.ZIP_DEFLATED, compresslevel=3) as z:
    z.writestr('t.img', img)
open(p('t.sha'), 'w').write(hashlib.sha256(img).hexdigest())
open(p('big.img.xz'), 'wb').write(lzma.compress(bytes(700 << 20), preset=1))
subprocess.check_call([sys.executable, os.path.join(here, 'mkiso.py'), p('win.iso')])

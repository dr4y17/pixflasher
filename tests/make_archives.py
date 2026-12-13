import os, sys, gzip, lzma, zipfile, random
out = sys.argv[1]
os.makedirs(out, exist_ok=True)
random.seed(7)
parts = []
for i in range(60):
    k = random.randint(0, 3)
    if k == 0:
        parts.append(os.urandom(random.randint(1000, 300000)))
    elif k == 1:
        parts.append(b'\0' * random.randint(1000, 3000000))
    else:
        words = ['alpha', 'beta', 'gamma', 'disk', 'image', 'x' * random.randint(1, 40)]
        parts.append(' '.join(random.choice(words) for _ in range(random.randint(100, 50000))).encode())
d = b''.join(parts)
def w(name, data):
    open(os.path.join(out, name), 'wb').write(data)
w('ref.bin', d)
w('plain.gz', gzip.compress(d, 6))
w('multi.gz', gzip.compress(d[:1000000], 1) + gzip.compress(d[1000000:], 9))
w('p6.xz', lzma.compress(d, preset=6))
w('p9e.xz', lzma.compress(d, check=lzma.CHECK_CRC32, preset=9 | lzma.PRESET_EXTREME))
w('concat.xz', lzma.compress(d[:5000000]) + lzma.compress(d[5000000:], check=lzma.CHECK_NONE))
w('lclppb.xz', lzma.compress(d, filters=[{"id": lzma.FILTER_LZMA2, "preset": 6, "lc": 0, "lp": 2, "pb": 0}]))
with zipfile.ZipFile(os.path.join(out, 'deflate.zip'), 'w', zipfile.ZIP_DEFLATED) as z:
    z.writestr('readme.txt', 'hi')
    z.writestr('sub/disk.img', d)
with zipfile.ZipFile(os.path.join(out, 'stored.zip'), 'w', zipfile.ZIP_STORED) as z:
    z.writestr('a.raw', d)
x = bytearray(open(os.path.join(out, 'p6.xz'), 'rb').read()); x[200000] ^= 0x55; w('bad_crc.xz', bytes(x))
g = bytearray(open(os.path.join(out, 'plain.gz'), 'rb').read()); g[200000] ^= 0x55; w('bad_crc.gz', bytes(g))
w('truncated.xz', open(os.path.join(out, 'p6.xz'), 'rb').read()[:100000])

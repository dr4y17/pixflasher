import gzip, lzma, zipfile, random, sys, os
out = sys.argv[1]
os.makedirs(out, exist_ok=True)
random.seed(7)
d = bytearray()
while len(d) < 60000:
    d += random.choice([b"ABCD" * random.randint(1, 30), bytes(random.getrandbits(8) for _ in range(random.randint(1, 40))), b"\0" * random.randint(1, 300)])
d = bytes(d[:60000])
def w(name, data): open(os.path.join(out, name), 'wb').write(data)
w('a.gz', gzip.compress(d, 9))
w('b.gz', gzip.compress(d[:30000], 1) + gzip.compress(d[30000:], 6))
w('c.xz', lzma.compress(d, preset=6))
w('d.xz', lzma.compress(d, preset=9 | lzma.PRESET_EXTREME, check=lzma.CHECK_CRC64))
w('e.xz', lzma.compress(d, filters=[{'id': lzma.FILTER_LZMA2, 'lc': 1, 'lp': 2, 'pb': 0}], check=lzma.CHECK_CRC32))
w('f.xz', lzma.compress(d[:20000]) + lzma.compress(d[20000:]))
w('n.xz', lzma.compress(d, check=lzma.CHECK_NONE))
for name, comp in (('g.zip', zipfile.ZIP_DEFLATED), ('h.zip', zipfile.ZIP_STORED)):
    with zipfile.ZipFile(os.path.join(out, name), 'w', comp) as z:
        z.writestr('disk.img', d)

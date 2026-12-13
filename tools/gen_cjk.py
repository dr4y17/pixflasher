#!/usr/bin/env python3
\
\

import sys, glob, os
from PIL import Image, ImageDraw, ImageFont
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
def is_cjk(ch):
    o = ord(ch)
    return 0x2E80 <= o <= 0x9FFF or 0xFF00 <= o <= 0xFFEF or 0x3000 <= o <= 0x303F
chars = set()
for f in glob.glob(os.path.join(root, 'src', '*.c')):
    chars |= {c for c in open(f, encoding='utf-8').read() if is_cjk(c)}
chars = sorted(chars)
def raster(path, size):
    f = ImageFont.truetype(path, size); a, d = f.getmetrics()
    out = []
    for ch in chars:
        im = Image.new('1', (size, a + d), 0); dr = ImageDraw.Draw(im); dr.fontmode = '1'
        dr.text((0, a), ch, font=f, fill=1, anchor='ls')
        rows = [sum(1 << (size - 1 - x) for x in range(size) if im.getpixel((x, y))) for y in range(size)]
        out.append((ord(ch), rows))
    return out
g12 = raster(sys.argv[1], 12); g8 = raster(sys.argv[2], 8)
with open(os.path.join(root, 'src', 'cjk.inc'), 'w', encoding='utf-8') as o:
    o.write('static const struct { uint16_t c; uint16_t r[12]; } CJK12[] = {\n')
    for c, r in g12: o.write('{0x%04X,{%s}},\n' % (c, ','.join('0x%03X' % v for v in r)))
    o.write('};\nstatic const struct { uint16_t c; uint8_t r[8]; } CJK8[] = {\n')
    for c, r in g8: o.write('{0x%04X,{%s}},\n' % (c, ','.join('0x%02X' % v for v in r)))
    o.write('};\n')
print(len(chars), 'glyphs')

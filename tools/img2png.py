import struct, sys
from PIL import Image
def load(p):
    b = open(p, 'rb').read()
    w, h = struct.unpack_from('<II', b, 8)
    palsz = struct.unpack_from('<I', b, 0x1C)[0]
    pal = [tuple(b[0x20+i*4:0x24+i*4]) for i in range(palsz // 4)]
    # PS2 CLUT CSM1 swizzle: swap bits 3 and 4 of the index
    sw = lambda i: (i & 0xE7) | ((i & 0x08) << 1) | ((i & 0x10) >> 1)
    px = b[0x20 + palsz:0x20 + palsz + w*h]
    im = Image.new('RGBA', (w, h))
    im.putdata([(lambda c: (c[0], c[1], c[2], min(255, c[3]*2)))(pal[sw(v)]) for v in px])
    return im
out = sys.argv[1]
ims = [load(p) for p in sys.argv[2:]]
W = max(i.width for i in ims); H = sum(i.height + 8 for i in ims)
sheet = Image.new('RGBA', (W, H), (60, 60, 60, 255)); y = 0
for i in ims:
    sheet.alpha_composite(i, (0, y)); y += i.height + 8
sheet = sheet.resize((W*2, H*2), Image.NEAREST); sheet.save(out); print('saved', out, sheet.size)

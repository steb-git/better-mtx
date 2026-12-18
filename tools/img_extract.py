"""Convert the game's 2D sprites (data\\images\\**\\*Zimg, .img) to PNG, keeping the folder layout.

  img_extract.py <game data\\images folder> <output folder>

Header (little endian): u32 version (2), u32 ?, u32 width, u32 height (texture, power of two), u32 format
(0x13 = 8-bit paletted), u32 ?, u16 used width, u16 used height (+0x18), u32 palette bytes (+0x1C: 64 = 16
colours, 1024 = 256, 0 = direct colour), then the palette (BGRA) and the pixels, one byte per pixel.
Paletted pixels are in the Xbox swizzled (Morton / Z-order) layout over the full power-of-two texture (other
sizes, and all 32-bit images, are plain rows), stored bottom-up, and only the used width x height (top left once
flipped) is the image. Palettes are in plain index order. Output is trimmed to the non-transparent area.
"""
import os
import struct
import sys

from PIL import Image


def morton_table(w, h):
    """Index into the swizzled data for every (x, y), row by row."""
    def m(x, y):
        o = bit = 0
        sx = sy = 1
        while sx < w or sy < h:
            if sx < w:
                if x & sx:
                    o |= 1 << bit
                bit += 1
                sx <<= 1
            if sy < h:
                if y & sy:
                    o |= 1 << bit
                bit += 1
                sy <<= 1
        return o
    return [m(x, y) for y in range(h) for x in range(w)]


_tables = {}


def bgra(c):
    """Colours are stored blue, green, red, alpha (Direct3D order)."""
    return (c[2], c[1], c[0], c[3])


def dxt1(data, w, h):
    """Decode DXT1 blocks (Xbox textures are swizzle-free when compressed)."""
    im = Image.new('RGBA', (w, h))
    p = im.load()
    def c565(v): return ((v >> 11 & 31) * 255 // 31, (v >> 5 & 63) * 255 // 63, (v & 31) * 255 // 31, 255)
    k = 0
    for by in range(0, h, 4):
        for bx in range(0, w, 4):
            a, b2, bits = struct.unpack_from('<HHI', data, k)
            k += 8
            c0, c1 = c565(a), c565(b2)
            if a > b2:
                cs = [c0, c1, tuple((2 * x + y) // 3 for x, y in zip(c0, c1)), tuple((x + 2 * y) // 3 for x, y in zip(c0, c1))]
            else:
                cs = [c0, c1, tuple((x + y) // 2 for x, y in zip(c0, c1)), (0, 0, 0, 0)]
            for i in range(16):
                p[bx + i % 4, by + i // 4] = cs[bits >> (2 * i) & 3]
    return im


def convert(path):
    b = open(path, 'rb').read()
    if len(b) < 0x20:
        return None
    if path.lower().endswith('.tga'):
        return Image.open(path).convert('RGBA')
    if b[:4] == b'XPR0':   # Xbox resource: the dashboard save icons, 64x64 DXT1 after a 2 KB header
        hdr = struct.unpack_from('<I', b, 8)[0]
        return dxt1(b[hdr:], 64, 64) if len(b) - hdr >= 2048 else None
    w, h = struct.unpack_from('<II', b, 8)
    palsz = struct.unpack_from('<I', b, 0x1C)[0]
    uw, uh = struct.unpack_from('<HH', b, 0x18)
    if not (0 < w <= 8192 and 0 < h <= 8192):
        return None
    pot = not (w & (w - 1) or h & (h - 1))
    # power-of-two textures are swizzled; other sizes (a few logos) are plain rows
    t = (_tables.get((w, h)) or _tables.setdefault((w, h), morton_table(w, h))) if pot else range(w * h)
    base = 0x20 + palsz
    if palsz in (64, 1024):
        n = palsz // 4
        pal = [bgra(b[0x20 + i * 4:0x24 + i * 4]) for i in range(n)]
        px = b[base:base + w * h]
        if len(px) < w * h:
            return None
        data = [pal[px[i] % n] for i in t]
    elif palsz == 0 and len(b) - 0x20 >= w * h * 4:
        px = b[0x20:0x20 + w * h * 4]
        # 32-bit power-of-two textures are usually swizzled, but some (SeriesFR_GhostTown) are plain rows and no
        # header field tells them apart: decode both ways and keep the smoother picture
        def decode(order): return [bgra(px[i * 4:i * 4 + 4]) for i in order]
        def roughness(d): return sum(abs(d[i][k] - d[i + 1][k]) for i in range(0, len(d) - 1, 3) for k in range(3))
        data = decode(range(w * h))
        if pot:
            sw = decode(t)
            if roughness(sw) < roughness(data):
                data = sw
        if not any(c[3] for c in data):   # no alpha channel: opaque
            data = [c[:3] + (255,) for c in data]
    else:
        return None
    im = Image.new('RGBA', (w, h))
    im.putdata(data)
    im = im.transpose(Image.FLIP_TOP_BOTTOM)   # stored bottom-up
    if 0 < uw <= w and 0 < uh <= h:
        im = im.crop((0, 0, uw, uh))   # the rest of the texture is padding
    box = im.getchannel('A').getbbox()
    return im.crop(box) if box else im


def main():
    src, dst = sys.argv[1], sys.argv[2]
    ok = bad = 0
    for root, _, files in os.walk(src):
        for f in files:
            p = os.path.join(root, f)
            name = f[:-4] if f.endswith('Zimg') else f
            try:
                im = convert(p)
            except Exception:
                im = None
            if im is None:
                bad += 1
                print('skipped', os.path.relpath(p, src))
                continue
            out_dir = os.path.join(dst, os.path.relpath(root, src))
            os.makedirs(out_dir, exist_ok=True)
            im.save(os.path.join(out_dir, name + '.png'))
            ok += 1
    print('converted', ok, 'skipped', bad)


if __name__ == '__main__':
    main()

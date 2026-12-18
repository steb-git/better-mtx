"""Brighten MTX menu palette colours in place.

Scans a compiled QB file for  <name> = [ r g b a ]  global assignments whose
name matches --prefix, and scales r,g,b by --factor (PS2 colour scale: 128 = full),
clamping at 128. Alpha is untouched. Token sizes don't change, so the patch is in place.
"""
import argparse
import struct
import sys

sys.path.insert(0, __import__('os').path.dirname(__file__))
from qbdis import collect_names  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('src')
    ap.add_argument('dst')
    ap.add_argument('--factor', type=float, default=1.33)
    ap.add_argument('--prefix', default='motox_menu_')
    a = ap.parse_args()
    b = bytearray(open(a.src, 'rb').read())
    names = collect_names(b)
    i = 0
    n = 0
    while True:
        i = b.find(b'\x07\x05\x17', i)
        if i < 0:
            break
        crc_at = i - 4
        if crc_at < 1 or b[crc_at - 1] != 0x16:
            i += 1; continue
        name = names.get(struct.unpack_from('<I', b, crc_at)[0], '')
        p = i + 2
        vals, offs = [], []
        while b[p] == 0x17 and len(vals) < 5:
            offs.append(p + 1); vals.append(struct.unpack_from('<i', b, p + 1)[0]); p += 5
        if name.startswith(a.prefix) and len(vals) == 4 and b[p] == 0x06:
            new = [min(128, round(v * a.factor)) for v in vals[:3]] + [vals[3]]
            for o, v in zip(offs, new):
                struct.pack_into('<i', b, o, v)
            print(f'{name:40} {vals} -> {new}')
            n += 1
        i = p
    open(a.dst, 'wb').write(b)
    print(f'patched {n} colours')


if __name__ == '__main__':
    main()

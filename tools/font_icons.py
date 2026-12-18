"""Cut the game's font sheets (data\\fonts\\**\\*.img: button prompts, HUD, PDA / laptop and menu fonts) into one
PNG per glyph.

  font_icons.py <game folder> <output folder>

The sheets are single strips with the glyphs left to right in the font's character order; glyphs are split at
fully transparent columns and named from the .fnt.xbx character codes in data\\pre\\fonts.pre (button fonts get
their button names). Uses img_extract.convert for the sheets.
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(__file__))
import img_extract  # noqa: E402
import thpre  # noqa: E402

BUTTONS = {
    'ButtonsPs2': ['Triangle', 'Square', 'Circle', 'Cross', 'DpadDown', 'DpadRight', 'DpadLeft', 'DpadUp', 'Select',
                   'Start', 'DpadDownLeft', 'DpadUpLeft', 'DpadUpRight', 'DpadDownRight', 'L1', 'R1', 'L2', 'R2'],
    'ButtonsXbox': ['Y', 'X', 'B', 'A', 'DpadDown', 'DpadRight', 'DpadLeft', 'DpadUp', 'Start', 'Back',
                    'DpadDownLeft', 'DpadUpLeft', 'DpadUpRight', 'DpadDownRight', 'LeftTrigger', 'RightTrigger',
                    'White', 'Black'],
}


def font_codes(game):
    """font name -> list of character codes, from fonts.pre."""
    pre = None
    for n in ('fontsZpre', 'fonts.pre'):
        p = os.path.join(game, 'data', 'pre', n)
        if os.path.exists(p):
            pre = p
    out = {}
    if not pre:
        return out
    _, entries = thpre.read_pre(pre)
    for e in entries:
        name = e['name'].split('\\')[-1]
        if not name.endswith('.fnt.xbx'):
            continue
        d = e['data']
        n = struct.unpack_from('<I', d, 4)[0]
        out[name[:-8]] = [struct.unpack_from('<hH', d, 16 + 4 * i)[1] for i in range(n)]
    return out


def split_columns(im):
    a = im.getchannel('A')
    w, h = im.size
    px = a.load()
    used = [any(px[x, y] > 8 for y in range(h)) for x in range(w)]
    parts, start = [], None
    for x, u in enumerate(used + [False]):
        if u and start is None:
            start = x
        elif not u and start is not None:
            parts.append((start, x))
            start = None
    return parts


def label(font, i, code):
    names = BUTTONS.get(font)
    if names and i < len(names):
        return names[i]
    if 0x21 <= code < 0x7F and chr(code).isalnum():
        return chr(code)
    return f'{code:04X}'


def main():
    game, dst = sys.argv[1], sys.argv[2]
    codes = font_codes(game)
    src = os.path.join(game, 'data', 'fonts')
    for root, _, files in os.walk(src):
        for f in files:
            if not (f.endswith('Zimg') or f.endswith('.img')):
                continue
            font = f[:-4]
            if font.endswith('.') or font.endswith('Z'):
                font = font[:-1]
            im = img_extract.convert(os.path.join(root, f))
            if im is None:
                print('skipped', f)
                continue
            key = im.getpixel((0, 0))
            if key[3] == 255:   # opaque sheet: its corner colour is the background
                im.putdata([(0, 0, 0, 0) if p[:3] == key[:3] else p for p in list(im.getdata())])
            parts = split_columns(im)
            cl = codes.get(font, [])
            out = os.path.join(dst, font)
            os.makedirs(out, exist_ok=True)
            im.save(os.path.join(out, '_sheet.png'))
            # the strip starts with the font's default glyph, then one glyph per character in the font's order
            named = len(parts) == len(cl) + 1
            if named:
                parts = parts[1:]
            for i, (x0, x1) in enumerate(parts):
                g = im.crop((x0, 0, x1, im.height))
                box = g.getchannel('A').getbbox()
                if box:
                    g = g.crop(box)
                name = label(font, i, cl[i]) if named else 'glyph'
                g.save(os.path.join(out, f'{i:03d}_{name}.png'))
            note = '' if named else ' (glyph count differs from the font: numbered only)'
            print(f'{font}: {len(parts)} glyphs{note}')


if __name__ == '__main__':
    main()

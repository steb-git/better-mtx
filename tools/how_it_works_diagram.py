"""'How it works' diagram drawn with MTX Mototrax's own fonts and button sprites.

  how_it_works_diagram.py <fonts folder> <background screenshot> <out.png>

<fonts folder> is the output of tools/font_icons.py run on your own game (it needs MenuTitle, MotoX_Selection,
Main, MainSmall, ButtonsXbox and ButtonsPs2). No game files are stored in this repository.
"""
import math
import os
import sys

from PIL import Image, ImageDraw, ImageFilter

FONTS, BG, OUT = sys.argv[1], sys.argv[2], sys.argv[3]
S = 2                                  # supersampling
W, H = 1800, 1076

YELLOW = (255, 226, 0)
ORANGE = (232, 104, 30)
WHITE = (245, 245, 245)
GREY = (226, 226, 226)
EDGE = (176, 176, 176)
DARK = (22, 22, 24)


def sc(v):
    if isinstance(v[0], (tuple, list)):
        return [tuple(int(round(c * S)) for c in p) for p in v]
    return [int(round(x * S)) for x in v]


# --- the game's fonts -----------------------------------------------------------------------------------
def split_columns(im):
    px = im.getchannel('A').load()
    w, h = im.size
    used = [any(px[x, y] > 8 for y in range(h)) for x in range(w)]
    parts, start = [], None
    for x, u in enumerate(used + [False]):
        if u and start is None:
            start = x
        elif not u and start is not None:
            parts.append((start, x))
            start = None
    return parts


class SpriteFont:
    """Glyphs cut from the sheet at full height, so they keep their place on the line."""

    def __init__(self, name, recolour=None, tracking=1, space=0.28):
        d = os.path.join(FONTS, name)
        sheet = Image.open(os.path.join(d, '_sheet.png')).convert('RGBA')
        if recolour:
            sheet = recolour(sheet)
        names = sorted(f for f in os.listdir(d) if f[:3].isdigit())
        parts = split_columns(sheet)[1:]          # the strip starts with the default glyph
        self.h = sheet.height
        self.glyphs = {}
        self.ink = {}
        for f, (x0, x1) in zip(names, parts):
            label = f[4:-4]
            ch = label if len(label) == 1 else chr(int(label, 16))
            g = sheet.crop((x0, 0, x1, sheet.height))
            self.glyphs[ch] = g
            # advance by the solid part of the glyph, not its faint glow
            px = g.getchannel('A').load()
            cols = [x for x in range(g.width) if any(px[x, y] > 150 for y in range(g.height))]
            self.ink[ch] = (cols[0], cols[-1] + 1) if cols else (0, g.width)
        self.tracking, self.space = tracking, space


def key_white(im):
    """MainSmall is a green fill with a red outline key: green -> white, red -> black."""
    r, g, b, a = im.split()
    return Image.merge('RGBA', (g, g, g, a))


def green_to_white(im):
    """MenuTitle is a black fill inside a green key outline: make it a white fill with a dark outline."""
    r, g, b, a = im.split()
    inv = g.point(lambda v: 255 - v)
    out = g.point(lambda v: 40 if v > 128 else 0)
    fill = Image.merge('RGBA', (inv, inv, inv, a))
    return Image.composite(Image.merge('RGBA', (out, out, out, a)), fill, g.point(lambda v: 255 if v > 128 else 0))


TITLE = SpriteFont('MenuTitle', green_to_white, tracking=-3, space=0.3)
SELECT = SpriteFont('MotoX_Selection', tracking=-2, space=0.3)
MAIN = SpriteFont('Main', tracking=-2, space=0.32)
SMALL = SpriteFont('MainSmall', key_white, tracking=-2, space=0.3)   # the footer / button-hint font
for _f in (TITLE, SELECT):                       # < and > are drawn as brackets in these fonts
    for _a, _b in (('(', '<'), (')', '>')):
        _f.glyphs[_a], _f.ink[_a] = _f.glyphs[_b], _f.ink[_b]
ICONS = {}
for pad in ('ButtonsXbox', 'ButtonsPs2'):
    for f in os.listdir(os.path.join(FONTS, pad)):
        if f[:3].isdigit():
            ICONS[f[4:-4]] = Image.open(os.path.join(FONTS, pad, f)).convert('RGBA')


def game_arrow(h):
    """The yellow option arrow, as an inline glyph."""
    im = Image.new('RGBA', (int(h * 0.62), h))
    dd = ImageDraw.Draw(im)
    w = im.width
    dd.polygon([(2, h * 0.2), (w - 2, h * 0.5), (2, h * 0.8)], fill=(0, 0, 0, 220))
    dd.polygon([(5, h * 0.29), (w - 8, h * 0.5), (5, h * 0.71)], fill=YELLOW)
    return im


def tokens(text):
    """Plain characters, {Icon} button sprites and the > arrow."""
    out, i = [], 0
    while i < len(text):
        if text[i] == '{':
            j = text.index('}', i)
            out.append(('icon', text[i + 1:j]))
            i = j + 1
        else:
            out.append(('ch', text[i]))
            i += 1
    return out


def render(text, font, height, tint=None, shear=0.0, shadow=True):
    """Text as an RGBA image `height` px tall (canvas pixels)."""
    k = height / font.h
    pieces, x = [], 0
    for kind, v in tokens(text):
        if kind == 'icon':
            g = ICONS[v]
            ih = int(height * 0.78)
            g = g.resize((max(1, int(g.width * ih / g.height)), ih), Image.LANCZOS)
            pieces.append((x, (height - ih) // 2, g, False))
            x += g.width + int(4 * k)
            continue
        if v == ' ':
            x += int(font.h * font.space * k)
            continue
        if v == '>':
            g = game_arrow(int(height * 0.8))
            pieces.append((x + int(2 * k), int(height * 0.12), g, False))
            x += g.width + int(5 * k)
            continue
        src = font if v in font.glyphs else (SMALL if font in (MAIN, SMALL) and v in SMALL.glyphs else None)
        if src is None:
            print('no glyph for', repr(v), 'in', text)
            continue
        g, (l, r) = src.glyphs[v], src.ink[v]
        g = g.resize((max(1, int(g.width * k)), height), Image.LANCZOS)
        pieces.append((x - int(l * k), 0, g, True))
        x += int((r - l) * k) + int(font.tracking * k)
    pad = int(height * 0.5)
    im = Image.new('RGBA', (x + 2 * pad, height + 2 * pad))
    for px, py, g, tintable in pieces:
        if tint and tintable:
            r, gg, b, a = g.split()
            g = Image.merge('RGBA', (r.point(lambda v: v * tint[0] // 255), gg.point(lambda v: v * tint[1] // 255),
                                     b.point(lambda v: v * tint[2] // 255), a))
        im.alpha_composite(g, (px + pad, py + pad))
    if shear:
        im = im.transform(im.size, Image.AFFINE, (1, shear, -shear * im.height / 2, 0, 1, 0), Image.BICUBIC)
    if shadow:
        sh = Image.new('RGBA', im.size, (0, 0, 0, 0))
        sh.putalpha(im.getchannel('A').point(lambda v: min(255, v * 2)))
        sh = sh.filter(ImageFilter.GaussianBlur(height * 0.06))
        base = Image.new('RGBA', im.size)
        base.alpha_composite(sh, (int(height * 0.05), int(height * 0.07)))
        base.alpha_composite(im)
        im = base
    return im, pad


def put(xy, text, font, size, tint=None, shear=0.0, anchor='l'):
    """Place text with its top-left (anchor 'l') or centre (anchor 'm') at xy, canvas units before scaling."""
    im, pad = render(text, font, int(size * S), tint, shear)
    x, y = sc(xy)
    if anchor == 'm':
        x -= im.width // 2
        y -= im.height // 2
    else:
        x -= pad
        y -= pad
    canvas.alpha_composite(im, (max(0, x), max(0, y)))
    return (im.width - 2 * pad) / S


def width(text, font, size):
    im, pad = render(text, font, int(size * S), shadow=False)
    return (im.width - 2 * pad) / S


# --- background: the game's stadium, blurred and darkened, with the menu scanlines -------------------------
canvas = Image.new('RGBA', (W * S, H * S))
bg = Image.open(BG).convert('RGB')
bw, bh = bg.size
scale = max(W * S / bw, H * S / bh)
bg = bg.resize((int(bw * scale) + 1, int(bh * scale) + 1), Image.LANCZOS).crop((0, 0, W * S, H * S))
bg = bg.filter(ImageFilter.GaussianBlur(10 * S))
bg = Image.blend(bg, Image.new('RGB', bg.size, (10, 10, 12)), 0.55)
canvas.paste(bg)
d = ImageDraw.Draw(canvas, 'RGBA')
d.polygon(sc([(1330, 0), (1395, 0), (1095, H), (1030, H)]), fill=(232, 104, 30, 70))
d.polygon(sc([(1395, 0), (1800, 0), (1800, H), (1095, H)]), fill=(255, 255, 255, 18))
for y in range(0, H * S, 4 * S):
    d.rectangle([0, y, W * S, y + S], fill=(0, 0, 0, 40))


def stripe_texture(lo, hi, period=10):
    """The ramped stripes inside the game's menu boxes: dark, rising to a light line, every ~10 px."""
    p = period * S
    col = Image.new('RGB', (1, p))
    for t in range(p):
        tri = 1 - abs(2 * t / p - 1)
        v = int(lo + (hi - lo) * tri ** 2)
        col.putpixel((0, t), (v, v, v + 2))
    return col.resize((W * S, p)).crop((0, 0, W * S, p))


BOX_STRIPES = stripe_texture(16, 84)      # value boxes, as sampled from the Display page
PANEL_STRIPES = stripe_texture(12, 50)    # the big boxes: same look, a little quieter


def striped(pts, texture, alpha):
    """Fill a polygon with see-through stripes (lined up across the whole picture, like the game's)."""
    box = sc(pts)
    xs, ys = [p[0] for p in box], [p[1] for p in box]
    x0, y0, x1, y1 = min(xs), min(ys), max(xs) + 1, max(ys) + 1
    mask = Image.new('L', (x1 - x0, y1 - y0))
    ImageDraw.Draw(mask).polygon([(x - x0, y - y0) for x, y in box], fill=alpha)
    tile = Image.new('RGB', (x1 - x0, y1 - y0))
    p = texture.height
    for ty in range(-(y0 % p), y1 - y0, p):
        tile.paste(texture.crop((x0, 0, x1, p)), (0, ty))
    canvas.paste(tile, (x0, y0), mask)


def hexagon(cx, cy, r, fill=(205, 205, 205)):
    for rr, col in ((r, (0, 0, 0, 200)), (r - 3, fill)):
        d.polygon(sc([(cx + rr * math.cos(math.radians(a)), cy + rr * math.sin(math.radians(a)))
                      for a in range(0, 360, 60)]), fill=col)
    hl = [(cx + (r - 8) * math.cos(math.radians(a)), cy + (r - 8) * math.sin(math.radians(a))) for a in (180, 240, 300)]
    d.line(sc(hl), fill=(255, 255, 255, 170), width=2 * S)


def panel(x0, y0, x1, y1, cut=34, title=None, num=None):
    """Trick Book style box: cut corners, striped dark fill, grey bevel, orange tabs."""
    pts = [(x0, y0), (x1 - cut, y0), (x1, y0 + cut), (x1, y1), (x0 + cut, y1), (x0, y1 - cut)]
    striped(pts, PANEL_STRIPES, 215)
    d.line(sc(pts + [pts[0]]), fill=EDGE + (255,), width=4 * S, joint='curve')
    d.line(sc([(x0 + 4, y0 + 4), (x1 - cut - 2, y0 + 4)]), fill=(90, 90, 90, 255), width=2 * S)
    d.rectangle(sc([x0 + 14, y0 - 3, x0 + 70, y0 + 3]), fill=ORANGE)
    d.rectangle(sc([x0 + 80, y0 - 3, x0 + 104, y0 + 3]), fill=ORANGE)
    if title:
        tx = x0 + 28
        if num:
            hexagon(tx + 18, y0 + 46, 22, YELLOW)
            put((tx + 18, y0 + 46), num, TITLE, 30, anchor='m')
            tx += 54
        put((tx, y0 + 26), title, TITLE, 40, shear=-0.18)


def chip(x, y, text, hot=False, h=46, slant=12, size=30):
    w = width(text, MAIN, size) + 40
    pts = [(x + slant, y), (x + w + slant, y), (x + w, y + h), (x, y + h)]
    striped(pts, BOX_STRIPES, 225)
    d.line(sc(pts + [pts[0]]), fill=(YELLOW if hot else (205, 205, 205)) + (255,), width=3 * S)
    d.line(sc([(x + slant + 10, y + 1), (x + slant + 46, y + 1)]), fill=ORANGE, width=3 * S)    # orange tabs
    d.line(sc([(x + slant + 52, y + 1), (x + slant + 64, y + 1)]), fill=ORANGE, width=3 * S)
    put((x + slant / 2 + w / 2, y + h / 2 + 2), text, MAIN, size, tint=YELLOW if hot else None, anchor='m')
    return x + w + slant


def arrow(x, y, h=46, gap=14):
    cy = y + h / 2
    x0 = x + gap
    d.polygon(sc([(x0, cy - 13), (x0 + 20, cy), (x0, cy + 13)]), fill=(0, 0, 0, 200))
    d.polygon(sc([(x0 + 2, cy - 9), (x0 + 16, cy), (x0 + 2, cy + 9)]), fill=YELLOW)
    return x0 + 20 + gap


def flow(x, y, items, hot_last=True, size=30, h=46):
    for i, t in enumerate(items):
        x = chip(x, y, t, hot=hot_last and i == len(items) - 1, size=size, h=h)
        if i < len(items) - 1:
            x = arrow(x, y, h=h)
    return x


def note(x, y, text, size=31, tint=GREY):
    return put((x, y), text, SMALL, size, tint=tint)


# --- header, like "TRICK BOOK ____/‾‾‾‾" ---------------------------------------------------------------------
tw = put((56, 30), 'HOW IT WORKS', TITLE, 66, shear=-0.18)
d.line(sc([(56 + tw + 26, 88), (56 + tw + 270, 88), (56 + tw + 310, 48), (W, 48)]), fill=EDGE + (255,), width=4 * S)
d.line(sc([(0, 104), (56 + tw + 260, 104)]), fill=(120, 120, 120, 255), width=2 * S)
note(56 + tw + 340, 58, 'Better MTX for MTX Mototrax PC', size=33)

# --- 1: setup ------------------------------------------------------------------------------------------------------
panel(40, 140, 880, 450, title='SETUP (ONCE)', num='1')
x = chip(72, 216, 'BetterMTX-Setup.exe', hot=True)
note(x + 16, 224, 'patches your own copy:')
hexagon(88, 305, 11)
flow(112, 282, ['MTX.exe', '4 GB memory patch'], hot_last=False, size=28, h=44)
hexagon(88, 361, 11)
flow(112, 338, ['qb.pre', 'menus, sliders, Better MTX page'], hot_last=False, size=28, h=44)
note(84, 396, 'originals kept as .mtxe-backup files, uninstall puts them back', size=29)

# --- 2: every launch ---------------------------------------------------------------------------------------------
panel(920, 140, 1760, 450, title='WHEN GAME EXECUTES', num='2')
flow(952, 226, ['MTX.exe', 'winmm.dll', 'BetterMTX.asi'])
note(952, 296, 'winmm.dll is the ASI loader: it loads the mod into the game.')
note(952, 332, 'Settings come from BetterMTX.ini, the same file as')
note(952, 366, 'Options > Better MTX in the game.')

# --- 3: inside the plugin ----------------------------------------------------------------------------------------
panel(40, 490, 1760, 1042, title='INSIDE BETTERMTX.ASI', num='3')
lanes = [
    ('CONTROLS', ['your controller', 'SDL3', 'virtual pad', 'the game\'s input'],
     'Xbox, PlayStation, Switch and more: {A}{B}{X}{Y} or {Cross}{Circle}{Square}{Triangle}, whichever you hold'),
    ('SCREEN', ['every frame', 'Direct3D hooks', 'window, 4:3 menus and HUD, brightness'],
     'Wide screens keep the original shape, and the 3D world still fills them'),
    ('FEEL', ['bike physics + engine', 'vibration model', 'rumble, triggers, lightbar, speaker'],
     'Speed, air, every wheel\'s surface, bumps, slides and landings'),
    ('MENUS', ['game scripts', 'new script functions', 'Better MTX pages, Help, Discord status'],
     'Added to the game\'s own menus, so it all looks like it belongs'),
]
y = 578
for name, items, sub in lanes:
    hexagon(84, y + 23, 16, YELLOW)
    put((112, y + 8), name, SELECT, 32, tint=YELLOW, shear=-0.18)
    flow(392, y, items)
    note(392, y + 56, sub, size=30)
    y += 112
    if name != 'MENUS':
        d.line(sc([(72, y - 16), (1728, y - 16)]), fill=(255, 255, 255, 28), width=S)

canvas.resize((W, H), Image.LANCZOS).convert('RGB').save(OUT, optimize=True)
print(OUT)

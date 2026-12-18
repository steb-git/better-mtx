"""How-it-works diagram in MTX Mototrax menu style: diagram.py <background screenshot> <out png>."""
import sys
from PIL import Image, ImageDraw, ImageFilter, ImageFont

S = 2                                  # supersampling
W, H = 1800, 1180
F = r'C:\Windows\Fonts'
BLACK_I = F + r'\seguibli.ttf'         # titles
BOLD_I = F + r'\segoeuiz.ttf'          # items
SEMI = F + r'\segoeuib.ttf'

YELLOW = (255, 226, 0)
ORANGE = (232, 104, 30)
WHITE = (245, 245, 245)
GREY = (190, 190, 190)
EDGE = (176, 176, 176)
DARK = (22, 22, 24)


def font(path, size):
    return ImageFont.truetype(path, size * S)


def sc(v):
    if isinstance(v[0], (tuple, list)):
        return [tuple(int(round(c * S)) for c in p) for p in v]
    return [int(round(x * S)) for x in v]


canvas = Image.new('RGBA', (W * S, H * S))

# --- background: the game's stadium, blurred and darkened, with the menu scanlines -------------------
bg = Image.open(sys.argv[1]).convert('RGB')
bw, bh = bg.size
scale = max(W * S / bw, H * S / bh)
bg = bg.resize((int(bw * scale) + 1, int(bh * scale) + 1), Image.LANCZOS).crop((0, 0, W * S, H * S))
bg = bg.filter(ImageFilter.GaussianBlur(10 * S))
bg = Image.blend(bg, Image.new('RGB', bg.size, (10, 10, 12)), 0.55)
canvas.paste(bg)
d = ImageDraw.Draw(canvas, 'RGBA')

# the orange and white slash on the right of every game menu
d.polygon(sc([(1330, 0), (1395, 0), (1095, H), (1030, H)]), fill=(232, 104, 30, 70))
d.polygon(sc([(1395, 0), (1800, 0), (1800, H), (1095, H)]), fill=(255, 255, 255, 18))

for y in range(0, H * S, 4 * S):        # scanlines over everything
    d.rectangle([0, y, W * S, y + S], fill=(0, 0, 0, 40))


# --- helpers ----------------------------------------------------------------------------------------
def italic_text(xy, text, f, fill=WHITE, stroke=3, shear=0.0, anchor='la'):
    """Text with the game's dark outline. Fonts used are already italic, so no extra shear by default."""
    d.text(sc(xy), text, font=f, fill=fill, stroke_width=stroke * S, stroke_fill=(0, 0, 0, 230), anchor=anchor)


def text_w(text, f):
    return d.textlength(text, font=f) / S


def panel(x0, y0, x1, y1, cut=34, title=None, num=None):
    """Trick Book style box: cut top-right and bottom-left corners, striped dark fill, grey bevel."""
    pts = [(x0, y0), (x1 - cut, y0), (x1, y0 + cut), (x1, y1), (x0 + cut, y1), (x0, y1 - cut)]
    d.polygon(sc(pts), fill=(18, 18, 20, 205))
    for y in range(int(y0 * S), int(y1 * S), 4 * S):
        d.line([x0 * S, y, x1 * S, y], fill=(255, 255, 255, 9), width=S)
    d.line(sc(pts + [pts[0]]), fill=EDGE + (255,), width=4 * S, joint='curve')
    d.line(sc([(x0 + 4, y0 + 4), (x1 - cut - 2, y0 + 4)]), fill=(90, 90, 90, 255), width=2 * S)
    d.rectangle(sc([x0 + 14, y0 - 3, x0 + 70, y0 + 3]), fill=ORANGE)         # orange tabs on the top edge
    d.rectangle(sc([x0 + 80, y0 - 3, x0 + 104, y0 + 3]), fill=ORANGE)
    if title:
        tx = x0 + 28
        if num:
            hexagon(tx + 18, y0 + 44, 22, YELLOW)
            italic_text((tx + 18, y0 + 44), num, font(BLACK_I, 24), fill=DARK, stroke=0, anchor='mm')
            tx += 52
        italic_text((tx, y0 + 22), title, font(BLACK_I, 34), fill=WHITE)


def hexagon(cx, cy, r, fill=(205, 205, 205)):
    import math
    pts = [(cx + r * math.cos(math.radians(a)), cy + r * math.sin(math.radians(a))) for a in range(0, 360, 60)]
    d.polygon(sc(pts), fill=(0, 0, 0, 200))
    pts = [(cx + (r - 3) * math.cos(math.radians(a)), cy + (r - 3) * math.sin(math.radians(a))) for a in range(0, 360, 60)]
    d.polygon(sc(pts), fill=fill)
    hl = [(cx + (r - 8) * math.cos(math.radians(a)), cy + (r - 8) * math.sin(math.radians(a))) for a in (180, 240, 300)]
    d.line(sc(hl), fill=(255, 255, 255, 170), width=2 * S)


def chip(x, y, text, hot=False, h=46, slant=12, size=24):
    """Slanted value box from the game's option pages. Returns the right edge."""
    f = font(BOLD_I, size)
    w = text_w(text, f) + 44
    pts = [(x + slant, y), (x + w + slant, y), (x + w, y + h), (x, y + h)]
    d.polygon(sc(pts), fill=(28, 28, 30, 235) if not hot else (52, 46, 10, 240))
    d.line(sc(pts + [pts[0]]), fill=(YELLOW if hot else EDGE) + (255,), width=3 * S)
    italic_text((x + slant / 2 + w / 2, y + h / 2 + 1), text, f, fill=YELLOW if hot else WHITE, stroke=2, anchor='mm')
    return x + w + slant


def arrow(x, y, h=46, gap=14):
    """The game's yellow option arrow (the ones either side of a value)."""
    cy = y + h / 2
    x0 = x + gap
    d.polygon(sc([(x0, cy - 13), (x0 + 20, cy), (x0, cy + 13)]), fill=(0, 0, 0, 200))
    d.polygon(sc([(x0 + 2, cy - 9), (x0 + 16, cy), (x0 + 2, cy + 9)]), fill=YELLOW)
    return x0 + 20 + gap


def flow(x, y, items, hot_last=True, size=24, h=46):
    for i, t in enumerate(items):
        x = chip(x, y, t, hot=hot_last and i == len(items) - 1, size=size, h=h)
        if i < len(items) - 1:
            x = arrow(x, y, h=h)
    return x


def note(x, y, text, size=21, fill=GREY):
    italic_text((x, y), text, font(BOLD_I, size), fill=fill, stroke=2)


# --- header, like "TRICK BOOK ____/‾‾‾‾" ------------------------------------------------------------------
tf = font(BLACK_I, 64)
italic_text((56, 26), 'HOW IT WORKS', tf, fill=WHITE, stroke=5)
tw = text_w('HOW IT WORKS', tf)
d.line(sc([(56 + tw + 16, 88), (56 + tw + 260, 88), (56 + tw + 300, 48), (W, 48)]), fill=EDGE + (255,), width=4 * S)
d.line(sc([(0, 104), (56 + tw + 250, 104)]), fill=(120, 120, 120, 255), width=2 * S)
note(56 + tw + 330, 62, 'Better MTX for MTX Mototrax PC', size=22, fill=GREY)

# --- 1: setup -----------------------------------------------------------------------------------------------
panel(40, 140, 880, 450, title='SETUP  (ONCE)', num='1')
x = chip(72, 218, 'BetterMTX-Setup.exe', hot=True)
note(x + 14, 226, 'patches your own copy:')
hexagon(88, 307, 11)
flow(112, 284, ['MTX.exe', '4 GB memory patch'], hot_last=False, size=22, h=44)
hexagon(88, 363, 11)
flow(112, 340, ['qb.pre', 'menus, sliders, Better MTX page'], hot_last=False, size=22, h=44)
note(84, 396, 'originals kept as *.mtxe-backup  ·  uninstall puts them back', size=19)

# --- 2: every launch ----------------------------------------------------------------------------------------
panel(920, 140, 1760, 450, title='EVERY TIME YOU PLAY', num='2')
flow(952, 228, ['MTX.exe', 'winmm.dll', 'BetterMTX.asi'])
note(952, 296, 'winmm.dll is the ASI loader: it loads the mod into the game.')
note(952, 330, 'Settings come from BetterMTX.ini, the same file as')
note(952, 360, 'Options > Better MTX in the game.')

# --- 3: inside the plugin -----------------------------------------------------------------------------------
panel(40, 490, 1760, 1042, title='INSIDE BETTERMTX.ASI', num='3')
lanes = [
    ('CONTROLS', ['your controller', 'SDL3', 'virtual pad', 'the game\'s input'],
     'Xbox, PlayStation, Switch and more; button icons follow the controller you hold'),
    ('SCREEN', ['every frame', 'Direct3D hooks', 'window · 4:3 menus & HUD · brightness'],
     'Wide screens keep the original shape; the 3D world still fills it'),
    ('FEEL', ['bike physics + engine', 'vibration model', 'rumble · triggers · lightbar · speaker'],
     'Speed, air, every wheel\'s surface, bumps, slides and landings'),
    ('MENUS', ['game scripts', 'new script functions', 'Better MTX pages · Help · Discord status'],
     'Added to the game\'s own menus, so it all looks like it belongs'),
]
y = 578
for name, items, sub in lanes:
    hexagon(84, y + 23, 16, YELLOW)
    italic_text((112, y + 3), name, font(BLACK_I, 30), fill=YELLOW, stroke=3)
    flow(330, y, items)
    note(330, y + 58, sub, size=20)
    y += 112
    if name != 'MENUS':
        d.line(sc([(72, y - 16), (1728, y - 16)]), fill=(255, 255, 255, 28), width=S)

# --- footer bar, like the game's button hints ------------------------------------------------------------
fy = 1080
d.rectangle(sc([0, fy, W, H]), fill=(14, 14, 16, 230))
for yy in range(int(fy * S), H * S, 4 * S):
    d.line([0, yy, W * S, yy], fill=(255, 255, 255, 10), width=S)
d.line(sc([(0, fy), (W, fy)]), fill=EDGE + (255,), width=3 * S)
ff = font(BOLD_I, 25)
msg = 'every patch checks the game first: anything unexpected is skipped and written to BetterMTX.log'
mx = (W - text_w(msg, ff)) / 2
hexagon(mx - 30, fy + 50, 13, YELLOW)
italic_text((mx, fy + 32), msg, ff, fill=WHITE, stroke=2)

canvas = canvas.resize((W, H), Image.LANCZOS).convert('RGB')
canvas.save(sys.argv[2], optimize=True)
print(sys.argv[2], canvas.size)

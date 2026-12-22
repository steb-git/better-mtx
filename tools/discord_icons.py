"""Build the Discord Rich Presence small icons (512x512 PNG, one per game state) from the extracted sprites.

  discord_icons.py <extracted_images folder> <output folder>

Each: the menus' LittleBlob hexagon (silver) with the icon's own gold hexagon fitted on it, on a transparent
background, the whole set sized to fit inside the circle Discord crops small images to.
Upload each PNG in the Discord Developer Portal (Rich Presence > Art Assets) under its file name without .png:
the plugin sends these keys as small_image (plugin\\src\\discord.cpp SmallIcon).
"""
import os
import sys

from PIL import Image, ImageDraw, ImageFilter

MENU = r'TPPMXSPRITES\NewShell\MenuIcons'
PDA = r'TPPMXSPRITES\NewShell\PDA'
OBJ = r'TPPMXSPRITES\NewShell\Objectives'

# asset key -> sprite (the game's own menu icons; the PDA has its own icon set)
ICONS = {
    'menu': MENU + r'\IconGameOptions.png',
    'options': MENU + r'\IconOptions.png',
    'pda': None,   # drawn: pda_icon()
    'photo': None,   # drawn: photo_icon() (the game has no stills camera icon)
    'paused': MENU + r'\IconPaused.png',
    'paddock': MENU + r'\IconLevelSelect.png',
    'career': MENU + r'\IconCareer.png',
    'race': MENU + r'\IconCustomRider.png',
    'series': MENU + r'\IconRaceSeries.png',
    # track types: road-sign silhouettes from the Objectives sprites, drawn in the menu icons' style
    'supercross': ('sign', OBJ + r'\GoalJump.img.png'),
    'motocross': ('sign', OBJ + r'\GoalRace.img.png'),
    'freestyle': ('sign', OBJ + r'\GoalFollowLeader.img.png'),
    'freeride': ('sign', OBJ + r'\GoalFlags.img.png'),
    'practice': MENU + r'\IconPractice.png',
    'replay': MENU + r'\IconReplay.png',
    'trackeditor': MENU + r'\IconTrackEditor.png',
    'multiplayer': MENU + r'\IconMultiPlayer.png',
    'online': MENU + r'\IconNetworkPlay.png',
}

SIZE = 512
DISC = (28, 28, 30, 255)


def is_gold(p):
    r, g, b, a = p
    return a > 128 and r > 110 and g > 70 and r - b > 60


def gold_map(icons):
    """The menu icons' gold, per pixel of their shared hexagon: the average over every icon that is gold there
    (rows' averages fill the spots that are always covered by a symbol)."""
    tw, th = _template.size
    acc = [[[0, 0, 0, 0] for _ in range(tw)] for _ in range(th)]
    for icon, (ox, oy, _, _) in icons:
        px = icon.load()
        for y in range(th):
            for x in range(tw):
                xx, yy = ox + x, oy + y
                if 0 <= xx < icon.width and 0 <= yy < icon.height and is_gold(px[xx, yy]):
                    p = px[xx, yy]
                    s = acc[y][x]
                    s[0] += p[0]; s[1] += p[1]; s[2] += p[2]; s[3] += 1
    out = [[None] * tw for _ in range(th)]
    for y in range(th):
        row = [s for s in acc[y] if s[3]]
        n = sum(s[3] for s in row)
        rowc = tuple(sum(s[k] for s in row) // n for k in range(3)) if n else None
        for x in range(tw):
            s = acc[y][x]
            out[y][x] = tuple(s[k] // s[3] for k in range(3)) if s[3] else rowc
    return out


SLANT = 0.22             # the menu symbols lean right: x shift per pixel of height
SHADOW = (-2, 2)         # and have a light grey copy down and to the left
SHADOW_C = (160, 160, 160, 255)
K = 2                    # drawn symbols are made at twice the menu icons' pixel size (finer silhouettes)


def gold_hex(base, gmap):
    """The menus' bare hexagon (IconGameOptions) with its black symbol painted over by the menu icons' gold."""
    im = base.copy()
    px = im.load()
    inner = _template.filter(ImageFilter.MinFilter(5))   # inside the black outline and bevel
    for y in range(im.height):
        for x in range(im.width):
            if inner.getpixel((x, y)) > 128 and gmap[y][x]:
                px[x, y] = gmap[y][x] + (255,)
    return im


def slanted(layer):
    """A symbol layer leaned like the menu symbols (top to the right), centre kept."""
    w, h = layer.size
    extra = int(SLANT * h) + 1
    out = layer.transform((w + extra, h), Image.AFFINE, (1, SLANT, -SLANT * h, 0, 1, 0), Image.NEAREST)
    return out.crop((extra // 2, 0, extra // 2 + w, h))


def on_hex(hexa, layer):
    """Symbol (RGBA, on the hexagon's canvas at K times its size) slanted, with the grey shadow, on the hexagon."""
    im = hexa.resize((hexa.width * K, hexa.height * K), Image.NEAREST)
    sym = slanted(layer)
    sh = Image.new('RGBA', sym.size, SHADOW_C)
    sh.putalpha(sym.getchannel('A'))
    im.alpha_composite(sh, (SHADOW[0] * K, SHADOW[1] * K)) if min(SHADOW) >= 0 else \
        im.alpha_composite(sh.crop((-SHADOW[0] * K, 0, sh.width, sh.height)), (0, SHADOW[1] * K))
    im.alpha_composite(sym)
    return im, (0, 0, im.width, im.height)


def pda_icon(hexa, gmap):
    """The menus have no PDA icon: a black handheld whose screen shows a bar chart, in the menu symbols' style."""
    golds = sorted((c for row in gmap for c in row if c), key=sum)
    gold, mid = golds[-1] + (255,), golds[len(golds) * 2 // 3] + (255,)
    layer = Image.new('RGBA', (hexa.width * K, hexa.height * K), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    black = (0, 0, 0, 255)
    x0, y0, x1, y1 = 32, 10, 60, 66
    d.rounded_rectangle((x0, y0, x1, y1), 6, fill=black)
    d.rectangle((x0 + 5, y0 + 5, x1 - 5, y0 + 29), fill=gold)          # screen
    for k, hgt in enumerate((8, 15, 11, 20)):                           # bar chart
        bx = x0 + 8 + k * 5
        d.rectangle((bx, y0 + 26 - hgt, bx + 2, y0 + 26), fill=black)
    d.ellipse((x0 + 6, y0 + 36, x0 + 16, y0 + 46), fill=mid)            # d-pad and buttons
    d.rectangle((x0 + 10, y0 + 38, x0 + 12, y0 + 44), fill=black)
    d.rectangle((x0 + 8, y0 + 40, x0 + 14, y0 + 42), fill=black)
    d.ellipse((x1 - 11, y0 + 35, x1 - 6, y0 + 40), fill=mid)
    d.ellipse((x1 - 11, y0 + 42, x1 - 6, y0 + 47), fill=mid)
    return on_hex(hexa, layer)


def photo_icon(hexa, gmap):
    """Photo mode (the menus have no camera icon): a black stills camera with a gold lens ring and flash."""
    golds = sorted((c for row in gmap for c in row if c), key=sum)
    gold, mid = golds[-1] + (255,), golds[len(golds) * 2 // 3] + (255,)
    layer = Image.new('RGBA', (hexa.width * K, hexa.height * K), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    black = (0, 0, 0, 255)
    d.polygon(((35, 25), (39, 15), (55, 15), (59, 25)), fill=black)     # viewfinder hump
    d.rectangle((22, 19, 30, 26), fill=black)                           # shutter button
    d.rounded_rectangle((17, 23, 76, 63), 7, fill=black)                # body
    d.rectangle((63, 28, 71, 33), fill=gold)                            # flash
    d.ellipse((31, 28, 61, 58), fill=gold)                              # lens: gold ring,
    d.ellipse((36, 33, 56, 53), fill=black)                             # black glass,
    d.ellipse((40, 37, 47, 44), fill=mid)                               # a glint
    return on_hex(hexa, layer)


def drop_specks(m, keep=0.04):
    """Only the silhouette's real shapes: connected parts smaller than keep x the largest are bits of the sign."""
    W, H = m.size
    px = m.load()
    seen, parts = set(), []
    for y in range(H):
        for x in range(W):
            if px[x, y] and (x, y) not in seen:
                stack, part = [(x, y)], []
                seen.add((x, y))
                while stack:
                    p = stack.pop()
                    part.append(p)
                    for dx in (-1, 0, 1):
                        for dy in (-1, 0, 1):
                            q = (p[0] + dx, p[1] + dy)
                            if 0 <= q[0] < W and 0 <= q[1] < H and px[q] and q not in seen:
                                seen.add(q)
                                stack.append(q)
                parts.append(part)
    big = max((len(p) for p in parts), default=0)
    for part in parts:
        if len(part) < big * keep:
            for p in part:
                px[p] = 0
    return m


def sign_icon(hexa, path):
    """The black silhouette from an Objectives road sign (inside its diamond), on the hexagon in the menu style."""
    s = Image.open(path).convert('RGBA')
    x0, y0, x1, y1 = s.getchannel('A').getbbox()
    cx, cy, r = (x0 + x1) / 2, (y0 + y1) / 2, (x1 - x0) / 2 - 7       # inside the sign's border
    m = Image.new('L', s.size, 0)
    px, mp = s.load(), m.load()
    for y in range(s.height):
        for x in range(s.width):
            if abs(x - cx) + abs(y - cy) < r:
                p = px[x, y]
                if p[3] > 128 and (p[0] + p[1] + p[2]) / 3 < 120:
                    mp[x, y] = 255
    m = drop_specks(m)
    m = m.crop(m.getbbox())
    W, H = hexa.width * K, hexa.height * K
    f = min(W * 0.70 / m.width, H * 0.76 / m.height)
    m = m.resize((max(1, round(m.width * f)), max(1, round(m.height * f))), Image.LANCZOS).point(
        lambda v: 255 if v > 90 else 0)
    layer = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    blk = Image.new('RGBA', m.size, (0, 0, 0, 255))
    blk.putalpha(m)
    layer.alpha_composite(blk, ((W - m.width) // 2, (H - m.height) // 2 + 1))
    return on_hex(hexa, layer)

def upscale(im, box):
    """Pixel art up to box: nearest-neighbour to well past the size, then a smooth reduction (crisp, not blocky)."""
    k = max(1, -(-box * 3 // max(im.size)))
    big = im.resize((im.width * k, im.height * k), Image.NEAREST)
    big.thumbnail((box, box), Image.LANCZOS)
    return big


def scale_px(im, f):
    """Pixel art scaled by f: nearest-neighbour to an integer multiple past it, then a smooth reduction."""
    k = max(1, int(f * 3) + 1)
    big = im.resize((im.width * k, im.height * k), Image.NEAREST)
    return big.resize((max(1, round(im.width * f)), max(1, round(im.height * f))), Image.LANCZOS)


_template = None


def hex_box(icon):
    """Where the icon's hexagon is. Every menu icon is drawn on the same hexagon (IconGameOptions is only that),
    with symbols sticking out of it: slide that shape over the icon and keep the best fit."""
    t = _template
    tw, th = t.size
    tm = [[t.getpixel((x, y)) > 128 for x in range(tw)] for y in range(th)]
    a = icon.getchannel('A')
    W, H = icon.size
    am = [[a.getpixel((x, y)) > 128 for x in range(W)] for y in range(H)]
    best, at = None, (0, 0)
    for oy in range(-4, H - th + 5):
        for ox in range(-4, W - tw + 5):
            score = 0
            for y in range(th):
                yy = oy + y
                row = am[yy] if 0 <= yy < H else None
                for x in range(tw):
                    xx = ox + x
                    on = row is not None and 0 <= xx < W and row[xx]
                    score += 1 if on == tm[y][x] else 0
            if best is None or score > best:
                best, at = score, (ox, oy)
    return at[0], at[1], at[0] + tw, at[1] + th


HEX_W = 0.76   # the silver hexagon's width, of the badge (before the set is fitted into Discord's circle)
FILL = 0.86    # the icon's gold hexagon, of the silver one: a thin silver rim stays as the frame
CANVAS = SIZE * 2   # working canvas: nothing is clipped while composing
MARGIN = 8     # px kept free inside Discord's circular crop


def compose(icon, box, blob):
    """Silver hexagon with the icon's gold hexagon fitted on it, centred on a transparent canvas."""
    c = Image.new('RGBA', (CANVAS, CANVAS), (0, 0, 0, 0))
    b = scale_px(blob, SIZE * HEX_W / blob.width)
    c.alpha_composite(b, ((CANVAS - b.width) // 2, (CANVAS - b.height) // 2))
    hx0, hy0, hx1, hy1 = box
    f = b.width * FILL / (hx1 - hx0)
    i = scale_px(icon, f)
    x = round(CANVAS / 2 - (hx0 + hx1) / 2 * f)
    y = round(CANVAS / 2 - (hy0 + hy1) / 2 * f)
    # soft shadow so the black outlines stay readable on the silver
    sh = Image.new('RGBA', i.size, (0, 0, 0, 0))
    sh.putalpha(i.getchannel('A').point(lambda a: a * 0.5))
    sh = sh.filter(ImageFilter.GaussianBlur(5))
    c.alpha_composite(sh, (x + 5, y + 6))
    c.alpha_composite(i, (x, y))
    return c


def reach(im):
    """Farthest solid pixel from the centre (the faint drop shadow may be cropped: fitting to it kept the
    hexagons at ~64 % of the image, too small in Discord's corner badge)."""
    a = im.getchannel('A').load()
    cx = cy = im.width / 2
    r = 0.0
    for y in range(0, im.height, 2):
        for x in range(0, im.width, 2):
            if a[x, y] > 160:
                r = max(r, ((x - cx) ** 2 + (y - cy) ** 2) ** 0.5)
    return r


def main():
    src, dst = sys.argv[1], sys.argv[2]
    os.makedirs(dst, exist_ok=True)
    blob = Image.open(os.path.join(src, MENU, 'LittleBlob.png')).convert('RGBA')
    global _template
    _template = Image.open(os.path.join(src, MENU, 'IconGameOptions.png')).convert('RGBA').getchannel('A')
    art, found = {}, {}
    for key, rel in ICONS.items():
        if isinstance(rel, str):
            icon = Image.open(os.path.join(src, rel)).convert('RGBA')
            found[key] = (icon, hex_box(icon))
    gmap = gold_map(list(found.values()))
    hexa = gold_hex(Image.open(os.path.join(src, MENU, 'IconGameOptions.png')).convert('RGBA'), gmap)
    for key, rel in ICONS.items():
        if rel is None:
            icon, box = (photo_icon if key == 'photo' else pda_icon)(hexa, gmap)
        elif isinstance(rel, tuple):
            icon, box = sign_icon(hexa, os.path.join(src, rel[1]))
        else:
            icon, box = found[key]
        art[key] = compose(icon, box, blob)
    # Discord shows small images cropped to a circle: the silver hexagon fills it (same size across the set);
    # an icon reaching past its hexagon (the race helmet) is made just small enough to stay inside the circle
    hexonly = Image.new('RGBA', (CANVAS, CANVAS), (0, 0, 0, 0))
    b = scale_px(blob, SIZE * HEX_W / blob.width)
    hexonly.alpha_composite(b, ((CANVAS - b.width) // 2, (CANVAS - b.height) // 2))
    k_hex = (SIZE / 2 - MARGIN) / reach(hexonly)
    k = k_hex
    for key, im in art.items():
        ki = min(k_hex, (SIZE / 2 - MARGIN) / reach(im))
        side = round(CANVAS * ki)
        im = im.resize((side, side), Image.LANCZOS)
        out = Image.new('RGBA', (SIZE, SIZE), (0, 0, 0, 0))
        out.alpha_composite(im.crop(((side - SIZE) // 2, (side - SIZE) // 2, (side - SIZE) // 2 + SIZE,
                                     (side - SIZE) // 2 + SIZE)))
        out.save(os.path.join(dst, key + '.png'))
    print(len(ICONS), 'icons ->', dst, f'(scale {k:.2f})')

if __name__ == '__main__':
    main()

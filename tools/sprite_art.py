"""Pixel art for the hand-plotted celebration sprites (Frogger, Galaga, DK, plumber,
Dig Dug/Pooka, Centipede + mushrooms). Edit the string art, then run:
    python3 tools/sprite_art.py preview.png > arrays.h
to get a zoomed preview PNG and the RGB565 C arrays to paste into the .ino.
"""
import sys
from PIL import Image, ImageDraw

PAL = {
    '.': None,
    'G': (0, 230, 40),     # frog green
    'g': (0, 120, 20),     # dark green
    'Y': (255, 230, 0),    # yellow
    'P': (230, 0, 160),    # pink/magenta
    'C': (0, 200, 255),    # cyan
    'W': (220, 220, 220),  # white-ish
    'w': (150, 150, 150),  # dim white (centipede legs)
    'R': (230, 0, 0),      # red
    'B': (0, 60, 255),     # blue
    'O': (255, 120, 0),    # orange
    'N': (140, 60, 10),    # brown
    'S': (255, 170, 110),  # skin
    'K': (40, 20, 0),      # near-black (dark eye) - not drawn as 0
}

SPRITES = {
'frogSit': """
GG..GG.
.GGGG..
.GGGGGY
.GGGGGY
.GGGG..
GG..GG.
""",
'frogHop': """
GGG..G.
..GGGG.
..GGGGY
..GGGGY
..GGGG.
GGG..G.
""",
'car': """
..W...W..
.PPPPPPPP
YPPCCPPPP
YPPCCPPPP
.PPPPPPPP
..W...W..
""",
'fighter': """
R.......
WW......
.WWBW...
RWWWWWWW
.WWBW...
WW......
R.......
""",
'beeA': """
..B..B.
.BB.BB.
..YYY..
RRYYYY.
..YYY..
.BB.BB.
..B..B.
""",
'beeB': """
.B..B..
BB.BB..
..YYY..
RRYYYY.
..YYY..
BB.BB..
.B..B..
""",
'jumpA': """
..RRR.
.RRRRR
.NSSK.
..SSSS
.BRB..
BBBBB.
N...N.
""",
'jumpB': """
..RRR.
.RRRRR
.NSSK.
..SSSS
.BRB..
.BBB..
..NN..
""",
'barrel0': """
.OOOO.
ONNNNO
OOOOOO
ONNNNO
OOOOOO
.OOOO.
""",
'barrel1': """
.ONNO.
OOOOOO
ONNNNO
OOOOOO
ONNNNO
.OOOO.
""",
'plumberA': """
.RRR.
RRRRR
NSSK.
.SSS.
RBRB.
N..N.
""",
'plumberB': """
.RRR.
RRRRR
NSSK.
.SSS.
.BRB.
.NN..
""",
'goomba': """
.NNN.
NWNWN
NNNNN
.SSS.
""",
'goombaFlat': """
NWNWN
.SSS.
""",
'pookaA': """
.RRRR.
RWWWWR
RWKWKR
RRRRRR
.Y..Y.
""",
'centBodyA': """
.w..w.
..GG..
.GGGG.
GGGGGG
GGGGGG
.GGGG.
..GG..
.w..w.
""",
'centBodyB': """
w....w
..GG..
.GGGG.
GGGGGG
GGGGGG
.GGGG.
..GG..
w....w
""",
'centHeadA': """
.w..w.
..GG..
.RGGG.
RGGGGG
RGGGGG
.RGGG.
..GG..
.w..w.
""",
'centHeadB': """
w....w
..GG..
.RGGG.
RGGGGG
RGGGGG
.RGGG.
..GG..
w....w
""",
'mushroom': """
.RRR.
RGGGR
RRRRR
.RGR.
.RRR.
""",
'digdug': """
.WWW..
WWWWB.
WWSSB.
.WWWW.
.BWWB.
.B..B.
""",
}


def parse(s):
    rows = [r for r in s.strip('\n').split('\n')]
    w = max(len(r) for r in rows)
    return [r.ljust(w, '.') for r in rows]


def rgb565(c):
    r, g, b = c
    v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    return v or 0x0001


def preview(path):
    scale = 12
    names = list(SPRITES)
    img = Image.new('RGB', (len(names) * 12 * scale, 10 * scale), (20, 20, 20))
    d = ImageDraw.Draw(img)
    for i, n in enumerate(names):
        rows = parse(SPRITES[n])
        ox = i * 12 * scale
        for y, r in enumerate(rows):
            for x, ch in enumerate(r):
                c = PAL[ch]
                if c:
                    d.rectangle([ox + x * scale, y * scale, ox + (x + 1) * scale - 2, (y + 1) * scale - 2], fill=c)
        d.text((ox, 8 * scale + 2), n, fill=(200, 200, 200))
    img.save(path)


def carrays():
    out = []
    for n, s in SPRITES.items():
        rows = parse(s)
        w, h = len(rows[0]), len(rows)
        vals = []
        for r in rows:
            vals.append(', '.join('0x%04x' % (rgb565(PAL[ch]) if PAL[ch] else 0) for ch in r))
        out.append('// %dx%d\nconst uint16_t PROGMEM %sSprite[] = {\n  %s,\n};' % (w, h, n, ',\n  '.join(vals)))
    return '\n'.join(out)


if __name__ == '__main__':
    preview(sys.argv[1])
    print(carrays())

#!/usr/bin/env python3
"""Read a MiSTer screenshot of the Osborne core (832x240, 52x24 cells of 16x10) back into text,
by matching each cell against the character ROM. Prints the screen like the simulator's screen.txt.
  shot2text.py screenshot.png [more.png ...]"""
import os, sys
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROM = open(os.path.join(os.environ.get('OSB_ROMS', os.path.join(HERE, 'roms')), 'boot1.rom'), 'rb').read()
GLYPH = {c: tuple(ROM[r * 128 + c] for r in range(10)) for c in range(128)}  # row 9: descenders (q/g) or underline


def bits(img, x0, y0, thr):
    px = img.load()
    rows = []
    for r in range(10):
        v = 0
        for b in range(8):
            v = (v << 1) | (1 if px[x0 + 2 * b, y0 + r] > thr else 0)
        rows.append(v)
    return rows


def decode(path, xoff=None):
    im = Image.open(path).convert('L')
    w, h = im.size
    cols = 104 if w >= 1600 else 52
    if cols != 52 or h < 240:
        raise SystemExit(f'{path}: {w}x{h} not supported (expect 832x240)')
    thr = max(20, im.getextrema()[1] // 4)  # half intensity is still well above this
    best = None
    offs = [xoff] if xoff is not None else range(0, 2)
    for xo in offs:                         # sample the left or right pixel of each doubled pair
        lines, err = [], 0
        for row in range(24):
            s = ''
            for col in range(cols):
                b = bits(im, col * 16 + xo, row * 10, thr)
                if not any(b):
                    s += ' '; continue
                n = 9 if b[9] == 0xFF else 10       # a solid row 9 is the underline: match rows 0-8 only
                c, e = min(((c, sum(bin(x ^ y).count('1') for x, y in zip(b[:n], g[:n]))) for c, g in GLYPH.items()),
                           key=lambda t: t[1])
                err += e
                s += chr(c) if 32 <= c < 127 else '#'
            lines.append(s)
        if best is None or err < best[0]:
            best = (err, lines)
    return best[1]


if __name__ == '__main__':
    for p in sys.argv[1:]:
        if len(sys.argv) > 2:
            print('==', p)
        for l in decode(p):
            print('|' + l + '|')

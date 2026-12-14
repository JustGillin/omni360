"""Generates Wordmark.h: the Omni360 logo for the startup screen, from
Media/Omni360-logo.svg.

The logo is a mark - a ring, a green arc in its gap and a green dot in its
middle, which is also the O - then "MNI" and "360". The console draws the
mark itself, so the startup screen can build it piece by piece: this works
out its geometry from the SVG (the ring's radius, stroke and where it starts
and ends, the arc's, the dot's). The letters are baked to images instead,
since they're the SVG's own outlines rather than a font: "MNI" and "360",
white with coverage as alpha, at the size the startup screen draws them at
1080p, so there they're pixel for pixel; at 720p they're scaled down.

Everything is placed from the ring's middle, in 1080p pixels.

It also draws the mark - ring, arc and dot - as shaded ASCII for the
terminal startup screen (see ascii_mark): ART_ROWS rows of TerminalFont.h's
cells, a character and an ink for each.

The SVG is read as Affinity exports it: groups with matrix() transforms,
and paths of absolute M, L, C and Z, filled nonzero; rects and circles.

Run from the repo root:  python tools/make_wordmark.py
"""

import io
import math
import os
import re
import xml.etree.ElementTree as ET

import numpy as np
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE = os.path.join(ROOT, 'Media', 'Omni360-logo.svg')
OUTPUT = os.path.join(ROOT, 'src', 'Wordmark.h')

CAP_PX = 110       # the capitals' height at 1080p
PAD = 2            # clear pixels round the ink, so filtering never reaches the edge
SUPER = 4          # samples a side per pixel
MAX_SIDE = 512     # PngDecode.cpp's cap
CELL_ASPECT = 30.0 / 13.0  # a terminal cell's height over its width (TerminalFont.h)

SVG = '{http://www.w3.org/2000/svg}'


# ---------------------------------------------------------------------------
# Reading the SVG
# ---------------------------------------------------------------------------

def parse_matrix(text):
    if not text:
        return (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
    m = re.match(r'\s*matrix\(([^)]*)\)\s*$', text)
    assert m, f'only matrix() transforms are read: {text!r}'
    return tuple(float(v) for v in re.split(r'[\s,]+', m.group(1).strip()))


def compose(a, b):
    """a after b: the matrix that applies b, then a."""
    a0, a1, a2, a3, a4, a5 = a
    b0, b1, b2, b3, b4, b5 = b
    return (a0 * b0 + a2 * b1, a1 * b0 + a3 * b1,
            a0 * b2 + a2 * b3, a1 * b2 + a3 * b3,
            a0 * b4 + a2 * b5 + a4, a1 * b4 + a3 * b5 + a5)


def apply(m, x, y):
    return (m[0] * x + m[2] * y + m[4], m[1] * x + m[3] * y + m[5])


def style_of(el):
    out = {}
    for part in (el.get('style') or '').split(';'):
        if ':' in part:
            k, v = part.split(':', 1)
            out[k.strip()] = v.strip()
    return out


def colour(text):
    if text is None or text == 'none':
        return None
    if text == 'white':
        return (255, 255, 255)
    m = re.match(r'rgb\((\d+),\s*(\d+),\s*(\d+)\)', text)
    assert m, f'colour {text!r}'
    return tuple(int(v) for v in m.groups())


def path_points(d, m, steps=24):
    """A path's subpaths as lists of points, transformed, curves flattened."""
    tokens = re.findall(r'[MLCZ]|-?\d*\.?\d+(?:e-?\d+)?', d)
    subpaths, current, i, cmd = [], [], 0, None
    pos = (0.0, 0.0)

    def num():
        nonlocal i
        v = float(tokens[i])
        i += 1
        return v

    while i < len(tokens):
        if tokens[i] in 'MLCZ':
            cmd = tokens[i]
            i += 1
        if cmd == 'M':
            if current:
                subpaths.append(current)
            pos = (num(), num())
            current = [apply(m, *pos)]
            cmd = 'L'
        elif cmd == 'L':
            pos = (num(), num())
            current.append(apply(m, *pos))
        elif cmd == 'C':
            p0 = pos
            p1, p2, p3 = (num(), num()), (num(), num()), (num(), num())
            for s in range(1, steps + 1):
                t = s / steps
                u = 1 - t
                x = u ** 3 * p0[0] + 3 * u * u * t * p1[0] + 3 * u * t * t * p2[0] + t ** 3 * p3[0]
                y = u ** 3 * p0[1] + 3 * u * u * t * p1[1] + 3 * u * t * t * p2[1] + t ** 3 * p3[1]
                current.append(apply(m, x, y))
            pos = p3
        elif cmd == 'Z':
            if current:
                subpaths.append(current)
            current = []
            cmd = None
        else:
            raise AssertionError(f'path command {cmd!r}')
    if current:
        subpaths.append(current)
    return subpaths


def read_logo():
    """Every shape in the SVG, in document order, transformed to its page."""
    shapes = []

    def walk(el, m):
        m = compose(m, parse_matrix(el.get('transform')))
        tag = el.tag.replace(SVG, '')
        st = style_of(el)
        if tag == 'path':
            shapes.append({'kind': 'path', 'points': path_points(el.get('d'), m),
                           'fill': colour(st.get('fill')), 'stroke': colour(st.get('stroke')),
                           'width': float(st.get('stroke-width', '0').rstrip('px')) * math.hypot(m[0], m[1])})
        elif tag == 'rect' and el.get('id', '').startswith('Artboard'):
            pass  # the background
        elif tag == 'rect':
            x, y, w, h = (float(el.get(k)) for k in ('x', 'y', 'width', 'height'))
            corners = [apply(m, x, y), apply(m, x + w, y), apply(m, x + w, y + h), apply(m, x, y + h)]
            shapes.append({'kind': 'path', 'points': [corners], 'fill': colour(st.get('fill')), 'stroke': None})
        elif tag == 'circle':
            cx, cy, r = (float(el.get(k)) for k in ('cx', 'cy', 'r'))
            x, y = apply(m, cx, cy)
            shapes.append({'kind': 'circle', 'x': x, 'y': y, 'r': r * math.hypot(m[0], m[1]),
                           'fill': colour(st.get('fill'))})
        for child in el:
            walk(child, m)

    walk(ET.parse(SOURCE).getroot(), (1.0, 0.0, 0.0, 1.0, 0.0, 0.0))
    return shapes


# ---------------------------------------------------------------------------
# Baking letters
# ---------------------------------------------------------------------------

def rasterise(subpaths, w, h):
    """Coverage (0-255) of the subpaths, nonzero, w x h pixels."""
    sw, sh = w * SUPER, h * SUPER
    winding = np.zeros((sh, sw + 1), dtype=np.int32)
    for poly in subpaths:
        for (x0, y0), (x1, y1) in zip(poly, poly[1:] + poly[:1]):
            if y0 == y1:
                continue
            direction = 1 if y1 > y0 else -1
            ya, yb = sorted((y0 * SUPER, y1 * SUPER))
            rows = np.arange(max(0, math.ceil(ya - 0.5)), min(sh, math.ceil(yb - 0.5)))
            if rows.size == 0:
                continue
            yc = rows + 0.5
            t = (yc - y0 * SUPER) / ((y1 - y0) * SUPER)
            xc = x0 * SUPER + t * (x1 - x0) * SUPER
            cols = np.clip(np.ceil(xc - 0.5).astype(np.int64), 0, sw)
            np.add.at(winding, (rows, cols), direction)
    inside = np.cumsum(winding, axis=1)[:, :sw] != 0
    cover = inside.reshape(h, SUPER, w, SUPER).mean(axis=(1, 3))
    return (cover * 255.0 + 0.5).astype(np.uint8)


def bake(shapes, scale, cx, cy):
    """The shapes' fills as one white image; where its top-left sits from the
    ring's middle, in 1080p pixels."""
    pts = [p for s in shapes for poly in s['points'] for p in poly]
    left = math.floor(min(x for x, _ in pts) * scale) - PAD
    top = math.floor(min(y for _, y in pts) * scale) - PAD
    right = math.ceil(max(x for x, _ in pts) * scale) + PAD
    bottom = math.ceil(max(y for _, y in pts) * scale) + PAD
    w, h = right - left, bottom - top
    assert w <= MAX_SIDE and h <= MAX_SIDE, f'{w}x{h}, over {MAX_SIDE}'
    polys = [[(x * scale - left, y * scale - top) for x, y in poly] for s in shapes for poly in s['points']]
    alpha = Image.fromarray(rasterise(polys, w, h), 'L')
    image = Image.new('RGBA', (w, h), (255, 255, 255, 0))
    image.putalpha(alpha)
    out = io.BytesIO()
    image.save(out, 'PNG', optimize=True)
    return out.getvalue(), w, h, left - cx * scale, top - cy * scale


def c_array(name, data):
    lines = [f'static const unsigned char {name}[] = {{']
    for i in range(0, len(data), 20):
        lines.append('    ' + ', '.join(f'0x{b:02X}' for b in data[i:i + 20]) + ',')
    lines.append('};')
    lines.append(f'static const unsigned long {name}Size = {len(data)};')
    return '\n'.join(lines)


# ---------------------------------------------------------------------------
# The mark
# ---------------------------------------------------------------------------

def turn_of(x, y, cx, cy):
    """Where x, y is round from cx, cy: a share of a turn clockwise from the top."""
    return (math.atan2(x - cx, -(y - cy)) / (2 * math.pi)) % 1.0


def arc_of(stroke, cx, cy):
    """A stroked arc's start and length, in turns clockwise, and its radius."""
    pts = [p for poly in stroke['points'] for p in poly]
    a, b = turn_of(*pts[0], cx, cy), turn_of(*pts[-1], cx, cy)
    mid = turn_of(*pts[len(pts) // 2], cx, cy)
    sweep = (b - a) % 1.0
    if not ((mid - a) % 1.0 < sweep):  # drawn the other way round
        a, sweep = b, (a - b) % 1.0
    r = sum(math.hypot(x - cx, y - cy) for x, y in pts) / len(pts)
    return a, sweep, r


ART_ROWS = 18               # the terminal's shaded mark, in rows
ART_RAMP = ' .:-=+*#%@'     # lightest to heaviest
# Inks, as the terminal draws them (GameListUI.cpp's TERM_INK_ART_*).
ART_NONE, ART_WHITE, ART_GREY, ART_DIM, ART_GREEN, ART_GREEN_DIM = range(6)


def ascii_mark(ring, arc, dot, cx, cy, ring_r):
    """The mark alone - ring, arc and dot - as shaded ASCII: a character from
    ART_RAMP for each cell and an ink for it. Lit from the top left, so the
    ring rounds off like the shaded logos in other boot screens, and a
    little uneven, so it reads as text rather than a stencil."""
    outer = ring_r + ring['width'] / 2
    sub = 6                                     # image pixels across a cell
    sub_h = sub * CELL_ASPECT
    scale = ART_ROWS * sub_h / (outer * 2)
    cols = math.ceil(outer * 2 * scale / sub) + 2
    w, h = cols * sub, round(ART_ROWS * sub_h)
    ox, oy = w / 2 - cx * scale, h / 2 - cy * scale

    white, green = Image.new('L', (w, h), 0), Image.new('L', (w, h), 0)
    for stroke, layer in ((ring, white), (arc, green)):
        d = ImageDraw.Draw(layer)
        r = stroke['width'] * scale / 2
        for poly in stroke['points']:
            for a, b in zip(poly, poly[1:]):
                for t in (0.0, 0.25, 0.5, 0.75):
                    x, y = (a[0] + (b[0] - a[0]) * t) * scale + ox, (a[1] + (b[1] - a[1]) * t) * scale + oy
                    d.ellipse([x - r, y - r, x + r, y + r], fill=255)
            x, y = poly[-1][0] * scale + ox, poly[-1][1] * scale + oy
            d.ellipse([x - r, y - r, x + r, y + r], fill=255)
    x, y, r = dot['x'] * scale + ox, dot['y'] * scale + oy, dot['r'] * scale
    ImageDraw.Draw(green).ellipse([x - r, y - r, x + r, y + r], fill=255)
    wa, ga = np.asarray(white, dtype=float) / 255.0, np.asarray(green, dtype=float) / 255.0

    chars, inks = [], []
    for row in range(ART_ROWS):
        crow, irow = [], []
        for col in range(cols):
            y0, y1, x0, x1 = round(row * sub_h), round((row + 1) * sub_h), col * sub, (col + 1) * sub
            wv, gv = wa[y0:y1, x0:x1].mean(), ga[y0:y1, x0:x1].mean()
            cover = max(wv, gv)
            if cover < 0.08:
                crow.append(' ')
                irow.append(ART_NONE)
                continue
            # Light from the top left, on the ring's rounded face.
            px, py = (x0 + x1) / 2 - w / 2, (y0 + y1) / 2 - h / 2
            dist = math.hypot(px, py) or 1.0
            light = 0.74 + 0.26 * (-(px / dist) * 0.6 - (py / dist) * 0.8)
            if dist < ring_r * scale * 0.5:  # the dot, flat
                light = 1.0
            grain = ((row * 7919 + col * 104729) % 97) / 97.0 - 0.5  # steady, not random each run
            v = min(1.0, max(0.0, cover * light + grain * 0.12))
            crow.append(ART_RAMP[max(1, min(len(ART_RAMP) - 1, round(v * (len(ART_RAMP) - 1))))])
            if gv > wv:
                irow.append(ART_GREEN if v > 0.45 else ART_GREEN_DIM)
            else:
                irow.append(ART_WHITE if v > 0.72 else ART_GREY if v > 0.42 else ART_DIM)
        chars.append(''.join(crow))
        inks.append(irow)
    return chars, inks


def main():
    shapes = read_logo()
    dot = next(s for s in shapes if s['kind'] == 'circle')
    cx, cy = dot['x'], dot['y']
    strokes = [s for s in shapes if s['kind'] == 'path' and s['stroke'] is not None]
    letters = [s for s in shapes if s['kind'] == 'path' and s['fill'] is not None]
    assert len(strokes) == 2 and len(letters) == 6, (len(strokes), len(letters))
    ring = max(strokes, key=lambda s: len(s['points'][0]))
    arc = min(strokes, key=lambda s: len(s['points'][0]))

    # The letters left to right: M, N, I, then 3, 6, 0.
    letters.sort(key=lambda s: min(x for poly in s['points'] for x, _ in poly))
    cap_top = min(y for s in letters[:3] for poly in s['points'] for _, y in poly)
    cap_bottom = max(y for s in letters[:3] for poly in s['points'] for _, y in poly)
    scale = CAP_PX / (cap_bottom - cap_top)

    ring_start, ring_sweep, ring_r = arc_of(ring, cx, cy)
    arc_start, arc_sweep, arc_r = arc_of(arc, cx, cy)
    right = max(x for s in letters for poly in s['points'] for x, _ in poly)

    art_chars, art_inks = ascii_mark(ring, arc, dot, cx, cy, ring_r)
    art_text = '\n'.join('    "' + row + '",' for row in art_chars)
    ink_text = '\n'.join('    {' + ', '.join(str(v) for v in row) + '},' for row in art_inks)

    mni_png, mni_w, mni_h, mni_x, mni_y = bake(letters[:3], scale, cx, cy)
    num_png, num_w, num_h, num_x, num_y = bake(letters[3:], scale, cx, cy)

    def px(v):
        return f'{v * scale:.2f}f'

    header = f'''// Generated by tools/make_wordmark.py from Media/Omni360-logo.svg - don't
// edit; run it again.
//
// The Omni360 logo at the size the startup screen draws it at 1080p, in
// pixels from the ring's middle. The mark's pieces are drawn on the console;
// "MNI" and "360" are images, white with coverage as alpha. Turns are
// clockwise from the top.

#ifndef WORDMARK_H
#define WORDMARK_H

#define LOGO_RING_R        {px(ring_r)}  // to the middle of the stroke
#define LOGO_RING_STROKE   {px(ring['width'])}
#define LOGO_RING_START    {ring_start:.4f}f
#define LOGO_RING_SWEEP    {ring_sweep:.4f}f
#define LOGO_ARC_R         {px(arc_r)}
#define LOGO_ARC_STROKE    {px(arc['width'])}
#define LOGO_ARC_START     {arc_start:.4f}f
#define LOGO_ARC_SWEEP     {arc_sweep:.4f}f
#define LOGO_DOT_R         {px(dot['r'])}
#define LOGO_CAP_TOP       {px(cap_top - cy)}
#define LOGO_CAP_BOTTOM    {px(cap_bottom - cy)}
#define LOGO_LEFT          {px(-(ring_r + ring['width'] / 2))}  // the ring's outside edge
#define LOGO_RIGHT         {px(right - cx)}  // the 0's right edge
#define LOGO_RING_COLOUR   0xFF{ring['stroke'][0]:02X}{ring['stroke'][1]:02X}{ring['stroke'][2]:02X}
#define LOGO_GREEN         0xFF{dot['fill'][0]:02X}{dot['fill'][1]:02X}{dot['fill'][2]:02X}

#define LOGO_MNI_X {mni_x:.2f}f // its image's top-left
#define LOGO_MNI_Y {mni_y:.2f}f
#define LOGO_MNI_W {mni_w}
#define LOGO_MNI_H {mni_h}
#define LOGO_360_X {num_x:.2f}f
#define LOGO_360_Y {num_y:.2f}f
#define LOGO_360_W {num_w}
#define LOGO_360_H {num_h}

{c_array('kLogoMniPng', mni_png)}

{c_array('kLogo360Png', num_png)}

// The mark as shaded ASCII, for the terminal startup screen: a character
// for each cell, and its ink - 0 none, 1 white, 2 grey, 3 dim, 4 the
// accent, 5 the accent dimmed.
#define LOGO_ART_COLS {len(art_chars[0])}
#define LOGO_ART_ROWS {len(art_chars)}
static const char kLogoArt[LOGO_ART_ROWS][LOGO_ART_COLS + 1] = {{
{art_text}
}};
static const unsigned char kLogoArtInk[LOGO_ART_ROWS][LOGO_ART_COLS] = {{
{ink_text}
}};

#endif
'''
    with open(OUTPUT, 'w', newline='\r\n') as f:
        f.write(header)
    print(f'ring r {ring_r * scale:.1f} stroke {ring["width"] * scale:.1f} from {ring_start:.3f} for {ring_sweep:.3f}; '
          f'arc from {arc_start:.3f} for {arc_sweep:.3f}; dot r {dot["r"] * scale:.1f}; '
          f'MNI {mni_w}x{mni_h}, 360 {num_w}x{num_h}; logo {(right - cx) * scale + (ring_r + ring["width"] / 2) * scale:.0f}px wide'
          f' -> {os.path.relpath(OUTPUT, ROOT)}')


if __name__ == '__main__':
    main()

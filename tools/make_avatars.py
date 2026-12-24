#!/usr/bin/env python3
"""Make the stock avatars shipped inside Omni360.

The account picker lets you change a profile's avatar (Y) to one of these
original, full-bleed pictures or to your own JPG/PNG. They are drawn here
with Pillow at four times the final size and scaled down, then written to
Media/Avatars and compiled into src/BuiltInAvatars.h as PNG bytes, like the
button atlas, so the console needs no extra files.

Run from anywhere: python tools/make_avatars.py
"""
import os
import sys
import math
from PIL import Image, ImageDraw, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DIR = os.path.join(ROOT, "Media", "Avatars")
HEADER = os.path.join(ROOT, "src", "BuiltInAvatars.h")
SIZE = 256
SS = 4
W = SIZE * SS


def sc(v):
    return v * SS


def box(x0, y0, x1, y1):
    return [sc(x0), sc(y0), sc(x1), sc(y1)]


def pts(items):
    return [(sc(x), sc(y)) for x, y in items]


def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))


def gradient(top, bottom, glow=None):
    img = Image.new("RGB", (W, W))
    px = img.load()
    for y in range(W):
        c = lerp(top, bottom, y / (W - 1))
        for x in range(W):
            px[x, y] = c
    if glow:
        gx, gy, gr, color, strength = glow
        g = Image.new("RGBA", (W, W), (0, 0, 0, 0))
        gd = ImageDraw.Draw(g)
        for i in range(14, 0, -1):
            r = gr * SS * i / 14.0
            a = int(strength * 255 * (1.0 - i / 14.0) ** 1.6)
            gd.ellipse([sc(gx) - r, sc(gy) - r, sc(gx) + r, sc(gy) + r], fill=color + (a,))
        img = Image.alpha_composite(img.convert("RGBA"), g)
    return img.convert("RGBA")


def alpha_layer():
    return Image.new("RGBA", (W, W), (0, 0, 0, 0))


def over(img, layer):
    return Image.alpha_composite(img, layer)


def ellipse(d, cx, cy, rx, ry, fill, outline=None, width=0):
    d.ellipse(box(cx - rx, cy - ry, cx + rx, cy + ry), fill=fill, outline=outline, width=int(sc(width)))


def poly(d, points, fill):
    d.polygon(pts(points), fill=fill)


def line(d, points, fill, width):
    d.line(pts(points), fill=fill, width=int(sc(width)), joint="curve")


def rrect(d, x0, y0, x1, y1, r, fill, outline=None, width=0):
    d.rounded_rectangle(box(x0, y0, x1, y1), radius=sc(r), fill=fill, outline=outline, width=int(sc(width)))


def arc(d, x0, y0, x1, y1, start, end, fill, width):
    d.arc(box(x0, y0, x1, y1), start, end, fill=fill, width=int(sc(width)))


def pie(d, x0, y0, x1, y1, start, end, fill):
    d.pieslice(box(x0, y0, x1, y1), start, end, fill=fill)


def circle_glow(img, cx, cy, r, color, strength=150):
    g = alpha_layer()
    gd = ImageDraw.Draw(g)
    for i in range(10, 0, -1):
        rr = r * SS * i / 10.0
        gd.ellipse([sc(cx) - rr, sc(cy) - rr, sc(cx) + rr, sc(cy) + rr],
                   fill=color + (int(strength * (1.0 - i / 10.0) ** 1.8),))
    return over(img, g)


# --- the pictures -----------------------------------------------------------

def av_orbit():
    img = gradient((18, 28, 78), (10, 12, 34), (188, 92, 60, (255, 157, 66), 170))
    l = alpha_layer(); d = ImageDraw.Draw(l)
    # stars
    for x, y, r, a in [(42, 58, 1.5, 190), (212, 48, 2, 170), (66, 198, 1.6, 160),
                       (221, 176, 1.4, 150), (188, 204, 1.1, 140), (96, 30, 1.2, 140)]:
        ellipse(d, x, y, r, r, (255, 255, 255, a))
    img = over(img, l)
    l = alpha_layer(); d = ImageDraw.Draw(l)
    # tilted ring behind
    ellipse(d, 128, 130, 105, 34, (255, 206, 122, 220), outline=(255, 225, 165, 240), width=2)
    img = over(img, l)
    # planet
    l = alpha_layer(); d = ImageDraw.Draw(l)
    ellipse(d, 128, 126, 70, 70, (255, 145, 74, 255))
    ellipse(d, 132, 132, 66, 66, (255, 167, 96, 255))
    ellipse(d, 108, 104, 49, 49, (255, 209, 150, 255))
    # ring stripes on planet
    ellipse(d, 142, 156, 70, 18, (206, 88, 54, 190))
    ellipse(d, 135, 110, 70, 15, (214, 101, 58, 160))
    img = over(img, l)
    # front of ring over the planet
    l = alpha_layer(); d = ImageDraw.Draw(l)
    d.arc(box(23, 96, 233, 164), 12, 168, fill=(255, 234, 188, 255), width=int(sc(12)))
    d.arc(box(23, 96, 233, 164), 20, 160, fill=(255, 201, 124, 255), width=int(sc(6)))
    img = over(img, l)
    # small moon
    l = alpha_layer(); d = ImageDraw.Draw(l)
    ellipse(d, 204, 62, 14, 14, (173, 205, 255, 255))
    ellipse(d, 200, 58, 5, 5, (221, 235, 255, 190))
    return over(img, l)


def av_fox():
    img = gradient((255, 152, 67), (218, 68, 42), (110, 210, 70, (255, 221, 140), 130))
    l = alpha_layer(); d = ImageDraw.Draw(l)
    # ears
    poly(d, [(50, 142), (42, 38), (112, 96)], (104, 45, 30, 255))
    poly(d, [(206, 142), (214, 38), (144, 96)], (104, 45, 30, 255))
    poly(d, [(58, 120), (54, 62), (96, 98)], (255, 221, 190, 255))
    poly(d, [(198, 120), (202, 62), (160, 98)], (255, 221, 190, 255))
    # head
    ellipse(d, 128, 138, 88, 73, (235, 99, 39, 255))
    # white cheeks and muzzle
    ellipse(d, 80, 154, 47, 42, (255, 242, 220, 255))
    ellipse(d, 176, 154, 47, 42, (255, 242, 220, 255))
    poly(d, [(82, 150), (174, 150), (128, 206)], (255, 246, 230, 255))
    ellipse(d, 128, 197, 16, 13, (36, 30, 38, 255))
    ellipse(d, 124, 193, 4, 3, (105, 95, 105, 220))
    # eyes
    ellipse(d, 86, 130, 10, 15, (36, 30, 38, 255))
    ellipse(d, 170, 130, 10, 15, (36, 30, 38, 255))
    ellipse(d, 83, 125, 3.5, 4.5, (255, 255, 255, 255))
    ellipse(d, 167, 125, 3.5, 4.5, (255, 255, 255, 255))
    # brows
    poly(d, [(68, 112), (96, 116), (96, 123), (72, 119)], (150, 54, 30, 255))
    poly(d, [(188, 112), (160, 116), (160, 123), (184, 119)], (150, 54, 30, 255))
    return over(img, l)


def av_cat():
    img = gradient((74, 212, 198), (32, 130, 174), (60, 30, 225, (255, 244, 188), 175))
    l = alpha_layer(); d = ImageDraw.Draw(l)
    # ears
    poly(d, [(46, 132), (56, 40), (116, 94)], (37, 57, 78, 255))
    poly(d, [(210, 132), (200, 40), (140, 94)], (37, 57, 78, 255))
    poly(d, [(62, 116), (67, 68), (100, 99)], (255, 171, 164, 255))
    poly(d, [(194, 116), (189, 68), (156, 99)], (255, 171, 164, 255))
    # head
    ellipse(d, 128, 144, 91, 76, (44, 67, 90, 255))
    # muzzle
    ellipse(d, 128, 167, 47, 37, (245, 247, 250, 234))
    ellipse(d, 128, 155, 16, 11, (255, 148, 148, 255))
    # eyes
    ellipse(d, 88, 138, 15, 20, (246, 255, 238, 255))
    ellipse(d, 168, 138, 15, 20, (246, 255, 238, 255))
    ellipse(d, 89, 139, 6, 14, (22, 36, 46, 255))
    ellipse(d, 167, 139, 6, 14, (22, 36, 46, 255))
    ellipse(d, 86, 133, 2.6, 3.4, (255, 255, 255, 255))
    ellipse(d, 164, 133, 2.6, 3.4, (255, 255, 255, 255))
    # smile
    line(d, [(116, 173), (128, 181), (140, 173)], (40, 51, 66, 255), 4)
    # whiskers
    for dy in (-6, 6):
        line(d, [(66, 164 + dy * 0.4), (26, 153 + dy)], (235, 255, 252, 175), 3)
        line(d, [(190, 164 + dy * 0.4), (230, 153 + dy)], (235, 255, 252, 175), 3)
    return over(img, l)


def av_astronaut():
    img = gradient((15, 24, 74), (37, 15, 79), (86, 120, 250, (125, 88, 255), 150))
    l = alpha_layer(); d = ImageDraw.Draw(l)
    for x, y, r in [(38, 52, 1.8), (206, 38, 2), (222, 114, 1.4), (30, 176, 1.5),
                    (190, 212, 1.7), (68, 216, 1.1), (168, 30, 1.2)]:
        ellipse(d, x, y, r, r, (240, 245, 255, 210))
    img = over(img, l)
    # suit shoulders
    l = alpha_layer(); d = ImageDraw.Draw(l)
    ellipse(d, 128, 247, 104, 72, (238, 242, 252, 255))
    rrect(d, 62, 191, 194, 226, 14, (255, 130, 58, 255))
    rrect(d, 88, 182, 168, 238, 11, (236, 241, 252, 255))
    # helmet
    ellipse(d, 128, 125, 91, 91, (236, 242, 252, 255))
    ellipse(d, 128, 125, 76, 76, (30, 48, 92, 255))
    ellipse(d, 128, 114, 65, 56, (57, 101, 184, 255))
    ellipse(d, 101, 94, 27, 20, (139, 190, 255, 180))
    ellipse(d, 168, 155, 15, 20, (88, 222, 233, 210))
    ellipse(d, 151, 75, 7, 7, (255, 255, 255, 200))
    # helmet rim highlight
    arc(d, 41, 38, 215, 212, 194, 252, (255, 255, 255, 255), 8)
    # suit badge
    ellipse(d, 184, 222, 10, 10, (255, 130, 58, 255))
    return over(img, l)


def av_robot():
    img = gradient((36, 205, 172), (15, 101, 130), (128, 70, 240, (255, 249, 179), 160))
    l = alpha_layer(); d = ImageDraw.Draw(l)
    # antenna
    line(d, [(128, 100), (128, 54)], (17, 53, 66, 255), 8)
    ellipse(d, 128, 47, 12, 12, (255, 225, 82, 255))
    # ears
    rrect(d, 34, 103, 56, 159, 9, (17, 53, 66, 255))
    rrect(d, 200, 103, 222, 159, 9, (17, 53, 66, 255))
    # head
    rrect(d, 47, 86, 209, 190, 28, (234, 250, 245, 255))
    rrect(d, 60, 99, 196, 177, 20, (27, 63, 77, 255))
    # eyes
    ellipse(d, 96, 132, 16, 20, (108, 250, 232, 255))
    ellipse(d, 160, 132, 16, 20, (108, 250, 232, 255))
    ellipse(d, 92, 126, 4, 5, (255, 255, 255, 255))
    ellipse(d, 156, 126, 4, 5, (255, 255, 255, 255))
    # mouth bars
    rrect(d, 98, 158, 118, 168, 4, (255, 141, 128, 255))
    rrect(d, 122, 158, 134, 168, 4, (255, 205, 111, 255))
    rrect(d, 138, 158, 158, 168, 4, (255, 141, 128, 255))
    # neck + body
    rrect(d, 92, 190, 164, 221, 9, (27, 63, 77, 255))
    rrect(d, 82, 208, 174, 267, 22, (216, 242, 236, 255))
    ellipse(d, 128, 236, 11, 11, (255, 141, 128, 255))
    return over(img, l)


def av_synthwave():
    img = gradient((35, 16, 86), (122, 26, 127), (220, 115, 60, (255, 140, 72), 120))
    l = alpha_layer(); d = ImageDraw.Draw(l)
    for x, y, r in [(46, 42, 1.7), (206, 56, 1.5), (184, 22, 1.1), (32, 92, 1.2)]:
        ellipse(d, x, y, r, r, (255, 223, 244, 180))
    # sun
    ellipse(d, 128, 130, 76, 76, (255, 208, 77, 255))
    ellipse(d, 128, 130, 60, 60, (255, 133, 107, 255))
    for i, y in enumerate([112, 134, 156, 176]):
        rrect(d, 36, y, 220, y + 8 + i * 2, 4, (122, 26, 127, 0))
        ellipse(d, 128, y + 4 + i, 100, 0, (0, 0, 0, 0))
    # stripes cut into the sun (draw background-coloured bars)
    l2 = alpha_layer(); d2 = ImageDraw.Draw(l2)
    for i, y in enumerate([102, 118, 134, 151, 168, 185]):
        d2.rounded_rectangle(box(44, y, 212, y + 4 + i * 1.8), radius=sc(2), fill=(173, 38, 128, 255))
    img = over(img, l2)
    img = over(img, l)
    l = alpha_layer(); d = ImageDraw.Draw(l)
    # horizon and perspective grid
    rrect(d, 0, 206, 256, 256, 0, (38, 15, 82, 255))
    line(d, [(0, 204), (256, 204)], (255, 106, 213, 220), 3)
    for y, a in [(218, 150), (236, 180), (253, 210)]:
        line(d, [(0, y), (256, y)], (92, 205, 255, a), 2)
    for x in range(-40, 300, 40):
        line(d, [(128 + (x - 128) * 0.3, 204), (x, 256)], (92, 205, 255, 140), 2)
    return over(img, l)


def av_crown():
    img = gradient((109, 42, 190), (43, 19, 97), (135, 150, 255, (255, 122, 221), 160))
    l = alpha_layer(); d = ImageDraw.Draw(l)
    # soft crown backing shadow
    ellipse(d, 128, 225, 92, 18, (24, 10, 53, 120))
    # crown body
    poly(d, [(48, 185), (38, 86), (88, 131), (128, 64), (168, 131), (218, 86), (208, 185)],
         (255, 195, 61, 255))
    poly(d, [(48, 185), (60, 148), (196, 148), (208, 185)], (236, 139, 42, 255))
    rrect(d, 48, 176, 208, 202, 10, (255, 211, 85, 255))
    # jewels
    ellipse(d, 128, 122, 12, 16, (255, 86, 163, 255))
    ellipse(d, 128, 118, 4, 6, (255, 214, 240, 220))
    ellipse(d, 88, 174, 8, 8, (92, 219, 255, 255))
    ellipse(d, 168, 174, 8, 8, (92, 219, 255, 255))
    # tips
    for x, y in [(38, 86), (128, 64), (218, 86)]:
        ellipse(d, x, y, 9, 9, (255, 234, 149, 255))
    return over(img, l)


def av_gamepad():
    img = gradient((255, 221, 83), (250, 137, 51), (88, 45, 236, (255, 246, 192), 170))
    l = alpha_layer(); d = ImageDraw.Draw(l)
    # body silhouette
    rrect(d, 34, 86, 222, 171, 50, (40, 54, 78, 255))
    ellipse(d, 74, 160, 46, 57, (40, 54, 78, 255))
    ellipse(d, 182, 160, 46, 57, (40, 54, 78, 255))
    ellipse(d, 74, 156, 33, 46, (33, 45, 67, 255))
    ellipse(d, 182, 156, 33, 46, (33, 45, 67, 255))
    rrect(d, 43, 97, 213, 160, 38, (56, 73, 102, 255))
    # d-pad
    rrect(d, 69, 120, 103, 134, 4, (224, 237, 252, 255))
    rrect(d, 79, 110, 93, 144, 4, (224, 237, 252, 255))
    # face buttons
    ellipse(d, 180, 115, 9, 9, (255, 101, 116, 255))
    ellipse(d, 196, 134, 9, 9, (255, 207, 81, 255))
    ellipse(d, 163, 134, 9, 9, (82, 220, 167, 255))
    ellipse(d, 180, 153, 9, 9, (87, 165, 255, 255))
    # centre light
    rrect(d, 114, 126, 140, 134, 4, (120, 239, 232, 255))
    return over(img, l)


def av_ghost():
    img = gradient((34, 29, 91), (83, 32, 124), (100, 190, 250, (123, 95, 255), 140))
    l = alpha_layer(); d = ImageDraw.Draw(l)
    for x, y, r in [(40, 52, 1.7), (209, 72, 1.5), (222, 188, 1.2), (50, 200, 1.3)]:
        ellipse(d, x, y, r, r, (238, 226, 255, 190))
    # ghost body
    ellipse(d, 128, 116, 79, 82, (247, 246, 255, 255))
    rrect(d, 49, 116, 207, 206, 68, (247, 246, 255, 255))
    # bottom wavy fringe
    for i, x in enumerate([49, 82, 115, 148, 181]):
        ellipse(d, x + 16, 206, 20, 22, (247, 246, 255, 255))
    for x in [66, 115, 164]:
        ellipse(d, x, 218, 17, 16, (50, 26, 91, 255))
    # eyes and mouth
    ellipse(d, 96, 112, 13, 18, (38, 22, 72, 255))
    ellipse(d, 158, 112, 13, 18, (38, 22, 72, 255))
    ellipse(d, 92, 106, 4, 5, (255, 255, 255, 255))
    ellipse(d, 154, 106, 4, 5, (255, 255, 255, 255))
    ellipse(d, 124, 145, 13, 11, (38, 22, 72, 255))
    ellipse(d, 72, 142, 13, 7, (255, 161, 196, 160))
    ellipse(d, 184, 142, 13, 7, (255, 161, 196, 160))
    # little arm
    ellipse(d, 48, 154, 17, 25, (247, 246, 255, 255))
    return over(img, l)


def av_flame():
    img = gradient((54, 12, 35), (121, 27, 27), (120, 60, 30, (255, 119, 42), 175))
    l = alpha_layer(); d = ImageDraw.Draw(l)
    # outer flame
    poly(d, [(128, 27), (175, 82), (190, 116), (201, 161), (179, 211), (128, 236),
             (78, 220), (51, 172), (64, 126), (92, 100), (99, 62)], (238, 64, 43, 255))
    ellipse(d, 128, 163, 73, 75, (238, 64, 43, 255))
    # middle flame
    poly(d, [(128, 78), (163, 118), (171, 158), (156, 205), (128, 224), (98, 211),
             (81, 171), (93, 132), (111, 112)], (255, 138, 39, 255))
    ellipse(d, 128, 171, 48, 54, (255, 138, 39, 255))
    # inner flame
    poly(d, [(128, 128), (148, 162), (147, 196), (128, 216), (108, 201), (105, 166)], (255, 221, 87, 255))
    ellipse(d, 128, 181, 25, 36, (255, 221, 87, 255))
    ellipse(d, 128, 194, 12, 21, (255, 247, 197, 255))
    # sparks
    for x, y, r in [(69, 78, 4), (190, 95, 5), (207, 58, 3), (47, 118, 3)]:
        ellipse(d, x, y, r, r, (255, 190, 92, 230))
    return over(img, l)


def av_frog():
    img = gradient((108, 224, 132), (24, 139, 112), (68, 30, 180, (218, 255, 148), 170))
    l = alpha_layer(); d = ImageDraw.Draw(l)
    # eye bumps
    ellipse(d, 77, 91, 46, 46, (96, 203, 94, 255))
    ellipse(d, 179, 91, 46, 46, (96, 203, 94, 255))
    # face
    ellipse(d, 128, 151, 94, 77, (118, 222, 108, 255))
    ellipse(d, 128, 178, 55, 43, (166, 241, 145, 255))
    # eyes
    ellipse(d, 77, 91, 31, 31, (251, 250, 227, 255))
    ellipse(d, 179, 91, 31, 31, (251, 250, 227, 255))
    ellipse(d, 82, 97, 13, 16, (28, 47, 48, 255))
    ellipse(d, 174, 97, 13, 16, (28, 47, 48, 255))
    ellipse(d, 78, 91, 4, 5, (255, 255, 255, 255))
    ellipse(d, 170, 91, 4, 5, (255, 255, 255, 255))
    # nostrils & smile
    ellipse(d, 118, 148, 4, 3, (39, 95, 63, 230))
    ellipse(d, 138, 148, 4, 3, (39, 95, 63, 230))
    d.arc(box(86, 156, 170, 206), 18, 162, fill=(35, 86, 60, 255), width=int(sc(7)))
    # cheeks
    ellipse(d, 63, 164, 15, 9, (255, 157, 175, 130))
    ellipse(d, 193, 164, 15, 9, (255, 157, 175, 130))
    return over(img, l)


AVATARS = [
    ("orbit", av_orbit),
    ("fox", av_fox),
    ("cat", av_cat),
    ("astronaut", av_astronaut),
    ("robot", av_robot),
    ("synthwave", av_synthwave),
    ("crown", av_crown),
    ("gamepad", av_gamepad),
    ("ghost", av_ghost),
    ("flame", av_flame),
    ("frog", av_frog),
]


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    pngs = []
    for name, fn in AVATARS:
        img = fn().convert("RGB")
        img = img.resize((SIZE, SIZE), Image.LANCZOS)
        out = os.path.join(OUT_DIR, name + ".png")
        img.save(out, optimize=True)
        pngs.append((name, open(out, "rb").read()))

    lines = [
        "// GENERATED by tools/make_avatars.py - do not edit by hand; edit the",
        "// script and re-run it. Stock avatars for the account picker's avatar",
        "// gallery, 256x256 PNGs compiled into the XEX like the button atlas so",
        "// no extra files are needed on the console. Order matches the gallery.",
        "",
        "#ifndef BUILT_IN_AVATARS_H",
        "#define BUILT_IN_AVATARS_H",
        "",
        "#define BUILT_IN_AVATAR_COUNT %d" % len(pngs),
        "#define BUILT_IN_AVATAR_SIZE %d" % SIZE,
        "",
    ]
    for name, png in pngs:
        lines.append("static const unsigned char kBuiltInAvatarPng%s[%d] =" % (name.capitalize(), len(png)))
        lines.append("{")
        for i in range(0, len(png), 20):
            lines.append("    " + ",".join("0x%02X" % b for b in png[i:i + 20]) + ("," if i + 20 < len(png) else ""))
        lines.append("};")
        lines.append("")
    lines.append("static const unsigned char *const kBuiltInAvatarPngs[BUILT_IN_AVATAR_COUNT] =")
    lines.append("{")
    for name, _ in pngs:
        lines.append("    kBuiltInAvatarPng%s," % name.capitalize())
    lines.append("};")
    lines.append("")
    lines.append("static const unsigned long kBuiltInAvatarPngSizes[BUILT_IN_AVATAR_COUNT] =")
    lines.append("{")
    for _, png in pngs:
        lines.append("    %dUL," % len(png))
    lines.append("};")
    lines.append("")
    lines.append("#endif")
    with open(HEADER, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")

    # Contact sheet for a quick look, not shipped.
    sheet = Image.new("RGB", (256 * 4, 256 * 3), (14, 15, 20))
    for i, (name, png) in enumerate(pngs):
        sheet.paste(Image.open(os.path.join(OUT_DIR, name + ".png")), ((i % 4) * 256, (i // 4) * 256))
    sheet.save(os.path.join(ROOT, "..", "..", "screenshots", "avatars_sheet.png"))
    print("BuiltInAvatars.h: %d avatars, %d bytes of PNG" % (len(pngs), sum(len(p) for _, p in pngs)))


if __name__ == "__main__":
    main()

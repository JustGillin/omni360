"""Generates BoxArtBanner.h: the box art banners compiled into the XEX.

The banner down the left of every box art tile - for a disc game,
Media/Banners/BoxArtBanner.png: green at the top, "XBOX 360" reading
upwards, the logo at the foot. It replaces the header strip each cover's own case insert
carries, which changed design over the console's life, so every tile matches
whichever era its case came from. An Xbox Live Arcade game's tile has its own,
BoxArtBannerXbla.png, an indie game's BoxArtBannerXblig.png, an Original
Xbox game's BoxArtBannerXbo.png, and homebrew's - the Apps, Homebrew and
Emulators pages' - BoxArtBannerHomebrew.png; until there's one, those get
the disc banner too. The rest (Kinect, Platinum Hits, the bold ones and so
on) are there to pick: a kind's in Settings -> Library -> Box art banners,
and a game's own with Y -> Change banner. Each has a word for settings.txt
and the kind it was made for, which the pickers list first.

Each is drawn sideways, 512 x 94, as the strip across the top of a real
case: the logo on the left, the bar along the bottom - easier to make and
edit. This script turns it a quarter turn anticlockwise, to 94 x 512: in the
512 x 512 tile, the banner takes the left 94 pixels and the front of the
case the other 418 (CoverArt.h's COVER_BANNER_W and COVER_FRONT_W). The
upright PNGs are compiled in and decoded by PngDecode.cpp on the cover
worker, the same way the button atlas is.

Run from the repo root:  python tools/make_box_banner.py
"""

import io
import os
import struct

from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MEDIA = os.path.join(ROOT, 'Media', 'Banners')
OUTPUT = os.path.join(ROOT, 'src', 'BoxArtBanner.h')

DRAWN = (512, 94)    # as they're kept in Media/Banners
EXPECTED = (94, 512) # as the console gets them

# The kinds of game, as CoverArt.cpp's BANNER_* numbers them.
KINDS = {'disc': 0, 'arcade': 1, 'xbox': 2, 'homebrew': 3, 'indie': 4, 'app': 5, 'emulator': 6, 'port': 7}
OWN_BANNER_KINDS = 5 # the kinds with a banner of their own; apps, emulators and ports start on homebrew's

# (file in Media/Banners, its word in settings.txt, the kind it's made for,
# required). The first five are each kind's own, in KINDS' order: banner k
# is kind k's until Settings says otherwise. Add new ones at the end - a
# word, once used, mustn't change.
BANNERS = [
    ('BoxArtBanner.png', '360', 'disc', True),
    ('BoxArtBannerXbla.png', 'arcade', 'arcade', False),
    ('BoxArtBannerXbo.png', 'xbox', 'xbox', False),
    ('BoxArtBannerHomebrew.png', 'homebrew', 'homebrew', False),
    ('BoxArtBannerXblig.png', 'indie', 'indie', False),
    ('BoxArtBannerKinect.png', '360-kinect', 'disc', False),
    ('BoxArtBannerLive.png', '360-live', 'disc', False),
    ('BoxArtBannerLiveOnly.png', '360-only', 'disc', False),
    ('BoxArtBannerPlat.png', '360-platinum', 'disc', False),
    ('BoxArtBannerPlatAlt.png', '360-platinum-2', 'disc', False),
    ('BoxArtBannerKinectAlt.png', 'kinect-bold', 'disc', False),
    ('BoxArtBannerXblaAlt.png', 'arcade-white', 'arcade', False),
    ('BoxArtBannerXblaAltB.png', 'arcade-bold', 'arcade', False),
    ('BoxArtBannerXboAlt.png', 'xbox-2', 'xbox', False),
    ('BoxArtBannerXboAltOnly.png', 'xbox-only', 'xbox', False),
    ('BoxArtBannerXboPlat.png', 'xbox-platinum', 'xbox', False),
    ('BoxArtBannerHomebrewAlt.png', 'homebrew-bold', 'homebrew', False),
    ('BoxArtBannerAppAlt.png', 'app-bold', 'app', False),
    ('BoxArtBannerXbligAlt.png', 'indie-bold', 'indie', False),
    ('BoxArtBannerClassics.png', '360-classics', 'disc', False),
    ('BoxArtBanner360Alt.png', '360-bold', 'disc', False),
    ('BoxArtBannerXboAltB.png', 'xbox-bold', 'xbox', False),
    ('BoxArtBannerPortAlt.png', 'port-bold', 'port', False),
    ('BoxArtBannerEmulatorAlt.png', 'emulator-bold', 'emulator', False),
]


def read_banner(name, required):
    path = os.path.join(MEDIA, name)
    if not os.path.exists(path):
        if required:
            raise SystemExit('%s is missing' % path)
        return None
    png = open(path, 'rb').read()
    if png[:8] != b'\x89PNG\r\n\x1a\n':
        raise SystemExit('%s is not a PNG' % path)
    width, height = struct.unpack('>II', png[16:24])
    if (width, height) != DRAWN:
        raise SystemExit('%s is %dx%d; it has to be %dx%d, drawn sideways' % ((path, width, height) + DRAWN))
    image = Image.open(io.BytesIO(png))
    if image.mode in ('RGBA', 'LA', 'P'):
        # A banner is solid on a case: anything see-through - an edge row
        # left soft by the drawing program - goes onto white, rather than
        # showing what's behind the tile.
        rgba = image.convert('RGBA')
        flat = Image.new('RGBA', rgba.size, (255, 255, 255, 255))
        flat.alpha_composite(rgba)
        image = flat.convert('RGB')
    upright = image.rotate(90, expand=True) # a quarter turn anticlockwise: the logo to the foot
    assert upright.size == EXPECTED
    out = io.BytesIO()
    upright.save(out, 'PNG', optimize=True)
    return out.getvalue()


def array_lines(symbol, png):
    if png is None:
        # Not there yet: an empty one, which CoverArt.cpp takes as "use the
        # disc banner".
        return ['static const unsigned long %sSize = 0;' % symbol,
                'static const unsigned char %s[1] = { 0 };' % symbol, '']
    lines = ['static const unsigned long %sSize = %d;' % (symbol, len(png)),
             'static const unsigned char %s[%d] =' % (symbol, len(png)),
             '{']
    for i in range(0, len(png), 16):
        lines.append('    ' + ', '.join('0x%02X' % b for b in png[i:i + 16]) + ',')
    lines += ['};', '']
    return lines


lines = [
    '// GENERATED by tools/make_box_banner.py - do not edit by hand; edit',
    '// the PNGs in Media/Banners (drawn sideways) and re-run the script.',
    '//',
    '// The banners down the left of the box art tiles, as upright PNG bytes,',
    "// and kBoxArtBanners: each one's word in settings.txt and the kind of",
    "// game it was made for (CoverArt.cpp's BANNER_*). An empty one isn't",
    '// there yet; a tile then gets the disc banner.',
    '',
    '#ifndef BOX_ART_BANNER_H',
    '#define BOX_ART_BANNER_H',
    '',
    '#define BOX_ART_BANNER_WIDTH  %d' % EXPECTED[0],
    '#define BOX_ART_BANNER_HEIGHT %d' % EXPECTED[1],
    '',
]
symbols = []
for name, word, kind, required in BANNERS:
    symbol = 'k' + os.path.splitext(name)[0] + 'Png'
    symbols.append(symbol)
    png = read_banner(name, required)
    lines += array_lines(symbol, png)
    print('%s: %s' % (name, '%d bytes of PNG' % len(png) if png is not None else 'not there - left empty'))
assert len(set(w for _, w, _, _ in BANNERS)) == len(BANNERS), 'two banners share a word'
assert [k for _, _, k, _ in BANNERS[:OWN_BANNER_KINDS]] == sorted(KINDS, key=KINDS.get)[:OWN_BANNER_KINDS], 'the first are the kinds, in order'
lines += ['struct BoxArtBannerPng',
          '{',
          '    const unsigned char *png;',
          '    unsigned long size;',
          '    const char *word; // in settings.txt and CustomCovers\\Banners.txt',
          '    int kind;         // the kind of game it is made for: BANNER_*',
          '};',
          '',
          '#define BOX_ART_BANNER_COUNT %d' % len(BANNERS),
          'static const BoxArtBannerPng kBoxArtBanners[BOX_ART_BANNER_COUNT] = {']
for (name, word, kind, _), symbol in zip(BANNERS, symbols):
    lines.append('    { %s, %sSize, "%s", %d }, // %s' % (symbol, symbol, word, KINDS[kind], name))
lines += ['};', '', '#endif', '']

open(OUTPUT, 'w', newline='\r\n').write('\n'.join(lines))
print('wrote %s' % OUTPUT)

"""Makes the typeface Omni360 draws Arabic in: Noto Sans Arabic with Noto
Sans's Latin added, made into something the console's text drawing can use.

    python tools/make_arabic_font.py <folder with the four .ttf files>

The folder needs NotoSansArabic-Regular.ttf, NotoSansArabic-SemiBold.ttf,
NotoSans-Regular.ttf and NotoSans-SemiBold.ttf - the hinted TTFs from
github.com/notofonts/notofonts.github.io (fonts/NotoSansArabic and
fonts/NotoSans), under the SIL Open Font License, whose text is in
Media/Fonts/OFL.txt. Writes:

    Media/Fonts/NotoSansArabic-Omni360-Regular.ttf
    Media/Fonts/NotoSansArabic-Omni360-SemiBold.ttf

then run tools/make_font_data.py. Needs fontTools (pip install fonttools).

What the console needs, found on hardware (issue #162, 2026-12-25):

- XUI draws each character's own glyph: it joins nothing and doesn't
  reorder. Omni360 does both itself (src/ArabicText.cpp), turning the
  letters into their joined forms - Unicode's Arabic Presentation Forms-B,
  U+FE70-FEFF, and two of Forms-A - so those are kept, and the font's own shaping tables
  (GSUB, GPOS, GDEF) go: nothing reads them.
- A glyph made of others - Noto's yeh is a dotless yeh plus "two dots
  below" - was drawn without its parts, so every glyph is flattened into
  plain outlines.
- Latin taken from a second font sat higher than the Arabic beside it, so
  Noto Sans's Latin is copied into this one: one font, one baseline. Both
  are 1000 units to the em.
"""

import os
import sys

from fontTools.ttLib import TTFont
from fontTools import subset
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.pens.recordingPen import DecomposingRecordingPen

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONTS = os.path.join(ROOT, 'Media', 'Fonts')

ARABIC = (set(range(0x0600, 0x0700))            # letters, digits, punctuation
          | set(range(0xFE70, 0xFF00))          # their joined forms
          | {0xFBE8, 0xFBE9}                    # alef maksura's start, middle
          | {0x200C, 0x200D, 0x200E, 0x200F})   # joiners, direction marks
LATIN = (set(range(0x20, 0x7F)) | set(range(0xA0, 0x180))
         | set(range(0x2010, 0x2028)) | set(range(0x2030, 0x2040))
         | {0x2122, 0x2190, 0x2191, 0x2192, 0x2193, 0x00D7, 0x2026, 0x20AC})


def cut(path, unicodes):
    options = subset.Options()
    options.layout_features = []
    options.drop_tables += ['GSUB', 'GPOS', 'GDEF', 'kern']
    options.hinting = False
    options.name_IDs = ['*']
    options.notdef_outline = True
    font = TTFont(path)
    sub = subset.Subsetter(options)
    sub.populate(unicodes=unicodes)
    sub.subset(font)
    return font


def flatten(font):
    """Every composite glyph drawn out into plain outlines."""
    glyf = font['glyf']
    glyphs = font.getGlyphSet()
    for name in font.getGlyphOrder():
        if glyf[name].isComposite():
            recorded = DecomposingRecordingPen(glyphs)
            glyphs[name].draw(recorded)
            pen = TTGlyphPen(None)
            recorded.replay(pen)
            glyf[name] = pen.glyph()


def add_latin(font, latin):
    """latin's glyphs and characters copied into font, where it has none of
    its own for them."""
    cmap = font.getBestCmap()
    order = list(font.getGlyphOrder())
    glyf, hmtx = font['glyf'], font['hmtx']
    lglyphs = latin['glyf']
    added = {}
    for code, name in latin.getBestCmap().items():
        if code in cmap:
            continue
        new = added.get(name)
        if new is None:
            new = 'lat.' + name
            order.append(new)
            glyf.glyphs[new] = lglyphs[name]
            hmtx.metrics[new] = latin['hmtx'].metrics[name]
            added[name] = new
        for table in font['cmap'].tables:
            if table.isUnicode():
                table.cmap[code] = new
    font.setGlyphOrder(order)
    glyf.glyphOrder = order
    return len(added)


def name(font, family):
    for rec in list(font['name'].names):
        if rec.nameID in (1, 2, 3, 4, 6, 16, 17):
            font['name'].removeNames(nameID=rec.nameID)
    font['name'].setName(family, 1, 3, 1, 0x409)
    font['name'].setName('Regular', 2, 3, 1, 0x409)
    font['name'].setName(family + ' Omni360', 3, 3, 1, 0x409)
    font['name'].setName(family, 4, 3, 1, 0x409)
    font['name'].setName(family.replace(' ', ''), 6, 3, 1, 0x409)


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 1
    src = sys.argv[1]
    for weight, family in (('Regular', 'Noto Sans Arabic'), ('SemiBold', 'Noto Sans Arabic SemiBold')):
        font = cut(os.path.join(src, 'NotoSansArabic-%s.ttf' % weight), ARABIC)
        latin = cut(os.path.join(src, 'NotoSans-%s.ttf' % weight), LATIN)
        flatten(font)
        flatten(latin)
        assert font['head'].unitsPerEm == latin['head'].unitsPerEm
        n = add_latin(font, latin)
        name(font, family)
        out = os.path.join(FONTS, 'NotoSansArabic-Omni360-%s.ttf' % weight)
        font.save(out)
        check = TTFont(out)
        composites = sum(1 for g in check.getGlyphOrder() if check['glyf'][g].isComposite())
        assert composites == 0, composites
        print('%s: %d glyphs (%d Latin), %d KB' % (out, len(check.getGlyphOrder()), n,
                                                    os.path.getsize(out) // 1024))
    return 0


if __name__ == '__main__':
    sys.exit(main())

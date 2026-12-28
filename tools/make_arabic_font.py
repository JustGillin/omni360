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
    src/ArabicExtraLetters.h

then run tools/make_font_data.py. Needs fontTools and uharfbuzz (pip
install fonttools uharfbuzz).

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
- Letters past Arabic's own (U+0621-064A) that Kurdish Sorani and Persian
  write with - peh, gaf, keheh, farsi yeh, ae, reh and lam and yeh with a
  small v... - mostly have no Presentation Forms, and Noto builds their
  joined forms at draw time from a bare letter and its dots, placed by
  anchors. Each is shaped here with HarfBuzz, alone, at a word's end, start
  and middle, and the pieces drawn into one glyph at a private-use code
  point, U+F8A0 on (EXTRA_BASE). src/ArabicExtraLetters.h, written beside
  the fonts, tells ArabicText.cpp where each letter's forms are.
"""

import os
import sys

from fontTools.ttLib import TTFont
from fontTools import subset
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.pens.recordingPen import DecomposingRecordingPen
from fontTools.pens.transformPen import TransformPen
import uharfbuzz as hb

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONTS = os.path.join(ROOT, 'Media', 'Fonts')

ARABIC = (set(range(0x0600, 0x0700))            # letters, digits, punctuation
          | set(range(0xFE70, 0xFF00))          # their joined forms
          | {0xFBE8, 0xFBE9}                    # alef maksura's start, middle
          | {0x200C, 0x200D, 0x200E, 0x200F})   # joiners, direction marks
LATIN = (set(range(0x20, 0x7F)) | set(range(0xA0, 0x180))
         | set(range(0x2010, 0x2028)) | set(range(0x2030, 0x2040))
         | {0x2122, 0x2190, 0x2191, 0x2192, 0x2193, 0x00D7, 0x2026, 0x20AC})


# The letters given forms of their own: (code, dual-joining). A dual-joining
# letter gets four forms, in Presentation Forms-B's order - alone, end,
# start, middle; a right-joining one, alone and end. In this order from
# EXTRA_BASE, and then lam with a small v and alef as one, alone and end,
# as lam and alef are (LAMV_ALEF).
EXTRA_LETTERS = [
    (0x067E, True),   # peh
    (0x0686, True),   # tcheh
    (0x0695, False),  # reh with small v below (Sorani's rr)
    (0x0698, False),  # jeh
    (0x06A4, True),   # veh
    (0x06A9, True),   # keheh
    (0x06AF, True),   # gaf
    (0x06B5, True),   # lam with small v (Sorani's ll)
    (0x06BE, True),   # heh doachashmee
    (0x06C6, False),  # oe
    (0x06CC, True),   # farsi yeh
    (0x06CE, True),   # yeh with small v
    (0x06D5, False),  # ae
]
EXTRA_BASE = 0xF8A0
ZWJ = '\u200d'


def extra_forms():
    """[(code, text to shape)] for every form, from EXTRA_BASE on."""
    forms = []
    at = EXTRA_BASE
    for code, dual in EXTRA_LETTERS:
        ch = chr(code)
        shapes = [ch, ZWJ + ch] + ([ch + ZWJ, ZWJ + ch + ZWJ] if dual else [])
        for text in shapes:
            forms.append((at, text))
            at += 1
    lamv_alef = at
    forms.append((at, '\u06b5\u0627'))
    forms.append((at + 1, ZWJ + '\u06b5\u0627'))
    return forms, lamv_alef


def add_extra_forms(font, path):
    """Each form in extra_forms shaped from the whole font at path and drawn
    into font as one glyph at its code point."""
    data = open(path, 'rb').read()
    face = hb.Face(data)
    hbfont = hb.Font(face)
    hbfont.scale = (face.upem, face.upem)
    whole = TTFont(path)
    names = whole.getGlyphOrder()
    source = whole.getGlyphSet()
    order = list(font.getGlyphOrder())
    glyf, hmtx = font['glyf'], font['hmtx']
    forms, lamv_alef = extra_forms()
    for code, text in forms:
        buf = hb.Buffer()
        buf.add_str(text)
        buf.guess_segment_properties()
        hb.shape(hbfont, buf, {})
        pen = TTGlyphPen(None)
        x = 0
        for info, pos in zip(buf.glyph_infos, buf.glyph_positions):
            if text[info.cluster] == ZWJ:
                continue  # the joiner, there for the letter's joining only
            gname = names[info.codepoint]
            recorded = DecomposingRecordingPen(source)
            source[gname].draw(recorded)
            recorded.replay(TransformPen(pen, (1, 0, 0, 1, x + pos.x_offset, pos.y_offset)))
            x += pos.x_advance
        new = 'extra.%04X' % code
        glyph = pen.glyph()
        glyph.recalcBounds(None)
        order.append(new)
        glyf.glyphs[new] = glyph
        hmtx.metrics[new] = (x, glyph.xMin if glyph.numberOfContours else 0)
        for table in font['cmap'].tables:
            if table.isUnicode():
                table.cmap[code] = new
    font.setGlyphOrder(order)
    glyf.glyphOrder = order
    return len(forms), lamv_alef


def write_header(lamv_alef):
    out = os.path.join(ROOT, 'src', 'ArabicExtraLetters.h')
    lines = ['// Generated by tools/make_arabic_font.py - edit that, not this.',
             '//',
             '// The letters past U+064A that ArabicText.cpp joins, and where the',
             '// Arabic font keeps their forms (private-use code points, from',
             '// 0x%04X): alone, end, start, middle - the last two for a dual-joining' % EXTRA_BASE,
             '// letter only.',
             '',
             '#ifndef ARABIC_EXTRA_LETTERS_H',
             '#define ARABIC_EXTRA_LETTERS_H',
             '',
             'struct ArabicExtraLetter',
             '{',
             '    WCHAR code;',
             '    bool dual;   // joins on both sides; else to the letter before only',
             '    WCHAR first; // its alone form',
             '};',
             '',
             'static const ArabicExtraLetter kArabicExtraLetters[] = {']
    at = EXTRA_BASE
    for code, dual in EXTRA_LETTERS:
        lines.append('    { 0x%04X, %s, 0x%04X },' % (code, 'true' if dual else 'false', at))
        at += 4 if dual else 2
    lines += ['};',
              '',
              '// Lam with a small v and alef, as one: alone, and end one after.',
              '#define ARABIC_LAMV_ALEF 0x%04X' % lamv_alef,
              '',
              '#endif',
              '']
    with open(out, 'w', newline='\r\n') as f:
        f.write('\n'.join(lines))
    return out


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
        extra, lamv_alef = add_extra_forms(font, os.path.join(src, 'NotoSansArabic-%s.ttf' % weight))
        name(font, family)
        out = os.path.join(FONTS, 'NotoSansArabic-Omni360-%s.ttf' % weight)
        font.save(out)
        check = TTFont(out)
        composites = sum(1 for g in check.getGlyphOrder() if check['glyf'][g].isComposite())
        assert composites == 0, composites
        print('%s: %d glyphs (%d Latin, %d extra forms), %d KB' % (out, len(check.getGlyphOrder()), n, extra,
                                                                    os.path.getsize(out) // 1024))
    print(write_header(lamv_alef))
    return 0


if __name__ == '__main__':
    sys.exit(main())

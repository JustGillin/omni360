"""Makes the Chinese typeface Omni360 draws Simplified Chinese in: Noto Sans
SC, cut down to the characters the Chinese language file uses.

    python tools/make_cjk_font.py path/to/NotoSansSC[wght].ttf

The full font is 17 MB, too big to carry in the XEX, so this keeps only
Latin (game names, numbers), Cyrillic, common punctuation, and every character in
Languages/zh-cn.txt. Writes, at weight 400 and 600:

    Media/Fonts/NotoSansSC-Subset-Regular.ttf
    Media/Fonts/NotoSansSC-Subset-SemiBold.ttf

then run tools/make_font_data.py. Run this again whenever zh-cn.txt changes:
a character the subset hasn't got is drawn as nothing.

The variable font is from github.com/google/fonts (ofl/notosanssc), under
the SIL Open Font License, whose text is in Media/Fonts/OFL.txt. Needs
fontTools (pip install fonttools).
"""

import os
import sys

from fontTools.ttLib import TTFont
from fontTools.varLib import instancer
from fontTools import subset

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONTS = os.path.join(ROOT, 'Media', 'Fonts')
LANG = os.path.join(ROOT, 'Languages', 'zh-cn.txt')


def characters():
    chars = set(range(0x20, 0x7F)) | set(range(0xA0, 0x180))
    chars |= set(range(0x2010, 0x2070)) | set(range(0x3000, 0x3040)) | set(range(0xFF00, 0xFFF0))
    chars |= set(range(0x400, 0x530))  # Cyrillic: Русский on the language list
    chars |= {0x2122, 0x2190, 0x2191, 0x2192, 0x2193, 0x2026, 0x00D7}
    with open(LANG, encoding='utf-8') as f:
        chars |= {ord(c) for c in f.read() if ord(c) >= 0x20}
    return chars


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 1
    chars = characters()
    for weight, suffix in ((400, 'Regular'), (600, 'SemiBold')):
        font = TTFont(sys.argv[1])
        font = instancer.instantiateVariableFont(font, {'wght': weight})
        options = subset.Options()
        options.layout_features = ['*']
        options.name_IDs = ['*']
        options.notdef_outline = True
        sub = subset.Subsetter(options)
        sub.populate(unicodes=chars)
        sub.subset(font)
        # The instancer leaves the variable font's default names (Thin).
        family = 'Noto Sans SC' if weight == 400 else 'Noto Sans SC SemiBold'
        for rec in list(font['name'].names):
            if rec.nameID in (1, 2, 3, 4, 6, 16, 17):
                font['name'].removeNames(nameID=rec.nameID)
        font['name'].setName(family, 1, 3, 1, 0x409)
        font['name'].setName('Regular', 2, 3, 1, 0x409)
        font['name'].setName(family + ' Omni360 subset', 3, 3, 1, 0x409)
        font['name'].setName(family, 4, 3, 1, 0x409)
        font['name'].setName(family.replace(' ', ''), 6, 3, 1, 0x409)
        out = os.path.join(FONTS, 'NotoSansSC-Subset-%s.ttf' % suffix)
        font.save(out)
        print('%s: %d characters, %d KB' % (out, len(chars), os.path.getsize(out) // 1024))
    return 0


if __name__ == '__main__':
    sys.exit(main())

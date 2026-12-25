/*
FILE : BoldBanner.cpp
PROJECT : Omni360
DESCRIPTION : The bold box art banners' pictures, drawn from their words - see
              BoldBanner.h.

Laid out flat, 512 x 94, as the original pictures were made, then turned a
quarter left to stand upright. The measures are those of the
pictures these replaced (App, Kinect and Arcade, in Segoe UI Semibold at
45 px): capitals 31.5 px
tall (1434 of its 2048 units, as Selawik's are), on a line 59 px down, 15 px
in from the end they're aligned to.
*/
#include "BoldBanner.h"
#include "CoverArt.h" // COVER_SIZE, COVER_BANNER_W
#include "UiText.h"   // UiBuiltInBannerFont
#include "ArabicText.h"
#include "Strings.h"    // LanguageNeedsArabic

#include <xtl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#pragma warning(push)
#pragma warning(disable : 4244 4245 4701 4100 4127 4189 4456 4457 4702)
#include "../stb/stb_truetype.h"
#pragma warning(pop)

#define FLAT_W   COVER_SIZE     // along the banner
#define FLAT_H   COVER_BANNER_W // across it
#define CAP_H    31.5f
#define CAP_TOP  27.5f // so the line is 59 px down
#define MARGIN   15.0f
#define MAX_CHARS 64
#define FACES    4 // Selawik, Open Sans, Noto Sans SC, Noto Sans Arabic: UiBuiltInBannerFont

struct BannerFace
{
    stbtt_fontinfo info;
    float scale; // font units to pixels, for CAP_H capitals
    bool ok;
};

static void OpenFaces(BannerFace *faces)
{
    for (int i = 0; i < FACES; ++i)
    {
        BannerFace &f = faces[i];
        f.ok = false;
        unsigned long size = 0;
        const unsigned char *data = UiBuiltInBannerFont(i, &size);
        if (data == NULL || size == 0 || !stbtt_InitFont(&f.info, data, stbtt_GetFontOffsetForIndex(data, 0)))
            continue;
        int x0, y0, x1, y1;
        if (stbtt_GetCodepointBox(&f.info, 'H', &x0, &y0, &x1, &y1) && y1 > 0)
            f.scale = CAP_H / (float)y1;
        else
            f.scale = stbtt_ScaleForPixelHeight(&f.info, CAP_H * 1.4f);
        f.ok = true;
    }
}

// UTF-8 to code points; a broken byte is skipped.
static int Decode(const char *s, unsigned long *out, int max)
{
    int n = 0;
    const unsigned char *p = (const unsigned char *)(s != NULL ? s : "");
    while (*p != 0 && n < max)
    {
        unsigned long c = *p++;
        int more = 0;
        if (c >= 0xF0) { c &= 0x07; more = 3; }
        else if (c >= 0xE0) { c &= 0x0F; more = 2; }
        else if (c >= 0xC0) { c &= 0x1F; more = 1; }
        else if (c >= 0x80) continue;
        for (; more > 0 && (*p & 0xC0) == 0x80; --more)
            c = (c << 6) | (*p++ & 0x3F);
        if (more == 0)
            out[n++] = c;
    }
    return n;
}

struct Placed
{
    int face, glyph;
    float x; // pen position, before scaling by fit
};

unsigned long *DrawBoldBanner(const char *utf8, unsigned long colour, int align)
{
    unsigned long *flat = (unsigned long *)malloc((size_t)FLAT_W * FLAT_H * 4);
    unsigned long *upright = (unsigned long *)malloc((size_t)FLAT_W * FLAT_H * 4);
    if (flat == NULL || upright == NULL)
    {
        free(flat);
        free(upright);
        return NULL;
    }
    for (int i = 0; i < FLAT_W * FLAT_H; ++i)
        flat[i] = colour | 0xFF000000UL;

    BannerFace local[FACES]; // opened each call - cheap - so any thread may draw
    OpenFaces(local);

    unsigned long chars[MAX_CHARS];
    int count = Decode(utf8, chars, MAX_CHARS);

    // Arabic joined and turned round, as UiText does it (ArabicText.h):
    // what's laid out here is what's seen, left to right.
    WCHAR wide[MAX_CHARS + 1], visual[MAX_CHARS + 1];
    for (int i = 0; i < count; ++i)
        wide[i] = chars[i] <= 0xFFFF ? (WCHAR)chars[i] : (WCHAR)0xFFFD;
    wide[count] = 0;
    if (ArabicTextHas(wide))
    {
        count = ArabicTextVisual(wide, visual, MAX_CHARS + 1, LanguageNeedsArabic());
        for (int i = 0; i < count; ++i)
            chars[i] = visual[i];
    }
    Placed placed[MAX_CHARS];
    int n = 0;
    float pen = 0.0f, inkL = 1e9f, inkR = -1e9f;
    int prevFace = -1, prevGlyph = 0;
    for (int i = 0; i < count; ++i)
    {
        // The first face with the letter; a space from the first.
        int face = -1, glyph = 0;
        for (int f = 0; f < FACES && face < 0; ++f)
        {
            if (!local[f].ok)
                continue;
            glyph = stbtt_FindGlyphIndex(&local[f].info, (int)chars[i]);
            if (glyph != 0 || chars[i] == ' ')
                face = f;
        }
        if (face < 0)
            continue; // in none of them
        const BannerFace &bf = local[face];
        if (prevFace == face && prevGlyph != 0)
            pen += stbtt_GetGlyphKernAdvance(&bf.info, prevGlyph, glyph) * bf.scale;
        int advance = 0, bearing = 0;
        stbtt_GetGlyphHMetrics(&bf.info, glyph, &advance, &bearing);
        int x0, y0, x1, y1;
        if (stbtt_GetGlyphBox(&bf.info, glyph, &x0, &y0, &x1, &y1) && x1 > x0)
        {
            if (pen + x0 * bf.scale < inkL)
                inkL = pen + x0 * bf.scale;
            if (pen + x1 * bf.scale > inkR)
                inkR = pen + x1 * bf.scale;
        }
        placed[n].face = face;
        placed[n].glyph = glyph;
        placed[n].x = pen;
        ++n;
        pen += advance * bf.scale;
        prevFace = face;
        prevGlyph = glyph;
    }

    if (inkR > inkL)
    {
        // Smaller if it won't fit, kept in the middle across.
        const float room = FLAT_W - 2.0f * MARGIN;
        const float fit = (inkR - inkL) > room ? room / (inkR - inkL) : 1.0f;
        const float baseline = CAP_TOP + CAP_H * 0.5f + CAP_H * fit * 0.5f;
        const float width = (inkR - inkL) * fit;
        float start;
        if (align == BOLD_ALIGN_RIGHT)
            start = FLAT_W - MARGIN - width;
        else if (align == BOLD_ALIGN_CENTRE)
            start = (FLAT_W - width) * 0.5f;
        else
            start = MARGIN;
        const float shift = start - inkL * fit;

        for (int i = 0; i < n; ++i)
        {
            const BannerFace &bf = local[placed[i].face];
            const float s = bf.scale * fit;
            const float x = shift + placed[i].x * fit;
            const float ix = floorf(x);
            int w = 0, h = 0, xoff = 0, yoff = 0;
            unsigned char *bits = stbtt_GetGlyphBitmapSubpixel(&bf.info, s, s, x - ix, 0.0f, placed[i].glyph, &w, &h,
                                                               &xoff, &yoff);
            if (bits == NULL)
                continue;
            const int left = (int)ix + xoff, top = (int)floorf(baseline) + yoff;
            for (int y = 0; y < h; ++y)
            {
                const int fy = top + y;
                if (fy < 0 || fy >= FLAT_H)
                    continue;
                for (int xx = 0; xx < w; ++xx)
                {
                    const int fx = left + xx;
                    const int a = bits[y * w + xx];
                    if (fx < 0 || fx >= FLAT_W || a == 0)
                        continue;
                    // White over what's there: letters that touch don't darken.
                    const unsigned long p = flat[fy * FLAT_W + fx];
                    const int r = (p >> 16) & 0xFF, g = (p >> 8) & 0xFF, b = p & 0xFF;
                    flat[fy * FLAT_W + fx] = 0xFF000000UL | ((unsigned long)(r + (255 - r) * a / 255) << 16) |
                                             ((unsigned long)(g + (255 - g) * a / 255) << 8) |
                                             (unsigned long)(b + (255 - b) * a / 255);
                }
            }
            stbtt_FreeBitmap(bits, NULL);
        }
    }

    // A quarter turn left: the flat start ends up at the bottom.
    for (int uy = 0; uy < FLAT_W; ++uy)
        for (int ux = 0; ux < FLAT_H; ++ux)
            upright[uy * FLAT_H + ux] = flat[ux * FLAT_W + (FLAT_W - 1 - uy)];
    free(flat);
    return upright;
}

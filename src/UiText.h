/*
FILE : UiText.h
PROJECT : Omni360
DESCRIPTION : The UI's text renderer, backed by XUI rasterising a TrueType
              file directly.

This replaced ATG::Font, which drew from a bitmap atlas baked at one fixed
size by the XDK's FontMaker. That cost two things:

  - Sharpness. The atlas had a 28px strike while the layout wants 22px, so
    every string was resampled away from 1:1 and small text was visibly soft.
    XUI rasterises at whatever size is asked for, so text is drawn at its
    real size rather than scaled to it.

  - Characters. The atlas stopped at codepoint 0x7F, so a trademark or
    registered sign - both of which appear in real title names - had nothing
    to draw and came out as a gap. A TrueType file has no such ceiling.

It also lets the repo ship selawk.ttf unmodified, which is what the SIL Open
Font License contemplates, instead of a derived atlas that cannot keep the
font's name.

The class deliberately mirrors ATG::Font's shape - same method names, same
signatures, same flag values - so switching over changed the type of one
variable rather than forty-six call sites. Sizing still goes through
SetScaleFactors for the same reason: every caller already spoke that
language, and a migration that rewrites every call site is a migration that
introduces bugs in every call site.

ATG::Font is still in the build and still used by ATG::Console for the
pre-UI log output, which has to work before any of this is initialised.
*/

#ifndef __UiText_h
#define __UiText_h

#include <xtl.h>

// Text seen through Home's camera: drawn at zoom times its size, then moved
// by (x, y) pixels. 1, 0, 0 is as written.
// A built-in font's TrueType bytes, for the bold box art banners
// (BoldBanner.cpp): 0 Selawik Semibold, 1 Open Sans SemiBold, 2 Noto Sans SC
// SemiBold, 3 Noto Sans Arabic SemiBold. NULL past those.
const unsigned char *UiBuiltInBannerFont(int which, unsigned long *size);

void UiTextSetCamera(float zoom, float x, float y);
// Home's 16:9 band on a 4:3 screen, in screen pixels: text and icons that
// start outside it aren't drawn (GameListUI's ApplyClip cuts quads to it).
// Off when bottom isn't past top.
void UiTextSetBand(float top, float bottom);
// Text faded out: its colour's alpha times `fade`. 1 is as written.
void UiTextSetFade(float fade);

// Text drawn and measured since the start, and the time it took (timebase
// ticks), for the frame meter in GameListUI.cpp.
struct UiTextTally
{
    unsigned long drawn, measured;
    unsigned __int64 drawTicks, measureTicks;
};
extern UiTextTally g_uiTextTally;

// Same values ATG::Font uses, so callers can keep passing ATGFONT_* without
// caring which renderer is underneath.
#define UITEXT_LEFT       0x00000000
#define UITEXT_RIGHT      0x00000001
#define UITEXT_CENTER_X   0x00000002
#define UITEXT_CENTER_Y   0x00000004
#define UITEXT_TRUNCATED  0x00000008

// The typefaces the UI can draw in; the theme picks one. Every face is sized
// and placed to match Selawik's capitals, measured on the console, so the
// layout - written against Selawik - holds whichever is drawn.
enum UiFace
{
    UI_FACE_SELAWIK,   // the Xbox 360 theme's, and the fallback for any other
    UI_FACE_OPEN_SANS, // the Series and Light themes'
    UI_FACE_SPACE_GROTESK, // the Original Xbox theme's
    UI_FACE_BARLOW,    // presets anyone can pick, from Google Fonts
    UI_FACE_TITILLIUM,
    UI_FACE_CHAKRA_PETCH,
    UI_FACE_CUSTOM,    // a TrueType file of your own: SetCustomFace says which
    UI_FACE_NOTO_SC,   // Chinese, whatever the theme picks: never chosen itself
    UI_FACE_CUSTOM_HEADING, // a TrueType file of your own for headings: SetCustomHeadingFace
    UI_FACE_NOTO_ARABIC, // Arabic, whatever the theme picks: never chosen itself
    UI_FACE_COUNT
};

class UiFont
{
public:
    UiFont();

    // Brings XUI up against the device ATG::Console already created, loads
    // the typeface, and works out how point sizes map to pixels on this
    // device. The path argument is accepted and ignored - it exists so the
    // call site reads the same as it did with ATG::Font.
    HRESULT Create(const char *ignoredLegacyPath);
    void    Destroy();

    // Brackets a run of DrawText calls. Maps to XuiRenderBegin/XuiRenderEnd.
    //
    // Begin clears with a fully transparent colour, which on hardware leaves
    // everything already drawn this frame intact - confirmed before any of
    // this was built on top of it. That is what lets XUI text sit over the
    // quad path rather than replacing it.
    void Begin();
    void End();

    // Sets the size for subsequent draws, as a multiple of the UI's design
    // text height. Both axes are taken, for signature compatibility, but only
    // the X value is used - XUI has no independent vertical scale, and no
    // caller ever passed different values.
    void SetScaleFactors(float scaleX, float scaleY);

    // Bold or regular for subsequent draws and measurements. Selawik Bold is
    // a second typeface, loaded beside the regular one; if it couldn't be,
    // bold quietly draws regular instead.
    void SetBold(bool bold);

    // The typeface for subsequent draws (UI_FACE_*). Before Create it only
    // records the choice. A face that can't be loaded draws Selawik instead.
    void SetFace(int face);

    // SetFace's face again - after the language changes, as a language
    // written in Cyrillic draws a face without its letters in Open Sans.
    void RefreshFace();

    // The face text is actually drawn in: SetFace's, or Selawik if that
    // couldn't be loaded.
    int GetFace() const;

    // UI_FACE_CUSTOM's files, as paths under game: with forward slashes
    // ("Fonts/Mine.ttf"); bold NULL draws bold in the regular. Takes effect
    // at the next SetFace(UI_FACE_CUSTOM).
    void SetCustomFace(const char *regular, const char *bold);

    // The face bold text - titles and headings - is drawn in, over SetFace's
    // (UI_FACE_*); -1 draws it in SetFace's, as before. Its bold is used for
    // it, or its regular if it has none.
    void SetHeadingFace(int face);
    // UI_FACE_CUSTOM_HEADING's files, as SetCustomFace's.
    void SetCustomHeadingFace(const char *regular, const char *bold);

    // GetFace, but different for each custom file too - for caches of
    // anything measured in the face.
    int GetFaceKey() const;

    // The bold face's em, O advance, capital height and digit top, in its
    // own units - what the BETA badge is laid out by. A custom face reports
    // Selawik Bold's.
    void GetBoldGlyphs(float *em, float *oAdvance, float *cap, float *digitTop) const;

    // dwFlags takes UITEXT_* (identical to ATGFONT_*). fMaxPixelWidth bounds
    // the text and, with UITEXT_TRUNCATED, shortens it to a word and "...".
    // Text with Arabic in it is shortened as it's written, then joined and
    // turned round to be drawn (ArabicText.h): pass it in its usual order.
    void DrawText(float sx, float sy, DWORD dwColor, const WCHAR *strText,
                  DWORD dwFlags = 0L, float fMaxPixelWidth = 0.0f);

    // Rendered width of a string at the current scale - for Arabic, joined
    // as it's drawn.
    float GetTextWidth(const WCHAR *strText);

    // The design text height, NOT the underlying font's strike height.
    //
    // ComputeUiMetrics divides the design height by this to correct for a
    // font whose strike differs from what the layout assumes. With XUI that
    // correction is unnecessary, because the size requested is the size
    // drawn - so returning the design height makes that calculation a no-op
    // and leaves the layout code untouched.
    float GetFontHeight() const;

    bool IsReady() const;

    // One icon of Phosphor (Media/Fonts/Phosphor.ttf, written out beside the
    // XEX as the other fonts are): its character, centred on (cx, cy), as
    // tall as a full-size icon is at `pixels`. Between Begin and End, or on
    // its own among the quads. False if the font couldn't be loaded.
    bool DrawIcon(WCHAR glyph, float cx, float cy, float pixels, DWORD dwColor);
    bool HasIconFont();
    // Every icon from then on in one of Phosphor's weights - 0 Regular,
    // 1 Light, 2 Bold, 3 Fill (Phosphor-<Weight>.ttf, the same characters in
    // each): Edit Home's Icons.
    void SetIconWeight(int weight);

private:
    // A face with the string's letters when the one in use hasn't got them:
    // Chinese in Noto Sans SC, Cyrillic in Open Sans - "简体中文" and
    // "Русский" on the language list, whatever the language. -1 for none.
    int FaceForText(const WCHAR *text) const;
    void DrawTextInFace(float sx, float sy, DWORD dwColor, const WCHAR *strText, DWORD dwFlags, float fMaxPixelWidth);
    float TextWidthInFace(const WCHAR *strText);
    void ShortenToWidth(const WCHAR *text, float maxWidth, WCHAR *out, int outChars);
    float SizeForScale(float scale) const;
    void *FontForPixelSize(float pixels, bool bold); // HXUIFONT, opaque here to keep XUI headers out of this file

    float m_scale;
    bool  m_bold;
    bool  m_ready;
    int   m_face;
    int   m_override; // FaceForText's, for the one string being drawn or measured; -1 none
    int   m_heading;  // SetHeadingFace's, for bold text; -1 none
};

#endif // __UiText_h

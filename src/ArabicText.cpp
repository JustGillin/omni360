/*
FILE : ArabicText.cpp
PROJECT : Omni360
DESCRIPTION : Arabic letters joined and a line put in visual order, for the
              console's text drawing, which does neither (ArabicText.h).
*/

#include "ArabicText.h"
#include "ArabicExtraLetters.h" // Sorani's and Persian's letters past U+064A

// The longest line made ready at once; past it, text is cut. A UI line is a
// fraction of this.
#define ARABIC_LINE_MAX 512

// ---------------------------------------------------------------------------
// Shaping
// ---------------------------------------------------------------------------
//
// How each letter from U+0621 to U+064A joins, and where its forms start in
// Presentation Forms-B. A dual-joining letter (JOIN_DUAL) joins on both
// sides and has four forms there, in the order alone, end, start, middle; a
// right-joining one (JOIN_RIGHT) joins only to the letter before it, and has
// alone and end. Unicode's ArabicShaping.txt says which is which.

enum Joining
{
    JOIN_NONE,  // joins to nothing: hamza, and anything not listed
    JOIN_RIGHT, // joins to the letter before it only
    JOIN_DUAL,  // joins on both sides
    JOIN_CAUSING // tatweel and the zero-width joiner: join both ways, no forms
};

struct LetterForms
{
    unsigned char joining;
    WCHAR first; // its alone form; 0 for none
};

static const LetterForms kLetters[0x064A - 0x0621 + 1] = {
    { JOIN_NONE, 0xFE80 },  // 0621 hamza
    { JOIN_RIGHT, 0xFE81 }, // 0622 alef with madda
    { JOIN_RIGHT, 0xFE83 }, // 0623 alef with hamza above
    { JOIN_RIGHT, 0xFE85 }, // 0624 waw with hamza
    { JOIN_RIGHT, 0xFE87 }, // 0625 alef with hamza below
    { JOIN_DUAL, 0xFE89 },  // 0626 yeh with hamza
    { JOIN_RIGHT, 0xFE8D }, // 0627 alef
    { JOIN_DUAL, 0xFE8F },  // 0628 beh
    { JOIN_RIGHT, 0xFE93 }, // 0629 teh marbuta
    { JOIN_DUAL, 0xFE95 },  // 062A teh
    { JOIN_DUAL, 0xFE99 },  // 062B theh
    { JOIN_DUAL, 0xFE9D },  // 062C jeem
    { JOIN_DUAL, 0xFEA1 },  // 062D hah
    { JOIN_DUAL, 0xFEA5 },  // 062E khah
    { JOIN_RIGHT, 0xFEA9 }, // 062F dal
    { JOIN_RIGHT, 0xFEAB }, // 0630 thal
    { JOIN_RIGHT, 0xFEAD }, // 0631 reh
    { JOIN_RIGHT, 0xFEAF }, // 0632 zain
    { JOIN_DUAL, 0xFEB1 },  // 0633 seen
    { JOIN_DUAL, 0xFEB5 },  // 0634 sheen
    { JOIN_DUAL, 0xFEB9 },  // 0635 sad
    { JOIN_DUAL, 0xFEBD },  // 0636 dad
    { JOIN_DUAL, 0xFEC1 },  // 0637 tah
    { JOIN_DUAL, 0xFEC5 },  // 0638 zah
    { JOIN_DUAL, 0xFEC9 },  // 0639 ain
    { JOIN_DUAL, 0xFECD },  // 063A ghain
    { JOIN_NONE, 0 },       // 063B-063F: not Arabic's own letters
    { JOIN_NONE, 0 },
    { JOIN_NONE, 0 },
    { JOIN_NONE, 0 },
    { JOIN_NONE, 0 },
    { JOIN_CAUSING, 0 },    // 0640 tatweel
    { JOIN_DUAL, 0xFED1 },  // 0641 feh
    { JOIN_DUAL, 0xFED5 },  // 0642 qaf
    { JOIN_DUAL, 0xFED9 },  // 0643 kaf
    { JOIN_DUAL, 0xFEDD },  // 0644 lam
    { JOIN_DUAL, 0xFEE1 },  // 0645 meem
    { JOIN_DUAL, 0xFEE5 },  // 0646 noon
    { JOIN_DUAL, 0xFEE9 },  // 0647 heh
    { JOIN_RIGHT, 0xFEED }, // 0648 waw
    // Alef maksura's start and middle forms aren't in Forms-B but Forms-A
    // (U+FBE8, U+FBE9).
    { JOIN_DUAL, 0xFEEF },  // 0649 alef maksura
    { JOIN_DUAL, 0xFEF1 },  // 064A yeh
};

// The harakat and other marks: drawn on a letter, they don't come between
// it and the next for joining.
static bool Transparent(WCHAR c)
{
    return (c >= 0x0610 && c <= 0x061A) || (c >= 0x064B && c <= 0x065F) || c == 0x0670 ||
           (c >= 0x06D6 && c <= 0x06DC) || (c >= 0x06DF && c <= 0x06E4) || c == 0x06E7 || c == 0x06E8 ||
           (c >= 0x06EA && c <= 0x06ED);
}

// A letter past Arabic's own that the font has forms for - peh, gaf, ae,
// Sorani's rr and ll... (tools/make_arabic_font.py) - or NULL.
static const ArabicExtraLetter *ExtraLetter(WCHAR c)
{
    if (c < 0x067E || c > 0x06D5)
        return NULL;
    for (int i = 0; i < (int)(sizeof(kArabicExtraLetters) / sizeof(kArabicExtraLetters[0])); ++i)
        if (kArabicExtraLetters[i].code == c)
            return &kArabicExtraLetters[i];
    return NULL;
}

static int JoiningOf(WCHAR c)
{
    if (c >= 0x0621 && c <= 0x064A)
        return kLetters[c - 0x0621].joining;
    if (const ArabicExtraLetter *extra = ExtraLetter(c))
        return extra->dual ? JOIN_DUAL : JOIN_RIGHT;
    if (c == 0x200D)
        return JOIN_CAUSING;
    return JOIN_NONE;
}

// Joins to the letter after it.
static bool JoinsForward(int joining)
{
    return joining == JOIN_DUAL || joining == JOIN_CAUSING;
}

// Joins to the letter before it.
static bool JoinsBack(int joining)
{
    return joining == JOIN_DUAL || joining == JOIN_RIGHT || joining == JOIN_CAUSING;
}

// The ligature lam makes with each alef, alone; its end form is one after.
static WCHAR LamAlef(WCHAR alef)
{
    switch (alef)
    {
    case 0x0622: return 0xFEF5;
    case 0x0623: return 0xFEF7;
    case 0x0625: return 0xFEF9;
    case 0x0627: return 0xFEFB;
    default: return 0;
    }
}

// The next character of text from i on that isn't a mark, or -1.
static int NextLetter(const WCHAR *text, int n, int i)
{
    for (++i; i < n; ++i)
        if (!Transparent(text[i]))
            return i;
    return -1;
}

// Each letter as the form it takes where it is. Still in logical order.
static int Shape(const WCHAR *text, int n, WCHAR *out)
{
    int o = 0;
    bool prevJoins = false; // the letter before joins forward into this one
    for (int i = 0; i < n; ++i)
    {
        const WCHAR c = text[i];
        if (Transparent(c))
        {
            out[o++] = c; // a mark changes nothing about the joining
            continue;
        }
        const int joining = JoiningOf(c);
        const int next = NextLetter(text, n, i);
        const WCHAR after = next >= 0 ? text[next] : 0;

        if ((c == 0x0644 && LamAlef(after) != 0) || (c == 0x06B5 && after == 0x0627))
        {
            // Lam then alef: their ligature, which joins only to what's
            // before it - Sorani's lam with a small v makes one with alef
            // too. The marks between them go after it.
            const WCHAR alone = c == 0x0644 ? LamAlef(after) : (WCHAR)ARABIC_LAMV_ALEF;
            out[o++] = (WCHAR)(alone + (prevJoins ? 1 : 0));
            for (int k = i + 1; k < next; ++k)
                out[o++] = text[k];
            i = next;
            prevJoins = false;
            continue;
        }

        const LetterForms *forms = (c >= 0x0621 && c <= 0x064A) ? &kLetters[c - 0x0621] : NULL;
        const ArabicExtraLetter *extra = forms == NULL ? ExtraLetter(c) : NULL;
        const WCHAR first = forms != NULL ? forms->first : (extra != NULL ? extra->first : 0);
        if (first == 0)
        {
            out[o++] = c;
            prevJoins = JoinsForward(joining);
            continue;
        }

        const bool back = prevJoins && JoinsBack(joining);
        const bool forward = JoinsForward(joining) && next >= 0 && JoinsBack(JoiningOf(after));
        int form = 0; // alone
        if (joining == JOIN_DUAL)
            form = back ? (forward ? 3 : 1) : (forward ? 2 : 0);
        else if (back)
            form = 1; // end
        out[o++] = (c == 0x0649 && form >= 2) ? (WCHAR)(form == 2 ? 0xFBE8 : 0xFBE9) : (WCHAR)(first + form);
        prevJoins = forward;
    }
    return o;
}

// ---------------------------------------------------------------------------
// Order: a cut-down Unicode bidirectional algorithm (UAX #9)
// ---------------------------------------------------------------------------
//
// One line, as one paragraph whose direction is given: right to left when
// the UI is in Arabic, left to right otherwise - so the language list's
// "العربية (Arabic)" reads that way round in English. No embeddings or
// isolates: UI text has none.

enum BidiClass
{
    BIDI_R,  // right to left: Hebrew
    BIDI_AL, // right to left, Arabic: numbers after it are Arabic numbers
    BIDI_L,  // left to right: Latin, Cyrillic, Chinese...
    BIDI_EN, // a digit
    BIDI_AN, // an Arabic-Indic digit, or a digit after Arabic (W2)
    BIDI_ES, // + and -, joining digits into one number
    BIDI_CS, // . , : / - the same, for Arabic numbers too
    BIDI_ET, // what goes with a number: % $ # and the like
    BIDI_ON  // spaces and other punctuation: take the direction around them
};

static int ClassOf(WCHAR c)
{
    if (c == 0x200E) // left-to-right mark: what Strings puts before a Latin value
        return BIDI_L;
    if (c == 0x200F) // right-to-left mark
        return BIDI_R;
    if ((c >= '0' && c <= '9') || (c >= 0x06F0 && c <= 0x06F9))
        return BIDI_EN;
    if ((c >= 0x0660 && c <= 0x0669) || c == 0x066B || c == 0x066C)
        return BIDI_AN;
    if (c == '+' || c == '-')
        return BIDI_ES;
    if (c == '.' || c == ',' || c == ':' || c == '/' || c == 0x060C || c == 0x00A0)
        return BIDI_CS;
    if (c == '%' || c == '$' || c == '#' || c == 0x066A || c == 0x00B0 || c == 0x20AC || c == 0x00A3)
        return BIDI_ET;
    // ...and the forms of the letters past U+064A, which Shape gives
    // private-use code points (ArabicExtraLetters.h): they're ordered after.
    if ((c >= 0x0600 && c <= 0x07BF) || (c >= 0x0860 && c <= 0x08FF) || (c >= 0xFB50 && c <= 0xFDFF) ||
        (c >= 0xFE70 && c <= 0xFEFE) || (c >= 0xF8A0 && c <= 0xF8CF))
        return BIDI_AL;
    if ((c >= 0x0590 && c <= 0x05FF) || (c >= 0x07C0 && c <= 0x085F) || (c >= 0xFB1D && c <= 0xFB4F))
        return BIDI_R;
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= 0x00C0 && c <= 0x024F && c != 0x00D7 && c != 0x00F7) ||
        (c >= 0x0370 && c <= 0x058F) || (c >= 0x0900 && c <= 0x1FFF) || (c >= 0x2C00 && c <= 0x2DFF) ||
        (c >= 0x3040 && c <= 0xD7FF) || (c >= 0xF900 && c <= 0xFB1C) || (c >= 0xFF21 && c <= 0xFF3A) ||
        (c >= 0xFF41 && c <= 0xFF5A))
        return BIDI_L;
    return BIDI_ON;
}

static WCHAR Mirrored(WCHAR c)
{
    switch (c)
    {
    case '(': return ')';
    case ')': return '(';
    case '[': return ']';
    case ']': return '[';
    case '{': return '}';
    case '}': return '{';
    case '<': return '>';
    case '>': return '<';
    case 0x00AB: return 0x00BB;
    case 0x00BB: return 0x00AB;
    default: return c;
    }
}

static void Reverse(WCHAR *text, int from, int to) // to is one past the end
{
    for (--to; from < to; ++from, --to)
    {
        const WCHAR t = text[from];
        text[from] = text[to];
        text[to] = t;
    }
}

// text (shaped, logical) into visual order, in place.
static void Reorder(WCHAR *text, int n, bool rtl)
{
    unsigned char cls[ARABIC_LINE_MAX];
    for (int i = 0; i < n; ++i)
        cls[i] = (unsigned char)(Transparent(text[i]) ? (i > 0 ? cls[i - 1] : BIDI_R) : ClassOf(text[i]));

    // W2: a number after Arabic is an Arabic number. W3: Arabic is then
    // right to left like any other.
    const int base = rtl ? BIDI_R : BIDI_L; // the paragraph's direction, before its first letter
    int strong = base;
    for (int i = 0; i < n; ++i)
    {
        if (cls[i] == BIDI_L || cls[i] == BIDI_R || cls[i] == BIDI_AL)
            strong = cls[i];
        else if (cls[i] == BIDI_EN && strong == BIDI_AL)
            cls[i] = BIDI_AN;
    }
    for (int i = 0; i < n; ++i)
        if (cls[i] == BIDI_AL)
            cls[i] = BIDI_R;
    // W4: one separator between two digits is part of the number: + and -
    // for ordinary numbers, the rest for Arabic ones too.
    for (int i = 1; i + 1 < n; ++i)
    {
        if (cls[i] == BIDI_ES && cls[i - 1] == BIDI_EN && cls[i + 1] == BIDI_EN)
            cls[i] = BIDI_EN;
        else if (cls[i] == BIDI_CS && cls[i - 1] == cls[i + 1] && (cls[i - 1] == BIDI_EN || cls[i - 1] == BIDI_AN))
            cls[i] = cls[i - 1];
    }
    // W5: percent signs and the like next to an ordinary number go with it.
    for (int i = 0; i < n; ++i)
    {
        if (cls[i] != BIDI_ET)
            continue;
        int j = i;
        while (j < n && cls[j] == BIDI_ET)
            ++j;
        if ((i > 0 && cls[i - 1] == BIDI_EN) || (j < n && cls[j] == BIDI_EN))
            for (int k = i; k < j; ++k)
                cls[k] = BIDI_EN;
        i = j - 1;
    }
    // W6: separators and the rest left over are ordinary punctuation.
    for (int i = 0; i < n; ++i)
        if (cls[i] == BIDI_ES || cls[i] == BIDI_CS || cls[i] == BIDI_ET)
            cls[i] = BIDI_ON;
    // W7: a number after left-to-right text counts as left to right.
    strong = base;
    for (int i = 0; i < n; ++i)
    {
        if (cls[i] == BIDI_L || cls[i] == BIDI_R)
            strong = cls[i];
        else if (cls[i] == BIDI_EN && strong == BIDI_L)
            cls[i] = BIDI_L;
    }
    // N1, N2: punctuation and spaces take the direction on both sides of
    // them when that's the same, and the paragraph's otherwise. Numbers
    // count as right to left here.
    for (int i = 0; i < n; ++i)
    {
        if (cls[i] != BIDI_ON)
            continue;
        int j = i;
        while (j < n && cls[j] == BIDI_ON)
            ++j;
        const int before = i > 0 ? (cls[i - 1] == BIDI_L ? BIDI_L : BIDI_R) : base;
        const int after = j < n ? (cls[j] == BIDI_L ? BIDI_L : BIDI_R) : base;
        const int resolved = before == after ? before : base;
        for (int k = i; k < j; ++k)
            cls[k] = (unsigned char)resolved;
        i = j - 1;
    }

    // Levels (I1, I2): right to left is 1; left to right is the
    // paragraph's own 0, or 2 inside a right-to-left one; numbers are 2.
    // L4: what's drawn at an odd level has its brackets turned round. L2:
    // from the highest level down to 1, each run at least that high is
    // reversed.
    unsigned char level[ARABIC_LINE_MAX];
    int highest = 0;
    for (int i = 0; i < n; ++i)
    {
        level[i] = (unsigned char)(cls[i] == BIDI_R ? 1 : cls[i] == BIDI_L ? (rtl ? 2 : 0) : 2);
        if (level[i] > highest)
            highest = level[i];
        if (level[i] & 1)
            text[i] = Mirrored(text[i]);
    }
    for (int at = highest; at >= 1; --at)
        for (int i = 0; i < n; ++i)
        {
            if (level[i] < at)
                continue;
            int j = i;
            while (j < n && level[j] >= at)
                ++j;
            Reverse(text, i, j);
            i = j - 1;
        }
}

// ---------------------------------------------------------------------------

bool ArabicTextHas(const WCHAR *text)
{
    if (text == NULL)
        return false;
    for (const WCHAR *c = text; *c != 0; ++c)
        if (*c >= 0x0600 && *c <= 0x077F || *c == 0x200E || *c == 0x200F)
            return true;
    return false;
}

int ArabicTextVisual(const WCHAR *text, WCHAR *out, int outCount, bool rtl)
{
    if (out == NULL || outCount <= 0)
        return 0;
    out[0] = 0;
    if (text == NULL)
        return 0;
    int n = (int)wcslen(text);
    if (n > ARABIC_LINE_MAX - 1)
        n = ARABIC_LINE_MAX - 1;
    if (n > outCount - 1)
        n = outCount - 1;
    if (!ArabicTextHas(text))
    {
        memcpy(out, text, n * sizeof(WCHAR));
        out[n] = 0;
        return n;
    }
    int shaped = Shape(text, n, out);
    Reorder(out, shaped, rtl);
    // The direction marks and the joiners (Sorani writes a zero-width
    // non-joiner between some letters) have done their work; they're not drawn.
    int kept = 0;
    for (int i = 0; i < shaped; ++i)
        if (out[i] != 0x200E && out[i] != 0x200F && out[i] != 0x200C && out[i] != 0x200D)
            out[kept++] = out[i];
    out[kept] = 0;
    return kept;
}

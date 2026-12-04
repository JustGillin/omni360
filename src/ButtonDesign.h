#ifndef BUTTON_DESIGN_H
#define BUTTON_DESIGN_H

// Controller buttons drawn on the console from a few settings, in place of
// an atlas image: the shape, the colours, the fill, a border, the letter's
// colour and a shadow or glow. The letters and symbols come from
// ButtonGlyphs.h (tools/make_button_glyphs.py); everything else is drawn
// here into an atlas laid out as the built-in ones, so it's used as they are.

enum UiButtonShape
{
    UI_BTN_SHAPE_CIRCLE,
    UI_BTN_SHAPE_ROUNDED,
    UI_BTN_SHAPE_SQUARE,
    UI_BTN_SHAPE_DIAMOND,
    UI_BTN_SHAPE_OVAL, // wide, as the Original Xbox's
    UI_BTN_SHAPE_COUNT
};

enum UiButtonColours
{
    UI_BTN_COLOURS_CLASSIC, // green, red, blue, yellow
    UI_BTN_COLOURS_ACCENT,  // the theme's accent, all four
    UI_BTN_COLOURS_ONE,     // one colour of your own, all four
    UI_BTN_COLOURS_OWN,     // a colour each
    UI_BTN_COLOURS_COUNT
};

enum UiButtonFill
{
    UI_BTN_FILL_SOLID,
    UI_BTN_FILL_GRADIENT,
    UI_BTN_FILL_GLOSSY,
    UI_BTN_FILL_OUTLINE,
    UI_BTN_FILL_COUNT
};

enum UiButtonBorderColour
{
    UI_BTN_BORDER_DARKER, // the button's colour, darker
    UI_BTN_BORDER_WHITE,
    UI_BTN_BORDER_BLACK,
    UI_BTN_BORDER_LETTER, // the letter's colour
    UI_BTN_BORDER_COLOUR_COUNT
};

enum UiButtonLetter
{
    UI_BTN_LETTER_WHITE,
    UI_BTN_LETTER_DARK,   // the button's colour, very dark
    UI_BTN_LETTER_BLACK,
    UI_BTN_LETTER_COLOUR, // the button's colour - for outlines
    UI_BTN_LETTER_COUNT
};

enum UiButtonEffect
{
    UI_BTN_EFFECT_NONE,
    UI_BTN_EFFECT_SHADOW,
    UI_BTN_EFFECT_GLOW,
    UI_BTN_EFFECT_COUNT
};

struct UiButtonDesign
{
    int shape;        // UiButtonShape
    int colours;      // UiButtonColours
    float one[3];     // UI_BTN_COLOURS_ONE: hue, colourfulness, brightness
    int own[4];       // UI_BTN_COLOURS_OWN: A, B, X and Y's, UI_COLOUR_* - "Theme" its classic colour
    int fill;         // UiButtonFill
    int border;       // its width: 0 none, up to 12 (Thin was 2, Thick 4)
    int borderColour; // UI_COLOUR_*: UI_COLOUR_DARKER, UI_COLOUR_LETTERS, or a colour
    int letter;       // UI_COLOUR_*: UI_COLOUR_BUTTON_DARK, UI_COLOUR_BUTTONS, or a colour
    int effect;       // UiButtonEffect
    int shoulders;    // the other buttons: 0 grey, 1 the colour (the accent with Classic or a colour each)
};

void UiButtonDesignDefault(UiButtonDesign *design);

// The atlas, 256 x 256 ARGB (straight alpha), malloc'd; NULL if the glyphs
// wouldn't decode. accent is the theme's, for UI_BTN_COLOURS_ACCENT.
unsigned long *RenderButtonDesign(const UiButtonDesign &design, unsigned long accent);

#endif

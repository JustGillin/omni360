/*
FILE : ArabicText.h
PROJECT : Omni360
DESCRIPTION : Arabic text made ready for the console to draw: its letters
              joined and the line put in the order it's seen in.

The console's text drawing (XUI) draws each character's own glyph, left to
right: it joins no letters and turns nothing round, so Arabic came out as
separate letters, backwards (issue #162, tested on hardware 2026-12-25).
ArabicTextVisual does what it doesn't:

- Shaping. Each letter becomes the form it takes beside its neighbours -
  alone, at the start, middle or end of a word - and lam before alef
  becomes their one ligature: Unicode's Arabic Presentation Forms-B
  (U+FE70-FEFF, and two of Forms-A), which the Arabic font has
  (tools/make_arabic_font.py).
- Order. A cut-down Unicode bidirectional algorithm, for one line: Arabic
  reads from the right, while a run of Latin - a game's name - or a number
  keeps reading from the left inside it, and spaces and punctuation go with
  the text either side of them. Brackets in the right-to-left parts are
  turned round, as they're drawn facing the other way. The line's own
  direction - where what's between the two goes - is the UI's: right to
  left when it's in Arabic.

UiText calls it on a line just before drawing or measuring it, so the rest
of the UI keeps Arabic in its ordinary, logical order: translations, word
wrapping and shortening with "..." all work on that.
*/

#pragma once

#include <xtl.h>

// Whether text has Arabic letters still to be shaped (U+0600-06FF, -077F),
// or a direction mark (U+200E, 200F) still to be taken out.
bool ArabicTextHas(const WCHAR *text);

// text shaped and in visual order into out (outCount characters, ended), as
// a line whose direction is right to left if rtl. Text without Arabic
// letters is copied as it is. Returns the length.
int ArabicTextVisual(const WCHAR *text, WCHAR *out, int outCount, bool rtl);

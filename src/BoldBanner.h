/*
FILE : BoldBanner.h
PROJECT : Omni360
DESCRIPTION : The bold box art banners - a word in white on a solid colour -
              drawn on the console, in the language Omni360 is shown in.

The other banners are pictures (Media/Banners, compiled in by
tools/make_box_banner.py); these are drawn from their words instead, so a
translation changes them and Settings can say where the words sit. Drawn by
stb_truetype (stb/) with built-in fonts: Selawik Semibold - made to match
Segoe UI, whose Semibold the original bold banners use - then Open Sans
SemiBold for letters Selawik hasn't (Cyrillic), then Noto Sans SC SemiBold
(Chinese).
*/
#ifndef BOLD_BANNER_H
#define BOLD_BANNER_H

#define BOLD_ALIGN_LEFT   0 // the words' start at the banner's start (its bottom, upright)
#define BOLD_ALIGN_CENTRE 1
#define BOLD_ALIGN_RIGHT  2
#define BOLD_ALIGN_COUNT  3

// The banner upright, as CoverArt.cpp's tiles take it: COVER_BANNER_W x
// COVER_SIZE ARGB, reading bottom to top. utf8 drawn as given - the words
// are capitals in Strings.def - and made smaller if they wouldn't fit.
// malloc'd; NULL if out of memory. Any thread.
unsigned long *DrawBoldBanner(const char *utf8, unsigned long colour, int align);

#endif

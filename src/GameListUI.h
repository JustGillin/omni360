#ifndef GAME_LIST_UI_H
#define GAME_LIST_UI_H

#include "StfsParser.h"
#include "ButtonDesign.h" // UiButtonDesign, in UiHomeLayout

// Sets up the icon/quad-rendering shader + vertex declaration + a 1x1 white
// texture (for solid-color rects), and this UI's own Font instance (Console
// keeps its own privately, so we can't reuse it - see the fork's plan notes
// on why a from-scratch render loop was needed here). Call once after
// MakeConsole(...) has run, before any Render*/Show* call below.
bool InitGameListUI();
void ShutdownGameListUI();

// The footer's controller buttons: BUTTON_STYLE_JEWEL (the 360's glossy
// ones), _FLAT (the default - solid colour, white letter) or _OG (the
// Original Xbox's green ovals), from ButtonAtlas.h. Safe before
// InitGameListUI; the theme picks one.
void UiSetButtonStyle(int style);

// Themes: a preset's colours plus an accent. UiSetTheme also picks the
// preset's button style. Safe before InitGameListUI; until it is called the
// UI is Series with green. Pass accent -1 for the preset's own.
enum UiThemeId
{
    UI_THEME_SERIES,   // the default: charcoal, as the Xbox Series dashboard
    UI_THEME_XBOX360,  // the NXE's silver and white
    UI_THEME_ORIGINAL, // the Original Xbox's black and green
    UI_THEME_LIGHT,    // Series, light
    UI_THEME_COUNT
};

enum UiAccentId
{
    UI_ACCENT_GREEN,
    UI_ACCENT_LIME,
    UI_ACCENT_BLUE,
    UI_ACCENT_TEAL,
    UI_ACCENT_PURPLE,
    UI_ACCENT_PINK,
    UI_ACCENT_RED,
    UI_ACCENT_ORANGE,
    UI_ACCENT_COUNT
};

void UiSetTheme(int theme, int accent);

// The typeface everything is written in: -1 the theme's own, else a
// UI_FACE_* preset, or UI_FACE_CUSTOM with file the TrueType file's path
// under game: ("Fonts/Mine.ttf") and boldFile its bold's, or NULL.
void UiSetFont(int face, const char *file, const char *boldFile);
int UiThemeDefaultAccent(int theme);

// How big the text is: Small (the default) is roomiest; Medium and Large are
// for a TV across the room, and grow rows and buttons to fit - tiles,
// margins and the sidebar keep their sizes. Takes effect at once.
enum UiTextSize
{
    UI_TEXT_SMALL,
    UI_TEXT_MEDIUM,
    UI_TEXT_LARGE,
    UI_TEXT_SIZE_COUNT
};

void UiSetTextSize(int size);

// How the games look in the library and on Home: Square - the Series
// dashboard's, the front of the case beside its banner, the default -
// Portrait, the front of the case alone, taller than wide, as Aurora and most
// dashboards have them - Wide, the game's wallpaper with its name across
// the foot - or Box, the case in 3D, its banner folded round as the spine.
// Takes effect at once.
enum UiTileStyle
{
    UI_TILE_SQUARE,
    UI_TILE_PORTRAIT,
    UI_TILE_WIDE,
    UI_TILE_BOX,
    UI_TILE_STYLE_COUNT
};

void UiSetTileStyle(int style);

// How the Games, Apps, Homebrew and Emulators grids show what's on them,
// from the View button at the right of their filter row (issue #105): tiles
// smaller (more across), the usual size, larger (fewer across), or a list of
// one game a row with its cover small beside its name. Takes effect at once.
enum UiLibraryView
{
    UI_LIBRARY_VIEW_SMALL,
    UI_LIBRARY_VIEW_MEDIUM,
    UI_LIBRARY_VIEW_LARGE,
    UI_LIBRARY_VIEW_LIST,
    UI_LIBRARY_VIEW_COUNT
};

void UiSetLibraryView(int view);

// The same menu's other two, for those grids (issues #201 and #210): banners,
// whether a cover has its banner down the left, or is the front of the case
// alone, taller than wide; names, whether the focused tile says what it is -
// one without a cover always does. Both unless set; take effect at once.
void UiSetLibraryTiles(bool banners, bool names);

// Whether a 3D case's front has the cover's banner across its top, as the
// real cover does - the header the tiles cut off and stand down the side.
void UiSetCaseBanner(bool on);

// How Home's carousel is drawn: the focused tile large at the left with the
// rest in a flat row after it, or NXE's - the rest going off into the
// distance, smaller and closer together, over their reflections.
enum UiCarouselStyle
{
    UI_CAROUSEL_DEFAULT,
    UI_CAROUSEL_NXE,
    UI_CAROUSEL_COVERFLOW,
    UI_CAROUSEL_RECENT, // a flat row along the foot, the focus moving along it - Home's old recent games
    UI_CAROUSEL_STYLE_COUNT
};

void UiSetCarouselStyle(int style);

// How Home's carousel looks, built from a few numbers rather than picked: the
// styles above are only starting values for them (UiCarouselPreset). The
// games stand on a floor in a row; the camera looks at the focused one.
enum UiCarouselAt { UI_CAROUSEL_AT_LEFT, UI_CAROUSEL_AT_CENTRE, UI_CAROUSEL_AT_RIGHT };
enum UiCarouselName
{
    UI_CAROUSEL_NAME_TILE,  // on a band along the focused tile's foot
    UI_CAROUSEL_NAME_ABOVE, // large, over the focused game
    UI_CAROUSEL_NAME_BELOW, // under it
    UI_CAROUSEL_NAME_HIDDEN
};

struct UiCarouselLook
{
    // The way the games run: 0 across, in a row; 1 down, in a column, with
    // the name beside the focused game. Down, align lines the rest up across
    // (0 left edges, 50 middles, 100 right edges), focusGap and spacing are
    // a game's height, and there's no turning, reflection or peek.
    int direction;
    int focusAt;       // UI_CAROUSEL_AT_*: where the focused game is across the screen
    float place;       // where the carousel is down the room it has, %: 0 top, 50 middle, 100 bottom
    float size;        // a game's height, % of the screen's
    float focusSize;   // the focused game's size, % of the rest's (100-200)
    float align;       // the rest lined up with it, %: 0 their tops with its top, 50 middles, 100 feet
    float focusGap;    // extra space either side of it, % of a game's width
    float rotation;    // degrees the others turn towards it (-90-90; below 0, away; 90 edge on)
    float focusTurn;   // degrees the focused game itself turns, -45-45; 0 square on
    float focusTurnDelay; // ms it stays square on after landing before it turns, 0-3000
    float depth;       // degrees the row runs back into the screen (-75-75; below 0, out towards you)
    float spacing;     // space between the others, % of a game's width; below 0 they overlap
    float perspective; // how strong the 3D looks, 0-100
    float fade;        // how much darker games get further out, %
    float reflection;  // the floor's reflections, %
    float bounce;      // how far a glide runs past the game and springs back, % of a step; 0 none
    bool peek;         // with the focus at an edge, the one before it peeks in
    int name;          // UI_CAROUSEL_NAME_*
    bool count;        // "8 of 28"
    int focusStyle;    // the focused game marked by: 0 a ring, 1 a glow, 2 both, 3 nothing
    int focusColor;    // the ring's and glow's colour, UI_COLOUR_*: "Theme" the theme's focus
    int textColor;     // the name and count over or under it, UI_COLOUR_*: "Theme" the theme's text
    int title;         // what it shows over the row, "Arcade": 0 nothing, 1 its title, 2 with how many games
    float titleSize;   // the title's size, % - 0 read as 100
    float corners;     // how round the flat tiles' corners are, 0-30 (the theme's are 6)
    int scroll;        // how quickly it glides: 0 slow, 1 normal, 2 fast, 3 at once
    // 0: the row slides, the focus staying where Focus position puts it. 1:
    // the games stay put and the focus moves along them, the row sliding
    // only to keep it on the screen; Focus position is then where the row
    // starts, and there's no focus gap or peek.
    int moving;

    // What Home's games are drawn as; Games + Apps keeps its own. Art 0 the box cover, 1 the game's wallpaper
    // (a card, with its logo). With the cover: banner 0 hidden, 1 down the
    // left as the cover has it, 2 across the top as the case has it; spine,
    // a 3D case rather than a flat cover.
    int art;
    int banner;
    bool spine;
};

void UiCarouselPreset(int style, UiCarouselLook *look);

// Colours of your own, over the theme's: four picked, the rest worked out
// from them. Hue 0-360, saturation and brightness 0-100.
enum UiTextColor { UI_TEXT_AUTO, UI_TEXT_LIGHT, UI_TEXT_DARK };
struct UiCustomColors
{
    bool on;
    float bgH, bgS, bgV;      // the page's background
    float contrast;           // how far rows, cards and panels stand from it, 0-100
    int text;                 // UiTextColor
    float acH, acS, acV;      // the accent
};
void UiSetCustomColors(const UiCustomColors &colors);

// The wallpaper picker's previews from index on, let go: the list changed.
void UiForgetWallpaperPreviews(int from);
void UiForgetHomeWallpaper();
// The same, without resolving the theme again - for working out swatches.
void UiSetCustomColorsQuiet(const UiCustomColors &colors);
void UiGetCustomColors(UiCustomColors *colors);
// The theme's own as custom colours, for starting from.
void UiCustomColorsFromTheme(UiCustomColors *colors);
// An accent preset (UI_ACCENT_*) as your colours' accent.
void UiCustomAccentFromPreset(UiCustomColors *colors, int accent);
// What they come to: 0 the background, 1 a surface, 2 the text, 3 the accent.
unsigned long UiCustomColor(int which);

// Where the things round Home's edges go: each in one of six slots - the top
// or the bottom, left, centre or right - or hidden. An edge can instead
// spread what's on it across its whole width, evenly spaced. Padding is how
// far in from the screen's edges, as a percentage of the title-safe inset:
// 100 inside it, as a TV that crops needs; 0 touching the screen's edge.
enum UiHomePart
{
    UI_HOME_PART_PROFILE, // gamerpic, gamertag and gamerscore
    UI_HOME_PART_PAGES,   // the page buttons: Games + Apps, Store, Queue, Settings
    UI_HOME_PART_CLOCK,   // the clock, with the battery and helper icons
    UI_HOME_PART_HINTS,   // the controller's button hints
    UI_HOME_PART_NAME,    // the focused game's name, and where it is in the list
    UI_HOME_PART_TEMP,    // the console's temperatures
    UI_HOME_PART_DISC,    // what's in the disc tray
    UI_HOME_PART_DOWNLOAD, // the download under way
    UI_HOME_PART_STORAGE, // how full the drive content installs to is
    UI_HOME_PART_IMAGE,   // an image of your own, from Omni360's Images folder
    UI_HOME_PART_PAGEDOTS, // which of Home's pages is shown: dots, lines or "2 / 3"
    UI_HOME_PART_AVATAR,  // the profile's avatar, moving (Avatar.h)
    UI_HOME_KINDS
};

// Each kind of widget can be on Home up to UI_HOME_COPIES times - a clock on
// page 1 and a bigger one on page 2 - each with its own place, page and
// options. A part is a kind and a copy: copy 0 is the one there always was,
// its index the kind's own, so UI_HOME_PART_CLOCK is the first clock. The
// others start hidden; a hidden copy past the first isn't on Home at all.
// The button hints are only ever one (they're the footer).
#define UI_HOME_COPIES 4
#define UI_HOME_PART_COUNT (UI_HOME_KINDS * UI_HOME_COPIES)
#define UI_HOME_PART_ID(kind, copy) ((kind) + (copy) * UI_HOME_KINDS)
#define UI_HOME_PART_KIND(part) ((part) % UI_HOME_KINDS)
#define UI_HOME_PART_COPY(part) ((part) / UI_HOME_KINDS)

// Each widget's own options, as an index into its choices.
enum UiHomeOpt
{
    UI_OPT_PROFILE_LAYOUT,  // 0 a row, 1 a column
    UI_OPT_PROFILE_PICTURE, // a UiProfilePicture
    UI_OPT_PROFILE_NAME,    // gamertag: 0 hidden, 1 shown
    UI_OPT_PROFILE_SCORE,   // gamerscore: likewise
    UI_OPT_PROFILE_ALIGN,   // 0 left, 1 centre (a column's), 2 right - the picture on that side
    UI_OPT_PROFILE_SIZE,    // 0 small, 1 medium, 2 large
    UI_OPT_PROFILE_ACHIEVEMENTS, // achievements earned, on a line under the score: 0 hidden, 1 shown
    UI_OPT_PROFILE_GAMES,   // games played, on that line: likewise
    UI_OPT_PROFILE_GREET,   // with an avatar picture, coming back to Home: an AvatarGreeting (Avatar.h)
    UI_OPT_PAGES_LABELS,    // 0 icons, 1 icons and names, 2 names
    UI_OPT_PAGES_FOCUS,     // the focused one: 0 a ring, 1 a pill, 2 an underline, 3 bold text (the rest plain and dim)
    UI_OPT_PAGES_LAYOUT,    // 0 a row, 1 a column
    UI_OPT_PAGES_SIZE,      // 0 small, 1 medium, 2 large
    UI_OPT_PAGES_PLATE, // behind it: 0 none, 1 a plate, 2 a bar across the screen
    // Which buttons there are, each 0 hidden, 1 shown - in the order they sit.
    UI_OPT_PAGES_SHOW_HOME,     // unused: Home's button is gone - the page buttons are only on Home
    UI_OPT_PAGES_SHOW_GAMES,
    UI_OPT_PAGES_SHOW_FAVOURITES,
    UI_OPT_PAGES_SHOW_APPS,
    UI_OPT_PAGES_SHOW_HOMEBREW,
    UI_OPT_PAGES_SHOW_EMULATORS,
    UI_OPT_PAGES_SHOW_STORE,
    UI_OPT_PAGES_SHOW_QUEUE,
    UI_OPT_PAGES_SHOW_STORAGE,
    UI_OPT_PAGES_SHOW_FILES,    // the file manager (#34)
    UI_OPT_PAGES_SHOW_THEMES,
    UI_OPT_PAGES_SHOW_WALLPAPERS,
    UI_OPT_PAGES_SHOW_SETTINGS,
    UI_OPT_CLOCK_HELPER,    // the PC helper's icon: 0 hidden, 1 shown
    UI_OPT_CLOCK_BATTERY,   // the controller's battery: likewise
    UI_OPT_CLOCK_NETWORK,   // the network's link - wired, wireless or none: likewise
    UI_OPT_CLOCK_DATE,      // the date: 0 hidden, 1 under the time, 2 beside it (shortened)
    UI_OPT_CLOCK_SIZE,      // 0 small, 1 medium, 2 large
    UI_OPT_CLOCK_PLATE, // behind it: 0 none, 1 a plate, 2 a bar across the screen
    UI_OPT_CLOCK_ALIGN,     // 0 left (the time first, the icons after it), 1 centre, 2 right (icons, then the time)
    UI_OPT_CLOCK_BATTERY_STYLE, // the battery: 0 its icon, 1 a percentage, 2 both
    UI_OPT_HINTS_AB,        // A and B among them: 0 left out, 1 shown
    UI_OPT_HINTS_PLATE, // behind it: 0 none, 1 a plate, 2 a bar across the screen
    UI_OPT_HINTS_SIZE,      // 0 small, 1 medium, 2 large
    UI_OPT_HINTS_LABELS,    // their names: 0 hidden (buttons alone), 1 shown
    UI_OPT_HINTS_IDLE,      // fade out a few seconds after the last press: 0 no, 1 yes
    UI_OPT_HINTS_SYSTEM,    // BACK's System and START's Edit Home among them: 0 left out, 1 shown
    UI_OPT_NAME_NAME,       // the game's name: 0 hidden, 1 shown
    UI_OPT_NAME_COUNT,      // "8 of 28": likewise
    UI_OPT_NAME_COVER,      // its cover beside the name: 0 none, 1 small, 2 large
    UI_OPT_NAME_SIZE,       // the name: 0 medium, 1 large, 2 huge - the bigger two over two lines
    UI_OPT_NAME_ALIGN,      // 0 left, 1 centre, 2 right - a cover on that side, the text lined up with it
    UI_OPT_NAME_WIDTH,      // how wide the name may run: 0 by its size, 1 30%, 2 45%, 3 65% of the screen, 4 all
    UI_OPT_NAME_LINES,      // over how many lines: 0 by its size, 1, 2 or 3
    UI_OPT_NAME_GENRE,      // a line of details under the name: its genre (or studio): 0 hidden, 1 shown
    UI_OPT_NAME_YEAR,       // the year it came out
    UI_OPT_NAME_RATING,     // its rating on Xbox Live
    UI_OPT_NAME_ACHIEVEMENTS, // how many of its achievements are earned
    UI_OPT_NAME_SIZE_ON_DRIVE, // how much room it takes
    UI_OPT_NAME_PLAYED,     // when it was last played
    UI_OPT_NAME_TIME_PLAYED, // how long it's been played, as the Guide plugin counts it
    UI_OPT_NAME_PLATFORM,   // Xbox 360, Original Xbox, Arcade, Indie game or Homebrew
    UI_OPT_NAME_LOGO,       // the game's logo in place of its name, when it has one: 0 no, 1 yes
    UI_OPT_NAME_DESCRIPTION, // its description under the rest: 0 hidden, 1 two lines, 2 four
    UI_OPT_NAME_FADE,       // fade across when the game changes: 0 no, 1 yes
    UI_OPT_NAME_BG,         // behind it: 0 nothing (the text outlined), 1 a plate round it, 2 a bar across the screen
    UI_OPT_NAME_BG_COLOR,   // the plate's or bar's: UiNameBgColor
    UI_OPT_NAME_BG_OPACITY, // 0 25%, 1 50%, 2 75%, 3 solid
    UI_OPT_NAME_BG_PAD,     // room round the text inside it: 0 thin, 1 medium, 2 thick
    UI_OPT_DOWNLOAD_BAR,    // the progress bar: 0 hidden, 1 shown
    UI_OPT_DOWNLOAD_IDLE,   // with nothing under way: 0 the widget hides, 1 it says so
    UI_OPT_DOWNLOAD_COVER,  // the game's cover beside it: 0 no, 1 yes
    UI_OPT_DOWNLOAD_MORE,   // "+3 more" waiting after it: 0 hidden, 1 shown
    UI_OPT_DOWNLOAD_DETAILS, // its line: 0 percent and speed, 1 percent and time left, 2 percent
    UI_OPT_DOWNLOAD_SIZE,   // 0 small, 1 medium, 2 large
    UI_OPT_DOWNLOAD_PLATE, // behind it: 0 none, 1 a plate, 2 a bar across the screen
    UI_OPT_STORAGE_STYLE,   // 0 a ring, 1 a bar
    UI_OPT_STORAGE_NAME,    // the drive's name: 0 hidden, 1 shown
    UI_OPT_STORAGE_TOTAL,   // "of 931 GB": 0 hidden, 1 shown
    UI_OPT_STORAGE_DRIVES,  // 0 the drive content installs to, 1 every drive
    UI_OPT_STORAGE_HEAT,    // amber past 85% full, red past 95%: 0 no, 1 yes
    UI_OPT_STORAGE_PERCENT, // how full, in the ring: 0 hidden, 1 shown
    UI_OPT_STORAGE_SIZE,    // 0 small, 1 medium, 2 large
    UI_OPT_STORAGE_PLATE, // behind it: 0 none, 1 a plate, 2 a bar across the screen
    UI_OPT_IMAGE_SIZE,      // 0 extra small, 1 small, 2 medium, 3 large, 4 extra large
    UI_OPT_IMAGE_PULSE,     // 0 none, 1 rings spreading out over the floor under it, 2 a slow glow
    UI_OPT_IMAGE_OPACITY,   // 0 25%, 1 50%, 2 75%, 3 solid
    UI_OPT_IMAGE_MOTION,    // 0 still, 1 floating up and down, 2 swaying, 3 spinning slowly
    UI_OPT_RING_DURATION,   // a ring's life: 1 to 6 seconds, as 0 to 5
    UI_OPT_RING_COUNT,      // rings at once: 1 to 16, as 0 to 15
    UI_OPT_RING_SIZE,       // how far they spread: 0 small, 1 medium, 2 large, 3 huge
    UI_OPT_RING_SPACING,    // 0 evenly, 1 at random gaps round the even one
    UI_OPT_TEMP_SENSORS,    // 0 CPU and GPU, 1 all four, 2 CPU alone
    UI_OPT_TEMP_UNITS,      // 0 Celsius, 1 Fahrenheit
    UI_OPT_TEMP_HEAT,       // readings amber when warm, red when hot: 0 no, 1 yes
    UI_OPT_TEMP_STYLE,      // 0 text, 1 a ring each, filling as it heats
    UI_OPT_TEMP_LAYOUT,     // 0 a row, 1 a column
    UI_OPT_TEMP_SIZE,       // 0 small, 1 medium, 2 large
    UI_OPT_TEMP_PLATE, // behind it: 0 none, 1 a plate, 2 a bar across the screen
    UI_OPT_DISC_NAME,       // the disc's name beside it: 0 hidden, 1 shown
    UI_OPT_DISC_COVER,      // a game disc's cover in place of the disc: 0 no, 1 yes
    UI_OPT_DISC_IDLE,       // with no disc in: 0 the widget hides, 1 it says so
    UI_OPT_DISC_SIZE,       // 0 small, 1 medium, 2 large
    UI_OPT_DISC_PLATE, // behind it: 0 none, 1 a plate, 2 a bar across the screen
    UI_OPT_DISC_PROGRESS,   // while it installs, how far, with a bar: 0 hidden, 1 shown
    UI_OPT_DOTS_STYLE,      // the page indicator: 0 dots, 1 lines, 2 numbers ("2 / 3")
    UI_OPT_DOTS_LAYOUT,     // 0 along the pages (down: a column, across: a row), 1 a row, 2 a column
    UI_OPT_DOTS_SIZE,       // %, 100 as it was
    UI_OPT_DOTS_IDLE,       // with only one page: 0 hidden, 1 shown
    UI_OPT_AVATAR_VIEW,     // the avatar widget: 0 all of it, 1 head and shoulders
    UI_OPT_AVATAR_SIZE,     // %, 100 four rows tall
    UI_OPT_AVATAR_GREET,    // coming back to Home: an AvatarGreeting (Avatar.h)
    // Every widget's background and text, one of each per UiHomePart (+ the
    // part): its background's colour (UI_COLOUR_*: "Theme" the translucent
    // plate it always had), opacity %, corners (-1 its own shape, else 0-30)
    // and padding (-1 its own, else pixels at 100% size); its text's colour.
    // The game name keeps its own colour, opacity and padding above.
    UI_OPT_PLATE_COLOUR,
    UI_OPT_PLATE_OPACITY = UI_OPT_PLATE_COLOUR + UI_HOME_KINDS,
    UI_OPT_PLATE_CORNERS = UI_OPT_PLATE_OPACITY + UI_HOME_KINDS,
    UI_OPT_PLATE_PAD = UI_OPT_PLATE_CORNERS + UI_HOME_KINDS,
    UI_OPT_TEXT_COLOUR = UI_OPT_PLATE_PAD + UI_HOME_KINDS,
    UI_OPT_PROFILE_PLATE = UI_OPT_TEXT_COLOUR + UI_HOME_KINDS, // behind it: 0 none, 1 a plate, 2 a bar
    UI_OPT_IMAGE_PLATE,     // likewise
    UI_OPT_DOTS_PLATE,      // likewise
    UI_OPT_AVATAR_PLATE,    // likewise
    // Every widget's background, one per UiHomePart (+ the part) again: a
    // soft sheen over it, as a tile's Sheen - 0 flat, 1 the sheen.
    UI_OPT_PLATE_SHEEN,
    // And its box, as a tile's size: its width in Home's grid columns and
    // height in grid rows, 0 for Auto (as big as what's on it), and the
    // UI_TILE_SHAPE_* that last set its height from its width. Never smaller
    // than what's on it, which sits in its middle.
    UI_OPT_BOX_SHAPE = UI_OPT_PLATE_SHEEN + UI_HOME_KINDS,
    UI_OPT_BOX_COLS = UI_OPT_BOX_SHAPE + UI_HOME_KINDS,
    UI_OPT_BOX_ROWS = UI_OPT_BOX_COLS + UI_HOME_KINDS,
    UI_OPT_COUNT = UI_OPT_BOX_ROWS + UI_HOME_KINDS
};

// A part's place: x across and y down the screen inside the padding, as
// percentages - 0 its left (top) edge on the left (top) padding, 50 centred,
// 100 its right (bottom) edge on the right (bottom) padding - so it can't
// leave the screen. Parts in the same place sit side by side.
enum UiGradientShape
{
    UI_GRADIENT_LINEAR, // straight across, at gradAngle
    UI_GRADIENT_RADIAL, // round from the middle: the first colour there
    UI_GRADIENT_SHAPE_COUNT
};
enum UiGradientMotion
{
    UI_GRADIENT_STILL,
    UI_GRADIENT_FLOW,    // the colours waver and drift, as lava lamps do
    UI_GRADIENT_TURN,    // the angle goes slowly round
    UI_GRADIENT_BREATHE, // it swells and settles
    UI_GRADIENT_MOTION_COUNT
};

// Tiles: as many as you like, each a game, Favourites, the Nth game played
// lately, or an icon that opens something - drawn as the 360's Metro tiles
// or the Series's. They sit on Home's grid (UiHomeGridNow): 60 columns with
// gaps between them, so 1, 2, 3, 4, 5, 6, 10 or 12 tiles across each fill
// the width exactly; and rows a little taller than a column is wide, so that
// six square tiles across are 13 rows tall, five 4:3 are 12 and four 16:9
// are 11 - each within 2% of its true shape, which it's drawn at.
#define UI_HOME_TILES_MAX 48
// The Pages widget's buttons, each of which can be shown: main.cpp's kNavButtons.
#define UI_NAV_BUTTONS 12
#define UI_HOME_GRID_COLS 60
// Home's pages, a screen each, in a grid: columns side by side, each going
// down as far as it has pages - "2" the second column's top, "2a" the page
// under it. A page is a number, column * UI_HOME_PAGE_ROWS + row; 0 the
// first. A widget on every page stays where it is on the screen as Home
// moves.
#define UI_HOME_PAGE_COLS 8
#define UI_HOME_PAGE_ROWS 8
#define UI_HOME_PAGES_MAX (UI_HOME_PAGE_COLS * UI_HOME_PAGE_ROWS)
#define UI_HOME_PAGE_ID(col, row) ((col) * UI_HOME_PAGE_ROWS + (row))
#define UI_HOME_PAGE_COL(page) ((page) / UI_HOME_PAGE_ROWS)
#define UI_HOME_PAGE_ROW(page) ((page) % UI_HOME_PAGE_ROWS)
#define UI_HOME_PAGE_EVERY -1

// A tile's corners - and with them its fill (flat, or a soft sheen), its
// focus ring and how much it grows. Kept as the looks they came from.
enum UiTileLook
{
    UI_TILE_LOOK_METRO,  // square corners, as the 360's Metro tiles
    UI_TILE_LOOK_SERIES, // rounded, as the Series's
    UI_TILE_LOOK_COUNT
};
enum UiTileShape
{
    UI_TILE_SHAPE_1_1,
    UI_TILE_SHAPE_4_3,
    UI_TILE_SHAPE_16_9,
    UI_TILE_SHAPE_3_4,  // tall: a cover's shape
    UI_TILE_SHAPE_9_16, // taller still
    UI_TILE_SHAPE_COUNT
};
// Phosphor's weights, for every icon: UiHomeLayout's iconWeight. Regular
// first, the default; UiText's SetIconWeight takes the same numbers.
enum UiIconWeight
{
    UI_ICON_REGULAR,
    UI_ICON_LIGHT,
    UI_ICON_BOLD,
    UI_ICON_FILL,
    UI_ICON_WEIGHT_COUNT
};

// What's behind an icon tile's icon: its colour, a picture of yours, or a
// strip of art from each of a few of your games.
enum UiTileBg
{
    UI_TILE_BG_COLOUR,
    UI_TILE_BG_PICTURE,
    UI_TILE_BG_GAMES,
    UI_TILE_BG_COUNT
};

enum UiTileKind
{
    UI_TILE_KIND_GAME,       // titleId
    UI_TILE_KIND_FAVOURITES,
    UI_TILE_KIND_RECENT,     // the recent'th game played lately, from 0
    UI_TILE_KIND_ACTION,     // action, with its icon and label
    UI_TILE_KIND_PICTURE,    // picture: an image of your own, filling it
    UI_TILE_KIND_APP,        // app: an app, homebrew or emulator, with its art; A starts it
    UI_TILE_KIND_FEATURED,   // the recent'th game featured in the Store, from 0; A opens its Store page
    UI_TILE_KIND_DISC,       // the disc in the drive: its game's art and name, or the tray's state; Y the tray
    UI_TILE_KIND_COUNT
};
// The sizes "N across" a tile had before its width was any number of
// columns: kept to read old settings and convert tiles from before the grid.
#define UI_TILE_ACROSS_COUNT 8
static const int kUiTileAcross[UI_TILE_ACROSS_COUNT] = { 1, 2, 3, 4, 5, 6, 10, 12 };

struct UiHomeTile
{
    bool used;
    int col, row;          // its top left: a grid column and row, inside the padding
    int look, shape;       // UI_TILE_LOOK_*, UI_TILE_SHAPE_*
    int cols;              // its width in grid columns, 1 to UI_HOME_GRID_COLS (60): 10 is six across
    int tall;              // its height in grid rows, so its foot is on a grid line as its top is; 0 from
                           // before, worked out once from shape. shape is then only what set it.
    int oldRows;           // from before the grid: cells of 1/18 the screen tall, and col/row in them;
                           // turned into across/col/row once. 0 for none.
    int kind;              // UI_TILE_KIND_*
    unsigned long titleId;
    int recent;            // a Recently played tile's game, or a Featured one's, from 0
    int action;            // main.cpp's
    int icon;              // -1 the action's own, UI_TILE_ICON_GLYPH or UI_TILE_ICON_PICTURE
    int iconAt;            // where it is: UI_TILE_ICON_*
    int iconWhite;         // a picture for its icon: 1 white, as the built-in icons, 0 its own colours
    unsigned short glyph;  // icon UI_TILE_ICON_GLYPH's: its character in Phosphor, UiText's icon font
    int color;             // a UI_COLOUR_* value: "Theme" is the theme's surface
    char label[40];        // "" for the action's own name
    char picture[128];     // a picture tile's: "Name.png" in game:\\Images, "Theme/Name.png" a theme's
    char app[256];         // an app tile's, or an "app" action's: its path, as the Apps page has it
    int nameMode;          // UI_TILE_NAME_*
    bool live;             // a game's: turns between its cover and its wallpaper (or logo)
    bool blurArt;          // a game's or app's: its art over a blurred copy of it, not over its colour
    int favStyle;          // a Favourites tile's: UI_FAV_STYLE_*
    int picFit;            // its picture's, a picture tile's or an icon's: UI_PIC_FIT_*
    int bg;                // an icon tile's background: UiTileBg
    char bgPicture[128];   // its Picture background's, named as picture is
    int fill;              // its colour's opacity, 0-100%
    int corners;           // how round its corners are, 0-30 as the carousel's
    int page;              // PROOF OF CONCEPT: which screen of Home it's on, 0 the first, 1 the one under it
};

// How a tile's own picture sits in it. Left at DEFAULT, a picture tile's
// fills it and an icon's fits in the icon's place.
enum UiPicFit
{
    UI_PIC_FIT_DEFAULT,
    UI_PIC_FIT_FIT,  // the whole picture, its shape kept, the tile's colour round it
    UI_PIC_FIT_FILL, // over the whole tile, cropped to its shape
    UI_PIC_FIT_COUNT
};

// How a Favourites tile shows them.
enum UiFavStyle
{
    UI_FAV_STYLE_GRID,      // covers in a grid, as many as fit at a size you can see
    UI_FAV_STYLE_SPOTLIGHT, // one at a time, filling the tile, fading to the next
    UI_FAV_STYLE_STACK,     // up to five covers overlapping, the first in front
    UI_FAV_STYLE_COUNT
};

// tile.icon: its picture (tile.picture) in place of a built-in icon, in the
// icon's place - the action's own icon if it won't load.
#define UI_TILE_ICON_PICTURE -2
// tile.icon: one of Phosphor's (tile.glyph) - the action's own icon if the
// font won't load.
#define UI_TILE_ICON_GLYPH -3

// Edit Home's icon picker, in place of a tile's panel while it's open: a
// group of icons at a time, in a grid, the focused one tried on the tile.
#define UI_ICON_PICK_COLS 6
#define UI_ICON_PICK_GLYPH 0x10000 // an item: this | a Phosphor character
struct UiIconPickView
{
    bool open;
    bool onLeft;           // the panel's side, as the tile's panel had it
    const char *group;     // "Suggested", "Games", "Search: car"
    int groupAt, groupCount;
    const int *items;      // UI_ICON_PICK_GLYPH | character
    int count;
    int focus;
    const char *focusName; // "Game controller"
    const char *empty;     // said in the grid when it has nothing
};
void UiSetIconPicker(const UiIconPickView &view);

// Where an icon tile's icon is: big in the middle, or small in a top corner
// with the name at the foot, as the 360's own tiles had it.
enum UiTileIconAt
{
    UI_TILE_ICON_MIDDLE,
    UI_TILE_ICON_TOP_RIGHT,
    UI_TILE_ICON_TOP_LEFT,
    UI_TILE_ICON_AT_COUNT
};

// How Home's tiles come in.
enum UiTileEntrance
{
    UI_TILE_ENTRANCE_OFF,  // there already
    UI_TILE_ENTRANCE_FADE, // fading in where they are
    UI_TILE_ENTRANCE_RISE, // fading in as they rise into place
    UI_TILE_ENTRANCE_COUNT
};
#define UI_TILE_DELAY_MAX 300 // ms between one tile and the next

// Where a tile's name goes.
enum UiTileName
{
    UI_TILE_NAME_STYLE,   // unset - from before there was a choice; read as the look had it
    UI_TILE_NAME_ALWAYS,  // on the tile, at its foot
    UI_TILE_NAME_FOCUSED, // under it, while it's focused
    UI_TILE_NAME_NEVER,
    UI_TILE_NAME_UNDER,   // under it, always
    UI_TILE_NAME_COUNT
};

enum UiTileColor
{
    UI_TILE_COLOR_ACCENT,
    UI_TILE_COLOR_DARK,
    UI_TILE_COLOR_GREEN,
    UI_TILE_COLOR_BLUE,
    UI_TILE_COLOR_TEAL,
    UI_TILE_COLOR_PURPLE,
    UI_TILE_COLOR_RED,
    UI_TILE_COLOR_ORANGE,
    UI_TILE_COLOR_GREY,
    UI_TILE_COLOR_COUNT
};

// Home's grid, in pixels: where its first column and row are, how wide a
// column is, the gap between, how tall a row is, and how many there are -
// inside the margins. It covers the whole screen: the margins are its own
// columns and rows, so there are always 60 columns between them.
struct UiHomeGrid
{
    float x, y;
    float colW, gap, colPitch;
    float rowH, rowPitch;
    int cols, rows;
};
UiHomeGrid UiHomeGridNow();

// The margins as they come to now, -1s worked out: columns and rows.
void UiHomeMargins(int *cols, int *rows);
#define UI_HOME_MARGIN_MAX 12

// How many columns and rows a tile takes on the grid.
void UiHomeTileSpan(const UiHomeTile &tile, int *cols, int *rows);
// The rows tall nearest a shape (UI_TILE_SHAPE_*) at a width in columns.
int UiTileRowsForShape(int cols, int shape);



// A UiIconId's character in Phosphor, the icon font they're drawn in.
unsigned short UiNavIconGlyph(int icon);

// The icons the UI has for itself - GameListUI.cpp's NavIconId, in its order.
enum UiIconId
{
    UI_NAVICON_LIBRARY, UI_NAVICON_APPS, UI_NAVICON_HOMEBREW, UI_NAVICON_EMULATORS, UI_NAVICON_STORE, UI_NAVICON_QUEUE,
    UI_NAVICON_SETTINGS, UI_NAVICON_DRIVE, UI_NAVICON_USB, UI_NAVICON_MEMORY, UI_NAVICON_FOLDER, UI_NAVICON_CHECK, UI_NAVICON_KEYBOARD, UI_NAVICON_FILE,
    UI_NAVICON_DISC, UI_NAVICON_COPY, UI_NAVICON_MOVE, UI_NAVICON_TRASH, UI_NAVICON_STAR, UI_NAVICON_HOME,
    UI_NAVICON_FRIENDS, UI_NAVICON_MESSAGES, UI_NAVICON_PARTY, UI_NAVICON_TROPHY, UI_NAVICON_GAMERCARD,
    UI_NAVICON_PLAYERS, UI_NAVICON_TICKET, UI_NAVICON_SHUFFLE,
    // The action menus' (UiListIcon's) - only drawn in those lists.
    UI_NAVICON_PENCIL, UI_NAVICON_UNDO, UI_NAVICON_COVER, UI_NAVICON_BACKGROUND, UI_NAVICON_LOGO, UI_NAVICON_CODE,
    UI_NAVICON_DLC, UI_NAVICON_UPDATE, UI_NAVICON_TRAINER, UI_NAVICON_STORAGE, UI_NAVICON_EXIT, UI_NAVICON_RESTART,
    UI_NAVICON_POWER, UI_NAVICON_THEME, UI_NAVICON_CLOSE, UI_NAVICON_HIDE, UI_NAVICON_SHOW,
    UI_NAVICON_PORTS, UI_NAVICON_COUNT
};

enum UiParticleStyle
{
    UI_PARTICLES_SPECKS,
    UI_PARTICLES_BOKEH,
    UI_PARTICLES_RINGS, // rings growing out from a point and fading, as NXE's background had
    UI_PARTICLES_RAIN,  // drops falling, each splashing where it lands
    UI_PARTICLES_SNOW,  // flakes drifting down, swaying
    UI_PARTICLES_FIREFLIES, // glowing dots wandering, lighting up and going dark
    UI_PARTICLES_EMBERS,    // sparks rising from the bottom, flickering and cooling
    UI_PARTICLES_STYLE_COUNT
};

// The Roll effect's lines: the square grid, the honeycomb, or both as the
// Original Xbox's wallpaper has always drawn them.
enum UiRollPattern
{
    UI_ROLL_PATTERN_BOTH,
    UI_ROLL_PATTERN_HONEYCOMB,
    UI_ROLL_PATTERN_GRID,
    UI_ROLL_PATTERN_COUNT
};

#define UI_BUTTONS_DESIGNED 4 // UiHomeLayout.buttons: drawn from its buttonDesign

struct UiHomeLayout
{
    float x[UI_HOME_PART_COUNT], y[UI_HOME_PART_COUNT];
    bool hidden[UI_HOME_PART_COUNT];
    // Which of Home's pages each is on, 0 the first: UI_HOME_PAGE_EVERY
    // stays put on all of them (the clock, the profile). The game's name
    // goes with the carousel, on the first.
    int partPage[UI_HOME_PART_COUNT];
    // How many pages each column has, left to right; 0 past the last. The
    // first always has one at least.
    unsigned char pageRows[UI_HOME_PAGE_COLS];
    // Each copy's own options (UiHomeOpt), its widget's among them: a part's
    // are opt[UI_HOME_PART_COPY(part)]. The button hints' are the first's.
    int opt[UI_HOME_COPIES][UI_OPT_COUNT];
    int buttons;   // the controller buttons, everywhere: 0 the theme's, else 1 + BUTTON_STYLE_*, or
                   // UI_BUTTONS_DESIGNED - drawn from buttonDesign
    UiButtonDesign buttonDesign;
    int sounds;    // UiSoundSet, plus one: 0 for UI_SOUND_SET_DEFAULT
    float soundVolume; // how loud they are, %: 100 as the files are
    // Art and sounds of your own, over the two above when set: a PNG laid
    // out as the built-in button atlas, a folder with move.wav, select.wav
    // and back.wav. "Name.png" is one in game:\\Buttons (Sounds);
    // "Theme/Name.png" one in that theme's folder, game:\\Themes\\Theme\\Buttons.
    char buttonsFile[128];
    char soundsFolder[128];
    int floor;     // NXE's floor over the background: 0 none, 1 shown
    int floorColour; // its colour, UI_COLOUR_*: NXE's grey or dark, the theme's, or any
    float floorHeight; // where its horizon is, % down the screen
    float dim;     // how much the background is darkened, %: page 1's, and any page's without its own
    // Each page's own, % - below 0 for page 1's (dim). Home fades from one
    // page's to the next as it moves.
    float pageDim[UI_HOME_PAGES_MAX];
    // The Gradient background: two or three colours (hue 0-360, colourfulness
    // and brightness 0-100 each), straight across at an angle or round from
    // the middle, still or moving.
    int gradShape;       // UI_GRADIENT_*
    float gradAngle;     // degrees: 0 the first colour at the top, 90 at the left
    int gradStops;       // 2 or 3
    float gradColor[3][3];
    int gradMotion;      // UI_GRADIENT_MOTION_*
    float gradSpeed;     // %
    float solidColor[3]; // the Solid colour background: hue, colourfulness, brightness
    // The Animated background: which (UI_ANIM_*), its two colours (hue,
    // colourfulness, brightness: what moves, and what it moves over), and
    // how fast, how big and how bright it is, 0-100 each.
    int animStyle;
    float animColor[2][3];
    float animSpeed, animSize, animGlow;
    // Effects over whatever is behind Home, on any theme: the Original Xbox's
    // grid rolling, the 360's light from above swaying, a glow in the accent
    // wandering. On the theme whose own background has the grid or the
    // light, that one moves instead of a second being drawn.
    bool fxRoll;
    int rollPattern; // UI_ROLL_PATTERN_*: the lines the Roll effect draws
    bool fxStageLight;
    bool fxGlow;
    int iconWeight; // every icon in this weight of Phosphor's: UiIconWeight
    // How focus is shown everywhere - Settings, the Store, lists, grids:
    // UI_FOCUS_* - in focusColour (UI_COLOUR_*: "Theme" is the theme's), with
    // a glow focusGlow big, 0-100 (issues #120). "home-focus: glow",
    // "home-focus-colour: accent", "home-focus-glow: 50".
    int focusStyle;
    int focusColour;
    float focusGlow;
    // The app's own colours over the theme's, one each UI_PALETTE_*:
    // UI_COLOUR_*, "Theme" leaving the theme's (issue #111). "colors-sidebar:
    // hsv 210 30 15".
    int paletteColour[6];
    // Particles over the background: specks rising and twinkling, or big soft
    // bokeh circles drifting.
    bool fxParticles;
    int particleStyle;     // UI_PARTICLES_*
    float particleAmount;  // %
    int particleColor;     // UI_COLOUR_*: "Theme" is the theme's text colour
    float particleSpeed;   // %
    // Scanlines over the background, as on an old TV: dark lines, a softer
    // band rolling slowly down them.
    bool fxScanlines;
    float scanStrength;    // %
    // More over the background, each on or off with one number, 0-100:
    // darker edges (how dark), film grain (how strong), an old TV's curved
    // glass (how curved), lightning flashes (how often), a gleam of light
    // passing over (how often).
    bool fxVignette, fxGrain, fxCrt, fxLightning, fxSweep;
    float vignette, grain, crt, lightning, sweep;
    UiHomeTile tiles[UI_HOME_TILES_MAX];
    bool carouselHidden; // Home without its games' row: tiles and widgets only
    // The games' row's top - its name over the focused game - in grid rows
    // from the padding's top, as a tile's is; -1 until it's set, when it's
    // worked out once from the carousel's Vertical position.
    int carouselRow;
    // A column's middle - its focused game's - as the grid line that many
    // columns from the padding's left; -1 until it's set, when it's worked
    // out once from Focus position.
    int carouselCol;
    // Up and down between pages: 0 a whole page at a time; 1 only as far as
    // brings what's focused on the screen, as the Xbox Series's Home does -
    // the bottom of one page and the top of the next shown together.
    int pageScroll;
    // How much of the pages beside and under this one shows at its edges, in
    // percent of the screen: 0 none. "home-page-peek: 10".
    int pagePeek;
    // And how solid they are there, percent: 100 as they are, less fading
    // them into the background as the 360's dashboard did. "home-page-peek-
    // opacity: 40".
    int pagePeekOpacity;
    // How the tiles come in, as Home appears - Omni360 starting, or coming
    // back from another page: UI_TILE_ENTRANCE_*, one after another in
    // reading order, tileDelay milliseconds apart. "home-tiles-entrance:
    // rise", "home-tiles-delay: 60".
    int tileEntrance;
    int tileDelay;
    // Each page's own name, "Games" say - "home-page-name-2a: Games"; "" for
    // none, when it goes by its number.
    char pageNames[UI_HOME_PAGES_MAX][24];
    unsigned short navGlyph[UI_HOME_COPIES][UI_NAV_BUTTONS]; // each page button's own icon, a Phosphor character; 0 its own
    char image[UI_HOME_COPIES][128]; // each image widget's file: "Name.png" in game:\\Images, "Theme/Name.png" a theme's; "" for none
    float padSide;  // from before the margins: % of the title-safe inset, left and right
    float padEdge;  // and top and bottom - only to work out the margins once
    // The edges: whole grid columns at each side and rows at the top and
    // bottom that nothing sits in. -1: not set yet, worked out from the
    // padding above (100% is the area every TV shows).
    int marginCols, marginRows;
};

// How focus is shown: UiHomeLayout's focusStyle.
enum UiFocusStyle
{
    UI_FOCUS_RING,  // a ring round it, as always
    UI_FOCUS_GLOW,  // a soft glow instead
    UI_FOCUS_BOTH,  // the ring and the glow round it
    UI_FOCUS_STYLE_COUNT
};

// The colours a theme or Edit Home can set over the palette: UiHomeLayout's
// paletteColour.
enum UiPaletteColour
{
    UI_PALETTE_SIDEBAR,   // the sidebar
    UI_PALETTE_PANELS,    // rows, cards, a tile's backing
    UI_PALETTE_SELECTED,  // the selected row, the current page in the sidebar
    UI_PALETTE_BUTTONS,   // a button on a row (a lighter shade with focus)
    UI_PALETTE_TEXT2,     // secondary text, and captions a shade further
    UI_PALETTE_LINES,     // dividers, and the troughs of progress and storage bars
    UI_PALETTE_COUNT
};

// What a palette colour, or focus, is on the theme and colours in use
// without one set over it - for Edit Home's swatches. slot -1 is focus.
unsigned long UiPaletteThemeColour(int slot);

// The font bold text - titles, headings - is drawn in, over the font's:
// UiSetFont's arguments. -1 for the font's own (issue #121).
void UiSetHeadingFont(int face, const char *file, const char *boldFile);

// The places the D-pad snaps a part to: the corners, the middles of the
// edges, and the middle - 0 to 8, the top row first. UiHomeSnapAt is the
// snap a place is on, or -1.
#define UI_HOME_SNAPS 9
void UiHomeSnap(int snap, float *x, float *y);
int UiHomeSnapAt(float x, float y);

// The right stick, -1 to 1 each way (down is +), with a dead zone.
void UiGetRightStick(float *x, float *y);

void UiHomeLayoutDefault(UiHomeLayout *layout);
void UiSetHomeLayout(const UiHomeLayout &layout);

// Controller buttons, page icons and sounds left at 0 ("the theme's", from
// before they were the theme's own settings) set to what the theme in use
// drew: its button style, the icons that go with it, the default sounds.
void UiResolveArtChoices(UiHomeLayout *layout);
void UiGetHomeLayout(UiHomeLayout *layout);

// Where the page buttons are, for which way is up to them: hidden, there's
// nothing to move to.
bool UiHomePagesShown();
bool UiHomePagesAtBottom(int copy = 0);
bool UiHomePagesColumn(int copy = 0); // the page buttons down a column, not along a row

// Editing Home: every widget outlined, one picked out - and, while it's
// being moved, held. The widgets are Home's parts, then the carousel.
#define UI_WIDGET_CAROUSEL UI_HOME_PART_COUNT
#define UI_WIDGET_COUNT (UI_HOME_PART_COUNT + 1)
// Tile i, as a widget in editing: after the parts and the carousel.
#define UI_WIDGET_TILE0 UI_WIDGET_COUNT
#define UI_WIDGET_ALL (UI_WIDGET_COUNT + UI_HOME_TILES_MAX)
// grid shows the places a moved widget snaps to.
void UiSetHomeEdit(bool on, int selected, bool held, bool grid);

// Editing's own buttons, in a bar of their own pinned to the screen's foot -
// not in the hints widget, which moves with the layout.
struct UiHint;
void UiSetHomeEditControls(const UiHint *hints, int count);

// Where a widget was on the last frame drawn; false when it isn't shown.
bool UiHomeWidgetRect(int widget, float *x, float *y, float *w, float *h);

// Whether a part would fit at x, y (percentages) without touching another
// shown one - as big as it was on the last frame drawn.
bool UiHomePlaceFree(int part, float x, float y);
// Each carousel's look, by its slot (UI_HOME_CAROUSEL_SLOT): put in range as
// it's set. UiUseCarouselLook says which is in use - the view's
// carouselSlot, until Home's next frame says so itself.
void UiSetCarouselLookAt(int slot, const UiCarouselLook &look);
void UiGetCarouselLookAt(int slot, UiCarouselLook *look);
void UiUseCarouselLook(int slot);

// Edit Home's panel, down one side of the screen: rows of a name and its
// value, one of them focused. A count of 0 closes it. Labels and choices are
// English, shown through TrEnglish.
enum UiTunerKind
{
    UI_TUNER_CHOICE, // a value, left and right step through
    UI_TUNER_NUMBER, // a value with a bar, fill 0..1
    UI_TUNER_TOGGLE, // a switch, on
    UI_TUNER_BUTTON, // A does it; value, if any, says what's there now
    UI_TUNER_SWATCHES // a strip of colours across the row, swatchPick ringed
};

struct UiTunerRow
{
    const char *label;
    char value[48];
    int kind;          // UI_TUNER_*
    float fill;        // a number's, 0..1
    bool on;           // a toggle's
    const char *help;  // a line on the focused row, or NULL
    const char *section; // a heading over this row, or NULL
    const char *group;   // a bigger heading over that, starting a group of sections; NULL for none
    unsigned long swatch; // a colour shown beside the label; 0 none
    bool opens;           // A opens more - a picker, a list, the keyboard: a small A by its value says so
    // UI_TUNER_SWATCHES: the colours, left to right, and the one picked.
    const unsigned long *swatches;
    int swatchCount;
    int swatchPick;
    // A heading that folds the rows under it: UI_TUNER_FOLD_*. Drawn as a
    // heading with a chevron, focused like a row.
    int fold;
};
enum
{
    UI_TUNER_FOLD_NONE,
    UI_TUNER_FOLD_OPEN,
    UI_TUNER_FOLD_CLOSED
};
#define UI_TUNER_ROWS_MAX 128
void UiSetCarouselTuner(const UiTunerRow *rows, int count, int focus, bool onLeft, const char *title,
                        const char *help);
// The kind of the panel's row as last set (UI_TUNER_*), or -1 for none.
int UiTunerRowKind(int row);
bool UiTunerRowOn(int row); // a switch's

// The triggers held right now, as UI_TRIGGER_*.
BYTE UiTriggersHeld();

// What's behind Home: the focused game's wallpaper (the default), the
// theme's own - drawn, not a picture - or one picked from xbox.com.
enum UiHomeBackground
{
    UI_HOME_BG_GAME,
    UI_HOME_BG_SOLID,    // one colour, UiHomeLayout's solidColor
    UI_HOME_BG_GRADIENT, // UiHomeLayout's gradient
    UI_HOME_BG_ANIMATED, // drawn and moving: UiHomeLayout's anim*
    UI_HOME_BG_CUSTOM,   // last: it's only a step once there's a wallpaper
    UI_HOME_BG_COUNT
};
void UiSetHomeBackground(int mode);
// With UI_HOME_BG_GAME: your own wallpaper behind a game with no art, in
// place of the theme's background (issue #91).
void UiSetHomeWallFallback(bool on);
// With either of the pictures: their colours, soft, behind the other pages.
void UiSetPageArtShown(bool on);
// Those of another game behind the page about to be drawn - said each frame,
// before it is. Nothing changes until they're here, or if it has none.
void UiSetPageArt(unsigned long titleId);

// The Animated background's styles.
enum UiAnimStyle
{
    UI_ANIM_WAVES,  // soft bands of colour drifting across, as behind a game with no wallpaper
    UI_ANIM_AURORA, // curtains of light hanging from the sky, swaying
    UI_ANIM_GRID,   // a glowing grid running to a horizon, a banded sun over it
    UI_ANIM_STARFIELD, // stars streaming out towards you
    UI_ANIM_PLASMA,    // swirling colour, as the old demos had
    UI_ANIM_RIBBONS,   // bands of light weaving and twisting across
    UI_ANIM_OCEAN,     // swells rolling in under a low sun, its trail on the water
    UI_ANIM_TUNNEL,    // a tunnel of glowing panels rushing past
    UI_ANIM_STYLE_COUNT
};

// A colour from hue (0-360), colourfulness and brightness (0-100), as the
// colour sliders give them.
unsigned long UiHsv(float h, float s, float v);
// And back: a colour's hue (0-360), colourfulness and brightness (0-100).
void UiToHsv(unsigned long color, float *h, float *s, float *v);

// A colour option's value, as every colour row keeps it in an int: the
// theme's own (what the thing drew before it had a colour of its own), the
// accent, one of the presets, or a colour of your own from hue,
// colourfulness and brightness.
#define UI_COLOUR_THEME 0
#define UI_COLOUR_ACCENT 1
#define UI_COLOUR_PRESET0 2
#define UI_COLOUR_PRESETS 13 // White, Light grey, Grey, Dark grey, Black, Red, Orange, Yellow, Green, Teal, Blue, Purple, Pink
#define UI_COLOUR_CUSTOM_FLAG 0x40000000
// Colours some rows have that aren't one colour but follow something: a
// button's border darker than it, or its letter's colour; a letter dark in
// the button's colour, or the button's colour itself; NXE's own grey and
// dark floors.
#define UI_COLOUR_DARKER 0x100
#define UI_COLOUR_LETTERS 0x101
#define UI_COLOUR_BUTTON_DARK 0x102
#define UI_COLOUR_BUTTONS 0x103
#define UI_COLOUR_FLOOR_GREY 0x104
#define UI_COLOUR_FLOOR_DARK 0x105
int UiColourCustom(float h, float s, float v);
bool UiColourIsCustom(int value);
// What value comes to, themeColour standing in for "the theme's".
unsigned long UiColourResolve(int value, unsigned long themeColour);
// The theme's own colours, as drawn now: 0 the background, 1 a surface (rows,
// cards, plates), 2 the text, 3 the accent, 4 the focus ring.
unsigned long UiThemeColour(int which);
// A preset's name ("Dark grey") and settings.txt word ("dark-grey").
const char *UiColourPresetName(int preset);
const char *UiColourPresetKey(int preset);

// The wallpaper picker: Xbox's wallpapers from xbox.com in a grid of
// previews, by category. items are indexes into Wallpapers.h's list, in the
// order shown; names their titles, alike. current is the index of Home's
// own, -1 if it isn't in the list. message stands in for an empty grid -
// loading, or couldn't reach xbox.com. scroll is in rows, the caller's to
// keep between frames; the Render call keeps it in range.
struct UiHint; // below, with the footer hints

struct WallpaperPageView
{
    const char *title;
    const char *const *filters;
    int filterCount;
    int filter;
    const int *items;
    const char *const *names;
    int count;
    int selected;
    int scroll;
    int current;
    bool focused;
    bool filterFocused; // the category row has focus instead
    const char *message;
};

void RenderWallpaperFrame(WallpaperPageView &view, const UiHint *hints, int hintCount);

// The Themes page: every theme down the left, the focused one's preview
// picture and details on the right.
struct ThemePageView
{
    const char *title;
    const char *const *names;
    const char *const *authors;
    int count;
    int selected;
    int scroll;
    int inUse;               // the row of the theme in use, or -1
    const char *byLine;      // the focused theme's "Author · version"
    const char *description; // its description, or ""
    const char *note;        // a line under it (a newer format), or ""
    const char *inUseLabel;  // "In use"

    // Installed and Store: chips over the list, `tab` filled. tabCount 0 for none.
    const char *const *tabs;
    int tabCount;
    int tab;
    const char *subtitle;     // beside the title - the Store's sort and filter - or NULL
    const char *badge;        // the pill on the preview in place of "In use" ("Installed", "Update"), or NULL
    const char *tagsLine;     // under the description - the Store's tags - or NULL
    const char *emptyText;    // what an empty list says; NULL for the Themes page's help

    // A button over the list, in the tabs' place - Browse community themes -
    // or NULL; storeFocused when the focus is on it, not a row.
    const char *storeButton;
    bool storeFocused;
};
// The focused theme's preview picture: its path, decoded and kept (the last
// few are), or "" for none - a plain card with the name then.
void UiSetThemePreview(const char *path);
// The last frame shown, shrunk to w pixels wide, saved as a PNG - a theme's
// preview. False if it couldn't be.
bool UiSaveScreenPng(const char *path, int w);
// The typeface again, for the language: after it changes.
void UiRefreshFaceForLanguage();
// Lets the previews go, after a theme's folder is deleted.
void UiForgetThemePreviews();
void RenderThemePageFrame(ThemePageView &view, const UiHint *hints, int hintCount);

// The Theme Store (Store > Themes): community themes - the maintainer's
// Featured across the top, then rows of them, or one grid for a search or a
// filter. Each tile is a theme's preview, its name and who made it under it.
struct ThemeStoreTile
{
    const char *name;
    const char *author;  // "by Razgriz G99", under the name
    const char *preview; // its picture's path, or "" while it comes down
    const char *badge;   // "Installed", "Update" - or NULL
};
#define THEME_STORE_ROWS_MAX 24
struct ThemeStoreRowView
{
    const char *name;    // over it; NULL for a grid's rows past the first
    const ThemeStoreTile *tiles;
    int count;
    int scroll;          // the first tile shown
};
struct ThemeStoreView
{
    const char *title;    // "Community themes"
    const char *subtitle; // who makes them, or the search and filters
    const char *featuredLabel;
    const ThemeStoreTile *featured;
    int featuredCount;    // up to STORE_FEATURED_MAX; none in a grid
    ThemeStoreRowView rows[THEME_STORE_ROWS_MAX];
    int rowCount;
    bool grid;            // rows as one grid, only the first named
    int focusRow;         // -1: the featured tiles
    int focusPlace;
    float scroll;         // down the page, eased: kept by the caller
    bool focused;
    const char *message;  // loading, no connection, nothing found - or NULL
};
int ThemeStoreAcross(); // a row's tiles on screen, and a grid's across
void RenderThemeStoreFrame(ThemeStoreView &view, const UiHint *hints, int hintCount);

// A store theme's page. Its picture is UiSetThemePreview's.
struct ThemeDetailView
{
    const char *title;       // the page's: "Community themes"
    const char *name;
    const char *byLine;      // "by Razgriz G99"
    const char *facts;       // version, size, downloads, category
    const char *description;
    const char *includes;    // "Comes with its own sounds and font"
    const char *tagsLine;
    const char *badge;       // on the picture, or NULL
    const char *note;        // under the picture: a community theme, by whom
};
void RenderThemeDetailFrame(const ThemeDetailView &view, const UiHint *hints, int hintCount);
int WallpaperGridColumns();
int WallpaperGridRows();
// Turns finished previews and Home's wallpaper into textures; Render calls do
// it themselves, so only needed while something else holds the screen.
void PumpWallpapers();
unsigned long UiAccentSwatch(int accent); // its fill (ARGB), for a swatch beside its name

// ---------------------------------------------------------------------------
// The shell: a sidebar of pages, with the current page beside it
// ---------------------------------------------------------------------------
//
// main.cpp runs one loop that reads input, updates whichever page is showing
// and draws one frame with the Render*Frame calls below - so this file only
// draws, and never decides what a button does. The blocking screens further
// down (progress, messages, confirmations) are still their own loops for now;
// they draw the sidebar too, so the app reads as one place throughout.

// In the order the sidebar lists them: Library, Favourites, Apps, Homebrew
// and Emulators, then a divider and the Queue. Home, the Store and Settings
// aren't in it; they're in Home's nav row (as is the Queue).
//
// Home is the app's root, and the one page the sidebar isn't drawn over: it
// has a nav row of its own across the top so the wallpaper can run the full
// width. Everything else in the shell is unchanged by it - see
// HomePageView below, and main.cpp's Home branch.
enum ShellPage
{
    SHELL_PAGE_HOME,
    SHELL_PAGE_LIBRARY,
    // In the sidebar only, under Games while View's "More games in the
    // sidebar" is on (issue #160): Games with one kind's filter, so
    // shell.page is never these either - see SidebarPage. In the order of
    // LibraryFilter's kinds.
    SHELL_PAGE_GAMES_360,
    SHELL_PAGE_GAMES_XBOX,
    SHELL_PAGE_GAMES_ARCADE,
    SHELL_PAGE_GAMES_INDIE,
    // In the sidebar only: main.cpp shows it as the library's page with
    // just the favourites, so shell.page is never this - see SidebarPage.
    SHELL_PAGE_FAVOURITES,
    SHELL_PAGE_APPS,
    SHELL_PAGE_HOMEBREW,
    SHELL_PAGE_EMULATORS,
    SHELL_PAGE_PORTS,
    SHELL_PAGE_STORE,
    SHELL_PAGE_QUEUE,
    SHELL_PAGE_SETTINGS,
    // In no sidebar and no nav row: reached from the sidebar's storage ring
    // and from Settings > Storage.
    SHELL_PAGE_STORAGE,
    // Nor this: A on Home's profile.
    SHELL_PAGE_PROFILE,
    SHELL_PAGE_COUNT
};

// A page's name, as the sidebar writes it - so Home's nav row and the
// sidebar can't drift apart.
const char *ShellPageName(ShellPage page);

struct ShellSidebar
{
    // Whether this page draws it at all. It is the Games/Apps/Homebrew/
    // Emulators/Queue group's own navigation, not the app's: Home and the
    // Store run full width without it (Settings shows its own sections in
    // it), and setting this also moves where their content starts.
    bool shown;

    ShellPage page;       // the highlighted page
    bool focused;         // the sidebar has focus, rather than the page
    int libraryCount;     // shown beside Your Library
    int favouritesCount;  // beside Favourites
    int appsCount;        // beside Apps
    int homebrewCount;    // beside Homebrew
    int emulatorsCount;   // beside Emulators
    int portsCount;       // beside Ports
    int kindCounts[4];    // beside the kinds under Games, from SHELL_PAGE_GAMES_360 on
    int queueCount;       // shown beside Queue; 0 shows nothing

    // The download under way, previewed above the storage ring as the
    // dashboard does: its name, then its percentage and speed (green through
    // the PC helper) - or, with no bytes moving, what it's doing - and a bar
    // (fraction negative: none).
    // queueName empty: nothing under way, or on the Queue page itself.
    // Copies, as the blocking screens draw the sidebar after the fact.
    char queueName[96];
    char queueStatus[96];
    char queueNumbers[64];
    float queueFraction;
    bool queueViaPc;
    // For Home's downloads widget: the job's ID and game (its cover), whether
    // it's paused, how long it has left ("3:21"; "" unknown), and how many
    // more wait after it.
    int queueJobId;            // -1 none
    unsigned long queueTitleId;
    bool queuePaused;
    char queueLeft[24];
    int queueMore;

    // Pages left out of the sidebar - Apps, Homebrew or Emulators with no
    // folders. The ones under them move up into their place.
    bool hidden[SHELL_PAGE_COUNT];

    // The drive content installs to, at the foot of the sidebar: a ring for
    // how full it is, its name, and the free space in words.
    float storageUsed;      // 0..1; negative hides the whole thing
    char storageLabel[16];  // "Hdd1"
    char storageDetail[32]; // "402 GB free"
    char storageTotal[32];  // "of 931 GB"
    bool storageFocused;    // with focused: the ring has it, not a page - A opens Storage

    // In place of the pages: a page's own sections, drawn the same way -
    // Settings' System, Internet, Storage... sectionCount 0 lists the pages.
    // The names are the caller's, and must outlive the frames that draw them.
    const char *const *sections;
    const unsigned short *sectionGlyphs; // an icon before each, Phosphor's (PhosphorIcons.h); NULL for none
    int sectionCount;
    int section;            // the highlighted one
};

// What every following frame draws in the sidebar, until it is called again.
// Kept here rather than passed to each Render call so the blocking screens,
// which main.cpp calls from deep inside a download, draw the same sidebar
// without every caller having to carry it through. They always draw it
// unfocused - while one of them is up, nothing in the sidebar can be chosen.
void SetShellSidebar(const ShellSidebar &sidebar);

// Whether the storage ring fits under the pages the last sidebar drawn
// listed: with the kinds under Games on a 720p screen it gives way, and Down
// off the last page has nowhere to go.
bool SidebarStorageFits();

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------

// One frame's controller state, from the first controller.
//
//   held    - buttons down right now
//   pressed - buttons that went down this frame (edge-triggered)
//   nav     - at most ONE of the D-pad direction bits, set on the frame a
//             direction is first pushed and then repeatedly while it's held,
//             so holding down scrolls a long list. The left stick counts as
//             the D-pad here, whichever axis it's pushed further along.
// The triggers, as buttons in UiInput's triggers: pulled past halfway.
#define UI_TRIGGER_LEFT  0x01
#define UI_TRIGGER_RIGHT 0x02

struct UiInput
{
    WORD held;
    WORD pressed;
    WORD nav;
    BYTE triggers; // UI_TRIGGER_*: those pulled since the last call
};

// Call once per frame.
UiInput PollUiInput();

// How long since anything on the pad was pressed or held, in ms.
unsigned long UiIdleMs();

// The wait at the end of a frame: what's left of a 60th of a second after
// its work, at least 1 ms. Every UI loop ends its frame with this.
void PaceFrame();

// Call after anything that took over the screen for a while - a keyboard, a
// download, a message. Whatever is held at that moment is treated as already
// handled, so the A that answered a message can't also act on the page
// underneath, and a held direction doesn't jump the moment control returns.
void ResyncUiInput();

// ---------------------------------------------------------------------------
// Footer hints
// ---------------------------------------------------------------------------

enum UiButton
{
    UI_BUTTON_A,
    UI_BUTTON_B,
    UI_BUTTON_X,
    UI_BUTTON_Y,
    UI_BUTTON_LBRB,
    UI_BUTTON_START,
    UI_BUTTON_LTRT,
    UI_BUTTON_DPAD_LR, // left and right on the D-pad: a value that they change
    UI_BUTTON_BACK,
    UI_BUTTON_LBRB_NEXT, // LB RB with LB dimmed: on the first page, only RB moves
    UI_BUTTON_LBRB_PREV, // and with RB dimmed, on the last
    UI_BUTTON_LTRT_NEXT, // the same for LT RT
    UI_BUTTON_LTRT_PREV,
    UI_BUTTON_A_SHOWN,   // A, said even so: what it does isn't on the screen
    UI_BUTTON_B_SHOWN    // and B - editing Home, where they don't pick and go back
};

// One button hint in the footer. A page's footer leaves out A and B, as the
// Series X's does: everyone knows A picks and B goes back, and the footer is
// then only there when a page has more to offer. UI_BUTTON_A_SHOWN is for the
// rare A that does something nothing on the page says. (Dialogs keep theirs.)
// shortLabel, when non-NULL, is used for every
// hint if the full labels don't fit the width of the page - which happens on
// a 640x480 screen, where the page beside the sidebar is narrow.
struct UiHint
{
    UiButton button;
    const WCHAR *label;
    const WCHAR *shortLabel;
};

// ---------------------------------------------------------------------------
// Pages
// ---------------------------------------------------------------------------

// Home: the focused game's wallpaper across the whole screen, a nav row
// along the top in place of the sidebar, and a row of the games played most
// recently under its name.
//
// Two things can have focus, and the page draws whichever has it: the nav
// row, or the recents row. main.cpp owns which (HOME_FOCUS_* below) and does
// the moving; this only draws.

#define HOME_RECENTS_MAX 8 // the favourites tile included; a 4:3 screen scrolls the last few
#define HOME_NAV_MAX 12 // UI_OPT_PAGES_SHOW_*

enum HomeFocus
{
    HOME_FOCUS_NAV,
    HOME_FOCUS_RECENTS,
    HOME_FOCUS_TILE,
    HOME_FOCUS_PROFILE, // the profile widget: A signs in or switches
    HOME_FOCUS_DISC,    // the disc widget: A plays, X its page, START installs
    HOME_FOCUS_DOWNLOAD, // the downloads widget: A the Queue, X pause or resume
    HOME_FOCUS_STORAGE,  // the storage widget: A the Storage page
    HOME_FOCUS_PAGE,     // a page with nothing on it, so it can still be gone to: A adds something
    HOME_FOCUS_AVATAR    // the avatar widget: A the Avatar Editor
};

// The favourites tile's covers: a 2x2 grid in one tile.
#define HOME_FAVOURITE_COVERS 16

// One tile in the recents row. The disc in the drive is one of these too,
// drawn as the library's disc tile is, so Home needs no separate case.
// Nothing under the name: what kind of package a game is and when it was
// last played are the app's business rather than anyone else's, and the
// disc's line only ever repeated the caption above it.
struct HomeRecentView
{
    unsigned long titleId; // its cover, and the page's wallpaper; 0 for none
    unsigned long cover;   // its cover's key where that isn't titleId (a library entry's own, #53); 0: titleId
    unsigned long art;     // its wallpaper's and logo's key where that isn't titleId (a library entry's own, #77); 0: titleId
    // Which library entry it is, plus one; 0 when not known. Two entries can
    // share a title ID (Red Dead Redemption and Undead Nightmare's own disc),
    // so A, X and Y go by this rather than finding the first with titleId.
    int entry;
    const char *name;
    bool disc;             // the disc in the drive rather than a library game

    // The favourites tile, last in the row: a 2x2 grid of the first
    // favourites' covers, and the Favorites page on A. titleId is then the
    // first favourite's, for the wallpaper behind it; name is how many.
    bool favourites;
    unsigned long covers[HOME_FAVOURITE_COVERS];
    int coverCount;

    bool app; // an app, homebrew or emulator: titleId is its cover's key, and it has no wallpaper
    bool disabled; // a Home tile that can't be used now (Xbox Live's screens on a local profile): dimmed

    // The carousel with nothing in it: one stand-in tile, drawn in the
    // carousel's own look - a panel with `icon` (a NavIconId) on it, named
    // "No titles found", counted as 0 of 0. HOME_EMPTY_* says why, for what
    // main.cpp's buttons on it do.
    int empty;
    int icon;
};
enum HomeEmptyKind
{
    HOME_EMPTY_NONE,
    HOME_EMPTY_LIBRARY, // no games at all: A the Store, X the library folders
    HOME_EMPTY_FILTER,  // games, but none the carousel's Show picks: A its options
};

// One button in the nav row. page is what main.cpp does with it when A is
// pressed - it means nothing here. glyph, if not 0, is a Phosphor icon
// picked for it in Edit Home, drawn in place of its own.
// pressed - it means nothing here. count, when above 0, is drawn as a pill
// on the button, the way the sidebar draws the queue's.
struct HomeNavView
{
    const char *label;
    int page;   // a ShellPage, or -1 for something that isn't one
    int count;
    int icon;   // a NavIconId; -1 for the page's own
    int action; // main.cpp's: what A on it does
    unsigned short glyph;
};

// A drive, as Home's storage widget shows it.
#define HOME_DRIVES_MAX 7 // the hard drive, three USB drives, built-in memory and two memory units
struct HomeDriveView
{
    char name[48];   // "Hard drive", "USB drive 1" - or the install drive's "Hdd1"
    char detail[48]; // "27.7 GB free"
    char total[48];  // "of 293 GB"
    float used;      // 0..1
};

// Another page's carousel, drawn as it was left while Home scrolls past it:
// the carousel being used is the view's own, on carouselPage.
struct HomeCarouselGhost
{
    int page;
    int slot;     // which carousel: UI_HOME_CAROUSEL_SLOT's
    int row, col; // its place on the grid; -1 Home's carousel's
    const HomeRecentView *recents;
    int count;
    int focus;
    const char *title; // what it shows, "Arcade"
};
// A page can have more than one carousel, each in its own place: a slot is
// a page and which of its carousels, the first's the page's own number.
#define UI_HOME_CAROUSEL_COPIES 3
#define UI_HOME_CAROUSEL_SLOTS (UI_HOME_PAGES_MAX * UI_HOME_CAROUSEL_COPIES)
#define UI_HOME_CAROUSEL_SLOT(page, copy) ((page) + (copy) * UI_HOME_PAGES_MAX)
#define UI_HOME_CAROUSEL_SLOT_PAGE(slot) ((slot) % UI_HOME_PAGES_MAX)
#define UI_HOME_CAROUSEL_SLOT_COPY(slot) ((slot) / UI_HOME_PAGES_MAX)
#define UI_HOME_GHOSTS_MAX 16 // a glide from 3b to 2a passes four pages, a few carousels each; exploded, as many as fit

struct HomePageView
{
    // The page the carousel is on, and the other pages' carousels on the
    // screen as it scrolls.
    int carouselPage;
    // Its own place on the grid; not carouselOwnPlace, Home's carousel's.
    bool carouselOwnPlace;
    int carouselRow, carouselCol;
    const char *carouselTitle; // what it shows, "Arcade", for its title over the row
    int carouselSlot;          // which carousel is in use, UI_HOME_CAROUSEL_SLOT's, for its own place in its row
    bool carouselOff; // the carousel in use is off (page 1's taken away): not drawn; the others still are
    HomeCarouselGhost ghosts[UI_HOME_GHOSTS_MAX];
    int ghostCount;
    // Along the top. clock may be NULL; gamertag is NULL until
    // there's a profile to show, and the row then starts with the app's name.
    const char *gamertag;
    const char *gamerscore; // digits, under the gamertag; NULL for none
    const char *achievements; // "1,240 achievements", under the score; NULL for none
    const char *gamesPlayed;  // "87 games", beside it; NULL for none
    const char *signIn;       // what the profile says with nobody signed in
    const char *clock;
    const char *date;      // "Wednesday, December 3"
    const char *dateShort; // "Wed, Dec 3"
    const char *storage;

    // Each copy of the page buttons' own buttons, as its options pick them.
    HomeNavView nav[UI_HOME_COPIES][HOME_NAV_MAX];
    int navCount[UI_HOME_COPIES];
    int navFocus;

    // The carousel: main.cpp's array - the disc, then the games (and apps)
    // its Show, Order and Limit pick.
    HomeRecentView *recents;
    int recentCount;
    int recentFocus;
    bool carouselStops; // stops at its first and last game: nothing drawn past them

    int focus; // HOME_FOCUS_*
    int focusCopy; // which copy of the widget focus is on: page buttons, profile, disc, downloads, storage
    int focusPage; // with HOME_FOCUS_PAGE: the empty page

    // Nothing played yet, so the row is a single card pointing at the Store.
    const char *emptyTitle;
    const char *emptyHint;

    // For the widgets: the console's four temperatures (CPU, GPU, memory,
    // case - degrees C) and their names, and the disc tray - DISC_* from
    // DiscWorker.h, and the disc's name when it's known.
    float temps[4];
    const char *tempNames[4];
    int disc;
    const char *discName;
    unsigned long discTitleId; // a game disc's, for its cover; 0 for none
    float discProgress;        // how far its install is, 0..1; < 0 none under way
    // The storage widget's drives: the one content installs to, or all.
    HomeDriveView drives[UI_HOME_COPIES][HOME_DRIVES_MAX]; // each copy's, by its own Drives
    int driveCount[UI_HOME_COPIES];
    bool trayOpen;             // the tray is out: said so, and the widget stays to close it

    // The focused game's details, as the game name widget's options ask for
    // them, in one line; empty for none.
    // Each copy's, by its own options.
    const char *nameDetail[UI_HOME_COPIES];
    const char *nameDescription[UI_HOME_COPIES]; // its description, on one line to wrap; NULL for none

    // The tiles' games, by tile: titleId 0 for none (an action, or a game
    // that isn't installed - name then says so). tileFocus is the focused
    // tile, -1 for none; tileLabels each one's name as drawn.
    HomeRecentView tiles[UI_HOME_TILES_MAX];
    const char *tileLabels[UI_HOME_TILES_MAX];
    int tileIcons[UI_HOME_TILES_MAX];
    int tileFocus;
};

// Where tile i and page button i were on the last frame drawn; false when
// it isn't shown.
bool UiHomeTileRect(int tile, float *x, float *y, float *w, float *h);
// Which page widget part is on (UI_HOME_PAGE_EVERY: all of them), and the
// widget a HOME_FOCUS_* is on (-1: a tile or the carousel).
int UiHomePartPage(int part);
int UiHomeFocusPart(int focus, int copy = 0);
// Where Home is, in pages across and down (1.5: half way from one to the
// next), and the page it's on or going to.
void UiHomeScroll(float *col, float *row);
int UiHomePageShown();
// How far a page's things are moved on the screen from where they'd be if
// it were the one shown.
void UiHomePageShift(int page, float *x, float *y);
void UiHomePageSize(float *w, float *h); // a page: the screen
// The grid: its columns, whether a page is in it, its pages in reading
// order (1, 2, 2a, 3 ...), a page's name ("2a") and the page a name means
// (-1 none).
int UiHomePageColumns(const UiHomeLayout &lay);
bool UiHomePageExists(const UiHomeLayout &lay, int page);
int UiHomePageOrder(const UiHomeLayout &lay, int *pages);
void UiHomePageName(int page, char *out, int size);
// What a page is called where people read it: its own name, or "2a".
void UiHomePageTitle(int page, char *out, int size);
int UiHomePageParse(const char *text);
int UiHomePageCount();
// In Edit Home: show this page - from the page map - until something else
// is picked out.
void UiHomeEditShowPage(int page);
// The page map, over Home in Edit Home: open or not, and the cell picked
// out (a page, or a + where one can be added).
// carousels: which pages have one, for what each box says.
void UiSetPageMap(bool open, int col, int row, const bool *carousels);
// The exploded view: Home's camera pulled back until every page shows as a
// card in its place, `pick` ringed. UiHomeExploded() is true from the moment
// it's asked for until it's all the way back in.
void UiHomeExplode(bool out, int pick);
bool UiHomeExploded();
// The carousel shown where it is at once, on focus - not gliding there:
// after it's changed to another page's games.
void UiCarouselJumpTo(int focus);
// copy: which of the widget's copies.
bool UiHomeNavRect(int button, float *x, float *y, float *w, float *h, int copy = 0);
// A carousel not in use, as last drawn (its games' row): false if it wasn't.
bool UiHomeGhostRect(int slot, float *x, float *y, float *w, float *h);

// Whether the edges of the pages beside and under this one show (Page peek).
bool UiHomePeeks();
bool UiHomeProfileRect(float *x, float *y, float *w, float *h, int copy = 0);
bool UiHomeDiscRect(float *x, float *y, float *w, float *h, int copy = 0);
bool UiHomeDownloadRect(float *x, float *y, float *w, float *h, int copy = 0);
bool UiHomeStorageRect(float *x, float *y, float *w, float *h, int copy = 0);
bool UiHomeAvatarRect(float *x, float *y, float *w, float *h, int copy = 0);
// The games' row as drawn - its focused game's height, across the screen;
// a column's focused game itself - for the D-pad to aim at, rather than all
// the room the carousel has.
bool UiHomeGamesRect(float *x, float *y, float *w, float *h);
// The focused game's left and width in the carousel in use, for the D-pad to
// go up and down from it rather than the row's middle; false with none.
bool UiHomeCarouselFocusSpan(float *x, float *w);
// The lowest grid row the games' row can start on and still fit, as of the
// last frame drawn.
int UiHomeCarouselRowMax();
// And the grid lines a column of games' middle can be on and still fit.
int UiHomeCarouselColMin();
int UiHomeCarouselColMax();
// Whether Home's games run down the screen in a column.
bool UiCarouselDown();

// How many recent tiles fit across, so main.cpp can page by a screenful.
int HomeRecentsAcross();

void RenderHomeFrame(HomePageView &view, const UiHint *hints, int hintCount);

// Which page the frames drawn from here on are of, as any number that's only
// that page's: some pages are drawn by the same function - Games and Apps, the
// Store's Homebrew and Ports - and this is what tells one from the next, so
// moving between them is shown as a change of page.
void UiSetPage(int page);

// The signed-in profile's picture for Home, as 0xAARRGGBB pixels, row after
// row - or NULL to clear it. Copied into a texture; the caller keeps pixels.
void SetGamerPicture(const unsigned long *pixels, unsigned long w, unsigned long h);
// The Profile widget's Picture: the gamer picture round or square, or the
// profile's avatar, moving (Avatar.h) - head and shoulders, or all of it.
enum UiProfilePicture
{
    UI_PROFILE_PICTURE_ROUND,
    UI_PROFILE_PICTURE_SQUARE,
    UI_PROFILE_PICTURE_AVATAR,
    UI_PROFILE_PICTURE_FULL
};
// The profile whose avatar Home shows (Avatar.h): a user index, -1 nobody.
void UiSetAvatarUser(int user);

// UTF-8 to UTF-16, as the UI draws text - for the on-screen keyboard's
// default text, which is wide.
void Utf8ToWideText(const char *in, WCHAR *out, int outSize);

// What the disc's tile shows.
enum LibraryDiscTile
{
    DISC_TILE_READY,       // a game disc, not installed - A plays it, START installs it
    DISC_TILE_INSTALLED,   // already in the games folder
    DISC_TILE_INSTALLING,  // on the Queue page now
    DISC_TILE_READING,     // just gone in
    DISC_TILE_UNREADABLE   // not a disc that can be installed
};

// The installed library.
//
// scroll is the first visible row. It's the caller's to keep between frames,
// and the Render call moves it so the selected row stays on screen. Pass -1
// to have it start with the selection in the middle of the view.
//
// count may be 0. The page then says the library is empty and names gamesPath
// as the folder that was searched.
//
// bannerText, when non-NULL, is shown in a highlighted strip above the list
// with a Y badge - for something the user needs to do in Settings, like adding
// their archive.org keys.
//
// A game's icon is decoded the first time it's drawn without a cover, and kept
// until ShutdownGameListUI or ReleaseGameListIcons.
// The apps on one of the Apps pages, for a grid that shows some among games.
struct LibraryShelfItems
{
    const InstalledGame *items;
    const unsigned long *coverKeys; // as LibraryPageView's
    const char *const *names;       // only those in order
    const char *detail;             // what the List view calls them: "Ports"
};

struct LibraryPageView
{
    const InstalledGame *games;
    int count;
    int selected;
    int scroll;
    const char *gamesPath;
    const char *bannerText;
    bool focused; // false while the sidebar has focus

    // The Apps and Homebrew pages are this grid too. heading NULL is the
    // library's own, with its empty-page text; otherwise emptyTitle and
    // emptyHint say what an empty page says. Their apps have no package
    // images, so isApps leaves the library's icons alone and names every
    // tile that has no box art.
    const char *heading;
    const char *emptyTitle;
    const char *emptyHint;
    bool isApps;
    const unsigned long *coverKeys; // an app's cover, by CoverArt.h's HomebrewCoverKey - one a game; NULL for the library

    // The disc in the drive, as the first tile, when hasDisc. selected and
    // scroll count it: game i is then item i + 1.
    bool hasDisc;
    LibraryDiscTile discTile;
    const char *discName;      // the game's, or what's wrong with the disc
    unsigned long discTitleId; // for its box art; 0 for none
    float discProgress;        // DISC_TILE_INSTALLING: 0..1, negative when unknown

    // The Favourites page is the library's grid showing some of its games:
    // order lists them, as indexes into games, and orderCount is how many.
    // NULL shows every game in games' order. games and count stay the whole
    // library either way - the covers are built for all of it.
    //
    // On Collections some are apps: a negative entry is item (-entry - 1) %
    // shelfSize of shelves[(-entry - 1) / shelfSize].
    const int *order;
    int orderCount;
    const LibraryShelfItems *shelves;
    int shelfSize;

    // Games' filters, a row of pills under the heading as on the dashboard:
    // filterCount labels, filter the chosen one. 0 draws no row (Favourites,
    // the shelves, a library of one kind). filterFocused: the row has focus,
    // not the grid.
    const char *const *filters;
    int filterCount;
    int filter;
    bool filterFocused;

    // The View button, at the right of the filter row - the row is drawn for
    // it alone when there are no filters. viewLabel is its name; viewFocused:
    // it has focus, not the grid or a filter.
    const char *viewLabel;
    bool viewFocused;

    // Per game in games, or NULL: a word or two the List view shows on the
    // right of its row - the library's kind of game (Xbox 360, Arcade...).
    const char *const *details;

    // Per game in games, or NULL: the name to show in place of displayName
    // (a rename; NULL entries keep the package's). Favourites carry no mark
    // of their own - as on the Xbox dashboard, being on the Favorites page is
    // what makes one.
    const char *const *names;
};

// The library is a grid of cover tiles. How many full rows fit - LB/RB page
// by this many rows - and how many tiles there are across. scroll counts
// rows, not games.
int LibraryPageVisibleRows(const LibraryPageView &view);
int LibraryGridColumns(); // 1 in the List view

// The Store's grid of covers - a letter's page, and a search's hits - is its
// own width: it runs the full page where the library sits beside a sidebar,
// so more tiles fit across. Anything moving about that grid has to count in
// these, not the library's, or the focus walks it diagonally.
int StoreGridColumns();

void RenderLibraryFrame(LibraryPageView &view, const UiHint *hints, int hintCount);

// Turns at most one cover that CoverArt.cpp has ready into a texture for the
// tiles - decoding and cutting it first if it was just downloaded. Call once
// per frame; a download costs a few tens of milliseconds the first time, a
// cached cover next to nothing.
void PumpCoverArt();

// The library's cover cache holds this many; a library bigger than that has
// covers asked for as their tiles are drawn. RequestLibraryCovers asks for
// no more than this up front.
int LibraryCoverRoom();

// Covers drawn without their texture since the last call, each at most once
// in 30 s: the main loop asks the cover worker for them.
int TakeWantedCovers(unsigned long *out, int max);

// A cover that changed - Change cover - let go of and asked for again, so
// the new one is drawn the next time it arrives. Done at the next frame's
// end, so it's safe between frames.
void ReloadBoxArt(unsigned long titleId);
// Every cover on hand let go of and asked for again - a kind's banner
// changed in Settings. At the next frame's end, like ReloadBoxArt.
void ReloadAllBoxArt();

// Drops the library's icons, so they're decoded afresh as they're drawn. Call
// after rescanning the library: the cache is matched to the game list by count
// alone, so a new library of the same size would otherwise show the old one's
// covers.
void ReleaseGameListIcons();

// The startup screen, one frame per call: a bouncing dot for as long as
// loaded is false, then the Omni360 mark forming and resting. True once it
// has finished; FadeOutStartupScreen then keeps it over the frames that
// follow until Home is ready - the wallpaper and the covers on it there, or
// known not to be coming - and fades it, so Home is never seen filling in.
bool RenderStartupFrame(bool loaded);
void FadeOutStartupScreen();
// The mark's last moments of rest are over Home, which gets ready meanwhile:
// not when something else comes first and picks up from the finished mark
// (first setup, Who's playing today?).
void UiStartupRestsOverHome(bool on);
// Whether the startup screen still covers the app: what's pressed isn't for
// anything that can be seen.
bool UiStartupCovers();
// Something else Home isn't ready without - a profile being signed in, whose
// look it takes. Said each frame it's so.
void UiStartupWaitsFor(bool waits);
// What the startup screen shows, set before the first RenderStartupFrame:
// the Omni360 logo (the dot bouncing, then the mark forming); a terminal
// printing each startup step as it happens; Orbit, the mark with an arc
// circling it; Phosphor, an old green screen with a loading line; a video (UiSetStartupVideo);
// or, Off (issue #55), the background alone until loading is done, then
// straight on.
enum UiStartupStyle
{
    UI_STARTUP_LOGO,
    UI_STARTUP_TERMINAL,
    UI_STARTUP_ORBIT,
    UI_STARTUP_PHOSPHOR,
    UI_STARTUP_VIDEO,
    UI_STARTUP_OFF,
    UI_STARTUP_STYLE_COUNT
};
void UiSetStartupAnimation(int style);
// The video Video plays: a file in game:\Videos, or "Theme/file" for one in
// a theme's Videos folder. Without one, or if it won't play, the logo.
void UiSetStartupVideo(const char *path);
// Plays a startup animation full screen, as at startup, with loading done
// after a couple of seconds; B stops it. video is Video's file, as above.
// Fades back into the page after.
void UiPreviewStartupAnimation(int style, const char *video);
// Whether the player takes Video's file (as UiSetStartupVideo names it) -
// asked when one's picked, so one that won't play is said there.
bool UiStartupVideoPlays(const char *video);

// A line for the terminal startup screen: one of startup's steps, done or
// failed, or a plain line of text. From any thread, from main()'s first
// line on - kept until the screen is drawn - and ignored once it has gone.
// English, as a terminal's are; printf-style.
enum StartupLogStatus
{
    STARTUP_LOG_TEXT,
    STARTUP_LOG_OK,
    STARTUP_LOG_FAIL
};
void StartupLog(int status, const char *format, ...);

// A list of text rows with an optional second line each: Settings, and the
// DLC pack and title update pickers.
//
// labels and sublabels are caller-owned arrays of `count` strings; sublabels
// may be NULL entirely, or hold NULL for an individual row. scroll works as it
// does for LibraryPageView.
//
// showCounter controls the "3 / 12" position readout, which means something
// for a list of results and nothing for a short fixed menu.
struct ListPageView
{
    const char *heading;
    const char *subheading; // the line under the title; may be NULL
    const char **labels;
    const char **sublabels;
    const char **sections;  // a heading over each row that starts a section, else NULL; may be NULL
    int count;
    int selected;
    int scroll;
    bool focused;
    bool showCounter;
};

void RenderListFrame(ListPageView &view, const UiHint *hints, int hintCount);

// Settings: a page of plain rows, laid out as the Steam Deck's settings are.
// A row has a name, sometimes a line of help under it, and at most one
// control at its right end - a switch, a value that opens a list, a button -
// so there is never a second thing to find along a row. Small headings group
// them. The page scrolls by pixels, and what doesn't fit fades at its edges.
//
// focusRow is the caller's, and never a heading. scroll, in pixels, is the
// caller's to keep between frames; the Render call moves it so the focused
// row stays on screen.
enum SettingsControlKind
{
    SETTINGS_CONTROL_NONE,    // nothing to press: value, if there is one, is only there to read
    SETTINGS_CONTROL_SWITCH,  // on or off
    SETTINGS_CONTROL_DROP,    // value, and an arrow: A opens a list from it (ShowDropDownUI)
    SETTINGS_CONTROL_BUTTON,  // value is its word
    SETTINGS_CONTROL_SLIDER,  // fraction as a bar, value beside it: left and right change it
    SETTINGS_CONTROL_BUSY,    // a spinner, in a button's place while it works
    SETTINGS_CONTROL_PROGRESS // fraction as a bar, value beside it, and nothing to press
};

struct SettingsRowView
{
    bool heading;        // a small heading over the rows after it: label alone
    const char *label;
    const char *help;    // under the name, up to two lines; may be NULL
    SettingsControlKind control;
    const char *value;
    bool on;             // a switch's
    bool accent;         // a button's: filled with the accent - the next thing to do
    bool missing;        // something that isn't there any more: its name dimmed
    float fraction;      // a slider's or a progress bar's, 0..1
};

struct SettingsPageView
{
    const char *title;
    const SettingsRowView *rows;
    int count;
    int focusRow;
    float scroll;
    bool focused;
};

void RenderSettingsFrame(SettingsPageView &view, const UiHint *hints, int hintCount);

// The list a Settings row's value opens, or a button's few choices: a card
// hung from the focused row's control - Settings' or Storage's, whichever
// was drawn last - over the dimmed page. A picks, returning the row; B
// returns -1. Takes over the screen, as the dialogs do.
#define DROP_DOWN_ROWS_MAX 96

struct DropDownView
{
    const char *heading;
    const char *const *labels;
    const char *const *notes; // a smaller line under a label; NULL, or NULL entries, for none
    const char *const *flags; // a flag before each label - codes from Flags.h; NULL for none
    int count;
    int current;              // the one in use, ticked, and focused first; -1 for a list of things to do
    int focus;                // with no current: the one focused first
    bool startupStills;       // the rows are UiStartupStyles: a still of the focused one beside the list
    const char *video;        // Video's file, for its still
};

int ShowDropDownUI(const DropDownView &view);

// The Store's front page: one to five featured games - one large tile, the
// rest smaller beside it - with their marketplace wallpaper, a row of four
// buttons, and the A-Z tiles.
//
// focus runs through them in that order: STORE_FOCUS_FEATURED + 0 to the
// featured count less one, then STORE_FOCUS_BUTTONS + 0..4, then
// STORE_FOCUS_LETTERS + 0..26. The page scrolls so the A-Z tiles come into
// view when one of them has focus; scroll is the caller's to keep between
// frames, and the Render call eases it.
#define STORE_FEATURED_MAX   5
#define STORE_BUTTON_COUNT   6 // Homebrew, Ports, Themes, Arcade, Indie, Original Xbox (Wishlist is X)
#define STORE_LETTER_COUNT   28 // All (STORE_LETTER_ALL), '#', then A to Z

#define STORE_FOCUS_FEATURED 0
#define STORE_FOCUS_BUTTONS  (STORE_FOCUS_FEATURED + STORE_FEATURED_MAX) // some featured slots may be unused
#define STORE_FOCUS_LETTERS  (STORE_FOCUS_BUTTONS + STORE_BUTTON_COUNT)
// Under the A to Z, the spotlight - "Only on Xbox 360" - a banner across the
// page, when there is one; under it rows of wide cards that scroll sideways:
// the Collections, a series each, then the Publishers. Focus on a card is
// STORE_FOCUS_COLLECTIONS + its row * STORE_COLLECTIONS_MAX + its place.
#define STORE_COLLECTIONS_MAX   32
#define STORE_CARD_ROWS         2
#define STORE_FOCUS_SPOTLIGHT   (STORE_FOCUS_LETTERS + STORE_LETTER_COUNT)
#define STORE_FOCUS_COLLECTIONS (STORE_FOCUS_SPOTLIGHT + 1)
// Under them, rows of games that scroll sideways - Popular, Top rated,
// a genre each. Focus on a row's game is STORE_FOCUS_ROWS + row *
// STORE_ROW_TILES_MAX + its place in the row.
#define STORE_ROWS_MAX       16
// A rows page's (StoreRowsView's) rows: more than the front page's, as the
// Ports page lays every port out a row at a time - 132 of them at 8 across
// was 17 rows, and the 16th's end was where the A to Z stopped (2026-12-29).
// Enough for FEATURED_HOMEBREW_MAX at 5 across, and the Homebrew page's rows.
#define STORE_PAGE_ROWS_MAX  40
#define STORE_ROW_TILES_MAX  24
#define STORE_FOCUS_ROWS     (STORE_FOCUS_COLLECTIONS + STORE_CARD_ROWS * STORE_COLLECTIONS_MAX)
#define STORE_FOCUS_COUNT    (STORE_FOCUS_ROWS + STORE_ROWS_MAX * STORE_ROW_TILES_MAX)

struct StoreTileView;

struct StoreRowView
{
    const char *name;
    const StoreTileView *tiles;
    int count;
    int scroll; // the first game shown; the caller's to keep, the Render call moves it
};

struct StoreCollectionView
{
    const char *name;
    unsigned long art; // the game whose wallpaper is its card; 0 for a publisher's
    int count;         // its games
    // A publisher's card instead: its colour washed over off-white, its name
    // in its shade (0xRRGGBB both), and its logos from PublisherLogos.h.
    bool publisher;
    unsigned long tint, shade;
    int logos[2];      // -1 for none
};

// A row of them: the Collections, or the Publishers.
struct StoreCardRowView
{
    const char *name;
    StoreCollectionView cards[STORE_COLLECTIONS_MAX];
    int count;
    int scroll; // the first card shown; the caller's to keep, the Render call moves it
};

struct StoreFeaturedView
{
    unsigned long titleId; // for its wallpaper
    const char *name;
    const char *detail;    // under the name on the large tile; may be NULL
};

struct StoreButtonView
{
    const char *label;
    bool disabled;         // drawn faded, marked SOON
};

struct StorePageView
{
    const char *featuredLabel; // over the featured tiles - "Featured", or an event's name
    StoreFeaturedView featured[STORE_FEATURED_MAX];
    int featuredCount;         // 1 to STORE_FEATURED_MAX
    StoreCollectionView spotlight; // the banner over the Collections; count 0 for none
    const char *spotlightDetail;   // under its name; may be NULL
    StoreCardRowView cardRows[STORE_CARD_ROWS];
    int cardRowCount;      // those with cards, from the top
    StoreRowView rows[STORE_ROWS_MAX];
    int rowCount;
    StoreButtonView buttons[STORE_BUTTON_COUNT];
    const char *letters;   // STORE_LETTER_COUNT characters
    int focus;
    float scroll;          // pixels the page has moved up; starts at 0
    bool focused;

    // The sign-in banner across the top, with no archive.org keys saved:
    // signIn its line and signInButton the button at its end (NULL: no
    // banner - SetStoreSignInBanner must agree, as it moves the page down).
    // signInFocused: it has focus, rather than focus.
    const char *signIn;
    const char *signInButton;
    bool signInFocused;
};

// Whether the Store's front page has the sign-in banner, which moves
// everything under it down - the rects below included. main.cpp sets it
// every frame, before anything asks where a tile is.
void SetStoreSignInBanner(bool shown);

// How many A-Z tiles fit across: they wrap onto as many rows as it takes.
int StoreLettersPerRow();

// How many of a row's games show across at once.
int StoreRowTilesAcross();

// How many Collections cards show across at once.
int StoreCollectionsAcross();

// Where featured tile i of count sits, before the page scrolls - and a
// button's - for the D-pad to go to whichever is next to it.
//   1: the large tile across the page
//   2: the large tile and one as tall beside it
//   3: the large tile and two stacked
//   4: the large tile, one beside it, two half as wide under that
//   5: the large tile and four beside it, two by two
void StoreFeaturedTileRect(int count, int i, float *x, float *y, float *w, float *h);
void StoreButtonRect(int i, float *x, float *y, float *w, float *h);

void RenderStoreFrame(StorePageView &view, const UiHint *hints, int hintCount);

// A page of the Store that is only rows of tiles scrolling sideways under its
// header, laid out as the front page's rows of games are - the Homebrew
// page's apps, homebrew and emulators. A row's tiles may be any number.
// focusRow and focusPlace are the caller's; scroll, in pixels, and each row's
// scroll, its first tile shown, are kept between frames and moved by the
// Render call so the focused tile is on screen. A tile marked installed
// carries an INSTALLED pill.
// What a rows page tile that isn't installed says on its pill.
enum StoreTilePill
{
    STORE_TILE_PILL_NONE,
    STORE_TILE_PILL_PC_REQUIRED, // made on a PC from your own copy: amber
    STORE_TILE_PILL_NO_RELEASE,  // nothing to install yet: grey
    STORE_TILE_PILL_UNOFFICIAL   // no release, but a copy someone else built (Tokyo Games'): blue
};

struct StoreRowsView
{
    const char *title;
    const char *subtitle;  // may be NULL
    StoreRowView rows[STORE_PAGE_ROWS_MAX];
    const bool *installed[STORE_PAGE_ROWS_MAX]; // each row's, a flag a tile; NULL for none
    // Each row's: a StoreTilePill a tile, for one that isn't installed - PC
    // REQUIRED (a Ports page "pc_ports" entry) or NO RELEASE (a
    // "listed_ports" one). NULL for none.
    const unsigned char *tilePill[STORE_PAGE_ROWS_MAX];
    int rowCount;
    int focusRow;
    int focusPlace;
    float scroll;
    bool focused;

    // A section's A to Z over its rows - the Arcade page's - as the front
    // page's: letters (STORE_LETTER_COUNT characters) or NULL for none,
    // each one's games (a letter with none is faded), and letterFocus the
    // letter with focus, or -1 while it's on the rows.
    const char *letters;
    const int *letterCounts;
    int letterFocus;

    // Featured tiles over the rows, laid out as the front page's - the
    // Homebrew page's featured homebrew: featuredCount of them (0 for none,
    // up to STORE_FEATURED_MAX), each by its wallpaper, under featuredLabel.
    // featuredFocus is the tile with focus, or -1 while it's on the rows.
    // featuredInstalled: a flag a tile, or NULL.
    const char *featuredLabel;
    StoreFeaturedView featured[STORE_FEATURED_MAX];
    int featuredCount;
    int featuredFocus;
    const bool *featuredInstalled;
    const unsigned char *featuredTilePill; // as tilePill, one a featured tile, or NULL

    // The rows as one grid - the Ports page's A to Z: a tile's gap between
    // them rather than a label's room, and only a row with a name labelled.
    bool grid;
};

// A rows page's featured tiles sit among themselves as the front page's do,
// so StoreFeaturedTileRect steps between them. Between them and the first
// row: which tile is nearest above the row's column'th tile on screen, and
// which column is under tile i.
int StoreRowsFeaturedAbove(int count, int column);
int StoreRowsColumnUnder(int count, int i);

void RenderStoreRowsFrame(StoreRowsView &view, const UiHint *hints, int hintCount);

// A section of the Store that is only its A-Z tiles - Xbox Live Arcade's -
// laid out as the front page's are. focus is the letter, 0 to
// STORE_LETTER_COUNT - 1.
struct StoreSectionView
{
    const char *title;    // the header's
    const char *subtitle;
    const char *letters;  // STORE_LETTER_COUNT characters
    const int *counts;    // the games under each; a letter with none is drawn faded
    int focus;
    bool focused;
};

void RenderStoreSectionFrame(StoreSectionView &view, const UiHint *hints, int hintCount);

// Turns at most one image StoreArt.cpp has ready into a texture. Call once
// per frame, as PumpCoverArt.
void PumpStoreArt();

// One letter's games: a grid of cover tiles like the library's. The covers on screen and the row after are
// asked for as they come into view, and only those are kept.
struct StoreTileView
{
    unsigned long titleId;  // for its cover; 0 for none
    const char *name;
    char letter;            // its A to Z tile's
    bool indie;             // an indie game: no cover, so the indie banner beside its name
    bool unavailable;       // nobody has uploaded it: drawn faded, and A does nothing
    unsigned long gameTitleId; // the game's own title ID (titleId is its cover's key); 0 if unknown
    bool installed;         // in the library already: an "Installed" pill, as the Store's rows have
};

// The Filter and sort panel, down the right over a letter's grid: a row each
// for a value left and right step through, a checkbox, or a button. Some
// start a group, with a heading over them.
enum StoreFilterRowKind
{
    STORE_FILTER_VALUE,
    STORE_FILTER_CHECK,
    STORE_FILTER_BUTTON
};

struct StoreFilterRowView
{
    StoreFilterRowKind kind;
    const char *heading; // over the row; NULL for none
    const char *label;
    const char *value;   // a value's
    bool canDown, canUp; // a value's: whether left and right go anywhere
    bool on;             // a checkbox's
    bool disabled;       // greyed out: it does nothing here
};

struct StoreFilterView
{
    const StoreFilterRowView *rows;
    int count;
    int focus;
};

struct StoreLetterView
{
    char letter;
    const char *title;   // in place of the letter - a search's; NULL for the letter
    const char *section; // before the count in the header - "Xbox Live Arcade"; NULL for none
    const char *filter;  // the filters chosen - "USA, Shooters +2"; NULL for none
    const char *filterAll; // every one of them, for a letter they've left empty
    const StoreFilterView *panel; // open over the grid; NULL when it's closed
    bool letterJumps;    // All games in A to Z order: the header names the focused game's letter
    const StoreTileView *tiles;
    int count;
    int selected;
    int scroll;  // rows, as LibraryPageView's
    bool focused;
};

// Full rows on screen - LB/RB page by this many.
int StoreLetterVisibleRows();

void RenderStoreLetterFrame(StoreLetterView &view, const UiHint *hints, int hintCount);

// A game's page: its wallpaper filling the screen, with the box, the
// catalog's details and its buttons along the foot of it. Down from there,
// each under a heading: Screenshots (one row), About (the synopsis), and More
// like this, a row of games that scrolls sideways. Its versions are a dialog
// main.cpp opens over the page, from its Versions button.
//
// Achievements, under About, is the signed-in profile's for the game - there
// only when it has played it: a count and a row of their pictures.
//
// focus: STORE_GAME_FOCUS_BUTTONS + STORE_GAME_BUTTON_* is a button,
// STORE_GAME_FOCUS_SHOTS + i a screenshot, STORE_GAME_FOCUS_ABOUT the
// synopsis, STORE_GAME_FOCUS_ACHIEVEMENTS the achievements (the whole row),
// STORE_GAME_FOCUS_SIMILAR + i a game in the row. similarScroll is
// the row's first game shown, and scroll how far the page has moved up to
// show what has focus.
// The Render call keeps what's focused on screen. A NULL button isn't shown:
// Versions while there's only one, Manage while nothing is installed, Trainer
// while the game has none and the pack offers none.
#define STORE_GAME_BUTTON_INSTALL  0
#define STORE_GAME_BUTTON_VERSIONS 1
#define STORE_GAME_BUTTON_DLC      2
#define STORE_GAME_BUTTON_UPDATES  3
#define STORE_GAME_BUTTON_TRAINER  4
#define STORE_GAME_BUTTON_MANAGE   5
#define STORE_GAME_BUTTONS        6
#define STORE_GAME_SHOTS          4 // StoreArt.h's STORE_MAX_SCREENSHOTS
#define STORE_GAME_FOCUS_BUTTONS  0
#define STORE_GAME_FOCUS_SHOTS    STORE_GAME_BUTTONS
#define STORE_GAME_FOCUS_ABOUT    (STORE_GAME_FOCUS_SHOTS + STORE_GAME_SHOTS)
#define STORE_GAME_FOCUS_ACHIEVEMENTS (STORE_GAME_FOCUS_ABOUT + 1)
#define STORE_GAME_FOCUS_SIMILAR  (STORE_GAME_FOCUS_ACHIEVEMENTS + 1)
#define STORE_GAME_ACH_ICONS      24  // the most the page's row shows
#define STORE_GAME_ACH_ALL        200 // every one's picture, for the dialog: Achievements.h's ACH_MAX
#define STORE_SIMILAR_MAX         24

struct StoreVersionView
{
    const char *label;  // "USA, Europe  ·  Disc 2"
    const char *detail; // "En, Fr, De  ·  Rev 1"; may be empty
    const char *size;   // "6.2 GB"
};

// Whether the game on a game page can be installed, or is on its way or
// already there.
enum StoreInstallState
{
    STORE_INSTALL_AVAILABLE,  // green - A installs the chosen version
    STORE_INSTALL_QUEUED,     // waiting its turn on the Queue page
    STORE_INSTALL_INSTALLING, // the button fills as it goes
    STORE_INSTALL_INSTALLED   // in the library
};

enum StoreXboxSupport
{
    STORE_XBOX_NONE,       // not an Original Xbox game - no badge
    STORE_XBOX_OFFICIAL,   // on Microsoft's backwards compatibility list
    STORE_XBOX_COMMUNITY,  // off it, but players got in-game on the unlocked emulator
    STORE_XBOX_NOT_PLAYABLE, // off it, and players got no further than the menus on any emulator
    STORE_XBOX_UNTESTED    // off it, and nobody has reported on it
};

struct StoreGameView
{
    unsigned long titleId;  // for the wallpaper - a library copy's own, where it has one
    unsigned long shotsKey; // for the screenshots: what they were asked for by
    unsigned long coverKey; // for the box - StoreCoverKey
    bool indie;             // an indie game: its box is the indie banner beside its name
    const char *name;
    const char *meta;       // "Bungie Studios  ·  Microsoft  ·  Shooter"; NULL while loading or for none
    const char *players;    // may be NULL
    const char *trainer;    // "Trainer on", in the accent after the players, while it's set to start; else NULL
    const char *played;     // "12 h played", after the players; NULL for none
    float rating;           // 0..5; 0 hides the stars
    unsigned long ratings;
    const char *description; // NULL: the page explains there's no catalog entry
    bool loading;           // the details haven't arrived yet
    bool unavailable;       // nobody has uploaded it: there's nothing to install
    int xboxSupport;        // an Original Xbox game's badge, in place of "No details": STORE_XBOX_*
    const char *badge;      // or a pill of its own there (a port's PC REQUIRED); NULL for none
    unsigned long badgeFill;
    bool nameOnBox;         // its name on the box while there's no cover, as the Store's tiles show it
    const int *screenshots; // their numbers, for STORE_ART_SCREEN + n
    int screenshotCount;

    const char *buttons[STORE_GAME_BUTTONS];
    bool buttonDisabled[STORE_GAME_BUTTONS];
    bool versionPicker;        // the Versions button, naming the chosen one, opens a choice: drawn with a chevron
    const char *versionShort;  // its label in brief, "USA", for a row without the room for all of it; NULL for none
    StoreInstallState install; // how the first button, Install, is drawn
    float installFraction;     // while installing: 0..1, negative when unknown

    // Achievements: achCount 0 hides the section. achSummary is the line
    // beside its heading; achEarned/achSecret are the row's, in its order -
    // achRow of them, their pictures set with SetAchievementIcon.
    int achCount;
    bool achLoading;        // still being read: the section's there, its row placeholders
    const char *achSummary;
    int achRow;
    const bool *achEarned;
    const bool *achSecret;
    const unsigned long *achCred; // each one's gamerscore, shown on one with no picture

    const StoreTileView *similar; // More like this; none hides the row
    int similarCount;
    int similarScroll;
    float scroll;           // pixels the page has moved up; starts at 0

    int focus;
    bool focused;
};

void RenderStoreGameFrame(StoreGameView &view, const UiHint *hints, int hintCount);

// A homebrew item's or a port's page, from the Store or the library, drawn as
// a game's: its wallpaper and box (its cover key), its name, the facts and
// where it's from under it, its buttons, and About - all of `about`, as much
// as fits, A on it showing the rest. Its own loop; B goes back.
#define STORE_ITEM_BUTTONS 3
#define STORE_ITEM_Y       STORE_ITEM_BUTTONS // what ShowStoreItemPageUI returns for Y
struct StoreItemPageView
{
    unsigned long artKey;
    const char *name;
    const char *meta;     // "by UncreativeXenon  ·  Version 0.1.3  ·  3.42 MB"; may be NULL
    const char *line;     // under it: "From github.com/..., released 2026-02-12"; may be NULL
    int pill;             // STORE_TILE_PILL_*, beside the facts, as the tile wears it
    // Its buttons, left to right; NULL for none past the first. The first
    // is drawn as Install, green, when firstGreen.
    const char *buttons[STORE_ITEM_BUTTONS];
    bool buttonDisabled[STORE_ITEM_BUTTONS];   // greyed out: A does nothing
    bool buttonShowsAbout[STORE_ITEM_BUTTONS]; // A shows all of About, and the page stays
    const WCHAR *actionLabels[STORE_ITEM_BUTTONS]; // the footer's A for each
    bool firstGreen;
    const WCHAR *yLabel;  // Y's footer label, which returns STORE_ITEM_Y; NULL for none
    const char *about;
};

// Which button A was pressed on, STORE_ITEM_Y for Y, or -1 for B.
int ShowStoreItemPageUI(const StoreItemPageView &v);

// An achievement's picture, at index in the page's order (the row's first,
// the dialog's all) - ARGB pixels, copied. A different titleId drops the
// last game's.
void SetAchievementIcon(unsigned long titleId, int index, const unsigned long *pixels, unsigned long w,
                        unsigned long h);

// A game's achievements in a card over the page, as the Guide has them: the
// focused one's name, gamerscore and how it's earned over a grid of their
// pictures (those set with SetAchievementIcon under titleId). Each array has
// count entries, in the page's order. B goes back. pump, if given, runs each
// frame - to hand over pictures still arriving.
struct AchievementsDialogView
{
    unsigned long titleId;
    const char *game;
    const char *summary;            // "0 of 79 unlocked  ·  0 / 1750 G"
    int count;
    const char *const *labels;
    const char *const *texts;       // how it's earned, or what the game says while it's locked
    const char *const *status;      // "Unlocked 2026-11-14", or "Locked"
    const unsigned long *cred;
    const bool *earned;
    const bool *secret;
    void (*pump)();
};

void ShowAchievementsUI(const AchievementsDialogView &v);

// A game page's screenshots, one at a time over the whole screen, from
// start: left and right go through them, B goes back to the page. Its own
// loop, as the dialogs are.
void ShowScreenshotsUI(unsigned long titleId, const int *screenshots, int count, int start);

// A page with nothing to choose on it - a heading and a line or two of text.
// For Store, which is a placeholder, and Queue while nothing is downloading.
// detailLine may be NULL.
void RenderPlaceholderFrame(const char *heading, const char *message, const char *detailLine,
                            const UiHint *hints, int hintCount);

// The download queue. Each row is one pack or title update, with the cover of
// the game it's for, two lines of text and, while it's waiting or
// downloading, a progress bar.
enum QueueRowTone
{
    QUEUE_ROW_WAITING,
    QUEUE_ROW_ACTIVE,
    QUEUE_ROW_DONE,
    QUEUE_ROW_FAILED,
    QUEUE_ROW_CANCELLED // dim like a waiting one, but not counted as to do
};

struct QueueRowView
{
    unsigned long coverKey; // an indie game's own cover (IndieCoverKey); else 0
    const char *title;    // the pack's or update's filename
    const char *gameName;
    const char *status;   // coloured by tone: "Waiting", "File 2 of 5", "Installed - restart your dashboard..."
    const char *numbers;  // right-aligned beside the status while downloading; may be NULL
    float fraction;       // the whole job, 0..1, the percentage beside the title; negative for none
    bool showBar;

    // A job of more than one step draws its bar in that many segments, as
    // the console's own update does: those before step full, step's as far
    // as stepFraction (negative: none yet), the rest empty. stepCount 0 or 1
    // draws one bar, filled to fraction.
    int step;
    int stepCount;
    float stepFraction;
    float stepWidths[4]; // each segment's share of the bar's width, adding up to 1
    int libraryIndex;     // whose icon to draw, into the view's games; -1 for none
    unsigned long titleId; // whose box art - found even for a game that isn't in the library
    QueueRowTone tone;
    bool viaPc;           // coming through the PC helper: the numbers are green, and say so
    bool slim;            // not running: a slim row of name, percentage and status
};

// A game that finished installing, as a tile in the row across the top of
// the page. A card had three lines and a bar's worth of height to say
// "Installed" in, and sat there saying it over whatever was still going;
// the cover and the name are all that's left to tell. Only installs come
// here - a job that failed or was stopped keeps its card, because the line
// under it is the point of it.
struct QueueRecentView
{
    const char *name;
    int libraryIndex;      // whose icon, into the view's games; -1 for none
    unsigned long titleId; // whose box art
    unsigned long coverKey; // an indie game's own cover (IndieCoverKey), when it has one; else 0
};

// games/gameCount are the library, for the covers - the same array the
// library page draws, so they share its cover cache.
struct QueuePageView
{
    const InstalledGame *games;
    int gameCount;
    const QueueRowView *rows;
    int count;
    int selected;
    int scroll;
    bool focused;

    // The row above the cards. recentFocused says the focus is up there
    // rather than on them, which keeps their selection where it was.
    const QueueRecentView *recents;
    int recentCount;
    int recentFocus;
    int recentScroll;
    bool recentFocused;
    bool recentHidden;    // set by RenderQueueFrame: the row gave way to the cards this frame

    // A line across the top of the page, when something is wrong that no
    // one download can explain - see GetServiceNotice. NULL or "" for none.
    const char *notice;
};

void RenderQueueFrame(QueuePageView &view, const UiHint *hints, int hintCount);

// Storage: every drive as a pill along the top; under them what the picked
// one's space went on, as one bar; a few things to do about it; and what's
// on it, a row each. One page that scrolls as a whole. main.cpp works out
// every line; this only draws.

#define STORAGE_VIEW_DRIVES  7

enum StorageShare
{
    STORAGE_SHARE_GAMES,  // Xbox 360, Original Xbox, Arcade and indie
    STORAGE_SHARE_APPS,   // apps, homebrew, emulators and ports
    STORAGE_SHARE_EXTRAS, // DLC and title updates
    STORAGE_SHARE_OTHER,  // everything else in use: the system, saves, Aurora...
    STORAGE_SHARE_COUNT
};

enum StorageTool
{
    STORAGE_TOOL_CLEAN_UP,
    STORAGE_TOOL_FILES,
    STORAGE_TOOL_RESCAN,
    STORAGE_TOOL_COUNT
};

// Which part of the page has the focus, top to bottom.
enum StorageZone
{
    STORAGE_ZONE_DRIVES, // index: the drive
    STORAGE_ZONE_TOOLS,  // index: a StorageTool
    STORAGE_ZONE_SORT,
    STORAGE_ZONE_LIST,   // index: the row
    STORAGE_ZONE_COUNT
};

struct StorageDriveView
{
    const char *name;     // "Hard drive"
    const char *freeLine; // "125.1 GB free of 293.3 GB"
    bool usb;
    bool memory;          // a memory unit, or the built-in one
};

struct StorageItemView
{
    const char *name;
    const char *kind;       // under the name: "Xbox 360, 3 DLC"
    const char *played;     // when it was last played; NULL when that isn't known
    const char *size;
    int libraryIndex;       // whose art, into games; -1 for none
    unsigned long coverKey; // else an app's, by CoverArt.h's HomebrewCoverKey; 0 for none
    unsigned long titleId;  // else the Store's box art for this game
    bool leftover;          // DLC or updates with no game: the line under the name reads amber
};

struct StoragePageView
{
    const InstalledGame *games; // the library, for its art
    int gameCount;

    const StorageDriveView *drives;
    int driveCount;
    int drive;                                   // the one picked
    float shares[STORAGE_SHARE_COUNT];           // of its capacity, 0..1; the rest of the bar is free
    const char *shareNames[STORAGE_SHARE_COUNT]; // the legend; NULL for a share with nothing in it
    const char *shareSizes[STORAGE_SHARE_COUNT];
    const char *freeName;                        // the legend's last entry
    const char *freeSize;

    const char *tools[STORAGE_TOOL_COUNT];
    bool measuring;      // Rescan's spinner
    const char *heading; // over the rows: "On this drive"
    const char *sort;    // how they're sorted
    const StorageItemView *items;
    int itemCount;
    const char *emptyLine; // in the drives' place while there are none, or in the rows'

    bool focused;
    int zone; // a StorageZone
    int index;
    float scroll;
};

void RenderStorageFrame(StoragePageView &view, const UiHint *hints, int hintCount);

// The signed-in profile's page: who it is, what it adds up to, and a card for
// each game it has played.
#define PROFILE_STATS 4

struct ProfileGameView
{
    const char *name;
    const char *progress; // "12 of 49 unlocked · 230 / 1000 G"; NULL for a game with none
    const char *played;   // "3 h played · Yesterday"; may be empty
    float fraction;       // of its achievements; under 0 with none to earn
    unsigned long titleId;
    int libraryIndex;     // into games, for its art; -1 when it isn't in the library
};

struct ProfilePageView
{
    const InstalledGame *games; // the library
    int gameCount;

    const char *gamertag;
    const char *statValues[PROFILE_STATS]; // "1,240"; NULL for one there's nothing to say about
    const char *statNames[PROFILE_STATS];

    const char *heading; // over the cards: how they're sorted
    const ProfileGameView *items;
    int itemCount;
    bool reading;          // the list isn't in yet
    const char *emptyLine; // with no games

    int index;
    float scroll;
};

void RenderProfileFrame(ProfilePageView &view, const UiHint *hints, int hintCount);

// How many cards go across, and how many rows of them fit, for moving about.
int UiProfileColumns();
int UiProfileRows();

// Storage's list: what's on a drive - or every drive, or just the leftovers -
// a row a game, biggest first, each with a checkbox; and down the right, how
// much is ticked. A ticks, X removes what's ticked.
struct StorageListRowView
{
    const char *name;
    const char *size;   // right-aligned on the name's line
    const char *detail; // "Hdd1 · Game 7.8 GB · 12 DLC · Update"
    bool checked;
    bool leftover;      // DLC or updates with no game - the detail reads amber
    int libraryIndex;   // whose icon, into games; -1 for none
    unsigned long titleId; // whose box art otherwise
    int artIndex;       // its own picture from SetStoragePartArt, ahead of both; -1 for none
};

// Pictures for the rows of a game's parts, from each package's PNG: made into
// textures now, replacing the last set. NULL or empty entries make none.
void SetStoragePartArt(const unsigned char *const *pngs, const unsigned long *sizes, int count);

struct StorageListView
{
    const InstalledGame *games; // the library, for the covers
    int gameCount;
    const char *title;
    const char *subtitle;
    const StorageListRowView *rows;
    int count;
    int selected;
    int scroll;
    const char *emptyLine;   // in the list's place while there are no rows
    const char *pickedCount; // "3 selected"
    const char *pickedSize;  // "12.4 GB"
    const char *note;        // under them, wrapped
};

void RenderStorageListFrame(StorageListView &view, const UiHint *hints, int hintCount);

// ---------------------------------------------------------------------------
// Popup
// ---------------------------------------------------------------------------

// A short notice at the top right of the page - a download finishing or
// failing, a pack added to the queue - that goes away on its own after a few
// seconds and never takes input, so it can turn up on any page without
// getting in the way. A new one replaces whatever is showing.
//
// Drawn by the shell's pages (the Render*Frame calls above), not by the
// blocking screens, which carry their own messages.
enum UiToastTone
{
    UI_TOAST_INFO,
    UI_TOAST_SUCCESS,
    UI_TOAST_ERROR
};

// sound: a UiSound, for a notice with one of its own - a download finishing, a
// drive going in; the tone's without it.
void ShowShellToast(const char *heading, const char *message, UiToastTone tone, int sound = -1);

// Something slow running behind the page, shown at the right of the footer
// on whatever page is up - "Refreshing library" while the drive is read
// again after an install. NULL clears it. It takes no input and blocks
// nothing; it is only there so a page that is briefly out of date says so.
void SetShellBusy(const char *label);

// ---------------------------------------------------------------------------
// Modal popup
// ---------------------------------------------------------------------------

// A card in the middle of the screen over whatever page is showing, which
// dims behind it - for something small enough not to need a page of its own
// (the System popup Back opens on Home). It is drawn last, after the page's
// own text, so nothing on the page shows through.
//
// It holds no state and takes no input: the caller owns both. Hand it the
// view every frame it should show, before that frame's Render*Frame call;
// the frame draws it and forgets it, so a frame without the call has none.
// The strings must last until that Render*Frame returns.
//
// Sections stack top to bottom: label/value rows, then bars. Either may be
// empty.
#define UI_POPUP_MAX_ROWS  6
#define UI_POPUP_MAX_BARS  6
#define UI_POPUP_MAX_HINTS 4

struct UiPopupRow
{
    const char *label; // small, dim, above the value
    const char *value;
};

struct UiPopupBar
{
    const char *label;     // left of the bar
    const char *valueText; // right of it, e.g. "62°C"
    float fraction;        // fill, 0-1; clamped
    D3DCOLOR color;
};

struct UiPopupView
{
    const char *heading;
    UiPopupRow rows[UI_POPUP_MAX_ROWS];
    int rowCount;
    const char *barsHeading; // NULL for none
    UiPopupBar bars[UI_POPUP_MAX_BARS];
    int barCount;
    UiHint hints[UI_POPUP_MAX_HINTS];
    int hintCount;
};

void ShowShellPopup(const UiPopupView &view);

// ---------------------------------------------------------------------------
// Blocking screens
// ---------------------------------------------------------------------------

// Draws one progress-bar frame. Intended to be called repeatedly from inside
// a download loop - see main.cpp's DlcProgressCallback, which drives it from
// downloadFile.cpp's own read loop via DownloadProgressFn.
//
//   title      - what's being downloaded (the game or pack name)
//   statusLine - which piece, e.g. "file 3 of 12"
//   detailLine - live numbers, e.g. "12.4 MB / 48.0 MB - 1.2 MB/s - 3:21 left".
//                May be NULL/empty when there's nothing to say yet.
//   fraction0to1 - bar fill; clamped internally. Pass a negative value for an
//                indeterminate download (unknown total size), which draws an
//                empty trough rather than a misleading 0%.
//   heading    - the screen heading. "Downloading" for the transfer itself;
//                the steps before it name themselves.
void RenderProgressFrame(const char *title, const char *statusLine,
                         const char *detailLine, float fraction0to1,
                         const char *heading = "Downloading");

// Draws one non-interactive status frame and returns immediately - for the
// blocking phases between screens (scanning the library, talking to
// archive.org, reading a pack's file list), which otherwise leave the last
// screen frozen or fall back to raw console text.
//
// detailLine may be NULL. Call it before starting the slow work, not after.
void RenderStatusFrame(const char *heading, const char *message, const char *detailLine);

// Night mode's screen: black but for the time, with one line under it -
// NULL for none. Both drift slowly, so six hours don't sit on the same
// pixels. See NightMode.h.
void RenderNightFrame(const char *clock, const char *message);

// ---------------------------------------------------------------------------
// Who's playing today? - Settings, Sign in at start, Ask who's playing
// ---------------------------------------------------------------------------
//
// The Xbox Series sign-in screen: a row of circles, one a profile with its
// gamer picture and gamertag under it, then Add new and (unless switching)
// Skip sign in, over the Home wallpaper or the focused picture's colours.
// main.cpp runs the loop (it waits on the console's own sign-in screen for
// Add new); this draws a frame of it.
//
// UiWhoOpen before the first one. Once something is picked, `leaving` says
// what until UiWhoGone: the others go and the picked profile's circle comes
// to the middle. UiWhoBack undoes that, when the sign-in was refused;
// UiWhoStaysOver, with the last view drawn, keeps it over the page that
// follows, as the startup screen stays over Home (UiStartupCovers, and
// UiStartupWaitsFor for what the page isn't ready without), until the circle
// goes to where that page has the profile's picture.

#define WHO_PICTURES_MAX 32

struct WhosPlayingView
{
    const char *const *gamertags; // one a profile
    int count;                    // profiles; Add new (and Skip sign in when !switching) follow them
    int focus;                    // 0..count, or 0..count+1 when !switching
    bool waiting;                 // the console's sign-in screen is over it: nothing focused
    bool switching;               // opened from Home's profile menu: no Skip circle
    int leaving;                  // what was picked, in the row, once something is; else -1
    const char *title;            // heading above the row; NULL keeps "Who's playing today?"
};

// A profile's picture, by its place in the row; NULL pixels clears it, and
// index -1 clears them all (when the screen is done).
void UiSetWhoPicture(int index, const unsigned long *pixels, unsigned long width, unsigned long height);

void RenderWhosPlayingFrame(const WhosPlayingView &view, const UiHint *hints, int hintCount);

void UiWhoOpen();
bool UiWhoGone();
void UiWhoBack();
void UiWhoStaysOver(const WhosPlayingView &view);
void UiWhoStaysPut(); // the circle fades where it is instead: that profile isn't signed in after all

// Choose a picture: the stock pictures in a grid, plus a "Your own picture"
// circle for the file picker - Y on a profile in Who's playing today?, or on
// Home's profile widget. Returns UI_PICTURE_PICK_BUILTIN with *builtInIndex,
// UI_PICTURE_PICK_OWN for the file picker, or UI_PICTURE_PICK_CANCEL on B.
// From aRczi137's pull request #142.
enum UiPicturePick
{
    UI_PICTURE_PICK_CANCEL,
    UI_PICTURE_PICK_BUILTIN,
    UI_PICTURE_PICK_OWN
};
int ShowPictureGalleryUI(int *builtInIndex);

// A stock picture's PNG bytes (BuiltInAvatars.h, made by
// tools/make_avatars.py), for saving one as a profile's picture. NULL past
// the last.
const unsigned char *UiBuiltInPicture(int index, unsigned long *size);

// The frame left on screen as a game starts: its Xbox Live wallpaper - the
// one the Store's game page shows - filling the screen, waiting a moment
// for it if it isn't loaded. The name, as RenderStatusFrame draws it, for a
// game the marketplace has no wallpaper for. titleId may be 0.
void RenderLaunchFrame(const char *heading, const char *name, unsigned long titleId);

// Draws a message and waits for B. For terminal states (nothing found, an
// error, finished) that previously just printed a line and dropped the user
// back to a console screen.
void ShowMessageUI(const char *heading, const char *message, const char *detailLine);

// Draws a title, a few wrapped paragraphs and a line beneath them - for an
// update's release notes. body may hold '\n's; what doesn't fit is cut off.
// With an actionLabel, A does that and returns true; B, or A without one,
// returns false.
bool ShowNotesUI(const char *heading, const char *title, const char *body, const char *footLine,
                 const WCHAR *actionLabel = NULL);

// An alert over the page, like the web's window.alert or SweetAlert: the page
// as it was stays behind it, dimmed, and a card in the middle holds heading,
// a few wrapped lines of message, an optional dimmer detailLine, and its
// buttons. Left and right move between them, A presses the one with focus, B
// cancels. Returns true for confirmLabel. With no cancelLabel there's only
// the one button - an OK - and B closes it too.
bool ShowAlertUI(const char *heading, const char *message, const char *detailLine, const char *confirmLabel,
                 const char *cancelLabel);

// The same, with the game's cover at the card's left - when the cover cache
// has one for titleId; without, it's ShowAlertUI.
bool ShowAlertCoverUI(const char *heading, const char *message, const char *detailLine, const char *confirmLabel,
                      const char *cancelLabel, unsigned long titleId);

// ShowAlertUI with up to four buttons: labels[0] - the one that goes
// ahead - on the right, the rest leftward in order. Returns the index of
// the one pressed, or -1 for B (0 when there's only the one). Past five
// lines of message - a game's known issues - the card widens to fit more.
// focus is the button it opens on; give a Cancel's index wherever going
// ahead can't be undone.
int ShowAlertButtonsUI(const char *heading, const char *message, const char *detailLine, const char **labels,
                       int count, int maxMessageLines = 5, int focus = 0);

// ShowAlertButtonsUI with a QR code where a cover goes - qr is qrSize *
// qrSize modules, 1 for dark - and poll, if not NULL, asked every frame
// whether the dialog can close by itself: when it says so, this returns
// ALERT_CLOSED_BY_POLL. For a phone doing what the buttons would.
#define ALERT_CLOSED_BY_POLL (-2)
int ShowAlertQrUI(const char *heading, const char *message, const char *detailLine, const char **labels, int count,
                  int focus, const unsigned char *qr, int qrSize, bool (*poll)(), int maxMessageLines = 5);

// ShowAlertButtonsUI with the game's cover, as ShowAlertCoverUI.
int ShowAlertCoverButtonsUI(const char *heading, const char *message, const char *detailLine, const char **labels,
                            int count, int focus, unsigned long titleId);

// Icons for a list card's rows, so what a row is reads at a glance.
enum UiListIcon
{
    UI_ICON_NONE = -1,
    UI_ICON_DRIVE,    // the hard drive
    UI_ICON_USB,      // a USB drive
    UI_ICON_MEMORY,   // a memory unit
    UI_ICON_FOLDER,
    UI_ICON_CHECK,    // "this one" - Use this folder
    UI_ICON_KEYBOARD, // typing instead - Type a path
    UI_ICON_FILE,
    UI_ICON_DISC,     // the disc in the drive
    UI_ICON_COPY,     // two pages: copy
    UI_ICON_MOVE,     // an arrow out of a page: move
    UI_ICON_DELETE,   // a bin, drawn red: delete
    // The action menus' (game options, Exit...), as the Series' menus have them.
    UI_ICON_STAR,     // favourite
    UI_ICON_PENCIL, // Rename
    UI_ICON_UNDO, // back to how it was
    UI_ICON_COVER, // a cover
    UI_ICON_BACKGROUND, // a background
    UI_ICON_LOGO, // a logo
    UI_ICON_CODE, // an executable
    UI_ICON_DLC, // DLC
    UI_ICON_UPDATE, // title updates
    UI_ICON_TRAINER, // a trainer
    UI_ICON_STORAGE, // its parts on the drives
    UI_ICON_EXIT, // leave
    UI_ICON_RESTART, // restart
    UI_ICON_POWER, // turn off
    UI_ICON_THEME, // a theme
    UI_ICON_CLOSE, // no, or cancel
    UI_ICON_HOME,     // the Xbox dashboard
    UI_ICON_HIDE,     // an eye struck through: hide a game
    UI_ICON_SHOW      // an eye: show it again
};

// ---------------------------------------------------------------------------
// The file manager: two folders side by side
// ---------------------------------------------------------------------------
//
// Opened from Storage. Each pane is a folder - or, at the top, the drives -
// as a list of rows: an icon, the name, a file's size on the right. One pane
// has focus at a time; the other keeps its place, ringed faintly, as the
// destination of a copy or move.

struct FilesPaneView
{
    const char *path;          // over the list: "Hdd1:\Games", or "Drives" at the top
    const char *const *names;  // per row
    const char *const *sizes;  // per row, or NULL entries: a file's size, a drive's free space
    const int *icons;          // per row, a UiListIcon
    const bool *marked;        // per row, or NULL: ticked for Actions - a green tick in the icon's place
    int count;
    int selected;
    int scroll;                // the first row shown; the Render call moves it
    const char *emptyLine;     // in the rows' place when there are none
};

struct FilesPageView
{
    const char *title;
    const char *subtitle;
    FilesPaneView panes[2];
    int focusedPane;
};

void RenderFilesFrame(FilesPageView &view, const UiHint *hints, int hintCount);

// How many rows a pane shows at once - for LB/RB to page by.
int FilesVisibleRows();

// The same card holding a list to pick from: up and down move, the rest
// scroll, A picks - returning the row - and B returns -1. Each row is a bold
// label with a note on its right; notes may be NULL. focus is the row
// focused first. icons, when not NULL, puts a UiListIcon before each label.
int ShowAlertListUI(const char *heading, const char *message, const char **labels, const char **notes, int count,
                    int focus, const int *icons = NULL);

// The same, where B steps back (returning -1) and Y leaves altogether,
// returning ALERT_LIST_CANCELLED: a picker several levels deep.
#define ALERT_LIST_CANCELLED -2
int ShowAlertListCancelUI(const char *heading, const char *message, const char **labels, const char **notes,
                          int count, int focus, const int *icons = NULL);

// The same, with a kind for each row: a pick (as above), a row that's only
// there to read - it can be moved onto, to scroll, but A does nothing and
// its prompt goes - or a heading over the rows after it, which the focus
// skips. notesBelow puts each note on a line of its own under its label, for
// labels too long to share a line (archive.org's file names).
enum AlertRowKind
{
    ALERT_ROW_PICK,
    ALERT_ROW_INFO,
    ALERT_ROW_HEADING
};

int ShowAlertListExUI(const char *heading, const char *message, const char **labels, const char **notes, int count,
                      int focus, const int *icons, const int *kinds, bool notesBelow, const char *detailLine = NULL,
                      int messageLines = 5);

// The same, with a second thing to do with the focused row on Y - yLabel in
// the footer: it returns the row too, with *yPressed set. Issue #27: a DLC
// pack installed whole, without opening it first.
int ShowAlertListYActionUI(const char *heading, const char *message, const char **labels, const char **notes,
                           int count, int focus, bool notesBelow, const WCHAR *yLabel, bool *yPressed,
                           const int *icons = NULL);

// The same with X, and its word for each row: NULL for a row X does nothing
// on, which has no X in the footer. Choose a disc sets and clears a game's
// default disc with it.
int ShowAlertListXActionUI(const char *heading, const char *message, const char **labels, const char **notes,
                           int count, int focus, bool notesBelow, const WCHAR *const *xLabels, bool *xPressed,
                           const char *detailLine = NULL);

// Change cover's adjusting: for the focused row, its picture cut again,
// moved by the right stick's travel (moveX right, moveY down, in its
// position's 0-1 range - only the way it has room to go counts), and
// switched between filling the cover and showing all of it when
// switchMode - the row's new pixels, the size load gave. *whole says which
// it's showing. NULL when the row's picture can't be adjusted (it's a
// cover's shape already); asked with no move and switchMode false only to
// find that out.
typedef const unsigned long *(*CoverPickerAdjustFn)(int row, void *ctx, float moveX, float moveY, bool switchMode,
                                                    bool *whole);

// Change cover's picker: the covers to choose from in a list on the right,
// the focused one's picture large on the left, so it's seen before it's
// picked. load(row, ctx, &w, &h) gives a row's picture - ARGB pixels the
// caller keeps, NULL for none - asked once a row, when the focus has rested
// on it a moment, so scrolling doesn't wait on the network. Returns the row
// A picked, or -1 for B. With a yLabel, Y is in the footer too: it returns
// the focused row with *yPressed set. previewAspect, the preview's width over
// its height, is a cover's when 0; with one given - Change background's and
// Change logo's - each picture is fitted inside the box at its own shape.
// With an xLabel, X is in the footer as Y is, setting *xPressed; with a
// backLabel, Back - searching by another name (issue #108) - sets *backPressed.
typedef const unsigned long *(*CoverPickerLoadFn)(int row, void *ctx, int *w, int *h);
int ShowCoverPickerUI(const char *heading, const char *message, const char **labels, const char **notes, int count,
                      int focus, CoverPickerLoadFn load, void *ctx, const WCHAR *yLabel = NULL,
                      bool *yPressed = NULL, float previewAspect = 0.0f, const WCHAR *xLabel = NULL,
                      bool *xPressed = NULL, const WCHAR *backLabel = NULL, bool *backPressed = NULL,
                      CoverPickerAdjustFn adjust = NULL);

// After Change background or Change logo: key's wallpaper, tile art and
// logo let go, so each is read again - the new one - where it's next shown.
void ReloadStoreArtFor(unsigned long key);

// The same, for rows that are each turned on or off: A's word in the footer
// follows the focused row (pickLabels[row] - "Turn on", "Turn off"), and
// backLabel is B's ("Done"). Shown again by the caller after each change.
int ShowAlertToggleListUI(const char *heading, const char *message, const char **labels, const char **notes,
                          int count, int focus, const WCHAR *const *pickLabels, const WCHAR *backLabel,
                          const char *detailLine);

// A run of dialogs opened one from another - a list, then what to do with a
// row, then its progress - each snapshots the screen behind it, which by
// then is the dialog before, so they'd stack up dimmed. Holding the page
// behind for the whole run draws every one over that instead. Nests; the
// last Release lets it go.
void HoldDialogBackdrop();
void ReleaseDialogBackdrop();

// A progress dialog: the same card, following something that runs on its own
// - a download on the Queue, a search - a frame at a time. Begin snapshots
// what's behind it; each Render draws one frame (fraction 0..1, or negative
// for a bar with no end in sight); End lets the snapshot go. The caller
// polls input between frames. hint is the one button shown, e.g. B Hide.
void BeginProgressDialog();
void RenderProgressDialog(const char *heading, const char *line, const char *detail, float fraction,
                          UiButton hintButton, const WCHAR *hintLabel);
void EndProgressDialog();

// An alert asking to go ahead - confirmLabel names what that does, e.g.
// "Remove" - or Cancel. For actions that take long or can't be undone.
bool ShowConfirmUI(const char *heading, const char *message, const char *detailLine,
                   const char *confirmLabel);

// The same, with the sound that says to read it first: for what deletes
// something, or stops it part of the way.
bool ShowWarningUI(const char *heading, const char *message, const char *detailLine,
                   const char *confirmLabel);

// While one of these is around, a dialog opens with this sound (a UiSound)
// rather than the usual one.
struct AlertSoundScope
{
    explicit AlertSoundScope(int sound);
    ~AlertSoundScope();

private:
    int m_before;
    AlertSoundScope(const AlertSoundScope &);
    AlertSoundScope &operator=(const AlertSoundScope &);
};

// A short list over the page, as Settings draws one, and waits: A picks a
// row and returns its index, B returns -1. sublabels may be NULL.
int ShowChoiceUI(const char *heading, const char *subheading, const char **labels, const char **sublabels,
                 int count, const WCHAR *chooseLabel);

// ---------------------------------------------------------------------------
// First setup
// ---------------------------------------------------------------------------
//
// The screens a first start opens with (main.cpp RunFirstSetup): welcome,
// how it's used, the settings that picked, the network, Aurora's library,
// storage, the Internet Archive sign-in, extras and a last screen pointing
// at Home. main.cpp owns
// what's focused and every string; this draws one frame of whichever step.
// A step changing (step differs from the last frame's) slides the new one in
// from the side dir says.

enum UiSetupStep
{
    UI_SETUP_WELCOME,
    UI_SETUP_USE,
    UI_SETUP_SETTINGS,
    UI_SETUP_NETWORK,
    UI_SETUP_IMPORT, // Aurora's library, when there's an Aurora
    UI_SETUP_STORAGE,
    UI_SETUP_SIGN_IN,
    UI_SETUP_CHECK, // "Extras": the Original Xbox emulator, the indie update
    UI_SETUP_DONE,
    UI_SETUP_STEP_COUNT
};

// A row's status mark: the network check's services, the chips.
enum UiSetupMark
{
    UI_SETUP_MARK_NONE,
    UI_SETUP_MARK_WAITING, // a dim dot
    UI_SETUP_MARK_BUSY,    // spinning
    UI_SETUP_MARK_OK,      // a green tick
    UI_SETUP_MARK_BAD,     // a red cross
    UI_SETUP_MARK_WARN     // amber
};

#define UI_SETUP_MAX_ROWS    8
#define UI_SETUP_MAX_CHECKS  6
#define UI_SETUP_MAX_DRIVES  4
#define UI_SETUP_MAX_COVERS  24
#define UI_SETUP_MAX_BUTTONS 3
#define UI_SETUP_MAX_TIPS    4

struct UiSetupRow
{
    const char *label;
    const char *value; // on the right, for a folder; NULL for a checkbox
    const char *tag;   // a small pill beside the label, or NULL
    bool on;           // the checkbox
    bool disabled;
    bool warnTag;      // the tag in amber, not the accent
};

struct UiSetupCheck
{
    const char *name;
    const char *what;
    const char *status;
    const char *why;    // under the status, or NULL
    const char *action; // what A does on it, shown beside an A while it's focused; NULL if nothing
    int mark;           // UiSetupMark
};

struct UiSetupDrive
{
    const char *name;   // "Hdd1:"
    const char *detail; // "91 GB free of 250 GB"
    const char *count;  // "27 games"
    float used;         // 0-1, < 0 hides the ring
    bool scanning;
};

#define UI_SETUP_GUIDE_GLYPH (-2) // a tip's button: the Guide button

struct UiSetupTip
{
    int button; // UiButton, -1 for the help QR, or UI_SETUP_GUIDE_GLYPH
    const char *heading;
    const char *text;
};

struct UiSetupView
{
    int step;  // UiSetupStep
    int dir;   // +1 arrived going forward, -1 back
    int focus; // the step's controls, in the order below

    const char *stepNames[8]; // the bar along the top: Use .. Done
    bool signInStep;          // the bar has Sign in in it
    bool importStep;          // and Import

    // The two jobs started on the first screen, top right; NULL hides one.
    const char *chipNetwork;
    int chipNetworkMark;
    const char *chipLibrary;
    int chipLibraryMark;

    const char *title;
    const char *lead;
    const char *help; // the footer's left: what the focused control does

    // Welcome: the title is the heading under the mark.
    const char *welcomeButton;
    const char *language;

    // Use: two cards. chosen is -1 before a pick.
    const char *cardTitle[2];
    const char *cardText[2];
    const char *cardNote[2];
    const char *chosenLabel;
    int chosen;

    // Settings and Storage: rows, then buttons.
    int rowCount;
    UiSetupRow rows[UI_SETUP_MAX_ROWS];
    const char *rowsHeading; // over the rows, or NULL
    const char *rowsNote;    // under them, or NULL
    int buttonCount;
    const char *buttons[UI_SETUP_MAX_BUTTONS];

    // Network.
    float speed;         // MB/s on the ring
    float speedMax;      // the ring's full turn
    const char *speedText;
    const char *speedUnit;
    const char *connection; // "Cable"
    bool wireless;
    bool connected;
    const char *expect;
    const char *tip; // amber, or NULL
    int checkCount;
    UiSetupCheck checks[UI_SETUP_MAX_CHECKS]; // Extras' checks; Import's kinds

    // Import: the kinds as checks, Storage's covers panel beside them, and
    // while it runs, a bar under them with what it's on.
    const char *importLine;
    float importProgress; // 0-1, < 0 without a bar, or a spinner while it can't tell
    bool importRunning;

    // Storage.
    int driveCount;
    UiSetupDrive drives[UI_SETUP_MAX_DRIVES];
    const char *noDrivesTitle; // instead of the drives, when there are none
    const char *noDrivesText;
    const char *coversHeading;
    const char *coversCount;
    const char *coversFoot;
    float coversProgress; // 0-1
    int coverCount;
    unsigned long coverIds[UI_SETUP_MAX_COVERS]; // the library's; drawn as they arrive

    // Sign in.
    const unsigned char *qr; // qrSize * qrSize, 1 a dark module
    int qrSize;
    const char *qrCaption;
    const char *signHeading;
    const char *signText;
    const char *waiting;
    const char *signedInText; // non-NULL once signed in
    const char *signNote;     // small, under the rest: for an account made with Google, or NULL

    // Done.
    int summaryCount;
    const char *summary[4];
    int tipCount;
    UiSetupTip tips[UI_SETUP_MAX_TIPS];
    const unsigned char *helpQr;
    int helpQrSize;
    const char *calloutPages; // on the little Home
    const char *calloutStart;
};

void RenderSetupFrame(const UiSetupView &view, const UiHint *hints, int hintCount);

// Setup is done with, after its last frame. forHome: that frame stays over
// Home until its wallpaper and covers are there, then goes, as the startup
// screen does (UiStartupCovers); else the page it was opened from comes back.
void LeaveSetupScreen(bool forHome);

#endif

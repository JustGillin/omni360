#ifndef WALLPAPERS_H
#define WALLPAPERS_H

#include <xtl.h> // DWORD

// ---------------------------------------------------------------------------
// Home wallpapers from xbox.com
// ---------------------------------------------------------------------------
//
// Xbox's wallpaper page (xbox.com/wallpapers) builds its grid from one
// script, a JSON array in all but name:
//
//   https://www.xbox.com/en-US/wallpapers/JS/wallpapers-Sheet.js
//     wallpapers = [ { "title", "category", "preview", "console", ... }, ... ]
//
// each image a path under https://assets.xboxservices.com/assets - a 960x540
// preview and a 1920x1080 "console" size, JPEG mostly, a few PNG. Nothing is
// shipped with Omni360: the list and the previews are fetched when the
// picker opens and kept in game:\Wallpapers, the list for a week.
//
// The one picked is downloaded at its console size and kept as
// game:\Wallpapers\home.jpg (or .png), with its title in home.txt, and Home
// draws it when its background is set to it.
//
// A worker thread does the fetching and the decoding; the UI thread takes
// finished pixels (TakeWallpaperArt) and makes textures of them.

enum WallpaperCategory
{
    WALLPAPER_GAMES,
    WALLPAPER_COMMUNITY,
    WALLPAPER_DEVICES,
    WALLPAPER_EVENTS,
    WALLPAPER_YOURS,  // your own images, from Omni360's Backgrounds folder
    WALLPAPER_THEME,  // the theme in use's, from its folder's Wallpapers
    WALLPAPER_CATEGORY_COUNT
};

struct WallpaperEntry
{
    char title[128];      // UTF-8
    int category;         // WallpaperCategory
    char preview[160];    // paths under assets.xboxservices.com/assets, no query
    char full[160];
};

enum WallpaperListState
{
    WALLPAPER_LIST_NONE,     // not asked for yet
    WALLPAPER_LIST_LOADING,
    WALLPAPER_LIST_READY,
    WALLPAPER_LIST_FAILED    // xbox.com couldn't be reached, and nothing was kept from before
};

enum WallpaperPickState
{
    WALLPAPER_PICK_IDLE,
    WALLPAPER_PICK_WORKING,
    WALLPAPER_PICK_DONE,     // saved; the new Home texture follows through TakeWallpaperArt
    WALLPAPER_PICK_FAILED
};

// The index TakeWallpaperArt gives Home's own wallpaper; previews are 0 up.
#define WALLPAPER_HOME (-1)

bool StartWallpapers();
bool StopWallpapers(DWORD timeoutMs);

// The list: asked for once - later calls do nothing while it's loading or
// there. Entries don't change once it's READY.
void RequestWallpaperList();
WallpaperListState WallpaperListStatus();
int WallpaperCount();
const WallpaperEntry *WallpaperAt(int index);

// A preview, halved to 480x270. The newest asked for is fetched first, so
// the ones on screen win over those scrolled past.
void RequestWallpaperPreview(int index);
bool WallpaperPreviewPending(int index);

// Downloads one at its console size and saves it as Home's.
void RequestWallpaperPick(int index);
WallpaperPickState WallpaperPickStatus();
void ResetWallpaperPick();

// Home's saved wallpaper, decoded to cover 1280x720; it arrives through
// TakeWallpaperArt as WALLPAPER_HOME. Nothing comes if there's none saved.
void RequestHomeWallpaper();
// Change the active wallpaper storage; 0 selects the console default.
void SetWallpaperProfile(unsigned long long xuid);
bool HasHomeWallpaper();
// The saved one's title, "" if none.
void HomeWallpaperTitle(char *out, size_t outSize);

// Your own images, put in Omni360's Backgrounds folder - over FTP that's
// /Game/Backgrounds - JPEG or PNG, any size. Their file names, A to Z, up to
// max; the folder's made if it isn't there.
#define OWN_BACKGROUND_NAME 96
int ListOwnBackgrounds(char (*names)[OWN_BACKGROUND_NAME], int max);
// Copies the JPEGs and PNGs in another folder into it, leaving out any whose
// name is there already: Aurora's User\Backgrounds. Without copy, only
// counts them. How many.
int CopyInBackgrounds(const char *folder, bool copy);
// Makes one Home's wallpaper, as picking one from xbox.com does: copied in,
// titled with its name. False if it couldn't be read or written.
bool UseOwnBackground(const char *name);
// Any picture, by its path, as Home's wallpaper, with a title to show.
bool UseWallpaperFile(const char *path, const char *title);
// Home's wallpaper copied into folder, as <name>.jpg or .png - that file's
// name in fileName. False if there's none.
bool CopyHomeWallpaper(const char *folder, const char *name, char *fileName, size_t size);

// Your own images are in the list as WALLPAPER_YOURS, after xbox.com's. The
// folder's looked in again when the picker opens: true if what's in it
// changed, when the previews from OwnWallpapersStart() on are stale.
bool RefreshOwnWallpapers();

// The image widget's pictures: Omni360's Images folder (/Game/Images over
// FTP), PNG or JPEG, A to Z. The folder's made if it isn't there.
int ListWidgetImages(char (*names)[OWN_BACKGROUND_NAME], int max);
int OwnWallpapersStart();

// The theme in use's folder (game:\\Themes\\<name>), whose Wallpapers
// folder fills the picker's Theme tab; "" for a built-in theme.
void SetThemeWallpaperFolder(const char *folder);

struct WallpaperArt
{
    int index;             // WALLPAPER_HOME or a preview's
    unsigned long *pixels; // ARGB, malloc'd; the taker frees it
    int width, height;
};

bool TakeWallpaperArt(WallpaperArt *out);

#endif

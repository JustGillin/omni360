#ifndef THEME_STORE_H
#define THEME_STORE_H

#include <stddef.h>
#include "downloadFile.h" // DownloadProgressFn

// ---------------------------------------------------------------------------
// The Theme Store
// ---------------------------------------------------------------------------
//
// Themes people share, from the omni360-themes repository on GitHub: its
// themes.json lists them, each theme's zip is a Release there, and its
// preview a picture in the repository. See docs/theme-store.md.
//
// The list is fetched on a thread of its own and kept in game:\Store, so
// offline the last one fetched still shows. Previews are fetched one at a
// time as they're asked for and kept beside it. Downloading a theme is the
// caller's thread's, with a progress callback, as the trainer and DLC
// downloads are.

#define THEME_STORE_MAX 256
#define THEME_STORE_TAGS 10

// What a theme brings of its own, as the index's "has" says: the filters.
enum ThemePart
{
    THEME_HAS_SOUNDS    = 1 << 0,
    THEME_HAS_FONT      = 1 << 1,
    THEME_HAS_ICONS     = 1 << 2,
    THEME_HAS_BUTTONS   = 1 << 3,
    THEME_HAS_WALLPAPER = 1 << 4,
    THEME_HAS_PICTURES  = 1 << 5
};
#define THEME_PART_COUNT 6

// The store's categories, as the index names them; a theme is in one.
#define THEME_CATEGORY_MAX 16
struct ThemeCategory
{
    char id[24];   // "dashboards"
    char name[40]; // "Dashboards" - English, as the index has it
};

struct StoreTheme
{
    char id[48];           // stable: what installed copies remember
    char name[64];
    char author[48];
    char version[24];
    char description[256];
    char minApp[16];       // "" if any Omni360 will do
    char preview[96];      // its path in the repository, "previews/<id>.jpg"
    char download[320];    // the Release's zip
    char sha256[65];       // the zip's, lower-case hex
    char added[12];        // "2026-12-03"
    char updated[12];
    char tags[THEME_STORE_TAGS][28];
    int tagCount;
    unsigned long size;    // the zip's bytes
    long downloads;
    bool featured;
    int featuredRank;      // its place in the maintainer's Featured, from 0; -1 if it isn't
    char category[24];     // a ThemeCategory's id, "" for none
    unsigned int has;      // ThemePart bits
};

enum ThemeStoreState
{
    THEME_STORE_LOADING, // nothing yet: fetching
    THEME_STORE_READY,   // a list - fetched, or kept from before while a fetch runs
    THEME_STORE_FAILED   // nothing kept and the fetch failed
};

// Reads the kept list, then fetches the latest on a thread of its own - once
// a run, or again after a failure. Returns at once.
void StartThemeStore();

// The list as it is now, into out (up to max). changeCount goes up each time
// it changes, so the page knows to sort it again.
ThemeStoreState GetThemeStore(StoreTheme *out, int max, int *count, unsigned long *changeCount);

// The index's categories, in its order (out may be NULL): how many.
int GetThemeCategories(ThemeCategory *out, int max);

// The theme's preview, once it's on the drive: its path into out, true. If
// it isn't yet, it's asked for (the newest ask first) and this is false -
// ask again next frame.
bool ThemeStorePreview(const StoreTheme &theme, char *out, size_t outSize);

enum ThemeInstallResult
{
    THEME_INSTALL_OK,
    THEME_INSTALL_DOWNLOAD_FAILED, // no connection, or GitHub said no
    THEME_INSTALL_BAD_FILE,        // not the size or SHA-256 the list says
    THEME_INSTALL_UNPACK_FAILED,   // not a theme zip, or the drive is full
    THEME_INSTALL_CANCELLED
};

// Downloads the theme's zip, checks it against the list, and unpacks it into
// destDir (made; it must not exist). The caller moves it into place.
ThemeInstallResult DownloadStoreTheme(const StoreTheme &theme, const char *destDir, DownloadProgressFn progress);

#endif

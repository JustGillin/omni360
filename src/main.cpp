/*
FILE : main.cpp
PROJECT : Omni360
DESCRIPTION : entry point. Flow: mount drives -> scan installed games (STFS,
              local, no network) -> icon-list picker -> archive.org IAS3 key
              auth (cached after first run) -> look up + download DLC for the
              chosen game -> write into the matching Content folder.

Rewritten from X-Store's original main.cpp, which drove a typed Vimm's Lair
search + full-game/ISO download flow - none of that is reused here since this
fork's whole point is browsing your own installed library instead of typing
a search query. CheckGameMounted() is the one piece kept close to verbatim,
since drive mounting has nothing to do with Vimm specifically.

The full pipeline below (STFS library scan -> picker -> IAS3 auth ->
archive.org lookup -> RAR member walk -> download into Content) is proven
end-to-end on real hardware against a real 27-game library.
*/

#include "OutputConsole.h"
#include "AtgConsole.h"
#include "AtgUtil.h"
#include "driveMount.h"
#include "settings.h"
#include "Keyboard.h"
#include "StfsParser.h"
#include "FolderGames.h"
#include "ScanProgress.h" // a library read's progress, issue #21
#include "Launch.h"
#include "Trainers.h" // the cheat picker
#include "LibraryCache.h"
#include "Recents.h"
#include "Achievements.h"
#include "PngDecode.h" // PngFree, for the achievement pictures
#include "StorageScan.h" // StartStorageScan, for the Storage page
#include "UiSound.h"
#include "Featured.h"
#include "ServiceCheck.h"
#include "SpeedTest.h"
#include "GameListUI.h"
#include "UiText.h" // UI_FACE_*, for the font setting
#include "DevBuild.h" // the debug panel is a development build's
#include "Strings.h" // Tr() - every string the UI shows
#include "DownloadQueue.h"
#include "SearchWorker.h"
#include "CoverArt.h"
#include "StoreArt.h"
#include "StoreCatalog.h"
#include "XboxInfo.h"     // XboxInfo: an Original Xbox game's details, from LaunchBox
#include "IndieInfo.h"    // IndieInfo: an indie game's
#include "DiscWorker.h"
#include "PcHelper.h"
#include "Wallpapers.h"
#include "GameInstaller.h"
#include "QueueState.h" // TakeRestoredTally, for the one line about last time
#include "NightMode.h"
#include "ConsoleModel.h" // OnBuiltInWifiNow: the Queue's Wi-Fi tip
#include "ClockSync.h"   // SyncClock, StartClockSync
#include "Profiles.h"    // ListProfiles, SignInProfile - auto sign-in
#include "GameMarks.h"   // favourites and renamed games
#include "FolderBrowse.h" // drives and folders, for the folder picker
#include "FtpServer.h"   // the drives over FTP, while the setting is on
#include "FileJobs.h"    // the file manager's copies, moves and deletes
#include "TitleUpdates.h" // a game's installed title updates, on or set aside
#include "XboxUnity.h"    // title updates to download, from xboxunity.net
#include "UpdateCheck.h"
#include "ArchiveOrgDLC.h"
#include "ArchiveOrgSignIn.h"
#include "PhoneSignIn.h"
#include "qrcodegen.h"
#include "downloadFile.h" // DownloadProgressFn + FormatBytes, for the progress callback
#include "GodConvert.h"
#include "DiscSource.h"
#include "ReadAhead.h"
#include "TitleNames.h"
#include "XboxCompat.h"  // the Original Xbox emulator, checked before one starts
#define HOMEBREW_CATALOG_DATA
#include "HomebrewCatalog.h"
#include "dns.h"         // StartNetwork, LogNetworkStatus
#include "ImageDecode.h" // ImageTimerMs, for the startup timing lines

// Kernel exports with no XDK header.
extern "C" BOOL XexCheckExecutablePrivilege(DWORD privilege);
extern "C" NTSTATUS XexGetModuleHandle(PSZ moduleName, PHANDLE outHandle);

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h> // fabsf, for the featured tiles
#include <string>

#define SETTINGS_FILE "game:\\settings.txt"
#define SETTINGS_TEMP_FILE "game:\\settings.tmp"
#define GAMES_PATH_KEY "games-path: "
#define UPDATE_CHECK_KEY "check-updates: " // "off" stops the check at start
#define AUTO_UPDATE_KEY "auto-update: "    // "yes" installs one found at start
#define SOUNDS_KEY "nav-sounds: "         // "off" silences the interface
#define CASE_BANNER_KEY "case-banner: "   // "off" leaves the banner off 3D cases
#define HOME_BACKGROUND_KEY "home-background: " // game (unset), solid, gradient or custom
#define HOME_WALLPAPER_KEY "home-wallpaper: "   // before home-background: "off" meant the theme's
#define THEME_KEY "theme: "                // series (unset), xbox360, original or light
#define ACCENT_KEY "accent: "              // an accent name, or unset for the theme's own
#define TEXT_SIZE_KEY "text-size: "        // small (unset), medium or large
#define TILE_STYLE_KEY "tile-style: "      // square (unset), portrait, wide or box
#define HOME_VIEW_KEY "home-view: "        // recent (unset), games or all - Home's row
#define CAROUSEL_STYLE_KEY "carousel-style: " // default (unset) or nxe - how Home's carousel looks
#define INSTALL_TYPE_KEY "install-type: "   // "folder" copies a game's files out rather than making a GOD package - Store and disc installs
#define HELPER_ID_KEY "helper-id: "       // the paired PC helper (PcHelper.h); empty when not paired
#define HELPER_TOKEN_KEY "helper-token: " // what it gave this console when it paired
#define HELPER_USE_KEY "helper-use: "     // "off" leaves it out of downloads; on otherwise
#define HELPER_URL_KEY "helper-url: "     // where the paired helper was last, for a PC whose announcements don't arrive
#define EJECT_KEY "eject-after-install: " // "yes" opens the tray once a disc has installed
#define DISC_SPEED_KEY "disc-speed: "       // 1 to 4, DiscWorker's spindle speed for installs
#define STORE_FILTER_KEY "store-filter: "   // the Store letters' filters and order: "sort=a-z;regions=usa,eur;..."
#define LANGUAGE_KEY "language: "           // a code from Strings.h ("fr"); absent follows the console's language
#define CLOCK_KEY "clock: "                 // "12" or "24"; absent follows the language (its @clock)
#define CLOCK_SYNC_KEY "set-clock: "        // "yes" sets the clock from pool.ntp.org at start
#define FTP_KEY "ftp: "                     // "yes" runs the FTP server while Omni360 is open
#define FTP_USER_KEY "ftp-user: "           // its username; xboxftp, as Aurora's, unless set
#define FTP_PASSWORD_KEY "ftp-password: "   // and password; xboxftp unless set
#define SIGN_IN_KEY "sign-in-at-start: "    // a profile's offline XUID in hex, signed in at start when nobody is; "off" or absent for none
#define AUTOSCAN_KEY "library-autoscan: "
#define GUIDE_HOME_KEY "guide-home: "     // "yes": the Guide's Xbox Home becomes Omni360 Home (GuidePlugin/) // "off": start with the library kept from last time, read again only on Scan now
#define HOMEBREW_MIRROR_KEY "homebrew-mirror: " // for testing: homebrew from "http://PC:8000", a folder of the repo's .7z files
#define CREDENTIALS_FILE "game:\\ArchiveOrgKeys.txt"
#define CONTENT_PATH_KEY "xbla-path: "   // X-Store's name for it, kept so an old settings.txt still works
#define CONTENT_BASE_SUFFIX "\\Content\\0000000000000000" // the layout the dashboard and Aurora read content from
#define CONTENT_BASE_PATH_DEFAULT "Hdd1:" CONTENT_BASE_SUFFIX
#define GAMES_PATH_DEFAULT CONTENT_BASE_PATH_DEFAULT // where the dashboard itself keeps installed games
#define MAX_INSTALLED_GAMES 1024 // issue #20 has 355; covers are kept to LibraryCoverRoom()

// (There is deliberately no auto-select threshold here any more - see the
// comment above the pickers.)

// ---------------------------------------------------------------------------
// Drive mounting - kept close to X-Store's original CheckGameMounted(),
// since this has nothing to do with Vimm specifically.
// ---------------------------------------------------------------------------

bool CheckGameMounted()
{
    FILE *fd;
    FILE *fd1;
    if (fopen_s(&fd, "game:\\test.tmp", "w") != 0)
    {
        dprintf("GAME_NOT_MOUNTED_TRYING_USB\n");
        if (mount("game:", "\\Device\\Mass0") != 0)
        {
            dprintf("GAME_NOT_MOUNTED_TRYING_HDD\n");
            if (mount("game:", "\\Device\\Harddisk0\\Partition1") != 0)
            {
                dprintf("GAME_NOT_MOUNTED\n");
            }
        }
    }
    else
    {
        fclose(fd);
        remove("game:\\test.tmp");
    }

    fd = NULL;
    fd1 = NULL;

    if (fopen_s(&fd1, "Hdd1:\\test.tmp", "w") != 0)
    {
        dprintf("Hdd1 not mounted, mounting...\n");
        if (mount("Hdd1:", "\\Device\\Harddisk0\\Partition1") != 0)
        {
            dprintf("Warning: failed to mount Hdd1:\n");
        }
    }
    else
    {
        fclose(fd1);
        remove("Hdd1:\\test.tmp");
    }

    // The Original Xbox emulator's partition, for a restored install of its
    // files - see XboxCompat.h. A drive without one is fine until an
    // Original Xbox game is played.
    MountCompatPartition();
    // The emulator files as they were, if the last game off Microsoft's
    // list had them changed.
    RestoreXboxEmulator();

    // The USB ports, by Aurora's names, for library folders and installs on
    // a USB drive formatted FAT32. A port with nothing in it just reads as
    // empty. (A drive the dashboard formatted as Xbox storage keeps its
    // files inside a container these don't reach.)
    //
    // And the disc drive, for the file manager and FTP to read a disc's
    // files - empty while there's no disc. Launching a disc mounts the same.
    static const char *const usbDrives[][2] = {
        { "Usb0:", "\\Device\\Mass0" },
        { "Usb1:", "\\Device\\Mass1" },
        { "Usb2:", "\\Device\\Mass2" },
        { "Dvd:", "\\Device\\Cdrom0" },
    };
    for (int i = 0; i < (int)(sizeof(usbDrives) / sizeof(usbDrives[0])); ++i)
        mount(usbDrives[i][0], (char *)usbDrives[i][1]);

    return true;
}

// ---------------------------------------------------------------------------
// Text from the on-screen keyboard
// ---------------------------------------------------------------------------

// Strips leading and trailing whitespace. A key or path typed on the on-screen
// keyboard easily picks up a stray trailing space, and for a key that's
// enough to make every request fail with nothing on screen to show why.
static void TrimInPlace(std::string &s)
{
    size_t start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos)
    {
        s.clear();
        return;
    }
    size_t end = s.find_last_not_of(" \t\r\n");
    s = s.substr(start, end - start + 1);
}

// For prefilling the on-screen keyboard. Everything this is used on - keys,
// drive paths - is plain ASCII, so widening byte by byte is exact.
static void NarrowToWide(const char *in, WCHAR *out, int outSize)
{
    int i = 0;
    for (; i < outSize - 1 && in[i] != '\0'; ++i)
        out[i] = (WCHAR)(unsigned char)in[i];
    out[i] = L'\0';
}

// ---------------------------------------------------------------------------
// settings.txt - two separate paths matter for this fork, and they can be
// genuinely different locations:
//   - the GAMES path: where EnumerateInstalledGames looks for your existing
//     library, to populate the picker. Defaults to the Content folder, which
//     is where the dashboard installs Games on Demand and arcade titles.
//     Some people keep GOD games in a folder of their own instead (e.g.
//     Hdd1:\Games, with the same TitleID\ContentType\ContentID layout under
//     a different root) and point Aurora at it - this key is for them.
//   - the CONTENT path: where downloaded DLC, title updates and arcade and
//     indie games actually get written. This is always the standard
//     Content\0000000000000000 layout, since that's where Xbox/Aurora expect
//     content to be installed - but it follows the games path's DRIVE, so
//     someone who moves their install folder to a USB drive gets their
//     downloads on that drive too instead of on the internal disk, which is
//     the whole point of moving it. Reuses the "xbla-path:" key so an existing X-Store
//     settings.txt still works without editing.
// ---------------------------------------------------------------------------

// One spelling for each drive, however it was typed: "HDD1:" and "hdd1:"
// both show as "Hdd1:", "hddx:" as "HddX:", "USB0:" as "Usb0:". Drive names
// are case-blind on the console, so this only changes how a path reads.
static void CanonicalDriveCase(char *path)
{
    const char *colon = strchr(path, ':');
    if (colon == NULL)
        return;
    const int n = (int)(colon - path);
    for (int i = 0; i < n; ++i)
        path[i] = (char)((i == 0) ? toupper((unsigned char)path[i]) : tolower((unsigned char)path[i]));
    if (n == 4 && (_strnicmp(path, "hdd", 3) == 0 || _strnicmp(path, "usb", 3) == 0) && path[3] == 'x')
        path[3] = 'X';
}

// settings.txt, read once and kept: some settings are asked for every frame
// (the PC helper's, for one), and reading the file each time held the UI
// behind the hard drive whenever something else had it busy - 20 to 400 ms
// a frame on Home while wallpapers and the library were being read. Read
// again after SetSettingsValue or WriteSettingsLines rewrites it. A lock, as
// a worker could ask too.
struct SettingsCache
{
    CRITICAL_SECTION lock;
    bool read;
    bool exists;
    std::string text;
    SettingsCache() : read(false), exists(false) { InitializeCriticalSection(&lock); }
};
static SettingsCache g_settingsCache;

static void ForgetFoldersSeen(); // a folder may have been added

static void ForgetSettingsCache()
{
    ForgetFoldersSeen();
    EnterCriticalSection(&g_settingsCache.lock);
    g_settingsCache.read = false;
    g_settingsCache.exists = false;
    g_settingsCache.text.clear();
    LeaveCriticalSection(&g_settingsCache.lock);
}

// A copy of settings.txt to read lines from, as fopen and fgets would.
struct SettingsIn
{
    std::string text;
    size_t at;
};

// False, as fopen's NULL, when there's no settings.txt.
static bool OpenSettings(SettingsIn &in)
{
    EnterCriticalSection(&g_settingsCache.lock);
    if (!g_settingsCache.read)
    {
        g_settingsCache.read = true;
        g_settingsCache.exists = false;
        g_settingsCache.text.clear();
        FILE *fd = fopen(SETTINGS_FILE, "r");
        if (fd != NULL)
        {
            g_settingsCache.exists = true;
            char chunk[1024];
            size_t got;
            while ((got = fread(chunk, 1, sizeof(chunk), fd)) > 0)
                g_settingsCache.text.append(chunk, got);
            fclose(fd);
        }
    }
    const bool exists = g_settingsCache.exists;
    in.text = g_settingsCache.text;
    in.at = 0;
    LeaveCriticalSection(&g_settingsCache.lock);
    return exists;
}

// fgets on that copy: the next line, its newline kept, cut to size - 1 - and
// the rest of a long line is the next "line", as fgets has it.
static bool SettingsGets(char *line, int size, SettingsIn *in)
{
    if (in == NULL || size < 2 || in->at >= in->text.size())
        return false;
    int n = 0;
    while (n < size - 1 && in->at < in->text.size())
    {
        const char c = in->text[in->at++];
        line[n++] = c;
        if (c == '\n')
            break;
    }
    line[n] = '\0';
    return true;
}

// Returns whether settings.txt actually had the key - the caller can then
// tell a value someone set from the default it would have got anyway.
static bool GetSettingsPath(const char *key, const char *defaultValue, char *outPath, size_t outPathSize)
{
    strncpy(outPath, defaultValue, outPathSize - 1);
    outPath[outPathSize - 1] = '\0';

    SettingsIn fdCopy;
    SettingsIn *fd = OpenSettings(fdCopy) ? &fdCopy : NULL;
    if (fd == NULL)
        return false;

    char line[512];
    size_t keyLen = strlen(key);
    bool found = false;

    while (SettingsGets(line, sizeof(line), fd) != NULL)
    {
        if (line[0] == '#')
            continue;

        if (strncmp(line, key, keyLen) == 0)
        {
            char *value = line + keyLen;
            value[strcspn(value, "\r\n")] = '\0';

            if (strlen(value) >= 3)
            {
                strncpy(outPath, value, outPathSize - 1);
                outPath[outPathSize - 1] = '\0';
                CanonicalDriveCase(outPath);
                found = true;
            }
            break;
        }
    }
    return found;
}

// "Hdd1:" from "Hdd1:\Content\0000000000000000". Empty if the path names no
// drive at all, which NormaliseGamesPath already rules out for anything
// typed in Settings.
static void DriveOfPath(const char *path, char *out, size_t outSize)
{
    const char *colon = strchr(path, ':');
    size_t driveLen = (colon != NULL) ? (size_t)(colon - path) + 1 : 0;

    if (driveLen == 0 || driveLen >= outSize)
    {
        out[0] = '\0';
        return;
    }

    memcpy(out, path, driveLen);
    out[driveLen] = '\0';
}

// Where DLC, title updates and arcade and indie games install: the standard
// Content\0000000000000000 folder on whichever drive the install folder is
// on. A hand-written "xbla-path:" line still wins, for anyone who set the
// two to different drives on purpose.
static void GetContentBasePath(const char *gamesPath, char *outPath, size_t outPathSize)
{
    if (GetSettingsPath(CONTENT_PATH_KEY, CONTENT_BASE_PATH_DEFAULT, outPath, outPathSize))
        return;

    char drive[16];
    DriveOfPath(gamesPath, drive, sizeof(drive));

    if (drive[0] == '\0')
        return; // left at the default

    _snprintf(outPath, outPathSize, "%s" CONTENT_BASE_SUFFIX, drive);
    outPath[outPathSize - 1] = '\0';
}

// The content folder, where DLC, title updates and arcade and indie games
// install. Set at startup and again whenever Settings moves the install
// folder, so a download started afterwards goes to the new drive without
// restarting the app.
static char g_contentBase[MAX_TEXT_LENGTH] = CONTENT_BASE_PATH_DEFAULT;

// A library path's line can end in its scan depth - "Usb0:\Games|5", how
// many folders down its games are looked for (FolderGames.h). Takes it off
// value and returns it; FOLDER_GAME_DEPTH when there's none. A FATX name
// can't hold '|', so it's never part of the path.
static int SplitScanDepth(char *value)
{
    char *bar = strrchr(value, '|');
    if (bar == NULL)
        return FOLDER_GAME_DEPTH;
    int depth = atoi(bar + 1);
    if (depth < 0)
        depth = 0;
    if (depth > FOLDER_GAME_DEPTH_MAX)
        depth = FOLDER_GAME_DEPTH_MAX;
    *bar = '\0';
    size_t len = strlen(value);
    while (len > 0 && value[len - 1] == ' ')
        value[--len] = '\0';
    return depth;
}

// The line's value for path at depth: the path alone at the usual depth, so
// a settings.txt nobody changed stays as it was.
static void FormatScanDepth(const char *path, int depth, char *out, size_t outSize)
{
    if (depth == FOLDER_GAME_DEPTH)
        _snprintf(out, outSize, "%s", path);
    else
        _snprintf(out, outSize, "%s|%d", path, depth);
    out[outSize - 1] = '\0';
}

static void GetGamesPath(char *outPath, size_t outPathSize)
{
    GetSettingsPath(GAMES_PATH_KEY, GAMES_PATH_DEFAULT, outPath, outPathSize);
    SplitScanDepth(outPath);
}

// More library folders: every "games-path:" line after the first. The first
// is where games install to, and the one Settings changes; these are only
// scanned - games spread across drives, a USB drive's Content folder or a
// Games folder of Games on Demand. Added by editing settings.txt.
#define MAX_MORE_GAMES_PATHS 7
static char g_moreGamesPaths[MAX_MORE_GAMES_PATHS][MAX_TEXT_LENGTH];
static int g_moreGamesPathCount = 0;

// Each library folder's scan depth: [0] the folder games install to, then
// g_moreGamesPaths'. Read with them.
static int g_libraryDepths[1 + MAX_MORE_GAMES_PATHS];

static void ReadMoreGamesPaths()
{
    g_moreGamesPathCount = 0;
    for (int d = 0; d < 1 + MAX_MORE_GAMES_PATHS; ++d)
        g_libraryDepths[d] = FOLDER_GAME_DEPTH;
    SettingsIn fdCopy;
    SettingsIn *fd = OpenSettings(fdCopy) ? &fdCopy : NULL;
    if (fd == NULL)
        return;

    char line[512];
    const size_t keyLen = strlen(GAMES_PATH_KEY);
    bool first = true;
    while (SettingsGets(line, sizeof(line), fd) != NULL && g_moreGamesPathCount < MAX_MORE_GAMES_PATHS)
    {
        if (line[0] == '#' || strncmp(line, GAMES_PATH_KEY, keyLen) != 0)
            continue;
        char *value = line + keyLen;
        value[strcspn(value, "\r\n")] = '\0';
        if (strlen(value) < 3)
            continue;
        const int depth = SplitScanDepth(value);
        if (first)
        {
            first = false; // GetGamesPath's
            g_libraryDepths[0] = depth;
            continue;
        }
        _snprintf(g_moreGamesPaths[g_moreGamesPathCount], MAX_TEXT_LENGTH, "%s", value);
        g_moreGamesPaths[g_moreGamesPathCount][MAX_TEXT_LENGTH - 1] = '\0';
        g_libraryDepths[1 + g_moreGamesPathCount] = depth;
        g_moreGamesPathCount++;
    }
}

// Whether 3D cases have the cover's banner across the top. On unless turned
// off.
static bool CaseBannerSetting()
{
    char value[16];
    GetSettingsPath(CASE_BANNER_KEY, "yes", value, sizeof(value));
    return _stricmp(value, "off") != 0;
}

// Whether the interface makes sounds. On unless turned off.
static bool UiSoundsSetting()
{
    char value[16];
    GetSettingsPath(SOUNDS_KEY, "yes", value, sizeof(value));
    return _stricmp(value, "off") != 0;
}

// Whether Store games install as folder games (default.xex) rather than as
// Games on Demand. GOD unless set.
static bool InstallAsFolderSetting()
{
    char value[16];
    GetSettingsPath(INSTALL_TYPE_KEY, "god", value, sizeof(value));
    return _stricmp(value, "folder") == 0;
}

// The theme and its accent, as UI_THEME_* and UI_ACCENT_* - the names as
// settings.txt spells them, in the same order.
static const char *const kThemeNames[UI_THEME_COUNT] = { "series", "xbox360", "original", "light" };
static const char *const kAccentNames[UI_ACCENT_COUNT] = { "green", "lime", "blue", "teal", "purple", "pink", "red",
                                                           "orange" };

static int ThemeSetting()
{
    char value[16];
    GetSettingsPath(THEME_KEY, "series", value, sizeof(value));
    for (int i = 0; i < UI_THEME_COUNT; ++i)
        if (_stricmp(value, kThemeNames[i]) == 0)
            return i;
    return UI_THEME_SERIES;
}

// The accent picked, or the theme's own when none has been.
static int AccentSetting()
{
    char value[16];
    GetSettingsPath(ACCENT_KEY, "", value, sizeof(value));
    for (int i = 0; i < UI_ACCENT_COUNT; ++i)
        if (_stricmp(value, kAccentNames[i]) == 0)
            return i;
    return UiThemeDefaultAccent(ThemeSetting());
}

// The text size, as UI_TEXT_* - the names as settings.txt spells them.
static const char *const kTextSizeNames[UI_TEXT_SIZE_COUNT] = { "small", "medium", "large" };

static int TextSizeSetting()
{
    char value[16];
    GetSettingsPath(TEXT_SIZE_KEY, "small", value, sizeof(value));
    for (int i = 0; i < UI_TEXT_SIZE_COUNT; ++i)
        if (_stricmp(value, kTextSizeNames[i]) == 0)
            return i;
    return UI_TEXT_SMALL;
}

// The library's tiles, as UI_TILE_* - the names as settings.txt spells them.
static const char *const kTileStyleNames[UI_TILE_STYLE_COUNT] = { "square", "portrait", "wide", "box" };

static int TileStyleSetting()
{
    char value[16];
    GetSettingsPath(TILE_STYLE_KEY, "square", value, sizeof(value));
    for (int i = 0; i < UI_TILE_STYLE_COUNT; ++i)
        if (_stricmp(value, kTileStyleNames[i]) == 0)
            return i;
    return UI_TILE_SQUARE;
}

// What Home's row shows: the games played last, or - as a carousel -
// every game, or every game and app. Read at start and when Settings
// changes it, not every frame.
enum HomeView
{
    HOME_VIEW_GAMES,
    HOME_VIEW_ALL,
    HOME_VIEW_COUNT
};
static const char *const kHomeViewNames[HOME_VIEW_COUNT] = { "games", "all" };
static int g_homeView = HOME_VIEW_GAMES;

// "recent" (or unset) was Home's old row of recent games: now the carousel's
// Recent preset, which MigrateRecentHomeView puts in its place.
static int HomeViewSetting()
{
    char value[16];
    GetSettingsPath(HOME_VIEW_KEY, "games", value, sizeof(value));
    for (int i = 0; i < HOME_VIEW_COUNT; ++i)
        if (_stricmp(value, kHomeViewNames[i]) == 0)
            return i;
    return HOME_VIEW_GAMES;
}

// How Home's carousel looks, as UI_CAROUSEL_*.
static const char *const kCarouselStyleNames[UI_CAROUSEL_STYLE_COUNT] = { "default", "nxe", "coverflow", "recent" };

static int CarouselStyleSetting()
{
    char value[16];
    GetSettingsPath(CAROUSEL_STYLE_KEY, "default", value, sizeof(value));
    for (int i = 0; i < UI_CAROUSEL_STYLE_COUNT; ++i)
        if (_stricmp(value, kCarouselStyleNames[i]) == 0)
            return i;
    return UI_CAROUSEL_DEFAULT;
}

// The carousel's look: its style's values, with any of them set on its own
// in settings.txt over them - "carousel-rotation: 40" and so on. There's no
// page for them yet; they're how a theme will build its own carousel.
// A setting's value however short - GetSettingsPath passes over anything
// under three characters, and "40" or "on" is a whole value here.
static void GetSettingsShort(const char *key, char *out, size_t outSize)
{
    out[0] = '\0';
    SettingsIn in;
    if (!OpenSettings(in))
        return;
    char line[512];
    const size_t keyLen = strlen(key);
    while (SettingsGets(line, sizeof(line), &in))
    {
        if (line[0] == '#' || strncmp(line, key, keyLen) != 0)
            continue;
        char *value = line + keyLen;
        value[strcspn(value, "\r\n")] = '\0';
        while (*value == ' ')
            ++value;
        strncpy(out, value, outSize - 1);
        out[outSize - 1] = '\0';
        break;
    }
}

static void ReadCarouselNumber(const char *key, float *value)
{
    char text[32];
    GetSettingsShort(key, text, sizeof(text));
    if (text[0] != '\0')
        *value = (float)atof(text);
}

// A setting that's one of four words or the name of a file of your own:
// the name, or "" when it's one of the words.
static void ReadArtFile(const char *key, const char *const *words, char *out, size_t size, int wordCount = 4)
{
    char text[128];
    GetSettingsShort(key, text, sizeof(text));
    out[0] = '\0';
    if (text[0] == '\0')
        return;
    for (int i = 0; i < wordCount; ++i)
        if (_stricmp(text, words[i]) == 0)
            return;
    _snprintf(out, size, "%s", text);
    out[size - 1] = '\0';
}

static void ReadCarouselChoice(const char *key, const char *const *names, int count, int *value)
{
    char text[32];
    GetSettingsShort(key, text, sizeof(text));
    for (int i = 0; text[0] != '\0' && i < count; ++i)
        if (_stricmp(text, names[i]) == 0)
            *value = i;
}

// A percentage, or top, middle or bottom for 0, 50 and 100.
static void ReadCarouselPercent(const char *key, float *value)
{
    char text[32];
    GetSettingsShort(key, text, sizeof(text));
    if (_stricmp(text, "top") == 0)
        *value = 0.0f;
    else if (_stricmp(text, "middle") == 0)
        *value = 50.0f;
    else if (_stricmp(text, "bottom") == 0)
        *value = 100.0f;
    else if (text[0] != '\0')
        *value = (float)atof(text);
}

// How the carousel browses - not how it looks, so kept apart from
// UiCarouselLook: whether it wraps round or stops at its ends, which games
// it shows, in what order, and whether it glides on by itself when Home's
// been left alone a while. Saved with the rest of the carousel's.
static int g_carouselEnds = 0;    // 0 endless, 1 stops at the first and last
static int g_carouselShow = 0;    // 0 all, then by platform: CAROUSEL_SHOW_*
static int g_carouselOrder = 0;   // 0 A to Z, 1 played lately first, 2 added lately first
static int g_carouselLimit = 0;   // 0 every game Show picks; 1-CAROUSEL_LIMIT_MOST, only the first that many
// Show, Order or Limit changed: a different list, so the focus goes back to
// its first game - not left where it was, or clamped to its last.
static bool g_carouselRefocus = false;
static bool g_carouselAttract = false;
#define CAROUSEL_LIMIT_MOST 10
enum
{
    CAROUSEL_SHOW_ALL,
    CAROUSEL_SHOW_360,
    CAROUSEL_SHOW_XBOX,
    CAROUSEL_SHOW_ARCADE,
    CAROUSEL_SHOW_INDIE,
    CAROUSEL_SHOW_HOMEBREW,
    CAROUSEL_SHOW_FAVOURITES,
    CAROUSEL_SHOW_COUNT
};
static const char *const kCarouselEndsKeys[2] = { "endless", "stop" };
static const char *const kCarouselEndsNames[2] = { "Endless", "Stop at the ends" };
static const char *const kCarouselShowKeys[CAROUSEL_SHOW_COUNT] = { "all", "360", "xbox", "arcade", "indie",
                                                                    "homebrew", "favourites" };
static const char *const kCarouselShowNames[CAROUSEL_SHOW_COUNT] = { "Everything", "Xbox 360", "Original Xbox",
                                                                     "Arcade", "Indie games", "Homebrew",
                                                                     "Favourites" };
static const char *const kCarouselOrderKeys[3] = { "a-z", "played", "added" };
static const char *const kCarouselOrderNames[3] = { "A to Z", "Played lately", "Added lately" };
static const char *const kCarouselMovingKeys[2] = { "row", "focus" };
static const char *const kCarouselMovingNames[2] = { "Row slides", "Focus moves" };

static void ReadCarouselChoice(const char *key, const char *const *words, int count, int *out);
static void GetSettingsShort(const char *key, char *out, size_t outSize);
static void ReadCarouselBrowsing()
{
    static const char *const onOff[] = { "off", "on" };
    g_carouselEnds = g_carouselShow = g_carouselOrder = g_carouselLimit = 0;
    int attract = 0;
    ReadCarouselChoice("carousel-ends: ", kCarouselEndsKeys, 2, &g_carouselEnds);
    ReadCarouselChoice("carousel-show: ", kCarouselShowKeys, CAROUSEL_SHOW_COUNT, &g_carouselShow);
    ReadCarouselChoice("carousel-order: ", kCarouselOrderKeys, 3, &g_carouselOrder);
    ReadCarouselChoice("carousel-attract: ", onOff, 2, &attract);
    g_carouselAttract = attract != 0;
    char limit[16];
    GetSettingsShort("carousel-limit: ", limit, sizeof(limit)); // "all", or a number
    const int most = atoi(limit);
    g_carouselLimit = most < 0 ? 0 : (most > CAROUSEL_LIMIT_MOST ? CAROUSEL_LIMIT_MOST : most);
}

static void ApplyCarouselLook()
{
    UiCarouselLook look;
    UiCarouselPreset(CarouselStyleSetting(), &look);
    static const char *const at[] = { "left", "centre", "right" };
    static const char *const name[] = { "tile", "above", "below", "hidden" };
    static const char *const onOff[] = { "off", "on" };
    static const char *const directions[] = { "across", "down" };
    ReadCarouselChoice("carousel-direction: ", directions, 2, &look.direction);
    ReadCarouselChoice("carousel-focus: ", at, 3, &look.focusAt);
    ReadCarouselPercent("carousel-place: ", &look.place);
    ReadCarouselNumber("carousel-size: ", &look.size);
    ReadCarouselNumber("carousel-focus-size: ", &look.focusSize);
    ReadCarouselPercent("carousel-align: ", &look.align);
    ReadCarouselNumber("carousel-focus-gap: ", &look.focusGap);
    ReadCarouselNumber("carousel-rotation: ", &look.rotation);
    ReadCarouselNumber("carousel-depth: ", &look.depth);
    ReadCarouselNumber("carousel-spacing: ", &look.spacing);
    ReadCarouselNumber("carousel-perspective: ", &look.perspective);
    ReadCarouselNumber("carousel-fade: ", &look.fade);
    ReadCarouselNumber("carousel-reflection: ", &look.reflection);
    look.bounce = 0.0f; // none, unless set - a preset doesn't bring one
    ReadCarouselNumber("carousel-bounce: ", &look.bounce);
    ReadCarouselNumber("carousel-corners: ", &look.corners);
    {
        // From the tile style and case banner there were before, until set.
        const int was = TileStyleSetting();
        look.art = was == UI_TILE_WIDE ? 1 : 0;
        look.spine = was == UI_TILE_BOX;
        look.banner = was == UI_TILE_SQUARE ? 1 : was == UI_TILE_BOX && CaseBannerSetting() ? 2 : 0;
        static const char *const arts[] = { "cover", "wallpaper" };
        static const char *const banners[] = { "hidden", "left", "top" };
        static const char *const onOff[] = { "off", "on" };
        int spine = look.spine ? 1 : 0;
        ReadCarouselChoice("carousel-art: ", arts, 2, &look.art);
        ReadCarouselChoice("carousel-banner: ", banners, 3, &look.banner);
        ReadCarouselChoice("carousel-spine: ", onOff, 2, &spine);
        look.spine = spine != 0;
    }
    {
        static const char *const styles[] = { "ring", "glow", "ring-and-glow", "none" };
        static const char *const colors[] = { "white", "accent" };
        static const char *const speeds[] = { "slow", "normal", "fast", "instant" };
        ReadCarouselChoice("carousel-focus-style: ", styles, 4, &look.focusStyle);
        ReadCarouselChoice("carousel-focus-colour: ", colors, 2, &look.focusColor);
        ReadCarouselChoice("carousel-scroll: ", speeds, 4, &look.scroll);
        ReadCarouselChoice("carousel-moving: ", kCarouselMovingKeys, 2, &look.moving);
    }
    int peek = look.peek ? 1 : 0, count = look.count ? 1 : 0;
    ReadCarouselChoice("carousel-peek: ", onOff, 2, &peek);
    ReadCarouselChoice("carousel-name: ", name, 4, &look.name);
    ReadCarouselChoice("carousel-count: ", onOff, 2, &count);
    look.peek = peek != 0;
    look.count = count != 0;
    UiSetCarouselLook(look);
    ReadCarouselBrowsing();
}

// Where the parts round Home go: the default layout, with any of them set
// in settings.txt over it - "home-clock: bottom-left", "home-clock: 30,100"
// (across and down, as percentages) or "home-clock: hidden".
static const char *const kHomePartKeys[UI_HOME_PART_COUNT] = { "home-profile: ", "home-pages: ", "home-clock: ",
                                                               "home-hints: ",   "home-name: ",  "home-temp: ",
                                                               "home-disc: ",    "home-downloads: ", "home-storage: ",
                                                               "home-image: " };
static const char *const kHomePartNames[UI_HOME_PART_COUNT] = { "Profile",   "Page buttons", "Clock", "Button hints",
                                                                "Game name", "Temperature",  "Disc",  "Downloads",
                                                                "Storage",   "Image" };

// Each widget's options: what a panel row says, its settings.txt key, and
// its choices - saved as the choice's words, lower case, dashes for spaces.
struct HomeOptionDef
{
    int part, opt;
    const char *label;
    const char *key;
    const char *const *choices;
    int count;
};
static const char *const kOptShown[] = { "Hidden", "Shown" };
static const char *const kOptProfileLayout[] = { "Row", "Column" };
static const char *const kOptPicture[] = { "Round", "Square" };
static const char *const kOptPageLabels[] = { "Icons", "Icons and names", "Names" };
static const char *const kOptClockDate[] = { "Hidden", "Under", "Beside" };
static const char *const kOptNameDescription[] = { "Hidden", "2 lines", "4 lines" };
static const char *const kOptNameBg[] = { "None", "Plate", "Bar" };
static const char *const kOptNameBgColor[] = { "Black", "Dark grey", "Grey", "Accent", "Green", "Blue",
                                               "Teal", "Purple", "Red", "Orange", "Yellow", "White" };
static const char *const kOptOpacity[] = { "25%", "50%", "75%", "100%" };
static const char *const kOptPad[] = { "Thin", "Medium", "Thick" };
static const char *const kOptBatteryStyle[] = { "Icon", "Percentage", "Icon and percentage" };
static const char *const kOptStorageDrives[] = { "Install drive", "All drives" };
static const char *const kOptTempStyle[] = { "Text", "Rings" };
static const char *const kOptDownloadDetails[] = { "Percent and speed", "Percent and time left", "Percent" };
static const char *const kOptPageFocus[] = { "Ring", "Pill", "Underline", "Bold text" };
static const char *const kOptSensors[] = { "CPU and GPU", "All four", "CPU" };
static const char *const kOptUnits[] = { "Celsius", "Fahrenheit" };
static const char *const kOptCover[] = { "Hidden", "Small", "Large" };
static const char *const kOptNameSize[] = { "Medium", "Large", "Huge" };
static const char *const kOptAlign[] = { "Left", "Centre", "Right" };
static const char *const kOptNameWidth[] = { "Auto", "Narrow", "Medium", "Wide", "Full" };
static const char *const kOptNameLines[] = { "Auto", "1", "2", "3" };
static const char *const kOptIdle[] = { "Hide", "Say so" };
static const char *const kOptStorageStyle[] = { "Ring", "Bar" };
static const char *const kOptImageSize[] = { "Small", "Medium", "Large" };
// The image's: two more, either end. Kept by word in settings.txt, so the
// three it had read back as before.
static const char *const kOptImageSizes[] = { "Extra small", "Small", "Medium", "Large", "Extra large" };
static const char *const kOptImageMotion[] = { "None", "Float", "Sway", "Spin" };
static const char *const kOptPulse[] = { "Off", "Rings", "Glow" };
static const char *const kOptRingSeconds[] = { "1 s", "2 s", "3 s", "4 s", "5 s", "6 s" };
static const char *const kOptRingCount[] = { "1", "2", "3", "4", "5", "6", "7", "8",
                                             "9", "10", "11", "12", "13", "14", "15", "16" };
static const char *const kOptRingSpacing[] = { "Even", "Random" };
static const char *const kOptRingSize[] = { "Small", "Medium", "Large", "Huge" };
// The screen's art choices: the theme's first, then each style - in
// BUTTON_STYLE_* order for the buttons.
static const char *const kArtButtons[] = { "Theme", "Jewel", "Flat", "Original Xbox", "Custom" };
// The buttons drawn from settings (ButtonDesign.h): settings.txt's words and
// Edit Home's names.
static const char *const kBtnShapeKeys[UI_BTN_SHAPE_COUNT] = { "circle", "rounded", "square", "diamond", "oval" };
static const char *const kBtnShapeNames[UI_BTN_SHAPE_COUNT] = { "Circle", "Rounded", "Square", "Diamond", "Oval" };
static const char *const kBtnColourKeys[UI_BTN_COLOURS_COUNT] = { "classic", "accent", "one", "own" };
static const char *const kBtnColourNames[UI_BTN_COLOURS_COUNT] = { "Classic", "Accent colour", "One colour", "A colour each" };
static const char *const kBtnFillKeys[UI_BTN_FILL_COUNT] = { "solid", "gradient", "glossy", "outline" };
static const char *const kBtnFillNames[UI_BTN_FILL_COUNT] = { "Solid", "Gradient", "Glossy", "Outline" };
static const char *const kBtnBorderKeys[3] = { "none", "thin", "thick" };
static const char *const kBtnBorderNames[3] = { "None", "Thin", "Thick" };
static const char *const kBtnBorderColourKeys[UI_BTN_BORDER_COLOUR_COUNT] = { "darker", "white", "black", "letter" };
static const char *const kBtnBorderColourNames[UI_BTN_BORDER_COLOUR_COUNT] = { "Darker", "White", "Black", "Letter's" };
static const char *const kBtnLetterKeys[UI_BTN_LETTER_COUNT] = { "white", "dark", "black", "colour" };
static const char *const kBtnLetterNames[UI_BTN_LETTER_COUNT] = { "White", "Dark", "Black", "Button's colour" };
static const char *const kBtnEffectKeys[UI_BTN_EFFECT_COUNT] = { "none", "shadow", "glow" };
static const char *const kBtnEffectNames[UI_BTN_EFFECT_COUNT] = { "None", "Shadow", "Glow" };
static const char *const kBtnOthersKeys[2] = { "grey", "colour" };
static const char *const kBtnOthersNames[2] = { "Grey", "Coloured" };

static bool SetSettingsValue(const char *key, const char *value);

// The buttons' design from settings.txt: home-button-* keys, any left out
// as the default's.
static void ReadButtonDesign(UiButtonDesign *d)
{
    UiButtonDesignDefault(d);
    ReadCarouselChoice("home-button-shape: ", kBtnShapeKeys, UI_BTN_SHAPE_COUNT, &d->shape);
    ReadCarouselChoice("home-button-colours: ", kBtnColourKeys, UI_BTN_COLOURS_COUNT, &d->colours);
    ReadCarouselChoice("home-button-fill: ", kBtnFillKeys, UI_BTN_FILL_COUNT, &d->fill);
    ReadCarouselChoice("home-button-border: ", kBtnBorderKeys, 3, &d->border);
    ReadCarouselChoice("home-button-border-colour: ", kBtnBorderColourKeys, UI_BTN_BORDER_COLOUR_COUNT,
                       &d->borderColour);
    ReadCarouselChoice("home-button-letter: ", kBtnLetterKeys, UI_BTN_LETTER_COUNT, &d->letter);
    ReadCarouselChoice("home-button-effect: ", kBtnEffectKeys, UI_BTN_EFFECT_COUNT, &d->effect);
    ReadCarouselChoice("home-button-others: ", kBtnOthersKeys, 2, &d->shoulders);
    char text[48];
    float v[4];
    GetSettingsShort("home-button-colour: ", text, sizeof(text));
    if (sscanf(text, "%f,%f,%f", &v[0], &v[1], &v[2]) == 3)
        memcpy(d->one, v, sizeof(d->one));
    GetSettingsShort("home-button-hues: ", text, sizeof(text));
    if (sscanf(text, "%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3]) == 4)
        memcpy(d->own, v, sizeof(d->own));
}

// And back: every key, or with NULL none (another kind of buttons).
static bool SaveButtonDesign(const UiButtonDesign *d)
{
    bool ok = true;
    char one[48] = "", hues[48] = "";
    if (d != NULL)
    {
        _snprintf(one, sizeof(one), "%d,%d,%d", (int)(d->one[0] + 0.5f), (int)(d->one[1] + 0.5f),
                  (int)(d->one[2] + 0.5f));
        _snprintf(hues, sizeof(hues), "%d,%d,%d,%d", (int)(d->own[0] + 0.5f), (int)(d->own[1] + 0.5f),
                  (int)(d->own[2] + 0.5f), (int)(d->own[3] + 0.5f));
    }
    ok = SetSettingsValue("home-button-shape: ", d != NULL ? kBtnShapeKeys[d->shape] : "") && ok;
    ok = SetSettingsValue("home-button-colours: ", d != NULL ? kBtnColourKeys[d->colours] : "") && ok;
    ok = SetSettingsValue("home-button-colour: ", one) && ok;
    ok = SetSettingsValue("home-button-hues: ", hues) && ok;
    ok = SetSettingsValue("home-button-fill: ", d != NULL ? kBtnFillKeys[d->fill] : "") && ok;
    ok = SetSettingsValue("home-button-border: ", d != NULL ? kBtnBorderKeys[d->border] : "") && ok;
    ok = SetSettingsValue("home-button-border-colour: ", d != NULL ? kBtnBorderColourKeys[d->borderColour] : "") && ok;
    ok = SetSettingsValue("home-button-letter: ", d != NULL ? kBtnLetterKeys[d->letter] : "") && ok;
    ok = SetSettingsValue("home-button-effect: ", d != NULL ? kBtnEffectKeys[d->effect] : "") && ok;
    ok = SetSettingsValue("home-button-others: ", d != NULL ? kBtnOthersKeys[d->shoulders] : "") && ok;
    return ok;
}
static const char *const kArtIcons[] = { "Theme", "Outline", "Filled", "Original Xbox" };
static const char *const kArtSounds[] = { "Theme", "Soft", "Click", "Classic" };
static const char *const kArtFloor[] = { "Off", "Grey", "Dark", "Theme" };
// The Gradient background's, in settings.txt and in Edit Home.
static const char *const kGradientShapeKeys[UI_GRADIENT_SHAPE_COUNT] = { "linear", "radial" };
static const char *const kGradientShapeNames[UI_GRADIENT_SHAPE_COUNT] = { "Straight", "Round" };
static const char *const kGradientMotionKeys[UI_GRADIENT_MOTION_COUNT] = { "still", "flow", "turn", "breathe" };
static const char *const kGradientMotionNames[UI_GRADIENT_MOTION_COUNT] = { "Still", "Flow", "Turn", "Breathe" };
static const char *const kParticleStyleKeys[UI_PARTICLES_STYLE_COUNT] = { "specks", "bokeh", "rings" };
static const char *const kParticleStyleNames[UI_PARTICLES_STYLE_COUNT] = { "Specks", "Bokeh", "Rings" };
static const char *const kParticleColorKeys[2] = { "white", "accent" };
static const char *const kParticleColorNames[2] = { "White", "Accent" };
// Tiles: what an icon tile opens, and the words settings.txt keeps them by.
enum TileAction
{
    TILE_GO_EDIT_HOME,
    TILE_GO_GAMES,
    TILE_GO_FAVOURITES,
    TILE_GO_APPS,
    TILE_GO_HOMEBREW,
    TILE_GO_EMULATORS,
    TILE_GO_STORE,
    TILE_GO_QUEUE,
    TILE_GO_SETTINGS,
    TILE_GO_STORAGE,
    TILE_GO_THEMES,
    TILE_GO_WALLPAPERS,
    TILE_GO_TRAY,     // the disc tray out or in
    TILE_GO_SYSTEM,   // the System panel
    TILE_GO_SIGN_IN,  // the Guide's sign-in: switch profiles, sign out
    TILE_GO_RESTART,  // asked first
    TILE_GO_TURN_OFF, // asked first
    TILE_GO_COUNT
};
struct TileActionDef
{
    const char *key;
    const char *name;
    int icon;
};
static const TileActionDef kTileActions[TILE_GO_COUNT] = {
    { "edit-home", "Customize home", UI_NAVICON_HOME },   { "games", "Games", UI_NAVICON_LIBRARY },
    { "favourites", "Favourites", UI_NAVICON_STAR },       { "apps", "Apps", UI_NAVICON_APPS },
    { "homebrew", "Homebrew", UI_NAVICON_HOMEBREW },       { "emulators", "Emulators", UI_NAVICON_EMULATORS },
    { "store", "Store", UI_NAVICON_STORE },                { "queue", "Queue", UI_NAVICON_QUEUE },
    { "settings", "Settings", UI_NAVICON_SETTINGS },       { "storage", "Storage", UI_NAVICON_DRIVE },
    { "themes", "Themes", UI_NAVICON_STAR },               { "wallpapers", "Wallpapers", UI_NAVICON_FILE },
    { "tray", "Disc tray", UI_NAVICON_DISC },              { "system", "System", UI_NAVICON_SETTINGS },
    { "sign-in", "Switch profile", UI_NAVICON_CHECK },     { "restart", "Restart", UI_NAVICON_HOME },
    { "turn-off", "Turn off", UI_NAVICON_HOME },
};
static const char *const kTileLookKeys[UI_TILE_LOOK_COUNT] = { "metro", "series" };
static const char *const kTileLookNames[UI_TILE_LOOK_COUNT] = { "Square", "Rounded" };
static const char *const kTileShapeKeys[UI_TILE_SHAPE_COUNT] = { "1x1", "4x3", "16x9" };
static const char *const kTileShapeNames[UI_TILE_SHAPE_COUNT] = { "Square (1:1)", "4:3", "Wide (16:9)" };
static const char *const kTileKindKeys[UI_TILE_KIND_COUNT] = { "game", "favourites", "recent", "action", "picture" };
static const char *const kTileKindNames[UI_TILE_KIND_COUNT] = { "A game", "Favourites", "Recently played",
                                                                 "Icon and action", "A picture" };
static const char *const kTileNameKeys[UI_TILE_NAME_COUNT] = { "style", "always", "focused", "never", "under" };
static const char *const kTileNameNames[UI_TILE_NAME_COUNT] = { "On the tile", "On the tile", "Under it, when focused",
                                                                "Never", "Under it" };
static const char *const kTileFillKeys[4] = { "25", "50", "75", "100" };
static const char *const kTileColorKeys[UI_TILE_COLOR_COUNT] = { "accent", "dark",   "green", "blue",  "teal",
                                                                  "purple", "red",    "orange", "grey" };
static const char *const kTileColorNames[UI_TILE_COLOR_COUNT] = { "Accent", "Dark",   "Green",  "Blue", "Teal",
                                                                   "Purple", "Red",    "Orange", "Grey" };
static const char *const kTileIconKeys[UI_NAVICON_COUNT] = { "games", "apps", "homebrew", "emulators", "store",
                                                           "queue", "settings", "drive", "usb", "folder", "check",
                                                           "keyboard", "file", "disc", "copy", "move", "trash",
                                                           "star", "home" };
static const char *const kTileIconNames[UI_NAVICON_COUNT] = { "Games", "Apps", "Homebrew", "Emulators", "Store",
                                                            "Queue", "Settings", "Drive", "USB", "Folder", "Check",
                                                            "Keyboard", "File", "Disc", "Copy", "Move", "Trash",
                                                            "Star", "Home" };

static int TileWord(const char *word, const char *const *keys, int count, int fallback)
{
    for (int i = 0; i < count; ++i)
        if (_stricmp(word, keys[i]) == 0)
            return i;
    return fallback;
}

// A tile as settings.txt keeps it, one line: "look=series shape=1x1 rows=4
// at=2,10 shows=action action=edit-home color=accent icon=home label=...",
// label last, as it may have spaces. "" for none.
static void ParseTile(const char *text, UiHomeTile *tile)
{
    memset(tile, 0, sizeof(*tile));
    if (text[0] == '\0')
        return;
    tile->used = true;
    tile->look = UI_TILE_LOOK_SERIES;
    tile->across = 0;
    tile->kind = UI_TILE_KIND_ACTION;
    int oldRows = 4;
    tile->icon = -1;
    tile->fill = 3;
    const char *p = text;
    while (*p != '\0')
    {
        while (*p == ' ')
            ++p;
        if (strncmp(p, "label=", 6) == 0)
        {
            _snprintf(tile->label, sizeof(tile->label), "%s", p + 6);
            tile->label[sizeof(tile->label) - 1] = '\0';
            break;
        }
        if (strncmp(p, "picture=", 8) == 0)
        {
            // It may have spaces: to the label, or the line's end.
            p += 8;
            const char *end = strstr(p, " label=");
            const size_t len = end != NULL ? (size_t)(end - p) : strlen(p);
            const size_t keep = len < sizeof(tile->picture) - 1 ? len : sizeof(tile->picture) - 1;
            memcpy(tile->picture, p, keep);
            tile->picture[keep] = '\0';
            p += len;
            continue;
        }
        char word[64];
        int n = 0;
        while (p[n] != '\0' && p[n] != ' ' && n < (int)sizeof(word) - 1)
        {
            word[n] = p[n];
            ++n;
        }
        word[n] = '\0';
        p += n;
        char *eq = strchr(word, '=');
        if (eq == NULL)
            continue;
        *eq = '\0';
        const char *v = eq + 1;
        if (strcmp(word, "look") == 0)
            tile->look = TileWord(v, kTileLookKeys, UI_TILE_LOOK_COUNT, UI_TILE_LOOK_SERIES);
        else if (strcmp(word, "shape") == 0)
            tile->shape = TileWord(v, kTileShapeKeys, UI_TILE_SHAPE_COUNT, UI_TILE_SHAPE_1_1);
        else if (strcmp(word, "rows") == 0)
            oldRows = atoi(v); // from before the grid
        else if (strcmp(word, "across") == 0)
            tile->across = atoi(v);
        else if (strcmp(word, "at") == 0)
            sscanf(v, "%d,%d", &tile->col, &tile->row);
        else if (strcmp(word, "shows") == 0)
            tile->kind = TileWord(v, kTileKindKeys, UI_TILE_KIND_COUNT, UI_TILE_KIND_ACTION);
        else if (strcmp(word, "game") == 0)
            tile->titleId = strtoul(v, NULL, 16);
        else if (strcmp(word, "recent") == 0)
            tile->recent = atoi(v) - 1;
        else if (strcmp(word, "action") == 0)
        {
            tile->action = 0;
            for (int i = 0; i < TILE_GO_COUNT; ++i)
                if (_stricmp(v, kTileActions[i].key) == 0)
                    tile->action = i;
        }
        else if (strcmp(word, "color") == 0)
            tile->color = TileWord(v, kTileColorKeys, UI_TILE_COLOR_COUNT, UI_TILE_COLOR_ACCENT);
        else if (strcmp(word, "icon") == 0)
            tile->icon = TileWord(v, kTileIconKeys, UI_NAVICON_COUNT, -1);
        else if (strcmp(word, "name") == 0)
            tile->nameMode = TileWord(v, kTileNameKeys, UI_TILE_NAME_COUNT, UI_TILE_NAME_STYLE);
        else if (strcmp(word, "live") == 0)
            tile->live = _stricmp(v, "on") == 0;
        else if (strcmp(word, "fill") == 0)
            tile->fill = TileWord(v, kTileFillKeys, 4, 3);
    }
    if (tile->recent < 0)
        tile->recent = 0;
    // From before the name had a place of its own: where the look put it -
    // the 360's on every tile, the Series's on an icon's, under a game's when
    // it's focused.
    if (tile->nameMode == UI_TILE_NAME_STYLE)
        tile->nameMode = (tile->look == UI_TILE_LOOK_METRO || tile->kind == UI_TILE_KIND_ACTION ||
                          tile->kind == UI_TILE_KIND_PICTURE)
                             ? UI_TILE_NAME_ALWAYS
                             : UI_TILE_NAME_FOCUSED;
    if (tile->across <= 0)
        tile->oldRows = oldRows > 0 ? oldRows : 4; // placed on the old grid: the UI converts it
}

static void FormatTile(const UiHomeTile &tile, char *out, size_t size)
{
    if (!tile.used)
    {
        out[0] = '\0';
        return;
    }
    _snprintf(out, size,
              "look=%s shape=%s across=%d at=%d,%d shows=%s game=%08lX recent=%d action=%s color=%s icon=%s name=%s "
              "live=%s fill=%s%s%s%s%s",
              kTileLookKeys[tile.look], kTileShapeKeys[tile.shape], tile.across, tile.col, tile.row,
              kTileKindKeys[tile.kind], tile.titleId, tile.recent + 1, kTileActions[tile.action].key,
              kTileColorKeys[tile.color], tile.icon >= 0 ? kTileIconKeys[tile.icon] : "default",
              kTileNameKeys[tile.nameMode < 0 || tile.nameMode >= UI_TILE_NAME_COUNT ? 0 : tile.nameMode],
              tile.live ? "on" : "off", kTileFillKeys[tile.fill < 0 || tile.fill > 3 ? 3 : tile.fill],
              tile.picture[0] != '\0' ? " picture=" : "", tile.picture,
              tile.label[0] != '\0' ? " label=" : "", tile.label);
    out[size - 1] = '\0';
}

static const char *TileKey(int i)
{
    static char key[24];
    _snprintf(key, sizeof(key), "home-tile-%d: ", i + 1);
    key[sizeof(key) - 1] = '\0';
    return key;
}

static const char *const kGradientColorKeys[3] = { "home-gradient-1: ", "home-gradient-2: ", "home-gradient-3: " };
static const HomeOptionDef kHomeOptions[] = {
    { UI_HOME_PART_PROFILE, UI_OPT_PROFILE_LAYOUT, "Layout", "home-profile-layout: ", kOptProfileLayout, 2 },
    { UI_HOME_PART_PROFILE, UI_OPT_PROFILE_PICTURE, "Picture", "home-profile-picture: ", kOptPicture, 2 },
    { UI_HOME_PART_PROFILE, UI_OPT_PROFILE_NAME, "Gamertag", "home-profile-gamertag: ", kOptShown, 2 },
    { UI_HOME_PART_PROFILE, UI_OPT_PROFILE_SCORE, "Gamerscore", "home-profile-gamerscore: ", kOptShown, 2 },
    { UI_HOME_PART_PROFILE, UI_OPT_PROFILE_ALIGN, "Alignment", "home-profile-align: ", kOptAlign, 3 },
    { UI_HOME_PART_PROFILE, UI_OPT_PROFILE_SIZE, "Size", "home-profile-size: ", kOptImageSize, 3 },
    { UI_HOME_PART_PROFILE, UI_OPT_PROFILE_ACHIEVEMENTS, "Achievements", "home-profile-achievements: ", kOptShown, 2 },
    { UI_HOME_PART_PROFILE, UI_OPT_PROFILE_GAMES, "Games played", "home-profile-games: ", kOptShown, 2 },
    { UI_HOME_PART_PAGES, UI_OPT_PAGES_LABELS, "Buttons", "home-pages-buttons: ", kOptPageLabels, 3 },
    { UI_HOME_PART_PAGES, UI_OPT_PAGES_FOCUS, "Focused button", "home-pages-focus: ", kOptPageFocus, 4 },
    { UI_HOME_PART_PAGES, UI_OPT_PAGES_LAYOUT, "Layout", "home-pages-layout: ", kOptProfileLayout, 2 },
    { UI_HOME_PART_PAGES, UI_OPT_PAGES_SIZE, "Size", "home-pages-size: ", kOptImageSize, 3 },
    { UI_HOME_PART_PAGES, UI_OPT_PAGES_PLATE, "Background", "home-pages-background: ", kOptShown, 2 },
    { UI_HOME_PART_PAGES, UI_OPT_PAGES_SHOW_GAMES, "Games + Apps", "home-pages-games: ", kOptShown, 2 },
    { UI_HOME_PART_PAGES, UI_OPT_PAGES_SHOW_FAVOURITES, "Favourites", "home-pages-favourites: ", kOptShown, 2 },
    { UI_HOME_PART_PAGES, UI_OPT_PAGES_SHOW_APPS, "Apps", "home-pages-apps: ", kOptShown, 2 },
    { UI_HOME_PART_PAGES, UI_OPT_PAGES_SHOW_HOMEBREW, "Homebrew", "home-pages-homebrew: ", kOptShown, 2 },
    { UI_HOME_PART_PAGES, UI_OPT_PAGES_SHOW_EMULATORS, "Emulators", "home-pages-emulators: ", kOptShown, 2 },
    { UI_HOME_PART_PAGES, UI_OPT_PAGES_SHOW_STORE, "Store", "home-pages-store: ", kOptShown, 2 },
    { UI_HOME_PART_PAGES, UI_OPT_PAGES_SHOW_QUEUE, "Queue", "home-pages-queue: ", kOptShown, 2 },
    { UI_HOME_PART_PAGES, UI_OPT_PAGES_SHOW_STORAGE, "Storage", "home-pages-storage: ", kOptShown, 2 },
    { UI_HOME_PART_PAGES, UI_OPT_PAGES_SHOW_THEMES, "Themes", "home-pages-themes: ", kOptShown, 2 },
    { UI_HOME_PART_PAGES, UI_OPT_PAGES_SHOW_WALLPAPERS, "Wallpapers", "home-pages-wallpapers: ", kOptShown, 2 },
    { UI_HOME_PART_PAGES, UI_OPT_PAGES_SHOW_SETTINGS, "Settings", "home-pages-settings: ", kOptShown, 2 },
    { UI_HOME_PART_CLOCK, UI_OPT_CLOCK_HELPER, "PC helper icon", "home-clock-helper: ", kOptShown, 2 },
    { UI_HOME_PART_CLOCK, UI_OPT_CLOCK_BATTERY, "Controller battery", "home-clock-battery: ", kOptShown, 2 },
    { UI_HOME_PART_CLOCK, UI_OPT_CLOCK_BATTERY_STYLE, "Battery as", "home-clock-battery-style: ", kOptBatteryStyle, 3 },
    { UI_HOME_PART_CLOCK, UI_OPT_CLOCK_NETWORK, "Network", "home-clock-network: ", kOptShown, 2 },
    { UI_HOME_PART_CLOCK, UI_OPT_CLOCK_DATE, "Date", "home-clock-date: ", kOptClockDate, 3 },
    { UI_HOME_PART_CLOCK, UI_OPT_CLOCK_SIZE, "Size", "home-clock-size: ", kOptImageSize, 3 },
    { UI_HOME_PART_CLOCK, UI_OPT_CLOCK_ALIGN, "Alignment", "home-clock-align: ", kOptAlign, 3 },
    { UI_HOME_PART_CLOCK, UI_OPT_CLOCK_PLATE, "Background", "home-clock-background: ", kOptShown, 2 },
    { UI_HOME_PART_HINTS, UI_OPT_HINTS_AB, "A and B", "home-hints-ab: ", kOptShown, 2 },
    { UI_HOME_PART_HINTS, UI_OPT_HINTS_PLATE, "Background", "home-hints-background: ", kOptShown, 2 },
    { UI_HOME_PART_HINTS, UI_OPT_HINTS_SIZE, "Size", "home-hints-size: ", kOptImageSize, 3 },
    { UI_HOME_PART_HINTS, UI_OPT_HINTS_LABELS, "Labels", "home-hints-labels: ", kOptShown, 2 },
    { UI_HOME_PART_HINTS, UI_OPT_HINTS_IDLE, "Hide when idle", "home-hints-idle: ", kOptShown, 2 },
    { UI_HOME_PART_HINTS, UI_OPT_HINTS_SYSTEM, "System and Edit Home", "home-hints-system: ", kOptShown, 2 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_NAME, "Game name", "home-name-name: ", kOptShown, 2 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_COUNT, "Count", "home-name-count: ", kOptShown, 2 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_COVER, "Cover", "home-name-cover: ", kOptCover, 3 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_SIZE, "Name size", "home-name-size: ", kOptNameSize, 3 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_ALIGN, "Alignment", "home-name-align: ", kOptAlign, 3 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_WIDTH, "Width", "home-name-width: ", kOptNameWidth, 5 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_LINES, "Lines", "home-name-lines: ", kOptNameLines, 4 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_GENRE, "Genre", "home-name-genre: ", kOptShown, 2 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_YEAR, "Year", "home-name-year: ", kOptShown, 2 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_RATING, "Rating", "home-name-rating: ", kOptShown, 2 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_ACHIEVEMENTS, "Achievements", "home-name-achievements: ", kOptShown, 2 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_SIZE_ON_DRIVE, "Size", "home-name-size-on-drive: ", kOptShown, 2 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_PLAYED, "Last played", "home-name-played: ", kOptShown, 2 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_PLATFORM, "Platform", "home-name-platform: ", kOptShown, 2 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_LOGO, "Logo for the name", "home-name-logo: ", kOptShown, 2 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_DESCRIPTION, "Description", "home-name-description: ", kOptNameDescription, 3 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_FADE, "Fade on change", "home-name-fade: ", kOptShown, 2 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_BG, "Background", "home-name-background: ", kOptNameBg, 3 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_BG_COLOR, "Background colour", "home-name-background-colour: ", kOptNameBgColor, 12 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_BG_OPACITY, "Background opacity", "home-name-background-opacity: ", kOptOpacity, 4 },
    { UI_HOME_PART_NAME, UI_OPT_NAME_BG_PAD, "Padding", "home-name-padding: ", kOptPad, 3 },
    { UI_HOME_PART_DOWNLOAD, UI_OPT_DOWNLOAD_BAR, "Progress bar", "home-downloads-bar: ", kOptShown, 2 },
    { UI_HOME_PART_DOWNLOAD, UI_OPT_DOWNLOAD_IDLE, "When idle", "home-downloads-idle: ", kOptIdle, 2 },
    { UI_HOME_PART_DOWNLOAD, UI_OPT_DOWNLOAD_DETAILS, "Details", "home-downloads-details: ", kOptDownloadDetails, 3 },
    { UI_HOME_PART_DOWNLOAD, UI_OPT_DOWNLOAD_COVER, "Game's cover", "home-downloads-cover: ", kOptShown, 2 },
    { UI_HOME_PART_DOWNLOAD, UI_OPT_DOWNLOAD_MORE, "How many more", "home-downloads-more: ", kOptShown, 2 },
    { UI_HOME_PART_DOWNLOAD, UI_OPT_DOWNLOAD_SIZE, "Size", "home-downloads-size: ", kOptImageSize, 3 },
    { UI_HOME_PART_DOWNLOAD, UI_OPT_DOWNLOAD_PLATE, "Background", "home-downloads-background: ", kOptShown, 2 },
    { UI_HOME_PART_STORAGE, UI_OPT_STORAGE_STYLE, "Style", "home-storage-style: ", kOptStorageStyle, 2 },
    { UI_HOME_PART_STORAGE, UI_OPT_STORAGE_NAME, "Drive name", "home-storage-name: ", kOptShown, 2 },
    { UI_HOME_PART_STORAGE, UI_OPT_STORAGE_TOTAL, "Drive size", "home-storage-total: ", kOptShown, 2 },
    { UI_HOME_PART_STORAGE, UI_OPT_STORAGE_DRIVES, "Drives", "home-storage-drives: ", kOptStorageDrives, 2 },
    { UI_HOME_PART_STORAGE, UI_OPT_STORAGE_PERCENT, "Percentage", "home-storage-percent: ", kOptShown, 2 },
    { UI_HOME_PART_STORAGE, UI_OPT_STORAGE_HEAT, "Colour by fullness", "home-storage-heat: ", kOptShown, 2 },
    { UI_HOME_PART_STORAGE, UI_OPT_STORAGE_SIZE, "Size", "home-storage-size: ", kOptImageSize, 3 },
    { UI_HOME_PART_STORAGE, UI_OPT_STORAGE_PLATE, "Background", "home-storage-background: ", kOptShown, 2 },
    { UI_HOME_PART_IMAGE, UI_OPT_IMAGE_SIZE, "Size", "home-image-size: ", kOptImageSizes, 5 },
    { UI_HOME_PART_IMAGE, UI_OPT_IMAGE_OPACITY, "Opacity", "home-image-opacity: ", kOptOpacity, 4 },
    { UI_HOME_PART_IMAGE, UI_OPT_IMAGE_MOTION, "Motion", "home-image-motion: ", kOptImageMotion, 4 },
    { UI_HOME_PART_IMAGE, UI_OPT_IMAGE_PULSE, "Pulse", "home-image-pulse: ", kOptPulse, 3 },
    { UI_HOME_PART_IMAGE, UI_OPT_RING_DURATION, "Ring duration", "home-image-ring-duration: ", kOptRingSeconds, 6 },
    { UI_HOME_PART_IMAGE, UI_OPT_RING_COUNT, "Rings", "home-image-rings: ", kOptRingCount, 16 },
    { UI_HOME_PART_IMAGE, UI_OPT_RING_SIZE, "Ring size", "home-image-ring-size: ", kOptRingSize, 4 },
    { UI_HOME_PART_IMAGE, UI_OPT_RING_SPACING, "Spacing", "home-image-ring-spacing: ", kOptRingSpacing, 2 },
    { UI_HOME_PART_TEMP, UI_OPT_TEMP_SENSORS, "Show", "home-temp-show: ", kOptSensors, 3 },
    { UI_HOME_PART_TEMP, UI_OPT_TEMP_UNITS, "Units", "home-temp-units: ", kOptUnits, 2 },
    { UI_HOME_PART_TEMP, UI_OPT_TEMP_HEAT, "Colour by heat", "home-temp-heat: ", kOptShown, 2 },
    { UI_HOME_PART_TEMP, UI_OPT_TEMP_STYLE, "Style", "home-temp-style: ", kOptTempStyle, 2 },
    { UI_HOME_PART_TEMP, UI_OPT_TEMP_LAYOUT, "Layout", "home-temp-layout: ", kOptProfileLayout, 2 },
    { UI_HOME_PART_TEMP, UI_OPT_TEMP_SIZE, "Size", "home-temp-size: ", kOptImageSize, 3 },
    { UI_HOME_PART_TEMP, UI_OPT_TEMP_PLATE, "Background", "home-temp-background: ", kOptShown, 2 },
    { UI_HOME_PART_DISC, UI_OPT_DISC_NAME, "Disc name", "home-disc-name: ", kOptShown, 2 },
    { UI_HOME_PART_DISC, UI_OPT_DISC_COVER, "Game's cover", "home-disc-cover: ", kOptShown, 2 },
    { UI_HOME_PART_DISC, UI_OPT_DISC_IDLE, "With no disc", "home-disc-idle: ", kOptIdle, 2 },
    { UI_HOME_PART_DISC, UI_OPT_DISC_PROGRESS, "Install progress", "home-disc-progress: ", kOptShown, 2 },
    { UI_HOME_PART_DISC, UI_OPT_DISC_SIZE, "Size", "home-disc-size: ", kOptImageSize, 3 },
    { UI_HOME_PART_DISC, UI_OPT_DISC_PLATE, "Background", "home-disc-background: ", kOptShown, 2 },
};
#define HOME_OPTION_COUNT ((int)(sizeof(kHomeOptions) / sizeof(kHomeOptions[0])))

// Whether a widget's option applies to how its others are set: the rings'
// only when the picture pulses with rings, the name's size and lines only
// when the name is shown.
static bool HomeOptionApplies(int opt, const UiHomeLayout &lay)
{
    switch (opt)
    {
    case UI_OPT_RING_DURATION:
    case UI_OPT_RING_COUNT:
    case UI_OPT_RING_SIZE:
    case UI_OPT_RING_SPACING:
        return lay.opt[UI_OPT_IMAGE_PULSE] == 1;
    case UI_OPT_NAME_SIZE:
    case UI_OPT_NAME_LINES:
        return lay.opt[UI_OPT_NAME_NAME] != 0;
    case UI_OPT_STORAGE_PERCENT:
        return lay.opt[UI_OPT_STORAGE_STYLE] == 0; // a ring's
    case UI_OPT_CLOCK_BATTERY_STYLE:
        return lay.opt[UI_OPT_CLOCK_BATTERY] != 0;
    case UI_OPT_NAME_BG_COLOR:
    case UI_OPT_NAME_BG_OPACITY:
    case UI_OPT_NAME_BG_PAD:
        return lay.opt[UI_OPT_NAME_BG] != 0;
    default:
        return true;
    }
}

// The options Edit Home shows for a widget, as indexes into kHomeOptions:
// those that apply now.
static int HomeOptionsFor(int part, int *list)
{
    UiHomeLayout lay;
    UiGetHomeLayout(&lay);
    int n = 0;
    for (int i = 0; i < HOME_OPTION_COUNT; ++i)
        if (kHomeOptions[i].part == part && HomeOptionApplies(kHomeOptions[i].opt, lay))
            list[n++] = i;
    return n;
}

// A choice as settings.txt has it: "Icons and names" is "icons-and-names".
static void HomeOptionWord(const char *choice, char *out, size_t size)
{
    size_t i = 0;
    for (; choice[i] != '\0' && i + 1 < size; ++i)
    {
        const char ch = choice[i];
        out[i] = ch == ' ' ? '-' : (char)tolower((unsigned char)ch);
    }
    out[i] = '\0';
}
static const char *const kHomeSnapKeys[UI_HOME_SNAPS] = { "top-left",    "top-centre", "top-right",
                                                          "middle-left", "centre",     "middle-right",
                                                          "bottom-left", "bottom-centre", "bottom-right" };
static const char *const kHomeSnapNames[UI_HOME_SNAPS] = { "Top left",    "Top centre", "Top right",
                                                           "Middle left", "Centre",     "Middle right",
                                                           "Bottom left", "Bottom centre", "Bottom right" };

// A part's place in words, as settings.txt has it.
static void HomePlaceKey(const UiHomeLayout &lay, int part, char *out, size_t size)
{
    const int snap = UiHomeSnapAt(lay.x[part], lay.y[part]);
    if (lay.hidden[part])
        _snprintf(out, size, "hidden");
    else if (snap >= 0)
        _snprintf(out, size, "%s", kHomeSnapKeys[snap]);
    else
        _snprintf(out, size, "%d,%d", (int)floorf(lay.x[part] + 0.5f), (int)floorf(lay.y[part] + 0.5f));
    out[size - 1] = '\0';
}

static void ApplyHomeLayout()
{
    UiHomeLayout lay;
    UiHomeLayoutDefault(&lay);
    static const char *const onOff[] = { "off", "on" };
    for (int i = 0; i < UI_HOME_PART_COUNT; ++i)
    {
        char text[32];
        GetSettingsShort(kHomePartKeys[i], text, sizeof(text));
        if (text[0] == '\0')
            continue;
        float x, y;
        int snap = -1;
        for (int k = 0; k < UI_HOME_SNAPS; ++k)
            if (_stricmp(text, kHomeSnapKeys[k]) == 0)
                snap = k;
        // A place saved is a widget shown - the newer ones start hidden.
        if (_stricmp(text, "hidden") == 0)
            lay.hidden[i] = true;
        else if (snap >= 0)
        {
            UiHomeSnap(snap, &lay.x[i], &lay.y[i]);
            lay.hidden[i] = false;
        }
        else if (sscanf(text, "%f,%f", &x, &y) == 2)
        {
            lay.x[i] = x;
            lay.y[i] = y;
            lay.hidden[i] = false;
        }
    }
    ReadCarouselNumber("home-pad-side: ", &lay.padSide);
    ReadCarouselNumber("home-pad-edge: ", &lay.padEdge);
    {
        char text[16];
        GetSettingsShort("home-margin-side: ", text, sizeof(text));
        lay.marginCols = text[0] != '\0' ? atoi(text) : -1;
        GetSettingsShort("home-margin-edge: ", text, sizeof(text));
        lay.marginRows = text[0] != '\0' ? atoi(text) : -1;
    }
    GetSettingsShort("home-image-file: ", lay.image, sizeof(lay.image));
    {
        static const char *const buttons[] = { "theme", "jewel", "flat", "original-xbox", "design" };
        static const char *const icons[] = { "theme", "outline", "filled", "original-xbox" };
        static const char *const sounds[] = { "theme", "soft", "click", "classic" };
        ReadCarouselChoice("home-buttons: ", buttons, 5, &lay.buttons);
        ReadCarouselChoice("home-icons: ", icons, 4, &lay.icons);
        ReadCarouselChoice("home-sounds: ", sounds, 4, &lay.sounds);
        // Or files of your own: a word that isn't one of the three is a PNG
        // in Buttons or Icons, or a folder in Sounds.
        ReadArtFile("home-buttons: ", buttons, lay.buttonsFile, sizeof(lay.buttonsFile), 5);
        ReadButtonDesign(&lay.buttonDesign);
        ReadArtFile("home-icons: ", icons, lay.iconsFile, sizeof(lay.iconsFile));
        ReadArtFile("home-sounds: ", sounds, lay.soundsFolder, sizeof(lay.soundsFolder));
        static const char *const floors[] = { "off", "grey", "dark", "theme" };
        ReadCarouselChoice("home-floor: ", floors, 4, &lay.floor);
        ReadCarouselNumber("home-floor-height: ", &lay.floorHeight);
        ReadCarouselNumber("home-dim: ", &lay.dim);
        ReadCarouselChoice("home-gradient: ", kGradientShapeKeys, UI_GRADIENT_SHAPE_COUNT, &lay.gradShape);
        ReadCarouselNumber("home-gradient-angle: ", &lay.gradAngle);
        float stops = 0.0f;
        ReadCarouselNumber("home-gradient-colours: ", &stops);
        if (stops == 2.0f || stops == 3.0f)
            lay.gradStops = (int)stops;
        for (int i = 0; i < 3; ++i)
        {
            char text[32];
            float hsv[3];
            GetSettingsShort(kGradientColorKeys[i], text, sizeof(text));
            if (sscanf(text, "%f,%f,%f", &hsv[0], &hsv[1], &hsv[2]) == 3)
                memcpy(lay.gradColor[i], hsv, sizeof(hsv));
        }
        ReadCarouselChoice("home-gradient-motion: ", kGradientMotionKeys, UI_GRADIENT_MOTION_COUNT, &lay.gradMotion);
        ReadCarouselNumber("home-gradient-speed: ", &lay.gradSpeed);
        {
            char text[32];
            float hsv[3];
            GetSettingsShort("home-solid: ", text, sizeof(text));
            if (sscanf(text, "%f,%f,%f", &hsv[0], &hsv[1], &hsv[2]) == 3)
                memcpy(lay.solidColor, hsv, sizeof(hsv));
        }
        // Effects. Before they were three, "home-theme-motion: moving" moved
        // the theme's own background: that theme's effect.
        char text[16];
        GetSettingsShort("home-theme-motion: ", text, sizeof(text));
        if (_stricmp(text, "moving") == 0)
        {
            const int theme = ThemeSetting();
            if (theme == UI_THEME_ORIGINAL)
                lay.fxRoll = true;
            else if (theme == UI_THEME_XBOX360)
                lay.fxStageLight = true;
            else
                lay.fxGlow = true;
        }
        static const char *const onOff[] = { "off", "on" };
        int fx = -1;
        ReadCarouselChoice("home-fx-roll: ", onOff, 2, &fx);
        if (fx >= 0)
            lay.fxRoll = fx == 1;
        fx = -1;
        ReadCarouselChoice("home-fx-stage-light: ", onOff, 2, &fx);
        if (fx >= 0)
            lay.fxStageLight = fx == 1;
        fx = -1;
        ReadCarouselChoice("home-fx-glow: ", onOff, 2, &fx);
        if (fx >= 0)
            lay.fxGlow = fx == 1;
        fx = -1;
        ReadCarouselChoice("home-fx-particles: ", onOff, 2, &fx);
        if (fx >= 0)
            lay.fxParticles = fx == 1;
        ReadCarouselChoice("home-particles-style: ", kParticleStyleKeys, UI_PARTICLES_STYLE_COUNT, &lay.particleStyle);
        ReadCarouselNumber("home-particles-amount: ", &lay.particleAmount);
        ReadCarouselChoice("home-particles-colour: ", kParticleColorKeys, 2, &lay.particleColor);
        ReadCarouselNumber("home-particles-speed: ", &lay.particleSpeed);
    }
    for (int i = 0; i < HOME_OPTION_COUNT; ++i)
    {
        char text[32], word[32];
        GetSettingsShort(kHomeOptions[i].key, text, sizeof(text));
        for (int k = 0; text[0] != '\0' && k < kHomeOptions[i].count; ++k)
        {
            HomeOptionWord(kHomeOptions[i].choices[k], word, sizeof(word));
            if (_stricmp(text, word) == 0)
                lay.opt[kHomeOptions[i].opt] = k;
        }
    }
    for (int t = 0; t < UI_HOME_TILES_MAX; ++t)
    {
        char text[400];
        GetSettingsShort(TileKey(t), text, sizeof(text));
        ParseTile(text, &lay.tiles[t]);
    }
    {
        char text[16];
        GetSettingsShort("home-carousel: ", text, sizeof(text));
        lay.carouselHidden = _stricmp(text, "hidden") == 0;
        GetSettingsShort("home-carousel-y: ", text, sizeof(text)); // grid rows; "home-carousel-row:" was the old grid's
        lay.carouselRow = text[0] != '\0' ? atoi(text) : -1;
        GetSettingsShort("home-carousel-x: ", text, sizeof(text)); // a column's, in grid columns
        lay.carouselCol = text[0] != '\0' ? atoi(text) : -1;
    }
    UiResolveArtChoices(&lay);
    UiSetHomeLayout(lay);
}

// Colours of your own: "colors: on", "colors-bg: 210,30,12" (hue,
// saturation, brightness), "colors-contrast: 25", "colors-text: auto",
// "colors-accent: 120,85,49".
static void ReadCustomColors()
{
    UiCustomColors cc;
    memset(&cc, 0, sizeof(cc));
    cc.contrast = 25.0f;
    char text[48];
    GetSettingsShort("colors: ", text, sizeof(text));
    cc.on = _stricmp(text, "on") == 0;
    GetSettingsShort("colors-bg: ", text, sizeof(text));
    if (sscanf(text, "%f,%f,%f", &cc.bgH, &cc.bgS, &cc.bgV) != 3)
        cc.on = false;
    GetSettingsShort("colors-accent: ", text, sizeof(text));
    if (sscanf(text, "%f,%f,%f", &cc.acH, &cc.acS, &cc.acV) != 3)
        cc.on = false;
    ReadCarouselNumber("colors-contrast: ", &cc.contrast);
    static const char *const texts[] = { "auto", "light", "dark" };
    ReadCarouselChoice("colors-text: ", texts, 3, &cc.text);
    UiSetCustomColors(cc);
}

static bool SetSettingsValue(const char *key, const char *value); // further down

static bool SaveCustomColors()
{
    UiCustomColors cc;
    UiGetCustomColors(&cc);
    static const char *const texts[] = { "auto", "light", "dark" };
    char text[48];
    bool ok = SetSettingsValue("colors: ", cc.on ? "on" : "off");
    _snprintf(text, sizeof(text), "%d,%d,%d", (int)(cc.bgH + 0.5f), (int)(cc.bgS + 0.5f), (int)(cc.bgV + 0.5f));
    text[sizeof(text) - 1] = '\0';
    ok = SetSettingsValue("colors-bg: ", text) && ok;
    _snprintf(text, sizeof(text), "%d,%d,%d", (int)(cc.acH + 0.5f), (int)(cc.acS + 0.5f), (int)(cc.acV + 0.5f));
    text[sizeof(text) - 1] = '\0';
    ok = SetSettingsValue("colors-accent: ", text) && ok;
    _snprintf(text, sizeof(text), "%d", (int)(cc.contrast + 0.5f));
    text[sizeof(text) - 1] = '\0';
    ok = SetSettingsValue("colors-contrast: ", text) && ok;
    return SetSettingsValue("colors-text: ", texts[cc.text]) && ok;
}

// What's behind Home, as UI_HOME_BG_*. The game's wallpaper unless set.
static const char *const kHomeBackgroundNames[UI_HOME_BG_COUNT] = { "game", "solid", "gradient", "custom" };

// The built-in themes' looks behind Home - a background and an effect,
// all of them settings anyone's theme can have. Written with "theme:" when
// one is picked.
static const char *const kThemeLooks[UI_THEME_COUNT] = {
    // Series: black, with a glow of the accent wandering over it.
    "home-background: solid\nhome-solid: 0,0,0\n"
    "home-fx-roll: off\nhome-fx-stage-light: off\nhome-fx-glow: on\nfont: open-sans\n"
    "home-buttons: flat\nhome-icons: outline\nhome-sounds: soft\n",
    // Xbox 360: silver, lighter at the top, with the light from above.
    "home-background: gradient\nhome-gradient: linear\nhome-gradient-angle: 0\nhome-gradient-colours: 2\n"
    "home-gradient-1: 210,1,96\nhome-gradient-2: 210,7,71\nhome-gradient-motion: still\n"
    "home-fx-roll: off\nhome-fx-stage-light: on\nhome-fx-glow: off\nfont: selawik\n"
    "home-buttons: jewel\nhome-icons: filled\nhome-sounds: soft\n",
    // Original Xbox: dark green, brighter towards the edges, the grid rolling.
    "home-background: gradient\nhome-gradient: radial\nhome-gradient-colours: 2\n"
    "home-gradient-1: 124,90,12\nhome-gradient-2: 124,88,24\nhome-gradient-motion: still\n"
    "home-fx-roll: on\nhome-fx-stage-light: off\nhome-fx-glow: off\nfont: space-grotesk\n"
    "home-buttons: original-xbox\nhome-icons: original-xbox\nhome-sounds: soft\n",
    // Light: plain light grey.
    "home-background: solid\nhome-solid: 0,0,96\n"
    "home-fx-roll: off\nhome-fx-stage-light: off\nhome-fx-glow: off\nfont: open-sans\n"
    "home-buttons: flat\nhome-icons: outline\nhome-sounds: soft\n",
};

static int HomeBackgroundSetting()
{
    char value[16];
    GetSettingsShort(HOME_BACKGROUND_KEY, value, sizeof(value));
    for (int i = 0; i < UI_HOME_BG_COUNT; ++i)
        if (_stricmp(value, kHomeBackgroundNames[i]) == 0)
            return i;
    if (_stricmp(value, "theme") == 0)
        return UI_HOME_BG_SOLID; // until MigrateThemeBackground has run
    GetSettingsShort(HOME_WALLPAPER_KEY, value, sizeof(value));
    return _stricmp(value, "off") == 0 ? UI_HOME_BG_SOLID : UI_HOME_BG_GAME;
}

static bool SetSettingsValue(const char *key, const char *value);

// Before Solid colour there was "Theme" - the theme's own background behind
// Home, and before that "home-wallpaper: off". Either becomes the theme's
// look from kThemeLooks, written once. Its effect is turned on; effects you
// had on stay on.
static void MigrateThemeBackground()
{
    char value[16], old[16];
    GetSettingsShort(HOME_BACKGROUND_KEY, value, sizeof(value));
    GetSettingsShort(HOME_WALLPAPER_KEY, old, sizeof(old));
    if (!(_stricmp(value, "theme") == 0 || (value[0] == '\0' && _stricmp(old, "off") == 0)))
        return;
    const char *look = kThemeLooks[ThemeSetting()];
    while (*look != '\0')
    {
        const char *end = strchr(look, '\n');
        const char *colon = strstr(look, ": ");
        char key[48], val[32];
        const size_t keyLen = (size_t)(colon - look) + 2, valLen = (size_t)(end - colon) - 2;
        if (keyLen < sizeof(key) && valLen < sizeof(val))
        {
            memcpy(key, look, keyLen);
            key[keyLen] = '\0';
            memcpy(val, colon + 2, valLen);
            val[valLen] = '\0';
            if (strncmp(key, "home-", 5) == 0 && !(strncmp(key, "home-fx-", 8) == 0 && strcmp(val, "off") == 0))
                SetSettingsValue(key, val);
        }
        look = end + 1;
    }
    SetSettingsValue(HOME_WALLPAPER_KEY, "");
    dprintf("[themes] Home's Theme background became the theme's own look\n");
}

// ---------------------------------------------------------------------------
// The font
// ---------------------------------------------------------------------------
//
// "font: " in settings.txt: unset for the theme's own, a preset's word, or
// the name of a TrueType file in Omni360's Fonts folder (game:\Fonts). A
// file's bold is found beside it by name - Mine-Regular.ttf's Mine-Bold.ttf
// or Mine-SemiBold.ttf - or the regular draws bold too.
#define FONT_KEY "font: "
#define FONTS_DIR "game:\\Fonts"

struct FontPreset
{
    const char *key;
    const char *name;
    int face;
};
static const FontPreset kFontPresets[] = {
    { "selawik", "Selawik", UI_FACE_SELAWIK },
    { "open-sans", "Open Sans", UI_FACE_OPEN_SANS },
    { "space-grotesk", "Space Grotesk", UI_FACE_SPACE_GROTESK },
    { "barlow", "Barlow", UI_FACE_BARLOW },
    { "titillium-web", "Titillium Web", UI_FACE_TITILLIUM },
    { "chakra-petch", "Chakra Petch", UI_FACE_CHAKRA_PETCH },
};
#define FONT_PRESET_COUNT ((int)(sizeof(kFontPresets) / sizeof(kFontPresets[0])))

// The font as it is now - Edit Home changes it before it's saved.
static char g_fontSetting[160] = "";

static bool FileExists(const char *path)
{
    return GetFileAttributesA(path) != (DWORD)-1; // INVALID_FILE_ATTRIBUTES, which the XDK lacks
}

static bool HasBoldInName(const char *name)
{
    char lower[96];
    _snprintf(lower, sizeof(lower), "%s", name);
    lower[sizeof(lower) - 1] = '\0';
    _strlwr(lower);
    return strstr(lower, "bold") != NULL;
}

// A font file's bold beside it in dir: its name with Bold or SemiBold for
// Regular, or after it. "" if there's none.
static void FontBoldSibling(const char *dir, const char *file, char *out, size_t size)
{
    out[0] = '\0';
    char stem[96];
    _snprintf(stem, sizeof(stem), "%s", file);
    stem[sizeof(stem) - 1] = '\0';
    char *dot = strrchr(stem, '.');
    if (dot != NULL)
        *dot = '\0';
    char base[96];
    _snprintf(base, sizeof(base), "%s", stem);
    base[sizeof(base) - 1] = '\0';
    const size_t n = strlen(base);
    if (n > 8 && _stricmp(base + n - 8, "-Regular") == 0)
        base[n - 8] = '\0';
    static const char *const kSuffixes[] = { "-Bold", "-SemiBold", " Bold", "Bold" };
    for (int i = 0; i < 4; ++i)
    {
        char name[128], path[300];
        _snprintf(name, sizeof(name), "%s%s.ttf", base, kSuffixes[i]);
        name[sizeof(name) - 1] = '\0';
        _snprintf(path, sizeof(path), "%s\\%s", dir, name);
        path[sizeof(path) - 1] = '\0';
        if (FileExists(path))
        {
            _snprintf(out, size, "%s", name);
            out[size - 1] = '\0';
            return;
        }
    }
}

// The fonts in a folder to pick from: each .ttf but the bolds.
static int ListFontFiles(const char *dir, char (*out)[64], int max)
{
    int n = 0;
    char pattern[260];
    _snprintf(pattern, sizeof(pattern), "%s\\*.ttf", dir);
    pattern[sizeof(pattern) - 1] = '\0';
    WIN32_FIND_DATAA found;
    HANDLE find = FindFirstFileA(pattern, &found);
    if (find == INVALID_HANDLE_VALUE)
        return 0;
    do
    {
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || strlen(found.cFileName) >= 64 ||
            HasBoldInName(found.cFileName))
            continue;
        int k = n < max ? n++ : max - 1;
        while (k > 0 && _stricmp(out[k - 1], found.cFileName) > 0)
        {
            strcpy(out[k], out[k - 1]);
            --k;
        }
        strcpy(out[k], found.cFileName);
    } while (FindNextFileA(find, &found) && n < max);
    FindClose(find);
    return n;
}

// Your own buttons, icons and sounds: what's in game:\\Buttons and
// game:\\Icons (PNG or JPEG), and the folders in game:\\Sounds.
#define BUTTONS_DIR "game:\\Buttons"
#define ICONS_DIR "game:\\Icons"
#define SOUNDS_DIR "game:\\Sounds"

static int ListArtIn(const char *dir, bool folders, char (*out)[64], int max)
{
    int n = 0;
    char pattern[260];
    _snprintf(pattern, sizeof(pattern), "%s\\*", dir);
    pattern[sizeof(pattern) - 1] = '\0';
    WIN32_FIND_DATAA found;
    HANDLE find = FindFirstFileA(pattern, &found);
    if (find == INVALID_HANDLE_VALUE)
        return 0;
    do
    {
        const bool isDir = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (found.cFileName[0] == '.' || isDir != folders || strlen(found.cFileName) >= 64)
            continue;
        if (!folders)
        {
            const char *dot = strrchr(found.cFileName, '.');
            if (dot == NULL || (_stricmp(dot, ".png") != 0 && _stricmp(dot, ".jpg") != 0 && _stricmp(dot, ".jpeg") != 0))
                continue;
        }
        int k = n < max ? n++ : max - 1;
        while (k > 0 && _stricmp(out[k - 1], found.cFileName) > 0)
        {
            strcpy(out[k], out[k - 1]);
            --k;
        }
        strcpy(out[k], found.cFileName);
    } while (FindNextFileA(find, &found) && n < max);
    FindClose(find);
    return n;
}

// Buttons, icons, sounds and fonts of your own: loose in Omni360's own
// folders, or in a theme's folder - where they stay; using a theme copies
// nothing. A value is "Name.png" for a loose one, "Theme/Name.png" for a
// theme's.
enum ArtKind
{
    ART_BUTTONS,
    ART_ICONS,
    ART_SOUNDS,
    ART_FONTS,
    ART_IMAGES, // the image widget's pictures
    ART_KIND_COUNT
};
#define IMAGES_DIR "game:\\Images"
// A theme keeps each kind in a folder of its own. Format 1 themes had their
// fonts and pictures loose at the top of the theme; they're still found there.
static const char *const kArtSub[ART_KIND_COUNT] = { "Buttons", "Icons", "Sounds", "Fonts", "Images" };
static const char *const kArtOwn[ART_KIND_COUNT] = { BUTTONS_DIR, ICONS_DIR, SOUNDS_DIR, FONTS_DIR, IMAGES_DIR };

#define THEMES_FOLDER "game:\\Themes" // THEMES_DIR, further down

// The folder a kind is in: Omni360's own, or a theme's.
static void ArtDir(int kind, const char *theme, size_t themeLen, char *out, size_t size)
{
    if (theme == NULL || themeLen == 0)
        _snprintf(out, size, "%s", kArtOwn[kind]);
    else
        _snprintf(out, size, THEMES_FOLDER "\\%.*s\\%s", (int)themeLen, theme, kArtSub[kind]);
    out[size - 1] = '\0';
}

// A theme's file of a kind: in the theme's folder for the kind, or - a
// format 1 theme's font or picture - loose at its top. dir is where it is;
// false if it's in neither (dir is then the kind's folder).
static bool ThemeArtDir(int kind, const char *theme, size_t themeLen, const char *name, char *dir, size_t size)
{
    ArtDir(kind, theme, themeLen, dir, size);
    char path[300];
    _snprintf(path, sizeof(path), "%s\\%s", dir, name);
    path[sizeof(path) - 1] = '\0';
    if (GetFileAttributesA(path) != (DWORD)-1)
        return true;
    if (kind != ART_FONTS && kind != ART_IMAGES)
        return false;
    char top[260];
    _snprintf(top, sizeof(top), THEMES_FOLDER "\\%.*s", (int)themeLen, theme);
    top[sizeof(top) - 1] = '\0';
    _snprintf(path, sizeof(path), "%s\\%s", top, name);
    path[sizeof(path) - 1] = '\0';
    if (GetFileAttributesA(path) == (DWORD)-1)
        return false;
    _snprintf(dir, size, "%s", top);
    dir[size - 1] = '\0';
    return true;
}

// A value's folder and name.
static const char *ArtSplit(int kind, const char *value, char *dir, size_t size)
{
    const char *slash = strchr(value, '/');
    if (slash == NULL)
    {
        ArtDir(kind, NULL, 0, dir, size);
        return value;
    }
    ThemeArtDir(kind, value, (size_t)(slash - value), slash + 1, dir, size);
    return slash + 1;
}

// Where a value's file (or sounds folder) is.
static void ArtPath(int kind, const char *value, char *out, size_t size)
{
    char dir[260];
    const char *name = ArtSplit(kind, value, dir, sizeof(dir));
    _snprintf(out, size, "%s\\%s", dir, name);
    out[size - 1] = '\0';
}

static int ListKind(int kind, const char *dir, char (*out)[64], int max)
{
    return kind == ART_FONTS ? ListFontFiles(dir, out, max) : ListArtIn(dir, kind == ART_SOUNDS, out, max);
}

// Every one to pick from: the loose ones, then each theme's, by theme.
#define ART_CHOICES_MAX 96
static int ListArtChoices(int kind, char (*out)[128], int max)
{
    int n = 0;
    static char names[64][64];
    char dir[260];
    CreateDirectoryA(kArtOwn[kind], NULL);
    int count = ListKind(kind, kArtOwn[kind], names, 64);
    for (int i = 0; i < count && n < max; ++i)
        _snprintf(out[n++], 128, "%s", names[i]);

    WIN32_FIND_DATAA found;
    HANDLE find = FindFirstFileA(THEMES_FOLDER "\\*", &found);
    if (find == INVALID_HANDLE_VALUE)
        return n;
    static char themes[64][64];
    int themeCount = 0;
    do
    {
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && found.cFileName[0] != '.' &&
            strlen(found.cFileName) < 64 && themeCount < 64)
        {
            int k = themeCount++;
            while (k > 0 && _stricmp(themes[k - 1], found.cFileName) > 0)
            {
                strcpy(themes[k], themes[k - 1]);
                --k;
            }
            strcpy(themes[k], found.cFileName);
        }
    } while (FindNextFileA(find, &found));
    FindClose(find);
    for (int t = 0; t < themeCount && n < max; ++t)
    {
        ArtDir(kind, themes[t], strlen(themes[t]), dir, sizeof(dir));
        count = ListKind(kind, dir, names, 64);
        const int first = n;
        for (int i = 0; i < count && n < max; ++i)
        {
            _snprintf(out[n], 128, "%s/%s", themes[t], names[i]);
            out[n++][127] = '\0';
        }
        if (kind != ART_FONTS)
            continue;
        // A format 1 theme's fonts, loose at its top.
        _snprintf(dir, sizeof(dir), THEMES_FOLDER "\\%s", themes[t]);
        dir[sizeof(dir) - 1] = '\0';
        count = ListKind(kind, dir, names, 64);
        for (int i = 0; i < count && n < max; ++i)
        {
            char value[128];
            _snprintf(value, sizeof(value), "%s/%s", themes[t], names[i]);
            value[sizeof(value) - 1] = '\0';
            bool seen = false;
            for (int k = first; k < n && !seen; ++k)
                seen = _stricmp(out[k], value) == 0;
            if (!seen)
                strcpy(out[n++], value);
        }
    }
    return n;
}

// Left and right on buttons, icons or sounds: the three built-in styles
// (*style, 1 to 3), then each of yours (file).
static void StepArtOrFile(int *style, char *file, size_t size, int kind, int step, int builtIns = 3)
{
    static char items[ART_CHOICES_MAX][128];
    const int count = ListArtChoices(kind, items, ART_CHOICES_MAX);
    const int total = builtIns + count;
    int at = (*style < 1 ? 1 : *style) - 1;
    for (int i = 0; i < count; ++i)
        if (file[0] != '\0' && _stricmp(file, items[i]) == 0)
            at = builtIns + i;
    at = ((at + step) % total + total) % total;
    if (at < builtIns)
    {
        *style = at + 1;
        file[0] = '\0';
    }
    else
    {
        _snprintf(file, size, "%s", items[at - builtIns]);
        file[size - 1] = '\0';
    }
}

// A file of yours as Edit Home names it: without its extension or
// "-Regular", and with the theme it's from after it - "Gunmetal (Gears of
// War)".
static void ArtFileName(const char *value, char *out, size_t size)
{
    const char *slash = strchr(value, '/');
    const char *name = slash != NULL ? slash + 1 : value;
    char base[128];
    _snprintf(base, sizeof(base), "%s", name);
    base[sizeof(base) - 1] = '\0';
    char *dot = strrchr(base, '.');
    if (dot != NULL)
        *dot = '\0';
    const size_t n = strlen(base);
    if (n > 8 && _stricmp(base + n - 8, "-Regular") == 0)
        base[n - 8] = '\0';
    if (slash != NULL)
        _snprintf(out, size, "%s (%.*s)", base, (int)(slash - value), value);
    else
        _snprintf(out, size, "%s", base);
    out[size - 1] = '\0';
}

// The font a setting's value says, put on.
static void ApplyFontValue(const char *value)
{
    // Unset - from before the font was a setting of its own - is the font
    // the theme's colours came with.
    if (value[0] == '\0')
    {
        static const char *const kBaseFonts[UI_THEME_COUNT] = { "open-sans", "selawik", "space-grotesk", "open-sans" };
        value = kBaseFonts[ThemeSetting()];
    }
    _snprintf(g_fontSetting, sizeof(g_fontSetting), "%s", value);
    g_fontSetting[sizeof(g_fontSetting) - 1] = '\0';
    if (value[0] == '\0')
    {
        UiSetFont(-1, NULL, NULL);
        return;
    }
    for (int i = 0; i < FONT_PRESET_COUNT; ++i)
        if (_stricmp(value, kFontPresets[i].key) == 0)
        {
            UiSetFont(kFontPresets[i].face, NULL, NULL);
            return;
        }
    char path[300], dir[260];
    const char *name = ArtSplit(ART_FONTS, value, dir, sizeof(dir));
    _snprintf(path, sizeof(path), "%s\\%s", dir, name);
    path[sizeof(path) - 1] = '\0';
    if (!FileExists(path))
    {
        dprintf("[fonts] %s isn't there - the theme's font instead\n", path);
        UiSetFont(-1, NULL, NULL);
        return;
    }
    // XUI's locator: the path under game:, forward slashes.
    char bold[96], file[128], boldFile[128];
    FontBoldSibling(dir, name, bold, sizeof(bold));
    const char *under = dir + 6; // past "game:\\"
    _snprintf(file, sizeof(file), "%s/%s", under, name);
    file[sizeof(file) - 1] = '\0';
    _snprintf(boldFile, sizeof(boldFile), "%s/%s", under, bold);
    boldFile[sizeof(boldFile) - 1] = '\0';
    for (char *p = file; *p != '\0'; ++p)
        if (*p == '\\')
            *p = '/';
    for (char *p = boldFile; *p != '\0'; ++p)
        if (*p == '\\')
            *p = '/';
    UiSetFont(UI_FACE_CUSTOM, file, bold[0] != '\0' ? boldFile : NULL);
    dprintf("[fonts] %s, bold %s\n", value, bold[0] != '\0' ? bold : "(the same)");
}

static void ApplyFontSetting()
{
    char value[160];
    GetSettingsShort(FONT_KEY, value, sizeof(value));
    ApplyFontValue(value);
}

// The font's name as Edit Home shows it.
static void FontDisplayName(const char *value, char *out, size_t size)
{
    if (value[0] == '\0')
        _snprintf(out, size, "Theme");
    else
    {
        ArtFileName(value, out, size);
        for (int i = 0; i < FONT_PRESET_COUNT; ++i)
            if (_stricmp(value, kFontPresets[i].key) == 0)
                _snprintf(out, size, "%s", kFontPresets[i].name);
    }
    out[size - 1] = '\0';
}

// Left and right on the font: each preset, then each file - loose or a
// theme's.
static void StepFont(int step)
{
    static char files[ART_CHOICES_MAX][128];
    const int fileCount = ListArtChoices(ART_FONTS, files, ART_CHOICES_MAX);
    const int total = FONT_PRESET_COUNT + fileCount;
    int at = 0;
    for (int i = 0; i < FONT_PRESET_COUNT; ++i)
        if (_stricmp(g_fontSetting, kFontPresets[i].key) == 0)
            at = i;
    for (int i = 0; i < fileCount; ++i)
        if (_stricmp(g_fontSetting, files[i]) == 0)
            at = FONT_PRESET_COUNT + i;
    at = ((at + step) % total + total) % total;
    ApplyFontValue(at < FONT_PRESET_COUNT ? kFontPresets[at].key : files[at - FONT_PRESET_COUNT]);
}

// The PC helper's pairing, from settings.txt into PcHelper.
static bool PcHelperUseSetting()
{
    char value[16];
    GetSettingsPath(HELPER_USE_KEY, "yes", value, sizeof(value));
    return _stricmp(value, "off") != 0;
}

static void ApplyPcHelperSettings()
{
    char id[32], token[64];
    GetSettingsPath(HELPER_ID_KEY, "", id, sizeof(id));
    GetSettingsPath(HELPER_TOKEN_KEY, "", token, sizeof(token));
    char url[64];
    GetSettingsPath(HELPER_URL_KEY, "", url, sizeof(url));
    SetPcHelperPairing(id, token, PcHelperUseSetting(), url);
}

static bool SetSettingsValue(const char *key, const char *value);

// Where the paired helper is now, for next time - see SetPcHelperPairing.
static void SavePcHelperUrl()
{
    char url[64];
    if (PcHelperKnownUrl(url, sizeof(url)))
        SetSettingsValue(HELPER_URL_KEY, url);
}

// Whether the tray opens once a disc has installed. Off unless turned on.
static bool EjectAfterInstallSetting()
{
    char value[16];
    GetSettingsPath(EJECT_KEY, "off", value, sizeof(value));
    return _stricmp(value, "yes") == 0;
}

// Whether Omni360 puts its plugin in the Guide, so its Xbox Home button opens
// Omni360. Off unless turned on: it's a plugin in the system, until the
// console is turned off.
static bool GuideHomeOn()
{
    char value[16];
    GetSettingsPath(GUIDE_HOME_KEY, "off", value, sizeof(value));
    return _stricmp(value, "yes") == 0;
}

// Whether the library's folders are read again at start, behind the list kept
// from last time. On unless turned off. Off, a big library starts without
// touching the drive, and changes on it show after Scan now.
static bool AutoScanOn()
{
    char value[16];
    GetSettingsPath(AUTOSCAN_KEY, "yes", value, sizeof(value));
    return _stricmp(value, "off") != 0;
}

// Whether to ask GitHub for a newer version at start. On unless turned off.
static bool UpdateChecksOn()
{
    char value[16];
    GetSettingsPath(UPDATE_CHECK_KEY, "yes", value, sizeof(value));
    return _stricmp(value, "off") != 0;
}

// Whether a newer version found at start is installed without asking. Off
// unless turned on: a console shouldn't change under someone who didn't
// choose it.
static bool AutoUpdateOn()
{
    char value[16];
    GetSettingsPath(AUTO_UPDATE_KEY, "off", value, sizeof(value));
    return _stricmp(value, "yes") == 0;
}

// The two as Settings shows them: one row, three ways.
enum UpdatesAtStartMode
{
    UPDATES_AT_START_OFF,
    UPDATES_AT_START_CHECK,
    UPDATES_AT_START_INSTALL,
    UPDATES_AT_START_COUNT
};

static int UpdatesAtStart()
{
    if (!UpdateChecksOn())
        return UPDATES_AT_START_OFF;
    return AutoUpdateOn() ? UPDATES_AT_START_INSTALL : UPDATES_AT_START_CHECK;
}

// Whether to set the clock from the internet at start. Off unless turned on:
// it changes the console's own clock, which is something to ask for.
static bool ClockSyncAtStart()
{
    char value[16];
    GetSettingsPath(CLOCK_SYNC_KEY, "off", value, sizeof(value));
    return _stricmp(value, "yes") == 0;
}

// Whether the FTP server runs. Off unless turned on: it opens the drives to
// the network, which is something to ask for.
static bool FtpSetting()
{
    char value[16];
    GetSettingsPath(FTP_KEY, "off", value, sizeof(value));
    return _stricmp(value, "yes") == 0;
}

// Its username and password, from settings.txt - Aurora's xboxftp for both
// unless someone has changed them there.
static void FtpCredentials(char *user, size_t userSize, char *password, size_t passwordSize)
{
    GetSettingsPath(FTP_USER_KEY, "xboxftp", user, userSize);
    GetSettingsPath(FTP_PASSWORD_KEY, "xboxftp", password, passwordSize);
}

static bool StartFtpFromSettings()
{
    char user[64], password[64];
    FtpCredentials(user, sizeof(user), password, sizeof(password));
    return StartFtpServer(user, password);
}

// The profile signed in at start when nobody is signed in yet - its offline
// XUID, or 0 for none.
static unsigned long long SignInProfileSetting()
{
    char value[32];
    GetSettingsPath(SIGN_IN_KEY, "off", value, sizeof(value));
    return _strtoui64(value, NULL, 16);
}

// Writes one key into settings.txt - replacing its existing line, or adding
// one - and leaves every other line exactly as it was, comments and the
// content path included. Someone who hand-edited the file keeps their edits.
//
// Written in full to a temporary file first and only then swapped in, so a
// write that fails partway can't leave settings.txt truncated.
static bool SetSettingsValue(const char *key, const char *value)
{
    std::string contents;
    bool replaced = false;
    const size_t keyLen = strlen(key);

    SettingsIn inCopy;
    SettingsIn *in = OpenSettings(inCopy) ? &inCopy : NULL;
    if (in != NULL)
    {
        char line[512];
        while (SettingsGets(line, sizeof(line), in) != NULL)
        {
            // Same matching rule as GetSettingsPath, so the line replaced here
            // is the line that would have been read.
            if (!replaced && line[0] != '#' && strncmp(line, key, keyLen) == 0)
            {
                contents += key;
                contents += value;
                contents += "\n";
                replaced = true;
                continue;
            }
            contents += line;
        }

        if (!contents.empty() && contents[contents.size() - 1] != '\n')
            contents += "\n";
    }

    if (!replaced)
    {
        contents += key;
        contents += value;
        contents += "\n";
    }

    FILE *out = fopen(SETTINGS_TEMP_FILE, "w");
    if (out == NULL)
        return false;

    bool ok = fwrite(contents.data(), 1, contents.size(), out) == contents.size();
    ok = (fclose(out) == 0) && ok;

    if (!ok)
    {
        remove(SETTINGS_TEMP_FILE);
        return false;
    }

    remove(SETTINGS_FILE); // rename won't replace an existing file
    const bool renamed = rename(SETTINGS_TEMP_FILE, SETTINGS_FILE) == 0;
    ForgetSettingsCache(); // read again, whatever it now holds
    return renamed;
}

// Tidies a typed folder path into the form the library scan expects: no
// surrounding spaces, backslashes rather than forward slashes, and no trailing
// backslash, since the scan appends its own separator. Returns false if what
// is left has no drive (Hdd1:, Usb0:...) and so can't be a console path.
static bool NormaliseGamesPath(const std::string &typed, char *out, size_t outSize)
{
    std::string path = typed;
    TrimInPlace(path);

    for (size_t i = 0; i < path.size(); ++i)
    {
        if (path[i] == '/')
            path[i] = '\\';
    }

    while (!path.empty() && path[path.size() - 1] == '\\')
        path.erase(path.size() - 1);

    size_t colon = path.find(':');
    if (colon == std::string::npos || colon == 0)
        return false;

    // Under 3 characters would also be ignored when settings.txt is next read
    // (see GetSettingsPath), so refusing it here keeps the two in agreement.
    if (path.size() < 3 || path.size() >= outSize)
        return false;

    memcpy(out, path.c_str(), path.size() + 1);
    CanonicalDriveCase(out);
    return true;
}

static bool FolderExists(const char *path)
{
    // A bare drive ("Hdd1:") needs its root separator to be looked up at all.
    char probe[MAX_TEXT_LENGTH + 2];
    size_t len = strlen(path);
    if (len + 2 > sizeof(probe))
        return false;

    memcpy(probe, path, len + 1);
    if (len > 0 && probe[len - 1] == ':')
    {
        probe[len] = '\\';
        probe[len + 1] = '\0';
    }

    // (DWORD)-1 is GetFileAttributes' failure value. Win32 names it
    // INVALID_FILE_ATTRIBUTES, but the XDK's headers don't define that.
    DWORD attributes = GetFileAttributesA(probe);
    return attributes != (DWORD)-1 && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

// FolderExists for Settings' folder list, which is built again on every
// refresh - a finished download, a dialog closed - and looked up every
// usual place on every drive each time: tens of milliseconds while the
// hard drive was busy. An answer is kept for ten seconds, so a USB drive
// plugged in shows its folders a moment later. Anything checking a path
// typed in uses FolderExists itself.
#define FOLDER_SEEN_MS    10000
#define FOLDER_SEEN_SLOTS 96

struct FolderSeen
{
    char path[MAX_TEXT_LENGTH];
    bool exists;
    DWORD at;
};
static FolderSeen g_foldersSeen[FOLDER_SEEN_SLOTS];
static int g_folderSeenNext = 0;

static void ForgetFoldersSeen()
{
    for (int i = 0; i < FOLDER_SEEN_SLOTS; ++i)
        g_foldersSeen[i].path[0] = '\0';
}

static bool FolderExistsRecently(const char *path)
{
    const DWORD now = GetTickCount();
    for (int i = 0; i < FOLDER_SEEN_SLOTS; ++i)
    {
        FolderSeen &f = g_foldersSeen[i];
        if (f.path[0] != '\0' && now - f.at < FOLDER_SEEN_MS && _stricmp(f.path, path) == 0)
            return f.exists;
    }
    const bool exists = FolderExists(path);
    FolderSeen &f = g_foldersSeen[g_folderSeenNext];
    g_folderSeenNext = (g_folderSeenNext + 1) % FOLDER_SEEN_SLOTS;
    _snprintf(f.path, sizeof(f.path), "%s", path);
    f.path[sizeof(f.path) - 1] = '\0';
    f.exists = exists;
    f.at = now;
    return exists;
}

// Rewrites every key line in settings.txt as values, one line each - in
// place of every one there was, where the first of them was, or at the end;
// none removes them all. Every other line stays as it was. Written to a
// temporary file and swapped in, as SetSettingsValue does.
static bool WriteSettingsLines(const char *key, const char *const *values, int count)
{
    std::string paths;
    for (int i = 0; i < count; ++i)
        paths += std::string(key) + values[i] + "\n";

    std::string contents;
    bool placed = false;
    const size_t keyLen = strlen(key);
    SettingsIn inCopy;
    SettingsIn *in = OpenSettings(inCopy) ? &inCopy : NULL;
    if (in != NULL)
    {
        char line[512];
        while (SettingsGets(line, sizeof(line), in) != NULL)
        {
            if (line[0] != '#' && strncmp(line, key, keyLen) == 0)
            {
                if (!placed)
                    contents += paths;
                placed = true;
                continue;
            }
            contents += line;
        }
        if (!contents.empty() && contents[contents.size() - 1] != '\n')
            contents += "\n";
    }
    if (!placed)
        contents += paths;

    FILE *out = fopen(SETTINGS_TEMP_FILE, "w");
    if (out == NULL)
        return false;
    bool ok = fwrite(contents.data(), 1, contents.size(), out) == contents.size();
    ok = (fclose(out) == 0) && ok;
    if (!ok)
    {
        remove(SETTINGS_TEMP_FILE);
        return false;
    }
    remove(SETTINGS_FILE); // rename won't replace an existing file
    const bool renamed = rename(SETTINGS_TEMP_FILE, SETTINGS_FILE) == 0;
    ForgetSettingsCache(); // read again, whatever it now holds
    return renamed;
}

// ---------------------------------------------------------------------------
// Apps, Homebrew and Emulators
// ---------------------------------------------------------------------------
//
// Three pages laid out as the library is, of what's in the folders named by
// settings.txt's "apps-path:" lines - Aurora, file managers, tools - its
// "homebrew-path:" lines - homebrew games - and its "emulators-path:" lines.
// Each key can be given more than once, and Settings writes them; a page
// with no folders isn't in the sidebar. Read by the startup thread, after
// the library, and again when Settings changes them; A starts one as the
// Exit menu's "app:" lines are started.

#define APPS_PATH_KEY "apps-path: "
#define HOMEBREW_PATH_KEY "homebrew-path: "
#define EMULATORS_PATH_KEY "emulators-path: "
// Where the Homebrew store installs each kind - Settings' "Where new things
// go". Its own key, apart from the folders looked in: it's looked in for its
// kind whether or not they list it. Without one, the kind's first folder
// (as before these keys), or Hdd1:\Apps and the like.
#define APPS_INSTALL_KEY "apps-install: "
#define HOMEBREW_INSTALL_KEY "homebrew-install: "
#define EMULATORS_INSTALL_KEY "emulators-install: "
#define MAX_SHELF_PATHS 8
#define MAX_SHELF_ITEMS 64

enum ShelfKind
{
    SHELF_APPS,
    SHELF_HOMEBREW,
    SHELF_EMULATORS,
    SHELF_COUNT
};

struct Shelf
{
    InstalledGame items[MAX_SHELF_ITEMS]; // no images: an app's folder has none to keep
    int count;
    char paths[MAX_SHELF_PATHS][MAX_TEXT_LENGTH];
    int found[MAX_SHELF_PATHS]; // each folder's, at the last scan
    int depths[MAX_SHELF_PATHS]; // each folder's scan depth
    int installIndex; // of paths, the one its kind installs to, looked in whether or not it's listed; -1 for none
    unsigned long coverKeys[MAX_SHELF_ITEMS]; // each item's cover, by its name - CoverArt.h's HomebrewCoverKey
    int pathCount;
    char pathList[MAX_TEXT_LENGTH]; // the folders, for an empty page: "Hdd1:\Apps, Usb0:\Apps"
    int selected;
    int scroll; // -1 until placed - see LibraryPageView
};

static Shelf g_shelves[SHELF_COUNT];
static const char *const kShelfKeys[SHELF_COUNT] = { APPS_PATH_KEY, HOMEBREW_PATH_KEY, EMULATORS_PATH_KEY };

// Each shelf's sidebar page, and the other way round.
static const ShellPage kShelfPages[SHELF_COUNT] = { SHELL_PAGE_APPS, SHELL_PAGE_HOMEBREW, SHELL_PAGE_EMULATORS };

static bool ShelfForPage(int page, ShelfKind *out)
{
    for (int s = 0; s < SHELF_COUNT; ++s)
    {
        if (kShelfPages[s] == page)
        {
            *out = (ShelfKind)s;
            return true;
        }
    }
    return false;
}

// Set by the startup thread once the shelves are scanned. Until then their
// pages say they're still looking, and nothing else scans them.
static volatile LONG g_shelvesRead = 0;

// The shelf's folders from settings.txt. On the UI thread, before the startup
// thread scans them, so nothing reads settings.txt while Settings rewrites it.
static void ReadShelfPaths(Shelf &shelf, const char *key)
{
    shelf.pathCount = 0;
    shelf.installIndex = -1;
    shelf.pathList[0] = '\0';
    shelf.selected = 0;
    shelf.scroll = -1;
    SettingsIn fdCopy;
    SettingsIn *fd = OpenSettings(fdCopy) ? &fdCopy : NULL;
    if (fd == NULL)
        return;

    char line[512];
    const size_t keyLen = strlen(key);
    while (SettingsGets(line, sizeof(line), fd) != NULL && shelf.pathCount < MAX_SHELF_PATHS)
    {
        if (line[0] == '#' || strncmp(line, key, keyLen) != 0)
            continue;
        char *value = line + keyLen;
        value[strcspn(value, "\r\n")] = '\0';
        const int depth = SplitScanDepth(value);

        // The scan adds its own separator.
        size_t len = strlen(value);
        while (len > 0 && (value[len - 1] == '\\' || value[len - 1] == ' '))
            value[--len] = '\0';
        if (len < 3)
            continue;

        _snprintf(shelf.paths[shelf.pathCount], MAX_TEXT_LENGTH, "%s", value);
        shelf.paths[shelf.pathCount][MAX_TEXT_LENGTH - 1] = '\0';
        shelf.found[shelf.pathCount] = 0;
        shelf.depths[shelf.pathCount] = depth;
        const size_t used = strlen(shelf.pathList);
        _snprintf(shelf.pathList + used, sizeof(shelf.pathList) - used, "%s%s", used > 0 ? ", " : "", value);
        shelf.pathList[sizeof(shelf.pathList) - 1] = '\0';
        shelf.pathCount++;
    }
}

static int CompareGamesByName(const void *a, const void *b);

static void ScanShelf(Shelf &shelf)
{
    shelf.count = 0;
    for (int p = 0; p < shelf.pathCount; ++p)
    {
        shelf.found[p] = 0;
        ScanProgressFolder(p, shelf.paths[p], 0);
        if (shelf.count < MAX_SHELF_ITEMS)
            shelf.found[p] = EnumerateFolderApps(shelf.paths[p], shelf.items + shelf.count,
                                                 MAX_SHELF_ITEMS - shelf.count, shelf.depths[p], dprintf);
        shelf.count += shelf.found[p];
    }
    if (shelf.count > 1)
        qsort(shelf.items, shelf.count, sizeof(InstalledGame), CompareGamesByName);

    // Homebrew rarely carries a title ID to find its cover by, so it's found
    // by its name - its folder's, or an Original Xbox one's own.
    for (int i = 0; i < shelf.count; ++i)
        shelf.coverKeys[i] = HomebrewCoverKey(shelf.items[i].displayName);
}

// ---------------------------------------------------------------------------
// The folders Settings lists
// ---------------------------------------------------------------------------

// What a folder holds, which is the page that shows it and the settings.txt
// key that names it. In the order left and right step through them on its
// row in Settings.
enum FolderKind
{
    FOLDER_GAMES,
    FOLDER_HOMEBREW,
    FOLDER_APPS,
    FOLDER_EMULATORS,
    FOLDER_KIND_COUNT
};

static const char *const kFolderKindNames[FOLDER_KIND_COUNT] = { "Games", "Homebrew", "Apps", "Emulators" };
static const char *const kFolderKindKeys[FOLDER_KIND_COUNT] = { GAMES_PATH_KEY, HOMEBREW_PATH_KEY, APPS_PATH_KEY,
                                                                EMULATORS_PATH_KEY };
static const StringId kFolderKindPages[FOLDER_KIND_COUNT] = { STR_NAV_GAMES, STR_NAV_HOMEBREW, STR_NAV_APPS, STR_NAV_EMULATORS };
static const char *const kKindInstallKeys[FOLDER_KIND_COUNT] = { NULL, HOMEBREW_INSTALL_KEY, APPS_INSTALL_KEY,
                                                                 EMULATORS_INSTALL_KEY };
static const char *const kKindDefaultFolders[FOLDER_KIND_COUNT] = { NULL, "Hdd1:\\Homebrew", "Hdd1:\\Apps",
                                                                     "Hdd1:\\Emulators" };
// Each shelf's kind, in ShelfKind's order.
static const FolderKind kShelfFolderKinds[SHELF_COUNT] = { FOLDER_APPS, FOLDER_HOMEBREW, FOLDER_EMULATORS };

// The pages' folders, read into these on the library read's worker and
// copied over g_shelves on the UI thread once it's done. From when that read
// starts, their paths are newer than g_shelves': g_shelfPathsNewer.
static Shelf g_shelfFresh[SHELF_COUNT];
static bool g_shelfPathsNewer = false;

// Every kind but games has a shelf: its folders as settings.txt has them
// now - the read's copy while one is going, so Settings' list doesn't lose a
// folder that's just moved from Games to Homebrew until the read is done.
static Shelf &ShelfFor(FolderKind kind)
{
    Shelf *shelves = g_shelfPathsNewer ? g_shelfFresh : g_shelves;
    switch (kind)
    {
    case FOLDER_HOMEBREW:  return shelves[SHELF_HOMEBREW];
    case FOLDER_EMULATORS: return shelves[SHELF_EMULATORS];
    default:               return shelves[SHELF_APPS];
    }
}

// The folders the library is read from, in order: where games install, then
// every drive's Content folder - the console keeps arcade games, DLC and
// title updates there, so they're always looked in - then the folders added
// in Settings. Each once, with its scan depth. Built on the UI thread
// (BuildLibraryFolders) and copied to whichever thread reads them.
#define MAX_CONTENT_DRIVES 5
#define MAX_LIBRARY_FOLDERS (1 + MAX_CONTENT_DRIVES + MAX_MORE_GAMES_PATHS)

enum LibraryFolderSource
{
    LIBRARY_FOLDER_INSTALL, // where games install
    LIBRARY_FOLDER_CONTENT, // a drive's Content folder
    LIBRARY_FOLDER_ADDED    // added in Settings
};

struct LibraryFolders
{
    int count;
    char paths[MAX_LIBRARY_FOLDERS][MAX_TEXT_LENGTH];
    int depths[MAX_LIBRARY_FOLDERS];
    LibraryFolderSource sources[MAX_LIBRARY_FOLDERS];
};

struct Library
{
    InstalledGame *games; // MAX_INSTALLED_GAMES entries, allocated once
    int count;

    // The folders it was read from, and how many games each added.
    LibraryFolders folders;
    int folderFound[MAX_LIBRARY_FOLDERS];

    // Changed since Library.cache was written - kept again at the next refresh.
    bool cacheDirty;
};

// Whether two folder paths name the same folder: case aside, and a
// trailing backslash.
static bool SameFolder(const char *a, const char *b)
{
    size_t la = strlen(a), lb = strlen(b);
    while (la > 0 && a[la - 1] == '\\')
        la--;
    while (lb > 0 && b[lb - 1] == '\\')
        lb--;
    return la == lb && _strnicmp(a, b, la) == 0;
}

static LibraryFolders g_libraryFolders;

// Settings' "Where Omni360 looks": every folder the library and the Apps,
// Homebrew and Emulators pages are read from, each once. Some are looked in
// whatever you do - where each kind installs, and every drive's Content
// folder - and say "Always looked in"; the rest you added, and can remove,
// change, or step what they hold.
enum FolderRole
{
    FOLDER_ROLE_ADDED,  // added in Settings
    FOLDER_ROLE_ALWAYS  // where a kind installs, or a Content folder
};

#define FOLDER_COUNT_NONE (-2) // not looked in for that kind

struct LibraryFolderRow
{
    char path[MAX_TEXT_LENGTH];
    FolderKind kind;     // what it holds, for a folder you added: its value on the row
    FolderRole role;
    bool content;        // a Content folder
    unsigned installs;   // bit per FolderKind: the kinds that install here
    bool exists;
    int counts[FOLDER_KIND_COUNT]; // found there at the last scan, per kind; -1 still going; FOLDER_COUNT_NONE
    int depth;           // its scan depth
};

#define MAX_FOLDER_ROWS (MAX_LIBRARY_FOLDERS + SHELF_COUNT * MAX_SHELF_PATHS)
static LibraryFolderRow g_folderRows[MAX_FOLDER_ROWS];
static int g_folderRowCount = 0;

// "Hdd1:\Content\0000000000000000", "Usb0:\Content\0000000000000000\".
static bool IsContentFolderPath(const char *path)
{
    const size_t suffix = strlen(CONTENT_BASE_SUFFIX);
    size_t len = strlen(path);
    while (len > 0 && path[len - 1] == '\\')
        len--;
    return len > suffix && _strnicmp(path + len - suffix, CONTENT_BASE_SUFFIX, suffix) == 0;
}

// A folder looked in for kind. One already listed - looked in for another
// kind too, say - is the same row, with this kind's count added.
static void AddFolderRow(const char *path, FolderKind kind, bool always, bool installs, int found, int depth)
{
    int i = 0;
    while (i < g_folderRowCount && !SameFolder(g_folderRows[i].path, path))
        ++i;
    if (i == g_folderRowCount)
    {
        if (g_folderRowCount >= MAX_FOLDER_ROWS)
            return;
        LibraryFolderRow &row = g_folderRows[g_folderRowCount++];
        memset(&row, 0, sizeof(row));
        _snprintf(row.path, sizeof(row.path), "%s", path);
        row.path[sizeof(row.path) - 1] = '\0';
        CanonicalDriveCase(row.path);
        row.kind = kind;
        row.role = FOLDER_ROLE_ADDED;
        row.content = IsContentFolderPath(row.path);
        row.exists = FolderExistsRecently(row.path);
        for (int k = 0; k < FOLDER_KIND_COUNT; ++k)
            row.counts[k] = FOLDER_COUNT_NONE;
        row.depth = depth;
    }
    LibraryFolderRow &row = g_folderRows[i];
    if (always || row.content)
        row.role = FOLDER_ROLE_ALWAYS;
    if (installs)
        row.installs |= 1u << kind;
    row.counts[kind] = found;
}

// "Hdd1 · Content folder" for "Hdd1:\Content\0000000000000000"; other
// folders as they are.
static void FolderDisplayName(const char *path, char *out, size_t outSize)
{
    if (!IsContentFolderPath(path))
    {
        _snprintf(out, outSize, "%s", path);
        out[outSize - 1] = '\0';
        return;
    }
    char drive[16] = "";
    const char *colon = strchr(path, ':');
    if (colon != NULL && colon - path < (int)sizeof(drive))
    {
        memcpy(drive, path, colon - path);
        drive[colon - path] = '\0';
    }
    TrFormat(out, outSize, STR_CONTENT_FOLDER_NAME, drive);
    out[outSize - 1] = '\0';
}

static int CompareFolderRows(const void *a, const void *b)
{
    return _stricmp(((const LibraryFolderRow *)a)->path, ((const LibraryFolderRow *)b)->path);
}

static int LibraryFolderFound(const Library &lib, const char *path);

// The rows, from g_libraryFolders (BuildLibraryFolders) and the pages'
// folders. Sorted by path rather than grouped by what they hold, so changing
// that leaves a folder where it is.
static void FindLibraryFolders(const Library &lib)
{
    g_folderRowCount = 0;
    for (int i = 0; i < g_libraryFolders.count; ++i)
    {
        const LibraryFolderSource source = g_libraryFolders.sources[i];
        AddFolderRow(g_libraryFolders.paths[i], FOLDER_GAMES, source != LIBRARY_FOLDER_ADDED,
                     source == LIBRARY_FOLDER_INSTALL, LibraryFolderFound(lib, g_libraryFolders.paths[i]),
                     g_libraryFolders.depths[i]);
    }
    for (int s = 0; s < SHELF_COUNT; ++s)
    {
        const FolderKind kind = kShelfFolderKinds[s];
        const Shelf &shelf = ShelfFor(kind);
        for (int p = 0; p < shelf.pathCount; ++p)
            AddFolderRow(shelf.paths[p], kind, p == shelf.installIndex, p == shelf.installIndex,
                         g_shelvesRead && !g_shelfPathsNewer ? shelf.found[p] : -1, shelf.depths[p]);
    }
    if (g_folderRowCount > 1)
        qsort(g_folderRows, g_folderRowCount, sizeof(LibraryFolderRow), CompareFolderRows);
}

// The kind a row's A changes the depth of: games where they install or the
// console keeps them, else the first kind that installs there.
static FolderKind RowDepthKind(const LibraryFolderRow &row)
{
    if (row.role == FOLDER_ROLE_ADDED)
        return row.kind;
    if (row.installs & 1u)
        return FOLDER_GAMES;
    for (int k = FOLDER_HOMEBREW; k < FOLDER_KIND_COUNT; ++k)
        if (row.installs & (1u << k))
            return (FolderKind)k;
    return FOLDER_GAMES;
}


// How many more folders kind's key can take.
static int FolderKindRoom(FolderKind kind)
{
    if (kind == FOLDER_GAMES)
        return MAX_MORE_GAMES_PATHS - g_moreGamesPathCount;
    return MAX_SHELF_PATHS - ShelfFor(kind).pathCount;
}

// What a change to kind's folders is: one taken away, one added at a depth,
// one given a new depth where it is. Any may be left out (NULL).
struct FolderEdit
{
    const char *remove;
    const char *add;
    int addDepth;
    const char *redepth;
    int newDepth;
    const char *with; // remove's place taken by this path, at its depth, rather than remove dropped
    const char *first; // moved to the front of its kind's lines: where the homebrew store installs that kind
};

// Writes kind's folders back to settings.txt as they are now, with edit made,
// each with its scan depth. The games key's first line stays the folder
// games install to.
static bool WriteFolderKind(FolderKind kind, const char *gamesPath, const FolderEdit &edit)
{
    static char lines[1 + MAX_MORE_GAMES_PATHS + MAX_SHELF_PATHS + 1][MAX_TEXT_LENGTH + 8];
    const char *values[1 + MAX_MORE_GAMES_PATHS + MAX_SHELF_PATHS + 1];
    int n = 0;
    struct Local
    {
        static void Put(const char *path, int depth, const FolderEdit &edit, int &n, const char **values,
                        char (*lines)[MAX_TEXT_LENGTH + 8])
        {
            if (edit.remove != NULL && _stricmp(path, edit.remove) == 0)
            {
                if (edit.with == NULL)
                    return;
                path = edit.with;
            }
            if (edit.redepth != NULL && _stricmp(path, edit.redepth) == 0)
                depth = edit.newDepth;
            FormatScanDepth(path, depth, lines[n], MAX_TEXT_LENGTH + 8);
            values[n] = lines[n];
            n++;
        }
    };
    // The lines as settings.txt has them now, not as last read: two
    // changes close together - while a read for the first is going - would
    // otherwise write the second over the first.
    if (kind == FOLDER_GAMES)
    {
        // The first line is where games install, as given - edit can change
        // its depth, but not take it away.
        ReadMoreGamesPaths();
        int depth = g_libraryDepths[0];
        if (edit.redepth != NULL && _stricmp(gamesPath, edit.redepth) == 0)
            depth = edit.newDepth;
        FormatScanDepth(gamesPath, depth, lines[n], MAX_TEXT_LENGTH + 8);
        values[n] = lines[n];
        n++;
        for (int p = 0; p < g_moreGamesPathCount; ++p)
            if (!SameFolder(g_moreGamesPaths[p], gamesPath))
                Local::Put(g_moreGamesPaths[p], g_libraryDepths[1 + p], edit, n, values, lines);
    }
    else
    {
        static Shelf current; // only its paths are filled in
        ReadShelfPaths(current, kFolderKindKeys[kind]);
        // A folder added as where its kind installs goes before the rest.
        if (edit.add != NULL && edit.first != NULL && _stricmp(edit.add, edit.first) == 0)
        {
            FormatScanDepth(edit.add, edit.addDepth, lines[n], MAX_TEXT_LENGTH + 8);
            values[n] = lines[n];
            n++;
        }
        // edit.first, then the rest in their order.
        for (int pass = 0; pass < 2; ++pass)
            for (int p = 0; p < current.pathCount; ++p)
            {
                const bool isFirst = edit.first != NULL && _stricmp(current.paths[p], edit.first) == 0;
                if (isFirst == (pass == 0))
                    Local::Put(current.paths[p], current.depths[p], edit, n, values, lines);
            }
    }
    if (edit.add != NULL && !(kind != FOLDER_GAMES && edit.first != NULL && _stricmp(edit.add, edit.first) == 0))
    {
        FormatScanDepth(edit.add, edit.addDepth, lines[n], MAX_TEXT_LENGTH + 8);
        values[n] = lines[n];
        n++;
    }
    return WriteSettingsLines(kFolderKindKeys[kind], values, n);
}

// Where the Homebrew store installs kind, and that folder's scan depth.
// *isSet: from settings.txt - its install key, or its first folder as
// before there was one - rather than the usual folder.
static void KindInstallFolder(FolderKind kind, char *out, size_t outSize, int *depth, bool *isSet)
{
    *depth = FOLDER_GAME_DEPTH;
    *isSet = GetSettingsPath(kKindInstallKeys[kind], "", out, outSize);
    if (*isSet)
    {
        *depth = SplitScanDepth(out);
        return;
    }
    static Shelf raw; // only its paths are filled in
    ReadShelfPaths(raw, kFolderKindKeys[kind]);
    if (raw.pathCount > 0)
    {
        *isSet = true;
        _snprintf(out, outSize, "%s", raw.paths[0]);
        *depth = raw.depths[0];
    }
    else
        _snprintf(out, outSize, "%s", kKindDefaultFolders[kind]);
    out[outSize - 1] = '\0';
}

// A shelf's folders as they're looked in: the ones settings.txt lists for it,
// and the folder its kind installs to - once it's there - if they don't.
static void ReadShelfFolders(Shelf &shelf, int s)
{
    const FolderKind kind = kShelfFolderKinds[s];
    ReadShelfPaths(shelf, kShelfKeys[s]);
    char install[MAX_TEXT_LENGTH];
    int depth;
    bool isSet;
    KindInstallFolder(kind, install, sizeof(install), &depth, &isSet);
    for (int p = 0; p < shelf.pathCount; ++p)
    {
        if (SameFolder(shelf.paths[p], install))
        {
            shelf.installIndex = p;
            return;
        }
    }
    if (shelf.pathCount >= MAX_SHELF_PATHS || !FolderExists(install))
        return;
    shelf.installIndex = shelf.pathCount;
    _snprintf(shelf.paths[shelf.pathCount], MAX_TEXT_LENGTH, "%s", install);
    shelf.paths[shelf.pathCount][MAX_TEXT_LENGTH - 1] = '\0';
    shelf.found[shelf.pathCount] = 0;
    shelf.depths[shelf.pathCount] = depth;
    const size_t used = strlen(shelf.pathList);
    _snprintf(shelf.pathList + used, sizeof(shelf.pathList) - used, "%s%s", used > 0 ? ", " : "", install);
    shelf.pathList[sizeof(shelf.pathList) - 1] = '\0';
    shelf.pathCount++;
}

// Whether path is looked in for kind already: one of the library's folders
// for games, one of the shelf's for the rest.
static bool FolderScannedFor(const char *path, FolderKind kind)
{
    if (kind == FOLDER_GAMES)
    {
        for (int i = 0; i < g_libraryFolders.count; ++i)
            if (SameFolder(g_libraryFolders.paths[i], path))
                return true;
        return IsContentFolderPath(path);
    }
    const Shelf &shelf = ShelfFor(kind);
    for (int p = 0; p < shelf.pathCount; ++p)
        if (SameFolder(shelf.paths[p], path))
            return true;
    return false;
}

// ---------------------------------------------------------------------------
// Game list ordering
// ---------------------------------------------------------------------------

// EnumerateInstalledGames returns titles in raw FATX directory order, which is
// roughly the order they were written to the drive - so the list came out
// looking shuffled, with titles sharing a name prefix scattered apart rather
// than sitting together. Sorted by display name instead, which is the only
// order someone scanning for a specific game can actually predict.
//
// Case-insensitive, because FATX preserves whatever case the package's
// metadata used and a case-sensitive sort would file every lowercase title
// after every uppercase one. Ties break on title ID so the order is total and
// stable across launches: two titles genuinely can share a display name, and
// the ID is the thing that tells them apart (which is why the row draws it).
// A game's name as the user sees it: what they renamed it to, or the
// library's own. Only what's shown - the Store, DLC and title updates keep
// going by displayName.
static const char *ShownName(const InstalledGame &game)
{
    const char *renamed = RenamedTo(game.titleId, game.displayName);
    return renamed != NULL ? renamed : game.displayName;
}

//
// By the name shown, so a renamed game files under its new name.
static int CompareGamesByName(const void *a, const void *b)
{
    const InstalledGame *ga = (const InstalledGame *)a;
    const InstalledGame *gb = (const InstalledGame *)b;

    int byName = _stricmp(ShownName(*ga), ShownName(*gb));
    if (byName != 0)
        return byName;

    if (ga->titleId < gb->titleId)
        return -1;
    if (ga->titleId > gb->titleId)
        return 1;
    return 0;
}

// ---------------------------------------------------------------------------
// "Already installed" detection for the game list
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Archive.org auth - IAS3 access key + secret key (archive.org's official,
// script-friendly S3-like API auth: archive.org/services/docs/api/ias3.html),
// not a scraped browser login session.
//
// A from-scratch email/password login (POST /account/login, scrape the
// Set-Cookie session) was tried first and worked right up until the actual
// DLC download, which came back 401 even with a real, well-formed session
// cookie. Turned out every file in msx360gcdlc is marked "private":"true" in
// its own metadata, and archive.org's REAL login is a JS single-page app
// hitting a JSON API (/services/account/login/) with a CSRF token from
// /services/csrf-token - a completely different endpoint/shape than the
// classic form POST this used to do, discovered by inspecting the real
// login page's network traffic. Worse, that page's Content-Security-Policy
// references Google reCAPTCHA, so a scripted login could hit a bot check
// with no way for a console app to solve it.
//
// IAS3 keys sidestep all of that: a permanent access+secret key pair the
// user fetches once, in their own real logged-in browser, from
// archive.org/account/s3.php - the same mechanism archive.org's own "ia"
// CLI tool uses - sent as one "Authorization: LOW <access>:<secret>" header
// (built by BuildIas3AuthHeader). No cookies, no CSRF, no session expiry.
//
// Same plaintext-cache tradeoff as this project's earlier Aurora Lua
// prototype (see the fork's plan notes): convenient on your own console,
// not something to do if others have access to it.
// ---------------------------------------------------------------------------

// The file, read once and kept: every refresh of the shell asked, and
// reading it each time was 20-60 ms while the hard drive was busy. Read
// again after the keys are saved or removed here, and after archive.org
// refuses them - which is how keys replaced over FTP have always been
// picked up.
static bool g_keysRead = false;
static bool g_keysFound = false;
static std::string g_keysAccess, g_keysSecret;

static void ForgetSavedKeys()
{
    g_keysRead = false;
    g_keysFound = false;
    g_keysAccess.clear();
    g_keysSecret.clear();
}

static bool ReadKeysFile(std::string &accessKey, std::string &secretKey)
{
    FILE *f = fopen(CREDENTIALS_FILE, "rb");
    if (f == NULL)
        return false;

    char line1[256] = "";
    char line2[256] = "";
    bool ok = (fgets(line1, sizeof(line1), f) != NULL) && (fgets(line2, sizeof(line2), f) != NULL);
    fclose(f);

    if (!ok)
        return false;

    line1[strcspn(line1, "\r\n")] = '\0';
    line2[strcspn(line2, "\r\n")] = '\0';

    if (line1[0] == '\0' || line2[0] == '\0')
        return false;

    accessKey = line1;
    secretKey = line2;
    return true;
}

static bool LoadSavedKeys(std::string &accessKey, std::string &secretKey)
{
    if (!g_keysRead)
    {
        g_keysFound = ReadKeysFile(g_keysAccess, g_keysSecret);
        g_keysRead = true;
    }
    if (!g_keysFound)
        return false;
    accessKey = g_keysAccess;
    secretKey = g_keysSecret;
    return true;
}

static bool SaveKeys(const std::string &accessKey, const std::string &secretKey)
{
    ForgetSavedKeys();
    FILE *f = fopen(CREDENTIALS_FILE, "wb");
    if (f == NULL)
        return false;

    bool ok = fprintf(f, "%s\n%s\n", accessKey.c_str(), secretKey.c_str()) > 0;
    ok = (fclose(f) == 0) && ok;
    return ok;
}

// Asks for both keys with the on-screen keyboard. accessKey and secretKey come
// in as the current keys (empty when there are none) and go out as the new
// ones.
//
// The access key is offered for editing. The secret key never is - it is not
// put on screen at all - and leaving it blank keeps the current one, so
// correcting a typo in the access key doesn't mean retyping ~40 characters of
// secret. Returns false if either prompt is cancelled or a key ends up empty,
// leaving both strings as they came in.
static bool PromptKeys(std::string &accessKey, std::string &secretKey)
{
    WCHAR currentAccess[128];
    NarrowToWide(accessKey.c_str(), currentAccess, 128);

    std::string typedAccess;
    if (OpenKeyboardToString(XUSER_INDEX_ANY, &typedAccess, TrW(STR_ARCHIVE_ORG_ACCESS_KEY),
                             TrW(STR_FROM_ARCHIVE_ORG_ACCOUNT_S3), currentAccess) != ERROR_SUCCESS)
        return false;
    TrimInPlace(typedAccess);

    const bool haveSecret = !secretKey.empty();

    std::string typedSecret;
    if (OpenKeyboardToString(XUSER_INDEX_ANY, &typedSecret, TrW(STR_ARCHIVE_ORG_SECRET_KEY),
                             haveSecret ? TrW(STR_LEAVE_BLANK_TO_KEEP_YOUR)
                                        : TrW(STR_FROM_ARCHIVE_ORG_ACCOUNT_S3),
                             L"") != ERROR_SUCCESS)
        return false;
    TrimInPlace(typedSecret);

    if (typedSecret.empty())
        typedSecret = secretKey;

    if (typedAccess.empty() || typedSecret.empty())
        return false;

    accessKey = typedAccess;
    secretKey = typedSecret;
    return true;
}

enum KeyEntryOutcome
{
    KEY_ENTRY_SAVED,     // new keys are saved
    KEY_ENTRY_CANCELLED, // backed out of the keyboard - nothing shown yet, the caller may want to say so
    KEY_ENTRY_FAILED     // didn't save, and a screen already said why
};

// The one way keys get entered, from Settings or from a first download: ask
// for them, check them with archive.org, then save them.
//
// Checked before saving so a typo is caught while the keys are still on the
// user's mind, rather than as a failed download later. What happens next
// depends on the verdict:
//   accepted  - saved.
//   rejected  - not saved, since archive.org has said they won't work. Offers
//               to try again with what was typed still in the keyboard, so
//               fixing one character doesn't mean retyping both keys.
//   unchecked - saved anyway. An offline console isn't a reason to refuse
//               keys, and treating "no answer" as "wrong keys" would send
//               someone off to fix the wrong thing.
//
// accessKey and secretKey come in as the current keys (empty if none) and
// go out as whatever was last typed.
static KeyEntryOutcome EnterCheckAndSaveKeys(std::string &accessKey, std::string &secretKey)
{
    for (;;)
    {
        if (!PromptKeys(accessKey, secretKey))
            return KEY_ENTRY_CANCELLED;

        char header[IAS3_AUTH_HEADER_MAX];
        if (!BuildIas3AuthHeader(accessKey, secretKey, header, sizeof(header)))
        {
            if (ShowConfirmUI(Tr(STR_KEYS_TOO_LONG), Tr(STR_THOSE_ARE_TOO_LONG_TO),
                              Tr(STR_COPY_THEM_AGAIN_FROM_ARCHIVE), Tr(STR_TRY_AGAIN)))
                continue;
            return KEY_ENTRY_FAILED;
        }

        RenderStatusFrame(Tr(STR_CHECKING_KEYS), Tr(STR_ASKING_ARCHIVE_ORG_WHETHER_THESE), NULL);

        char reason[160] = "";
        KeyCheckResult check = CheckArchiveOrgKeys(header, reason, sizeof(reason), dprintf);

        if (check == KEYS_REJECTED)
        {
            // archive.org's own wording where it gave one - it can say which
            // of the two keys it objects to.
            if (ShowConfirmUI(Tr(STR_KEYS_NOT_ACCEPTED), Tr(STR_ARCHIVE_ORG_DIDNT_ACCEPT_THOSE),
                              reason[0] != '\0' ? reason : Tr(STR_CHECK_THEM_AT_ARCHIVE_ORG),
                              Tr(STR_TRY_AGAIN)))
                continue;
            return KEY_ENTRY_FAILED;
        }

        if (!SaveKeys(accessKey, secretKey))
        {
            ShowMessageUI(Tr(STR_KEYS_NOT_SAVED), Tr(STR_ARCHIVEORGKEYS_TXT_COULD_NOT_BE),
                          Tr(STR_YOUR_PREVIOUS_KEYS_IF_ANY));
            return KEY_ENTRY_FAILED;
        }

        if (check == KEYS_ACCEPTED)
            ShowMessageUI(Tr(STR_KEYS_SAVED), Tr(STR_ARCHIVE_ORG_ACCEPTED_YOUR_KEYS),
                          Tr(STR_THEYRE_SAVED_ON_THIS_CONSOLE));
        else
            ShowMessageUI(Tr(STR_KEYS_SAVED), Tr(STR_SAVED_BUT_NOT_CHECKED_ARCHIVE),
                          Tr(STR_IF_A_DOWNLOAD_FAILS_CHECK));

        return KEY_ENTRY_SAVED;
    }
}

// ---------------------------------------------------------------------------
// Signing in to archive.org
// ---------------------------------------------------------------------------
//
// Downloads need archive.org's IAS3 keys. Rather than sending people off to
// archive.org/account/s3.php to copy two keys and type them with a
// controller, this asks for the account's email and password and gets the
// keys from archive.org (ArchiveOrgSignIn.h) - the keys are saved, the
// password isn't. Typing the keys is still there, as Use keys.
//
// The email typed is remembered until Omni360 closes, so a wrong password
// doesn't mean typing the address again. Never written anywhere.
static std::string g_signInEmail;

// The email and password, then archive.org's answer. A failure says why and
// offers to try again; true once keys are saved.
static KeyEntryOutcome SignInWithPassword()
{
    for (;;)
    {
        WCHAR lastEmail[256];
        NarrowToWide(g_signInEmail.c_str(), lastEmail, 256);
        std::string email;
        if (OpenKeyboardToString(XUSER_INDEX_ANY, &email, TrW(STR_ARCHIVE_ORG_EMAIL), TrW(STR_ARCHIVE_ORG_EMAIL_HELP),
                                 lastEmail, VKBD_LATIN_EMAIL) != ERROR_SUCCESS)
            return KEY_ENTRY_CANCELLED;
        TrimInPlace(email);
        if (email.empty())
            return KEY_ENTRY_CANCELLED;
        g_signInEmail = email;

        // Hidden as it's typed: VKBD_LATIN_PASSWORD.
        std::string password;
        if (OpenKeyboardToString(XUSER_INDEX_ANY, &password, TrW(STR_ARCHIVE_ORG_PASSWORD),
                                 TrW(STR_ARCHIVE_ORG_PASSWORD_HELP), L"", VKBD_LATIN_PASSWORD) != ERROR_SUCCESS ||
            password.empty())
            return KEY_ENTRY_CANCELLED;

        RenderStatusFrame(Tr(STR_SIGNING_IN), Tr(STR_ASKING_ARCHIVE_ORG), NULL);
        std::string access, secret, screenName, reason;
        const ArchiveOrgSignInResult result =
            ArchiveOrgSignIn(email.c_str(), password.c_str(), access, secret, screenName, reason);
        // Gone as soon as it's used.
        if (!password.empty())
            SecureZeroMemory(&password[0], password.size());
        password.clear();

        if (result == SIGN_IN_OK)
        {
            if (!SaveKeys(access, secret))
            {
                ShowMessageUI(Tr(STR_KEYS_NOT_SAVED), Tr(STR_ARCHIVEORGKEYS_TXT_COULD_NOT_BE),
                              Tr(STR_YOUR_PREVIOUS_KEYS_IF_ANY));
                return KEY_ENTRY_FAILED;
            }
            ShowShellToast(Tr(STR_SIGNED_IN), screenName.empty() ? email.c_str() : screenName.c_str(), UI_TOAST_INFO);
            return KEY_ENTRY_SAVED;
        }

        char message[256];
        const char *heading;
        const char *detail = NULL;
        switch (result)
        {
        case SIGN_IN_NO_ACCOUNT:
            heading = Tr(STR_NO_ACCOUNT_WITH_THAT_EMAIL);
            TrFormat(message, sizeof(message), STR_ARCHIVE_ORG_DOESNT_KNOW, email.c_str());
            break;
        case SIGN_IN_BAD_PASSWORD:
            heading = Tr(STR_WRONG_PASSWORD);
            TrFormat(message, sizeof(message), STR_THAT_PASSWORD_ISNT_RIGHT, email.c_str());
            break;
        case SIGN_IN_WRONG_DETAILS:
            heading = Tr(STR_COULDNT_SIGN_IN);
            TrFormat(message, sizeof(message), STR_EMAIL_OR_PASSWORD_WRONG, email.c_str());
            break;
        case SIGN_IN_REFUSED:
            heading = Tr(STR_ARCHIVE_ORG_DIDNT_SIGN_IN);
            TrFormat(message, sizeof(message), STR_IT_SAID, reason.c_str());
            break;
        default:
            heading = Tr(STR_COULDNT_REACH_ARCHIVE_ORG);
            _snprintf(message, sizeof(message), "%s", Tr(STR_CHECK_THE_CONSOLE_IS_ONLINE));
            break;
        }
        message[sizeof(message) - 1] = '\0';
        if (!ShowConfirmUI(heading, message, detail, Tr(STR_TRY_AGAIN)))
            return KEY_ENTRY_FAILED;
    }
}

// What the phone signed in with (PhoneSignIn.h), taken by the question's
// check each frame.
static std::string g_phoneAccess, g_phoneSecret, g_phoneName;

static bool PhoneSignedIn()
{
    return PhoneSignInDone(g_phoneAccess, g_phoneSecret, g_phoneName);
}

// The page's address as a QR code, one byte a module. Small: the address is
// ~40 characters, a version 3 code (29 modules across) at medium correction.
#define SIGN_IN_QR_VERSION_MAX 6
static unsigned char g_signInQr[(SIGN_IN_QR_VERSION_MAX * 4 + 17) * (SIGN_IN_QR_VERSION_MAX * 4 + 17)];

static int MakeSignInQr(const char *url)
{
    static uint8_t code[qrcodegen_BUFFER_LEN_FOR_VERSION(SIGN_IN_QR_VERSION_MAX)];
    static uint8_t temp[qrcodegen_BUFFER_LEN_FOR_VERSION(SIGN_IN_QR_VERSION_MAX)];
    if (!qrcodegen_encodeText(url, temp, code, qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN, SIGN_IN_QR_VERSION_MAX,
                              qrcodegen_Mask_AUTO, true))
        return 0;
    const int size = qrcodegen_getSize(code);
    for (int y = 0; y < size; ++y)
    {
        for (int x = 0; x < size; ++x)
            g_signInQr[y * size + x] = qrcodegen_getModule(code, x, y) ? 1 : 0;
    }
    return size;
}

// The sign-in question: what downloading needs, and the ways to give it.
// forDownload is a download that was just asked for, rather than the banner
// or Settings - the wording leads with that. Not now leaves things as they
// were; browsing doesn't need an account.
//
// While it's open, a phone can sign in instead (PhoneSignIn.h): the page's
// address is in it as a QR code and in words, and the question closes by
// itself once the phone has signed in.
static KeyEntryOutcome SignInToArchiveOrg(bool forDownload)
{
    for (;;)
    {
        char url[96] = "";
        const bool phone = StartPhoneSignIn(url, sizeof(url));
        const int qrSize = phone ? MakeSignInQr(url) : 0;
        char scan[192];
        if (phone)
            TrFormat(scan, sizeof(scan), STR_SIGN_IN_SCAN, url + 7); // without "http://": it's typed without
        else
            _snprintf(scan, sizeof(scan), "%s", Tr(STR_SIGN_IN_PRIVACY));
        scan[sizeof(scan) - 1] = '\0';

        // labels[0] is the one that goes ahead, on the right.
        const char *labels[3] = { Tr(STR_SIGN_IN), Tr(STR_USE_KEYS), Tr(STR_NOT_NOW) };
        int choice = ShowAlertQrUI(Tr(STR_SIGN_IN_TO_ARCHIVE_ORG),
                                   Tr(forDownload ? STR_SIGN_IN_EXPLAIN_DOWNLOAD : STR_SIGN_IN_EXPLAIN), scan,
                                   labels, 3, 0, g_signInQr, qrSize, phone ? PhoneSignedIn : NULL);
        // A phone that finished as a button was pressed still counts.
        if (choice != ALERT_CLOSED_BY_POLL && phone && PhoneSignedIn())
            choice = ALERT_CLOSED_BY_POLL;
        StopPhoneSignIn();

        if (choice == ALERT_CLOSED_BY_POLL)
        {
            const bool saved = SaveKeys(g_phoneAccess, g_phoneSecret);
            if (!g_phoneSecret.empty())
                SecureZeroMemory(&g_phoneSecret[0], g_phoneSecret.size());
            g_phoneSecret.clear();
            g_phoneAccess.clear();
            if (!saved)
            {
                ShowMessageUI(Tr(STR_KEYS_NOT_SAVED), Tr(STR_ARCHIVEORGKEYS_TXT_COULD_NOT_BE),
                              Tr(STR_YOUR_PREVIOUS_KEYS_IF_ANY));
                return KEY_ENTRY_FAILED;
            }
            ShowShellToast(Tr(STR_SIGNED_IN), g_phoneName.empty() ? Tr(STR_ARCHIVE_ORG_ROW) : g_phoneName.c_str(),
                           UI_TOAST_INFO);
            return KEY_ENTRY_SAVED;
        }

        KeyEntryOutcome outcome;
        if (choice == 0)
        {
            outcome = SignInWithPassword();
        }
        else if (choice == 1)
        {
            std::string access, secret;
            LoadSavedKeys(access, secret);
            outcome = EnterCheckAndSaveKeys(access, secret);
        }
        else
        {
            return KEY_ENTRY_CANCELLED; // Not now, or B
        }
        // Backing out of a keyboard comes back to the question, not out of it.
        if (outcome != KEY_ENTRY_CANCELLED)
            return outcome;
    }
}

// A full drive, said plainly with both numbers. It used to show up only as a
// disk write error in the log, under a generic "download failed" - after the
// download had already filled what space there was.
// "Hdd1:" from "Hdd1:\Content\...", or the fallback if the path names no drive.
static void DriveLabel(const char *path, char *out, size_t outSize, const char *fallback)
{
    DriveOfPath(path, out, outSize);

    if (out[0] == '\0')
    {
        _snprintf(out, outSize, "%s", fallback);
        out[outSize - 1] = '\0';
    }
}

// The sidebar's storage: how full the drive content installs to is, its name
// ("Hdd1"), "402 GB free" and "of 931 GB" - three short lines, since one
// long one doesn't fit beside the ring. used stays negative if the drive
// can't say, which hides it rather than showing a wrong number.
struct StorageStatus
{
    float used;
    char label[16];
    char detail[32];
    char total[32];
};

static void ReadStorageStatus(const char *path, StorageStatus *out)
{
    out->used = -1.0f;
    out->label[0] = '\0';
    out->detail[0] = '\0';
    out->total[0] = '\0';

    const char *colon = strchr(path, ':');
    if (colon == NULL)
        return;

    size_t nameLen = (size_t)(colon - path);
    if (nameLen == 0 || nameLen >= sizeof(out->label) || nameLen + 3 > 32)
        return;

    char root[32];
    memcpy(root, path, nameLen + 1); // through the colon
    root[nameLen + 1] = '\\';
    root[nameLen + 2] = '\0';

    ULARGE_INTEGER freeToCaller, total;
    if (!GetDiskFreeSpaceExA(root, &freeToCaller, &total, NULL) || total.QuadPart == 0)
        return;

    memcpy(out->label, path, nameLen);
    out->label[nameLen] = '\0';
    {
        char withColon[20];
        _snprintf(withColon, sizeof(withColon), "%s:", out->label);
        withColon[sizeof(withColon) - 1] = '\0';
        CanonicalDriveCase(withColon);
        memcpy(out->label, withColon, nameLen);
    }

    char freeText[64] = "", totalText[64] = "";
    FormatBytes(freeToCaller.QuadPart, freeText, sizeof(freeText));
    FormatBytes(total.QuadPart, totalText, sizeof(totalText));
    TrFormat(out->detail, sizeof(out->detail), STR_FREE_SPACE, freeText);
    out->detail[sizeof(out->detail) - 1] = '\0';
    TrFormat(out->total, sizeof(out->total), STR_OF_TOTAL, totalText);
    out->total[sizeof(out->total) - 1] = '\0';

    out->used = (float)(1.0 - (double)freeToCaller.QuadPart / (double)total.QuadPart);
}

static void ShowNotEnoughSpace(const char *path, unsigned long long needed, unsigned long long freeSpace)
{
    char drive[16];
    DriveLabel(path, drive, sizeof(drive), Tr(STR_THE_DRIVE));

    char neededText[64] = "", freeText[64] = "";
    FormatBytes(needed, neededText, sizeof(neededText));
    FormatBytes(freeSpace, freeText, sizeof(freeText));

    char message[160];
    TrFormat(message, sizeof(message), STR_NEEDS_SPACE, neededText, drive, freeText);
    message[sizeof(message) - 1] = '\0';

    ShowMessageUI(Tr(STR_NOT_ENOUGH_SPACE), message, Tr(STR_FREE_UP_SOME_SPACE_ON));
}

static bool GetArchiveOrgAuthHeader(char *authHeader, unsigned long long authHeaderSize)
{
    std::string accessKey, secretKey;

    if (!LoadSavedKeys(accessKey, secretKey))
    {
        // Keys can still be put in ArchiveOrgKeys.txt by hand (access key on
        // line 1, secret on line 2) - LoadSavedKeys above finds them, and
        // nothing is asked.
        dprintf("archive.org sign-in needed for a download\n");

        // Drawn, not printed: the sign-in question, worded for a download
        // that was just asked for. Not now needs no second message - the
        // question already said browsing works without an account.
        KeyEntryOutcome entry = SignInToArchiveOrg(true);
        if (entry == KEY_ENTRY_SAVED && !LoadSavedKeys(accessKey, secretKey))
            entry = KEY_ENTRY_FAILED;

        if (entry != KEY_ENTRY_SAVED)
            return false; // every other outcome has already shown its own screen
    }

    // Saved keys that can't even form a header - hand-edited into something
    // far too long. Said on screen, since the caller now leaves explaining
    // failures to this function.
    if (!BuildIas3AuthHeader(accessKey, secretKey, authHeader, authHeaderSize))
    {
        dprintf("ERROR: could not build auth header from saved keys - delete %s and re-enter them\n", CREDENTIALS_FILE);
        ShowMessageUI(Tr(STR_SAVED_KEYS_UNUSABLE), Tr(STR_THE_SAVED_KEYS_ARE_TOO),
                      Tr(STR_RE_ENTER_THEM_IN_SETTINGS));
        return false;
    }

    return true;
}

// The edition named on a version's line, if it has one: "Grand Theft Auto IV"
// out of "Grand Theft Auto IV  ·  En, Fr, De, Es, It". Empty if it hasn't.
//
// The generator puts the edition first and only when that disc's own title
// differs from the game's (build_releases in make_store_titles.py), so the
// first part is the edition unless it's one of the other things that can lead:
// a list of languages or a revision. Worth getting roughly right rather than
// exactly - it is only ever a second thing to search for, and a string that
// isn't an edition matches nothing.
static void ReleaseEdition(const StoreRelease *release, char *out, size_t outSize)
{
    out[0] = '\0';
    if (release == NULL || release->detail == NULL || release->detail[0] == '\0')
        return;

    const char *end = strstr(release->detail, "  \xC2\xB7  "); // STORE_MIDDOT, defined further down
    const size_t len = (end != NULL) ? (size_t)(end - release->detail) : strlen(release->detail);
    if (len == 0 || len >= outSize)
        return;
    memcpy(out, release->detail, len);
    out[len] = '\0';

    if (strncmp(out, "Rev ", 4) == 0)
    {
        out[0] = '\0';
        return;
    }

    // Languages are two letters a word, comma-separated: "En", "En, Fr, De".
    bool languages = true;
    for (size_t i = 0; i + 1 < len && languages; i += 4)
    {
        if (!isalpha((unsigned char)out[i]) || !isalpha((unsigned char)out[i + 1]))
            languages = false;
        else if (i + 2 < len && (out[i + 2] != ',' || out[i + 3] != ' '))
            languages = false;
    }
    if (languages)
        out[0] = '\0';
}

// ---------------------------------------------------------------------------
// The title update manager
// ---------------------------------------------------------------------------
//
// The game page's Title updates button: the game's installed updates, on or
// set aside (TitleUpdates.h), with the one in use ticked - A on one turns it
// on or off, or deletes it - and "Find more online" at the foot. That's one
// list too: XboxUnity's updates for this copy first, archive.org's once it's
// been searched, all in the same dialog. Picking one downloads it, followed
// in a progress dialog, and turns it on.

static bool EnsureAuthHeader(bool &haveAuth, char *authHeader, unsigned long long authHeaderSize);
static void FormatTransferNumbers(const QueueJobSnapshot &job, char *out, size_t outSize);

// archive.org needs the keys, which main holds.
struct TitleUpdateAuth
{
    bool *haveAuth;
    char *header;
    unsigned long long headerSize;
};

// A download on the Queue, followed in a progress dialog until it finishes -
// its result shown, A to go on - or until B hides it, leaving it running.
// True if it finished installed.
// One frame of the progress dialog with no end in sight, before a lookup
// that holds the thread for a moment - so the dialog says what's happening
// rather than the screen sitting still.
static void ShowWorkingDialog(const char *heading, const char *line)
{
    BeginProgressDialog();
    RenderProgressDialog(heading, line, NULL, -1.0f, UI_BUTTON_B, TrW(STR_BUTTON_BACK));
    EndProgressDialog();
}

static bool FollowJobInDialog(const char *heading, int jobId)
{
    static QueueJobSnapshot jobs[MAX_QUEUE_JOBS > 64 ? MAX_QUEUE_JOBS : 64];
    const bool fileJob = IsFileJobId(jobId);
    bool installed = false;
    BeginProgressDialog();
    for (;;)
    {
        const int count = fileJob ? SnapshotFileJobs(jobs, 64) : SnapshotDownloadQueue(jobs, MAX_QUEUE_JOBS);
        const QueueJobSnapshot *job = NULL;
        for (int i = 0; i < count && job == NULL; ++i)
        {
            if (jobs[i].id == jobId)
                job = &jobs[i];
        }
        if (job == NULL)
            break;

        const bool finished = (job->state == QUEUE_FINISHED);
        char detail[160] = "";
        const char *line;
        float fraction = -1.0f;
        if (finished)
        {
            line = job->resultText;
            _snprintf(detail, sizeof(detail), "%s", job->resultDetail);
            installed = (job->outcome == QUEUE_OUTCOME_INSTALLED || job->outcome == QUEUE_OUTCOME_ALREADY_INSTALLED);
            fraction = installed ? 1.0f : 0.0f;
        }
        else if (job->state == QUEUE_ACTIVE)
        {
            line = job->phase[0] != '\0' ? job->phase : Tr(STR_STARTING);
            FormatTransferNumbers(*job, detail, sizeof(detail));
            fraction = job->fraction;
        }
        else
            line = Tr(STR_TU_WAITING_IN_THE_QUEUE);
        detail[sizeof(detail) - 1] = '\0';

        RenderProgressDialog(heading, line, detail[0] != '\0' ? detail : NULL, fraction,
                             finished ? UI_BUTTON_A : UI_BUTTON_B,
                             finished ? TrW(STR_BUTTON_OK) : TrW(STR_TU_HIDE));
        const UiInput input = PollUiInput();
        if (finished && (input.pressed & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_B)))
        {
            PlayUiSound(UI_SOUND_SELECT);
            if (fileJob)
                MarkFileJobSeen(jobId); // its result was just shown - no popup as well
            break;
        }
        if (!finished && (input.pressed & XINPUT_GAMEPAD_B))
        {
            PlayUiSound(UI_SOUND_BACK);
            break; // hidden: it carries on in the Queue, and its popup says how it went
        }
        PaceFrame();
    }
    EndProgressDialog();
    return installed;
}

// archive.org's search for the game's title updates, with a progress dialog
// while it runs; B stops waiting. How many it found, -1 if archive.org didn't
// answer, -2 if left.
static int SearchArchiveTitleUpdates(const char *gameName, const char *edition, TitleUpdateMatch *out, int max)
{
    const int id = BeginSearch(SEARCH_TITLE_UPDATES, gameName, edition);
    if (id == 0)
        return -1;
    static SearchResult result;
    int found = -2;
    BeginProgressDialog();
    for (;;)
    {
        if (TakeSearchResult(id, &result))
        {
            found = result.count;
            for (int i = 0; i < found && i < max; ++i)
                out[i] = result.updates[i];
            if (found > max)
                found = max;
            break;
        }
        RenderProgressDialog(Tr(STR_TU_SEARCHING_ARCHIVE), gameName, NULL, -1.0f, UI_BUTTON_B, TrW(STR_BUTTON_BACK));
        if (PollUiInput().pressed & XINPUT_GAMEPAD_B)
            break;
        PaceFrame();
    }
    EndProgressDialog();
    return found;
}

// The job archive.org's download queue made for this update, newest first.
static int FindTitleUpdateJob(const char *fileName)
{
    static QueueJobSnapshot jobs[MAX_QUEUE_JOBS];
    const int count = SnapshotDownloadQueue(jobs, MAX_QUEUE_JOBS);
    int id = 0;
    for (int i = 0; i < count; ++i)
    {
        if (jobs[i].kind == QUEUE_JOB_TITLE_UPDATE && strcmp(jobs[i].title, fileName) == 0 && jobs[i].id > id)
            id = jobs[i].id;
    }
    return id;
}

static void ShowOnlineTitleUpdates(unsigned long titleId, const char *gameName, const char *edition,
                                   unsigned long mediaId, TitleUpdateAuth &auth)
{
    ShowWorkingDialog(Tr(STR_TU_LOOKING_ONLINE), Tr(STR_TU_ASKING_XBOXUNITY));
    static UnityTitleUpdate unity[MAX_UNITY_UPDATES];
    static TitleUpdateMatch archive[MAX_TITLE_UPDATE_MATCHES];
    int unityCount = 0;
    const UnityResult unityResult = FindUnityTitleUpdates(titleId, mediaId, unity, MAX_UNITY_UPDATES, &unityCount);
    if (unityResult != UNITY_OK)
        unityCount = 0;

    // Which of these are already here - and, for the installed list, the
    // number each of those is, which their headers don't say.
    static InstalledTitleUpdate installed[MAX_TITLE_UPDATES];
    const int installedCount = ListTitleUpdates(titleId, installed, MAX_TITLE_UPDATES);
    bool have[MAX_UNITY_UPDATES];
    for (int i = 0; i < unityCount; ++i)
    {
        have[i] = false;
        for (int j = 0; j < installedCount; ++j)
        {
            if (_stricmp(unity[i].contentId, installed[j].contentId) == 0)
            {
                have[i] = true;
                if (installed[j].number != unity[i].version)
                    RememberTitleUpdateNumber(unity[i].contentId, unity[i].version);
            }
        }
    }
    int archiveCount = 0;
    bool archiveSearched = false, archiveFailed = false;

    // Nothing from XboxUnity: archive.org straight away, rather than a list
    // with nothing in it but the way there.
    if (unityCount == 0)
    {
        archiveSearched = true;
        archiveCount = SearchArchiveTitleUpdates(gameName, edition, archive, MAX_TITLE_UPDATE_MATCHES);
        if (archiveCount == -2)
            return;
        archiveFailed = archiveCount < 0;
        if (archiveCount < 0)
            archiveCount = 0;
    }

    static char labels[MAX_UNITY_UPDATES + MAX_TITLE_UPDATE_MATCHES][64];
    static char notes[MAX_UNITY_UPDATES + MAX_TITLE_UPDATE_MATCHES][64];
    const char *rowLabels[MAX_UNITY_UPDATES + MAX_TITLE_UPDATE_MATCHES + 1];
    const char *rowNotes[MAX_UNITY_UPDATES + MAX_TITLE_UPDATE_MATCHES + 1];
    int focus = 0;
    for (;;)
    {
        int rows = 0, forCopy = 0;
        for (int i = 0; i < unityCount; ++i, ++rows)
        {
            TrFormat(labels[rows], sizeof(labels[rows]), STR_TU_NUMBERED, TrNum(unity[i].version));
            char size[24] = "";
            if (have[i])
                _snprintf(size, sizeof(size), "%s", Tr(STR_TU_INSTALLED_NOTE));
            else
                FormatBytes(unity[i].size, size, sizeof(size));
            // Another release's: which, so two of the same number can be told apart.
            if (unity[i].forThisCopy)
                _snprintf(notes[rows], sizeof(notes[rows]), "%s", size);
            else
                _snprintf(notes[rows], sizeof(notes[rows]), "%s  \xC2\xB7  %08lX", size, unity[i].mediaId);
            if (unity[i].forThisCopy)
                forCopy++;
        }
        for (int i = 0; i < archiveCount; ++i, ++rows)
        {
            if (archive[i].version > 0)
                TrFormat(labels[rows], sizeof(labels[rows]), STR_TU_NUMBERED, TrNum(archive[i].version));
            else
                _snprintf(labels[rows], sizeof(labels[rows]), "%s", archive[i].filename);
            char size[24] = "";
            FormatBytes(archive[i].size, size, sizeof(size));
            _snprintf(notes[rows], sizeof(notes[rows]), "%s%s%s  \xC2\xB7  Internet Archive", archive[i].region,
                      archive[i].region[0] != '\0' ? "  \xC2\xB7  " : "", size);
        }
        for (int i = 0; i < rows; ++i)
        {
            labels[i][sizeof(labels[i]) - 1] = notes[i][sizeof(notes[i]) - 1] = '\0';
            rowLabels[i] = labels[i];
            rowNotes[i] = notes[i];
        }
        int total = rows;
        if (!archiveSearched)
        {
            rowLabels[total] = Tr(STR_TU_SEARCH_ARCHIVE_TOO);
            rowNotes[total++] = NULL;
        }

        const char *message;
        if (rows == 0)
            message = Tr(archiveFailed ? STR_TU_NOTHING_ANSWERED : STR_TU_NOTHING_ONLINE);
        else if (unityCount == 0)
            message = Tr(STR_TU_FROM_ARCHIVE);
        else if (forCopy > 0)
            message = Tr(STR_TU_FOR_YOUR_COPY);
        else
            message = Tr(mediaId == 0 ? STR_TU_COPY_NOT_KNOWN : STR_TU_NONE_FOR_YOUR_COPY);
        char listHeading[192];
        TrFormat(listHeading, sizeof(listHeading), STR_DIALOG_UPDATES_FOR, gameName);
        if (total == 0)
        {
            ShowAlertUI(listHeading, message, NULL, NULL, NULL);
            return;
        }

        const int picked = ShowAlertListUI(listHeading, message, rowLabels, rowNotes, total, focus, NULL);
        if (picked < 0)
            return;
        focus = picked;

        if (picked == rows)
        {
            // Search archive.org too: its results join this list.
            archiveSearched = true;
            archiveCount = SearchArchiveTitleUpdates(gameName, edition, archive, MAX_TITLE_UPDATE_MATCHES);
            archiveFailed = archiveCount == -1;
            if (archiveCount < 0)
            {
                if (archiveFailed)
                    ShowShellToast(Tr(STR_TU_ARCHIVE_DIDNT_ANSWER), gameName, UI_TOAST_ERROR);
                archiveSearched = !archiveFailed ? false : true;
                archiveCount = 0;
            }
            focus = unityCount;
            continue;
        }

        char heading[160];
        _snprintf(heading, sizeof(heading), "%s  \xC2\xB7  %s", gameName, labels[picked]);
        heading[sizeof(heading) - 1] = '\0';

        if (picked < unityCount)
        {
            // XboxUnity's: its file name and URL, the MD5 and exact size it's
            // checked by, then the download - checked, installed, turned on.
            const UnityTitleUpdate &u = unity[picked];
            ShowWorkingDialog(heading, Tr(STR_TU_ASKING_XBOXUNITY));
            char fileName[128], url[300], md5[48], folder[MAX_TEXT_LENGTH];
            unsigned long long size = 0;
            if (!UnityTitleUpdateFile(titleId, u, fileName, sizeof(fileName), url, sizeof(url)) ||
                !UnityTitleUpdateMd5(u, md5, sizeof(md5), &size))
            {
                ShowAlertUI(Tr(STR_TU_XBOXUNITY_DIDNT_ANSWER), Tr(STR_TU_TRY_AGAIN_LATER), NULL, NULL, NULL);
                continue;
            }
            TitleUpdateFolderFor(titleId, fileName, g_contentBase, folder, sizeof(folder));
            RememberTitleUpdateNumber(u.contentId, u.version);
            const int jobId = EnqueueTitleUpdateDownload(url, folder, fileName, md5, size, titleId, heading);
            if (jobId == 0)
            {
                ShowShellToast(Tr(STR_FILES_QUEUE_FULL), Tr(STR_FILES_TRY_AGAIN_WHEN), UI_TOAST_ERROR);
                continue;
            }
            FollowJobInDialog(heading, jobId);
            return;
        }

        // archive.org's: the download queue's job, followed here. It installs into 000B0000 as it always has;
        // once it's in, it's turned on and anything else set aside - found
        // as the one that wasn't there before.
        const TitleUpdateMatch &a = archive[picked - unityCount];
        if (!EnsureAuthHeader(*auth.haveAuth, auth.header, auth.headerSize))
            continue;
        static InstalledTitleUpdate before[MAX_TITLE_UPDATES];
        const int beforeCount = ListTitleUpdates(titleId, before, MAX_TITLE_UPDATES);
        const EnqueueResult queued = EnqueueTitleUpdate(a, gameName, titleId, auth.header);
        const int jobId = FindTitleUpdateJob(a.filename);
        if ((queued != ENQUEUE_ADDED && queued != ENQUEUE_ALREADY_QUEUED) || jobId == 0)
        {
            ShowShellToast(Tr(STR_FILES_QUEUE_FULL), Tr(STR_FILES_TRY_AGAIN_WHEN), UI_TOAST_ERROR);
            continue;
        }
        if (FollowJobInDialog(heading, jobId))
        {
            static InstalledTitleUpdate after[MAX_TITLE_UPDATES];
            const int afterCount = ListTitleUpdates(titleId, after, MAX_TITLE_UPDATES);
            for (int i = 0; i < afterCount; ++i)
            {
                bool isNew = after[i].on;
                for (int j = 0; j < beforeCount && isNew; ++j)
                    isNew = _stricmp(before[j].path, after[i].path) != 0;
                if (isNew)
                {
                    TurnOnTitleUpdate(titleId, after[i]);
                    break;
                }
            }
        }
        return;
    }
}

static void ManageTitleUpdatesHeld(unsigned long titleId, const char *gameName, const char *edition,
                                   unsigned long mediaId, TitleUpdateAuth &auth);

static void ManageTitleUpdates(unsigned long titleId, const char *gameName, const char *edition,
                               unsigned long mediaId, TitleUpdateAuth &auth)
{
    // Every dialog from here - the list, what to do with one, looking
    // online, a download's progress - over the game page, not each other.
    HoldDialogBackdrop();
    ManageTitleUpdatesHeld(titleId, gameName, edition, mediaId, auth);
    ReleaseDialogBackdrop();
}

static void ManageTitleUpdatesHeld(unsigned long titleId, const char *gameName, const char *edition,
                                   unsigned long mediaId, TitleUpdateAuth &auth)
{
    static InstalledTitleUpdate updates[MAX_TITLE_UPDATES];
    static char notes[MAX_TITLE_UPDATES][48];
    const char *labels[MAX_TITLE_UPDATES + 1];
    const char *rowNotes[MAX_TITLE_UPDATES + 1];
    int icons[MAX_TITLE_UPDATES + 1];
    int focus = 0;

    for (;;)
    {
        const int count = ListTitleUpdates(titleId, updates, MAX_TITLE_UPDATES);
        int onCount = 0;
        for (int i = 0; i < count; ++i)
        {
            // The heading already names the game, so a row from "Title
            // Update" on - "Title Update #3" of "Halo 3 FINAL (English)
            // Title Update #3" - when the header's name has those words.
            const char *name = updates[i].name;
            for (const char *p = name; *p != '\0'; ++p)
            {
                if (_strnicmp(p, "Title Update", 12) == 0)
                {
                    name = p;
                    break;
                }
            }
            if (updates[i].number > 0)
            {
                TrFormat(notes[i], sizeof(notes[i]), STR_TU_NUMBERED, TrNum((long)updates[i].number));
                notes[i][sizeof(notes[i]) - 1] = '\0';
                labels[i] = notes[i];
            }
            else
                labels[i] = name[0] != '\0' ? name : Tr(STR_TU_UNNAMED);
            rowNotes[i] = NULL;
            icons[i] = updates[i].on ? UI_ICON_CHECK : UI_ICON_FILE;
            if (updates[i].on)
                onCount++;
        }
        labels[count] = Tr(STR_TU_FIND_MORE_ONLINE);
        rowNotes[count] = NULL;
        icons[count] = UI_ICON_NONE;

        const char *message = count == 0      ? Tr(STR_TU_NONE_INSTALLED)
                              : onCount > 1   ? Tr(STR_TU_MORE_THAN_ONE_ON)
                              : onCount == 0  ? Tr(STR_TU_NONE_ON)
                                              : Tr(STR_TU_THE_TICKED_ONE);
        char heading[192];
        TrFormat(heading, sizeof(heading), STR_DIALOG_UPDATES_FOR, gameName);
        const int picked = ShowAlertListUI(heading, message, labels, rowNotes, count + 1, focus, icons);
        if (picked < 0)
            return;
        if (picked == count)
        {
            // Online, in this same dialog; back to this list afterwards,
            // which then has what was downloaded.
            ShowOnlineTitleUpdates(titleId, gameName, edition, mediaId, auth);
            focus = 0;
            continue;
        }
        focus = picked;

        // What to do with that one.
        const InstalledTitleUpdate u = updates[picked];
        char size[24] = "", detail[128];
        FormatBytes(u.size, size, sizeof(size));
        TrFormat(detail, sizeof(detail), STR_TU_DETAIL, TrNum((long)u.version), size, u.drive);
        detail[sizeof(detail) - 1] = '\0';
        const char *actions[2] = { Tr(u.on ? STR_TU_TURN_OFF : STR_TU_TURN_ON), Tr(STR_FILES_DELETE) };
        const int action = ShowAlertListUI(labels[picked], detail, actions, NULL, 2, 0, NULL);
        if (action == 0)
        {
            const bool ok = u.on ? TurnOffTitleUpdate(titleId, u) : TurnOnTitleUpdate(titleId, u);
            if (!ok)
                ShowAlertUI(Tr(STR_TU_COULDNT_SWITCH), Tr(STR_TU_COULDNT_SWITCH_DETAIL), u.name, NULL, NULL);
        }
        else if (action == 1 && ShowConfirmUI(Tr(STR_FILES_DELETE_QUESTION), u.name, Tr(STR_TU_DELETE_DETAIL),
                                              Tr(STR_FILES_DELETE)))
        {
            if (!DeleteTitleUpdate(u))
                ShowAlertUI(Tr(STR_FILES_COULDNT_DELETE), Tr(STR_FILES_NAME_TAKEN_OR_IN_USE), u.name, NULL, NULL);
            focus = 0;
        }
    }
}

// ---------------------------------------------------------------------------
// DLC, in dialogs over the game page
// ---------------------------------------------------------------------------
//
// Find DLC: what's installed for the game on every drive, each to delete, and
// "Find more online" - archive.org's packs for it in the same dialog, one
// picked downloading on the Queue with its progress followed right there.
// Back to the installed list afterwards, with what came down in it.

// Up with every removal or download from these dialogs and Storage's pages,
// so a game page asks the drive again whether there's anything to manage.
static int g_storageRemovals = 0;

// archive.org's DLC packs for the game, with a progress dialog while it
// looks; B stops waiting. How many, -1 if archive.org didn't answer, -2 if left.
static int SearchArchiveDlc(const char *gameName, const char *edition, DlcRarMatch *out, int max)
{
    const int id = BeginSearch(SEARCH_DLC, gameName, edition);
    if (id == 0)
        return -1;
    static SearchResult result;
    int found = -2;
    BeginProgressDialog();
    for (;;)
    {
        if (TakeSearchResult(id, &result))
        {
            found = result.count;
            for (int i = 0; i < found && i < max; ++i)
                out[i] = result.packs[i];
            if (found > max)
                found = max;
            break;
        }
        RenderProgressDialog(Tr(STR_TU_SEARCHING_ARCHIVE), gameName, NULL, -1.0f, UI_BUTTON_B, TrW(STR_BUTTON_BACK));
        if (PollUiInput().pressed & XINPUT_GAMEPAD_B)
            break;
        PaceFrame();
    }
    EndProgressDialog();
    return found;
}

// The download queue's newest job for this pack.
static int FindDlcPackJob(const char *fileName)
{
    static QueueJobSnapshot jobs[MAX_QUEUE_JOBS];
    const int count = SnapshotDownloadQueue(jobs, MAX_QUEUE_JOBS);
    int id = 0;
    for (int i = 0; i < count; ++i)
    {
        if (jobs[i].kind == QUEUE_JOB_DLC_PACK && strcmp(jobs[i].title, fileName) == 0 && jobs[i].id > id)
            id = jobs[i].id;
    }
    return id;
}

// An archive.org file name as a name to read: "Sonic.The.Hedgehog.DLC.RF.
// X360-ZTM.rar" reads "Sonic The Hedgehog DLC RF X360" - no extension, dots
// and underscores as spaces, and no release group after the last hyphen.
static void DlcPackDisplayName(const char *fileName, char *out, size_t outSize)
{
    _snprintf(out, outSize, "%s", fileName);
    out[outSize - 1] = '\0';

    char *dot = strrchr(out, '.');
    if (dot != NULL && (_stricmp(dot, ".rar") == 0 || _stricmp(dot, ".zip") == 0 || _stricmp(dot, ".7z") == 0))
        *dot = '\0';

    // A group is one word in capitals after the last hyphen - "-ZTM", not
    // the "-Man" of "Spider-Man".
    char *dash = strrchr(out, '-');
    if (dash != NULL && dash > out && dash[1] != '\0' && strlen(dash + 1) <= 12)
    {
        bool group = true;
        for (const char *p = dash + 1; *p != '\0' && group; ++p)
            group = (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9');
        if (group)
            *dash = '\0';
    }

    size_t o = 0;
    for (size_t i = 0; out[i] != '\0'; ++i)
    {
        char c = (out[i] == '.' || out[i] == '_') ? ' ' : out[i];
        if (c == ' ' && (o == 0 || out[o - 1] == ' '))
            continue;
        out[o++] = c;
    }
    while (o > 0 && out[o - 1] == ' ')
        o--;
    out[o] = '\0';
    if (o == 0)
        _snprintf(out, outSize, "%s", fileName); // nothing left: show it as it is
    out[outSize - 1] = '\0';
}

// Defined with the pages below.
static void StorageBytes(unsigned long long bytes, char *out, size_t outSize);
static void StepSelection(WORD nav, int count, int &selected);
static int AddHint(UiHint *hints, int count, UiButton button, const WCHAR *label, const WCHAR *shortLabel);
#ifndef STORE_MIDDOT
#define STORE_MIDDOT "  \xC2\xB7  "
#endif

// ---------------------------------------------------------------------------
// Picking from a DLC pack: what's in it, by name, before any of it downloads
// ---------------------------------------------------------------------------
//
// The pack's file list is read (one small request a member), then each
// member's own name and picture from its first few KB (PeekDlcMembers), and
// the list is shown with a checkbox a row - the Storage list's layout. What's
// ticked goes in the pack's picks; the worker installs just those.

static DlcMember g_pickMembers[MAX_DLC_MEMBERS];
static DlcMemberPeek g_pickPeeks[MAX_DLC_MEMBERS];
static const char *g_pickHeading = NULL;
static bool g_pickCancelled = false;

// A frame of the reading dialog, and B to cancel - from the list and peek
// callbacks, which run between requests on this thread.
static bool PickReadingFrame(const char *line, float fraction)
{
    RenderProgressDialog(g_pickHeading, line, NULL, fraction, UI_BUTTON_B, TrW(STR_BUTTON_CANCEL));
    const UiInput input = PollUiInput();
    if (input.pressed & XINPUT_GAMEPAD_B)
    {
        PlayUiSound(UI_SOUND_BACK);
        g_pickCancelled = true;
    }
    return !g_pickCancelled;
}

static bool PickListProgress(unsigned long long scanned, unsigned long long size, int files, int avatars)
{
    (void)files;
    (void)avatars;
    return PickReadingFrame(Tr(STR_DLC_READING_PACK), size > 0 ? (float)((double)scanned / (double)size) : -1.0f);
}

static bool PickPeekProgress(int done, int total)
{
    char n1[16], n2[16], line[96];
    _snprintf(n1, sizeof(n1), "%d", done + 1);
    n1[sizeof(n1) - 1] = '\0';
    _snprintf(n2, sizeof(n2), "%d", total);
    n2[sizeof(n2) - 1] = '\0';
    TrFormat(line, sizeof(line), STR_DLC_READING_NAMES, n1, n2);
    return PickReadingFrame(line, total > 0 ? (float)done / (float)total : -1.0f);
}

// What kind of content a member is, from its folder: TitleID\ContentType\ID.
static StringId PickedKind(const DlcMember &member)
{
    const char *slash = strchr(member.contentPath, '\\');
    const unsigned long type = (slash != NULL) ? strtoul(slash + 1, NULL, 16) : 0;
    if (type == 0x000B0000)
        return STR_STORAGE_KIND_UPDATE;
    if (type == 0x000D0000 || type == 0x00080000)
        return STR_STORAGE_KIND_GAME;
    return STR_STORAGE_KIND_DLC;
}

// Lists what's in pack and lets them tick what they want, setting its picks.
// False if they backed out. A pack of one file, or one whose list couldn't
// be read, is left whole - the queue then installs it, or says why it can't,
// as it always has.
static bool PickDlcMembers(DlcRarMatch &pack, const char *packName, unsigned long titleId, const char *authHeader)
{
    pack.pickOf = 0;
    memset(pack.picks, 0, sizeof(pack.picks));

    g_pickHeading = packName;
    g_pickCancelled = false;
    BeginProgressDialog();
    PickReadingFrame(Tr(STR_DLC_READING_PACK), -1.0f);
    const int count = ListDlcMembers(pack, g_pickMembers, MAX_DLC_MEMBERS, authHeader, dprintf, PickListProgress);
    if (g_pickCancelled)
    {
        EndProgressDialog();
        return false;
    }
    if (count <= 1)
    {
        EndProgressDialog();
        return true;
    }

    PeekDlcMembers(pack, g_pickMembers, count, authHeader, g_pickPeeks, dprintf, PickPeekProgress);
    EndProgressDialog();
    if (g_pickCancelled)
    {
        FreeDlcMemberPeeks(g_pickPeeks, count);
        return false;
    }

    static StorageListRowView rows[MAX_DLC_MEMBERS];
    static char names[MAX_DLC_MEMBERS][128];
    static char sizes[MAX_DLC_MEMBERS][32];
    static bool installed[MAX_DLC_MEMBERS];
    static bool checked[MAX_DLC_MEMBERS];
    static const unsigned char *pngs[MAX_DLC_MEMBERS];
    static unsigned long pngSizes[MAX_DLC_MEMBERS];

    const std::string contentBase(g_contentBase);
    unsigned long long total = 0;
    bool unnamed = false;
    for (int i = 0; i < count; ++i)
    {
        if (g_pickPeeks[i].name[0] != '\0')
            _snprintf(names[i], sizeof(names[i]), "%s", g_pickPeeks[i].name);
        else
        {
            char n[16];
            _snprintf(n, sizeof(n), "%d", i + 1);
            n[sizeof(n) - 1] = '\0';
            TrFormat(names[i], sizeof(names[i]), STR_DLC_ITEM_N, n);
            unnamed = true;
        }
        names[i][sizeof(names[i]) - 1] = '\0';
        StorageBytes(g_pickMembers[i].unpSize, sizes[i], sizeof(sizes[i]));
        installed[i] = DlcMemberIsInstalled(g_pickMembers[i], contentBase);
        checked[i] = !installed[i];
        pngs[i] = g_pickPeeks[i].png;
        pngSizes[i] = g_pickPeeks[i].pngSize;
        total += g_pickMembers[i].unpSize;
    }
    SetStoragePartArt(pngs, pngSizes, count);

    char subtitle[96], itemCount[32], totalText[32];
    TrCount(itemCount, sizeof(itemCount), STR_DLC_ITEMS_ONE, STR_DLC_ITEMS, count);
    StorageBytes(total, totalText, sizeof(totalText));
    _snprintf(subtitle, sizeof(subtitle), "%s" STORE_MIDDOT "%s", itemCount, totalText);
    subtitle[sizeof(subtitle) - 1] = '\0';

    int selected = 0, scroll = 0;
    bool chosen = false;
    for (;;)
    {
        int picked = 0, open = 0;
        unsigned long long pickedBytes = 0;
        bool all = true;
        for (int i = 0; i < count; ++i)
        {
            StorageListRowView &v = rows[i];
            v.name = names[i];
            v.size = sizes[i];
            v.detail = installed[i] ? Tr(STR_INSTALLED) : Tr(PickedKind(g_pickMembers[i]));
            v.checked = checked[i];
            v.leftover = false;
            v.libraryIndex = -1;
            v.titleId = titleId;
            v.artIndex = pngs[i] != NULL ? i : -1;
            if (!installed[i])
            {
                open++;
                all = all && checked[i];
            }
            if (checked[i])
            {
                picked++;
                pickedBytes += g_pickMembers[i].unpSize;
            }
        }

        static char pickedCount[48], pickedSize[32];
        TrCount(pickedCount, sizeof(pickedCount), STR_STORAGE_SELECTED_ONE, STR_STORAGE_SELECTED, picked);
        StorageBytes(pickedBytes, pickedSize, sizeof(pickedSize));

        StorageListView view;
        memset(&view, 0, sizeof(view));
        view.title = packName;
        view.subtitle = subtitle;
        view.rows = rows;
        view.count = count;
        view.selected = selected;
        view.scroll = scroll;
        view.pickedCount = pickedCount;
        view.pickedSize = pickedSize;
        view.note = unnamed ? Tr(STR_DLC_SOME_UNNAMED) : Tr(STR_DLC_PICK_NOTE);

        UiHint hints[5];
        int hintCount = 0;
        if (!installed[selected])
            hintCount = AddHint(hints, hintCount, UI_BUTTON_A,
                                checked[selected] ? TrW(STR_STORAGE_DESELECT) : TrW(STR_SELECT), NULL);
        if (picked > 0)
            hintCount = AddHint(hints, hintCount, UI_BUTTON_X, TrW(STR_DLC_DOWNLOAD_PICKED), NULL);
        if (open > 0)
            hintCount = AddHint(hints, hintCount, UI_BUTTON_Y,
                                all ? TrW(STR_STORAGE_CLEAR_SELECTION) : TrW(STR_STORAGE_SELECT_ALL), NULL);
        hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_BUTTON_BACK), NULL);

        RenderStorageListFrame(view, hints, hintCount);
        selected = view.selected;
        scroll = view.scroll;

        const UiInput input = PollUiInput();
        if (input.pressed & XINPUT_GAMEPAD_B)
        {
            PlayUiSound(UI_SOUND_BACK);
            break;
        }
        StepSelection(input.nav, count, selected);
        if ((input.pressed & XINPUT_GAMEPAD_A) && !installed[selected])
        {
            checked[selected] = !checked[selected];
            PlayUiSound(UI_SOUND_SELECT);
        }
        else if ((input.pressed & XINPUT_GAMEPAD_Y) && open > 0)
        {
            for (int i = 0; i < count; ++i)
                checked[i] = !installed[i] && !all;
            PlayUiSound(UI_SOUND_SELECT);
        }
        else if ((input.pressed & XINPUT_GAMEPAD_X) && picked > 0)
        {
            PlayUiSound(UI_SOUND_SELECT);
            // Every one that isn't installed: the whole pack, as before -
            // the installed ones are skipped either way.
            if (picked < open)
            {
                pack.pickOf = count;
                for (int i = 0; i < count; ++i)
                {
                    if (checked[i])
                        pack.picks[i / 32] |= 1UL << (i % 32);
                }
            }
            chosen = true;
            break;
        }

        // Paced as the main loop is.
        PaceFrame();
    }

    SetStoragePartArt(NULL, NULL, 0);
    FreeDlcMemberPeeks(g_pickPeeks, count);
    return chosen;
}

// The packs on archive.org: one picked is queued and followed. True if
// something was queued, so the installed list is read again.
static bool ShowOnlineDlc(unsigned long titleId, const char *gameName, const char *edition, TitleUpdateAuth &auth)
{
    static DlcRarMatch packs[MAX_DLC_RAR_MATCHES];
    const int count = SearchArchiveDlc(gameName, edition, packs, MAX_DLC_RAR_MATCHES);
    if (count == -2)
        return false;
    if (count <= 0)
    {
        ShowAlertUI(gameName, Tr(count < 0 ? STR_DLC_ARCHIVE_DIDNT_ANSWER : STR_DLC_NOTHING_ONLINE), NULL, NULL, NULL);
        return false;
    }

    static char notes[MAX_DLC_RAR_MATCHES][64];
    static char names[MAX_DLC_RAR_MATCHES][MAX_PATH];
    const char *labels[MAX_DLC_RAR_MATCHES];
    const char *rowNotes[MAX_DLC_RAR_MATCHES];
    int best = 0;
    for (int i = 1; i < count; ++i)
    {
        if (packs[i].score > packs[best].score)
            best = i;
    }
    for (int i = 0; i < count; ++i)
        DlcPackDisplayName(packs[i].filename, names[i], sizeof(names[i]));
    for (int i = 0; i < count; ++i)
    {
        char size[24] = "";
        FormatBytes(packs[i].size, size, sizeof(size));
        // The closest one is marked, rather than every row carrying a score.
        if (i == best)
            TrFormat(notes[i], sizeof(notes[i]), STR_DLC_PACK_BEST, size);
        else
            _snprintf(notes[i], sizeof(notes[i]), "%s", size);
        notes[i][sizeof(notes[i]) - 1] = '\0';

        // Two files that tidy to the same name keep their own, so they can
        // be told apart.
        bool twin = false;
        for (int j = 0; j < count && !twin; ++j)
            twin = (j != i && strcmp(names[i], names[j]) == 0);
        labels[i] = twin ? packs[i].filename : names[i];
        rowNotes[i] = notes[i];
    }

    // A pack, then what's in it; backing out of that comes back here.
    DlcRarMatch pack;
    int focus = 0;
    for (;;)
    {
        const int picked =
            ShowAlertListExUI(gameName, Tr(STR_DLC_FROM_ARCHIVE), labels, rowNotes, count, focus, NULL, NULL, true);
        if (picked < 0)
            return false;
        if (!EnsureAuthHeader(*auth.haveAuth, auth.header, auth.headerSize))
            return false;
        focus = picked;
        pack = packs[picked];
        if (PickDlcMembers(pack, labels[picked], titleId, auth.header))
            break;
    }

    const EnqueueResult queued = EnqueueDlcPack(pack, gameName, titleId, auth.header);
    const int jobId = FindDlcPackJob(pack.filename);
    if ((queued != ENQUEUE_ADDED && queued != ENQUEUE_ALREADY_QUEUED) || jobId == 0)
    {
        ShowShellToast(Tr(STR_FILES_QUEUE_FULL), Tr(STR_FILES_TRY_AGAIN_WHEN), UI_TOAST_ERROR);
        return false;
    }
    char heading[200];
    _snprintf(heading, sizeof(heading), "%s  \xC2\xB7  %s", Tr(STR_FIND_DLC), gameName);
    heading[sizeof(heading) - 1] = '\0';
    FollowJobInDialog(heading, jobId);
    return true;
}

static void ManageDlcHeld(unsigned long titleId, const char *gameName, const char *edition, TitleUpdateAuth &auth)
{
    static StoragePart parts[STORAGE_MAX_PARTS];
    static int partCount = 0;
    static char notes[STORAGE_MAX_PARTS][64];
    const char *labels[STORAGE_MAX_PARTS + 2];
    const char *rowNotes[STORAGE_MAX_PARTS + 2];
    int icons[STORAGE_MAX_PARTS + 2];
    int kinds[STORAGE_MAX_PARTS + 2];

    for (;;)
    {
        // Every drive's, only the DLC.
        static StoragePart all[STORAGE_MAX_PARTS];
        FreeTitleParts(parts, partCount);
        partCount = 0;
        unsigned long long total = 0;
        for (int d = 0; d < STORAGE_MAX_DRIVES && titleId != 0; ++d)
        {
            const int n = ListTitleParts(titleId, d, all, STORAGE_MAX_PARTS);
            for (int i = 0; i < n; ++i)
            {
                if (all[i].kind == STORAGE_DLC && partCount < STORAGE_MAX_PARTS)
                {
                    parts[partCount] = all[i];
                    all[i].art = NULL; // moved
                    total += parts[partCount].bytes;
                    partCount++;
                }
            }
            FreeTitleParts(all, n);
        }

        // Find more online - the one thing to pick - then what's installed,
        // under its heading, to read. Removing it is Manage's.
        int rows = 0;
        labels[rows] = Tr(STR_TU_FIND_MORE_ONLINE);
        rowNotes[rows] = NULL;
        icons[rows] = UI_ICON_NONE;
        kinds[rows++] = ALERT_ROW_PICK;
        if (partCount > 0)
        {
            labels[rows] = Tr(STR_DLC_INSTALLED_HEADING);
            rowNotes[rows] = NULL;
            icons[rows] = UI_ICON_NONE;
            kinds[rows++] = ALERT_ROW_HEADING;
        }
        for (int i = 0; i < partCount; ++i, ++rows)
        {
            char size[24] = "";
            FormatBytes(parts[i].bytes, size, sizeof(size));
            _snprintf(notes[i], sizeof(notes[i]), "%s  \xC2\xB7  %s", size, StorageDriveName(parts[i].drive));
            notes[i][sizeof(notes[i]) - 1] = '\0';
            labels[rows] = parts[i].name;
            rowNotes[rows] = notes[i];
            icons[rows] = UI_ICON_FILE;
            kinds[rows] = ALERT_ROW_INFO;
        }

        char message[160], size[24] = "";
        FormatBytes(total, size, sizeof(size));
        if (partCount == 0)
            TrFormat(message, sizeof(message), STR_DLC_NONE_INSTALLED);
        else
            TrCount(message, sizeof(message), STR_DLC_INSTALLED_ONE, STR_DLC_INSTALLED, partCount, size);

        char heading[192];
        TrFormat(heading, sizeof(heading), STR_DIALOG_DLC_FOR, gameName);
        const int picked = ShowAlertListExUI(heading, message, labels, rowNotes, rows, 0, icons, kinds, false);
        if (picked != 0)
            break; // B - the installed rows can't be picked
        if (ShowOnlineDlc(titleId, gameName, edition, auth))
            g_storageRemovals++; // the game page looks again
    }
    FreeTitleParts(parts, partCount);
    partCount = 0;
}

static void ManageDlc(unsigned long titleId, const char *gameName, const char *edition, TitleUpdateAuth &auth)
{
    // Every dialog from here over the game page, not each other - as the
    // title updates' are.
    HoldDialogBackdrop();
    if (titleId == 0)
        ShowOnlineDlc(titleId, gameName, edition, auth); // nothing to look for installed by
    else
        ManageDlcHeld(titleId, gameName, edition, auth);
    ReleaseDialogBackdrop();
}

// ---------------------------------------------------------------------------
// The installed library
// ---------------------------------------------------------------------------

// The scanned library, replaced whenever the games folder changes.

// Goes up with every scan on the UI thread, so a scan startup left running
// behind the library can tell it's been overtaken.
static int g_libraryGeneration = 0;

// ---------------------------------------------------------------------------
// Favourites and renames, per library game
// ---------------------------------------------------------------------------
//
// GameMarks.h's answers for each game in the library, worked out again only
// when the library or the marks change - the grid wants them every frame.

static const char *g_shownNames[MAX_INSTALLED_GAMES]; // a rename, or NULL
static int g_favouriteOrder[MAX_INSTALLED_GAMES];     // the favourites, as library indexes, in its order
static int g_favouriteShown = 0;

// Games' filters, across the top as the dashboard's library has them: every
// game, or one kind. A kind with no games isn't offered, and with fewer than
// two kinds there is nothing to choose between, so no row at all.
enum LibraryFilter
{
    LIBRARY_FILTER_ALL,
    LIBRARY_FILTER_360,
    LIBRARY_FILTER_XBOX,
    LIBRARY_FILTER_ARCADE,
    LIBRARY_FILTER_INDIE,
    LIBRARY_FILTER_COUNT
};
static int g_filterOrder[MAX_INSTALLED_GAMES]; // the chosen kind's games, as library indexes
static int g_filterShown = 0;
static int g_filterOffered[LIBRARY_FILTER_COUNT]; // the filters the row shows, as LibraryFilter
static int g_filterOfferedCount = 0;              // 0: no row
static const char *g_filterLabels[LIBRARY_FILTER_COUNT];

// Which filter a game falls under, by its content type: Arcade and indie
// games have their own; an Original Xbox game is one whether it's a package
// or a folder; everything else - discs installed, Games on Demand, demos,
// extracted folders - is an Xbox 360 game.
static LibraryFilter FilterOfGame(const InstalledGame &game)
{
    switch (game.contentType)
    {
    case 0x00005000: return LIBRARY_FILTER_XBOX;
    case 0x000D0000: return LIBRARY_FILTER_ARCADE;
    case 0x000E0000: return LIBRARY_FILTER_INDIE;
    case INDIE_GAMES_CONTENT_TYPE: return LIBRARY_FILTER_INDIE; // see NameIndieGames
    default:         return LIBRARY_FILTER_360;
    }
}
static int g_marksVersion = 0; // up with every favourite or rename made here

// The media ID of the title's installed copy - which release it is, for
// XboxUnity to match updates by. 0 when it isn't installed or can't be read.
static unsigned long InstalledMediaId(const Library &lib, unsigned long titleId)
{
    for (int i = 0; i < lib.count; ++i)
    {
        unsigned long mediaId = 0;
        if (lib.games[i].titleId == titleId &&
            ReadGameMediaId(lib.games[i].packagePath, lib.games[i].folder, &mediaId))
            return mediaId;
    }
    return 0;
}

static void RefreshGameMarks(const Library &lib)
{
    static int builtVersion = -1, builtGeneration = -1, builtCount = -1;
    static const InstalledGame *builtGames = NULL;
    if (builtVersion == g_marksVersion && builtGeneration == g_libraryGeneration && builtCount == lib.count &&
        builtGames == lib.games)
        return;
    builtVersion = g_marksVersion;
    builtGeneration = g_libraryGeneration;
    builtCount = lib.count;
    builtGames = lib.games;

    g_favouriteShown = 0;
    for (int i = 0; i < lib.count && i < MAX_INSTALLED_GAMES; ++i)
    {
        g_shownNames[i] = RenamedTo(lib.games[i].titleId, lib.games[i].displayName);
        if (IsFavourite(lib.games[i].titleId, lib.games[i].displayName))
            g_favouriteOrder[g_favouriteShown++] = i;
    }
}

// The disc in the drive's title ID, while there's a game disc in it - its
// box art is asked for ahead of the library's, as it's the first tile.
static unsigned long g_coverDiscTitleId = 0;

static void NameHomebrewCovers(); // with the Store's Homebrew page

// What RequestLibraryCovers asked for, and whether that was all of it.
static unsigned long g_coverPrefetch[MAX_INSTALLED_GAMES + 1 + SHELF_COUNT * MAX_SHELF_ITEMS];
static int g_coverPrefetchCount = 0;
static bool g_coverPrefetchFits = true;

static void RequestLibraryCovers(const Library &lib)
{
    static unsigned long titleIds[MAX_INSTALLED_GAMES + 1 + SHELF_COUNT * MAX_SHELF_ITEMS];
    int n = 0;
    if (g_coverDiscTitleId != 0)
        titleIds[n++] = g_coverDiscTitleId;
    for (int i = 0; i < lib.count; ++i)
        titleIds[n++] = lib.games[i].titleId;

    // Then the apps', once they're read - xboxunity has covers for some.
    if (g_shelvesRead)
    {
        for (int s = 0; s < SHELF_COUNT; ++s)
            for (int i = 0; i < g_shelves[s].count; ++i)
                titleIds[n++] = g_shelves[s].coverKeys[i];
    }
    NameHomebrewCovers(); // by name, which the cover worker searches xboxunity for

    // All of them when they fit the UI's cover cache, as it always was; for a
    // bigger library, the first that many - the rest are asked for as their
    // tiles are drawn (PumpWantedCovers).
    const int room = LibraryCoverRoom();
    g_coverPrefetchFits = (n <= room);
    if (n > room)
        n = room;
    memcpy(g_coverPrefetch, titleIds, n * sizeof(titleIds[0]));
    g_coverPrefetchCount = n;
    RequestCoverArt(titleIds, n);
}

// Covers a tile was drawn without - let go of to make room, or not asked for
// up front in a big library - asked for, a few times a second. With a
// library that fits the cache, the whole list again with them first (what's
// been handed over already is skipped); a bigger one, just them, or the
// covers let go of would be fetched again only to push out others.
static void PumpWantedCovers()
{
    static DWORD last = 0;
    const DWORD now = GetTickCount();
    if (now - last < 250)
        return;
    last = now;
    static unsigned long list[64 + MAX_INSTALLED_GAMES + 1 + SHELF_COUNT * MAX_SHELF_ITEMS];
    int n = TakeWantedCovers(list, 64);
    if (n == 0)
        return;
    if (g_coverPrefetchFits)
    {
        for (int i = 0; i < g_coverPrefetchCount; ++i)
            list[n++] = g_coverPrefetch[i];
    }
    RequestCoverArt(list, n);
}

// Indie games all carry the Indie Games title's ID, so each is given a key
// of its own (IndieGameKey) by its Store name, found by its package's file
// name - or by its own name where the Store doesn't list it. The key finds
// its LaunchBox cover, as the Store's tiles do, and keeps Recents,
// favourites and the one-copy-a-title rule below from taking every indie
// game for the same one. The package path still says what to launch.
//
// Some games come as more than one package (Castle Miner Z's two): one tile
// a game, from its first package - the Store lists them biggest first, the
// game before its extras. How many of games[0..count) are left.
static int NameIndieGames(InstalledGame *games, int count)
{
    static bool extra[MAX_INSTALLED_GAMES];
    for (int i = 0; i < count; ++i)
    {
        InstalledGame &game = games[i];
        extra[i] = false;
        if (game.folder || !IsIndieGame(game.titleId, game.contentType))
            continue;
        const char *slash = strrchr(game.packagePath, '\\');
        const char *file = slash != NULL ? slash + 1 : game.packagePath;
        const XblaGame *store = IndieGameByPackage(file);
        if (store != NULL)
        {
            _snprintf(game.displayName, sizeof(game.displayName), "%s", store->name);
            game.displayName[sizeof(game.displayName) - 1] = '\0';
            extra[i] = _strnicmp(store->files, file, strlen(file)) != 0;
        }
        game.titleId = IndieGameKey(game.displayName);
    }

    // An extra package goes when its game is listed - by its first package,
    // or, without that, by another extra before it.
    int kept = 0;
    for (int i = 0; i < count; ++i)
    {
        bool drop = false;
        for (int j = 0; j < count && !drop && IsIndieGameKey(games[i].titleId); ++j)
            drop = j != i && games[j].titleId == games[i].titleId && (!extra[j] || (extra[i] && j < i));
        if (drop)
        {
            FreeInstalledGames(&games[i], 1);
            continue;
        }
        if (kept != i)
            games[kept] = games[i];
        kept++;
    }
    return kept;
}

// The games found at lib.games[from..from+found), less any whose title is
// already listed before them, kept at the end of the list. How many were kept.
static int KeepNewTitles(Library &lib, int from, int found)
{
    int kept = from;
    for (int i = from; i < from + found; ++i)
    {
        bool seen = false;
        for (int j = 0; j < from && !seen; ++j)
            seen = (lib.games[j].titleId == lib.games[i].titleId);
        if (seen)
        {
            FreeInstalledGames(&lib.games[i], 1);
            continue;
        }
        if (kept != i)
            lib.games[kept] = lib.games[i];
        kept++;
    }
    lib.count = kept;
    return kept - from;
}


// One library folder's games into the list: its packages - a Content
// folder's - then its extracted games' folders. How many it added.
static int ScanLibraryFolder(Library &lib, const char *path, int depth)
{
    int added = 0;
    const double start = ImageTimerMs();
    int found = EnumerateInstalledGames(path, lib.games + lib.count, MAX_INSTALLED_GAMES - lib.count, dprintf);
    found = NameIndieGames(lib.games + lib.count, found);
    if (found > 0)
        added += KeepNewTitles(lib, lib.count, found);
    const double packagesDone = ImageTimerMs();
    found = EnumerateFolderGames(path, lib.games + lib.count, MAX_INSTALLED_GAMES - lib.count, depth, dprintf);
    // Packages kept in folders a game (Games\Xbox 360\Halo 3\4D5307E6\...)
    // come back from the folder scan too: indie ones are named here as the
    // Content folder's are. Folder games are left as they are.
    found = NameIndieGames(lib.games + lib.count, found);
    if (found > 0)
        added += KeepNewTitles(lib, lib.count, found);
    dprintf("[timing] scan %s (depth %d): packages %.1f + folder games %.1f ms (%d games)\n", path, depth,
            packagesDone - start, ImageTimerMs() - packagesDone, added);
    return added;
}

// The library's folders read into the list, named and sorted. Nothing drawn
// and nothing asked of the UI, so startup runs it on a thread of its own
// while the loading screen animates, or behind the library kept from last
// time; the icons made from the old list must already be released.
// folders is a copy, for a read on another thread: Settings can change the
// list meanwhile.
static void ReadLibrary(Library &lib, const LibraryFolders &folders)
{
    FreeInstalledGames(lib.games, lib.count);
    lib.count = 0;
    memset(lib.folderFound, 0, sizeof(lib.folderFound));
    memcpy(&lib.folders, &folders, sizeof(lib.folders));

    // Each folder in turn. A game in two of them - copied to a USB drive,
    // say - is listed once, from the first. The list has each folder once.
    ScanProgressBegin(folders.count);
    for (int p = 0; p < folders.count && lib.count < MAX_INSTALLED_GAMES; ++p)
    {
        ScanProgressFolder(p, folders.paths[p], lib.count);
        lib.folderFound[p] = ScanLibraryFolder(lib, folders.paths[p], folders.depths[p]);
        dprintf("Found %d installed games under %s\n", lib.folderFound[p], folders.paths[p]);
    }

    // A folder game is named for its folder, which may be anything - the
    // bundled list's name, or the Store's, where they have it.
    const double namingStart = ImageTimerMs();
    for (int i = 0; i < lib.count; ++i)
    {
        InstalledGame &game = lib.games[i];
        if (!game.folder)
            continue;
        const char *listed = LookupTitleName(game.titleId);
        StoreGame store;
        if (listed == NULL && StoreGameByTitleId(game.titleId, &store) && store.name != NULL && store.name[0] != '\0')
            listed = store.name;
        if (listed != NULL)
        {
            _snprintf(game.displayName, sizeof(game.displayName), "%s", listed);
            game.displayName[sizeof(game.displayName) - 1] = '\0';
        }
    }

    // Sorted here rather than inside EnumerateInstalledGames - that
    // function's job is to walk the filesystem, and leaving presentation order
    // to the caller keeps it that way. Everything downstream (the installed
    // flags, the library selection) indexes into this array after the sort, so nothing
    // else has to know it happened.
    if (lib.count > 1)
        qsort(lib.games, lib.count, sizeof(InstalledGame), CompareGamesByName);

    dprintf("Found %d installed games in %d folder(s)\n", lib.count, folders.count);
    dprintf("[timing] scan: names + sort %.1f ms\n", ImageTimerMs() - namingStart);
    ScanProgressEnd();
}

// The folders a library is read from, now: where games install, each
// drive's Content folder that's there (and the one add-ons install to,
// wherever it is), then the folders added in Settings - each once. Reads
// settings.txt and looks at the drives, so on the UI thread.

static void AddLibraryFolderPath(LibraryFolders &list, const char *path, int depth, LibraryFolderSource source)
{
    if (list.count >= MAX_LIBRARY_FOLDERS || path[0] == '\0')
        return;
    for (int i = 0; i < list.count; ++i)
        if (SameFolder(list.paths[i], path))
            return;
    _snprintf(list.paths[list.count], MAX_TEXT_LENGTH, "%s", path);
    list.paths[list.count][MAX_TEXT_LENGTH - 1] = '\0';
    CanonicalDriveCase(list.paths[list.count]);
    list.depths[list.count] = depth;
    list.sources[list.count] = source;
    list.count++;
}

static void BuildLibraryFolders(const char *gamesPath)
{
    ReadMoreGamesPaths();
    LibraryFolders &list = g_libraryFolders;
    list.count = 0;
    AddLibraryFolderPath(list, gamesPath, g_libraryDepths[0], LIBRARY_FOLDER_INSTALL);

    // The Content folder add-ons install to, whether or not anything's in it
    // yet, then every other drive's that's there.
    AddLibraryFolderPath(list, g_contentBase, FOLDER_GAME_DEPTH, LIBRARY_FOLDER_CONTENT);
    FolderEntry drives[16];
    const int driveCount = ListDrives(drives, 16);
    for (int d = 0; d < driveCount; ++d)
    {
        if (IsDiscPath(drives[d].name))
            continue;
        char content[MAX_TEXT_LENGTH];
        _snprintf(content, sizeof(content), "%s" CONTENT_BASE_SUFFIX, drives[d].name);
        content[sizeof(content) - 1] = '\0';
        if (FolderExistsRecently(content))
            AddLibraryFolderPath(list, content, FOLDER_GAME_DEPTH, LIBRARY_FOLDER_CONTENT);
    }

    for (int p = 0; p < g_moreGamesPathCount; ++p)
        AddLibraryFolderPath(list, g_moreGamesPaths[p], g_libraryDepths[1 + p], LIBRARY_FOLDER_ADDED);
}

// The folders as one string - Library.cache keeps the one it was read with,
// and is only used for the same. Each with its depth when it isn't the usual
// one, so a cache from before depths still fits.
static void LibraryFoldersKey(const LibraryFolders &list, char *out, size_t outSize)
{
    out[0] = '\0';
    for (int p = 0; p < list.count; ++p)
    {
        char folder[MAX_TEXT_LENGTH + 8];
        FormatScanDepth(list.paths[p], list.depths[p], folder, sizeof(folder));
        const size_t len = strlen(out);
        _snprintf(out + len, outSize - len, "%s%s", p > 0 ? "|" : "", folder);
        out[outSize - 1] = '\0';
    }
}

static void SaveLibrary(Library &lib, const char *gamesPath)
{
    (void)gamesPath;
    char folders[4096];
    LibraryFoldersKey(lib.folders, folders, sizeof(folders));
    SaveLibraryCache(folders, lib.games, lib.count, lib.folderFound, lib.folders.count);
    lib.cacheDirty = false;
}

// How many games the library's last read found in path; -1 if it wasn't
// one of the folders read.
static int LibraryFolderFound(const Library &lib, const char *path)
{
    for (int i = 0; i < lib.folders.count; ++i)
        if (SameFolder(lib.folders.paths[i], path))
            return lib.folderFound[i];
    return -1;
}

static void ScanLibrary(Library &lib, const char *gamesPath)
{
    RenderStatusFrame(Tr(STR_SCANNING), Tr(STR_READING_YOUR_INSTALLED_GAMES), gamesPath);

    // The cover cache was built from the old scan's images - drop both.
    ReleaseGameListIcons();
    BuildLibraryFolders(gamesPath);
    ReadLibrary(lib, g_libraryFolders);
    g_libraryGeneration++;
    lib.cacheDirty = true;

    // Box art, in the library's order so the first screenful comes first.
    RequestLibraryCovers(lib);
}

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------

struct SettingsOutcome
{
    bool libraryChanged; // the games folder changed and the library was rescanned
    bool rescanLibrary;  // the library's folders changed: read them again, behind the page, and say how it went
    bool rescanShelves;  // the Apps, Homebrew or Emulators folders changed: read them again, behind the page
    bool keysChanged;    // the saved keys were replaced or removed
    bool openStorage;    // Manage storage: the caller opens the Storage page
    bool editHome;       // Edit Home: the caller goes to Home and edits it
};

enum SettingsRow
{
    SETTINGS_ROW_NONE,
    SETTINGS_ROW_GAMES_FOLDER,
    SETTINGS_ROW_KEYS,
    SETTINGS_ROW_REMOVE_KEYS,
    SETTINGS_ROW_UPDATES,      // the version, and what's newer
    SETTINGS_ROW_UPDATES_AT_START, // don't check, check, or install: left and right
    SETTINGS_ROW_LIBRARY_FOLDER, // one of g_folderRows: A opens its menu (depth, remove)
    SETTINGS_ROW_ADD_FOLDER,   // another library folder, typed
    SETTINGS_ROW_SCAN_NOW,     // every folder read again
    SETTINGS_ROW_ADDONS_DRIVE, // which drive's Content folder arcade games, DLC and updates go to
    SETTINGS_ROW_KIND_INSTALL, // where the Homebrew store installs a kind (arg is the FolderKind)
    SETTINGS_ROW_AUTOSCAN,     // whether the library is read again at start, on or off
    SETTINGS_ROW_GUIDE_HOME,   // Omni360 Home in the Xbox Guide, on or off
    SETTINGS_ROW_SOUNDS,       // the interface's sounds, on or off
    SETTINGS_ROW_CASE_BANNER,  // the banner across 3D cases, on or off
    SETTINGS_ROW_SPEED_TEST,   // where a download's speed goes - SpeedTest.h
    SETTINGS_ROW_EJECT,        // opening the tray after a disc install, on or off
    SETTINGS_ROW_HELPER_PAIR,  // the PC helper: pair with the one running
    SETTINGS_ROW_HELPER_UNPAIR,
    SETTINGS_ROW_HELPER_SCAN,  // look for it on the network, then pair
    SETTINGS_ROW_HELPER_USE,   // whether downloads go through it
    SETTINGS_ROW_INSTALL_TYPE, // Games on Demand or folder games, for Store installs
    SETTINGS_ROW_THEME,        // the theme: left and right change it
    SETTINGS_ROW_ACCENT,       // its accent: left and right change it
    SETTINGS_ROW_TEXT_SIZE,    // the text size: left and right change it
    SETTINGS_ROW_TILE_STYLE,   // the library's tiles: left and right change it
    SETTINGS_ROW_HOME_VIEW,    // what Home's row shows: left and right change it
    SETTINGS_ROW_CAROUSEL_STYLE, // how its carousel looks: left and right change it
    SETTINGS_ROW_HOME_BACKGROUND, // what's behind Home: left and right change it
    SETTINGS_ROW_WALLPAPER,    // opens the wallpaper picker
    SETTINGS_ROW_RESYNC_LIBRARY, // re-read the library from disk and re-fetch missing icons
    SETTINGS_ROW_CLEAR_CACHE,    // empty the art cache (ClearArtCache)
    SETTINGS_ROW_LANGUAGE,     // a language's row: A picks it (arg is its index)
    SETTINGS_ROW_LANGUAGE_REFRESH, // looks again for language files beside Omni360
    SETTINGS_ROW_CLOCK,        // 12- or 24-hour, or what the language says: left and right
    SETTINGS_ROW_CLOCK_SYNC_NOW, // set the clock from the internet now
    SETTINGS_ROW_CLOCK_SYNC,   // ...and at start, on or off
    SETTINGS_ROW_SIGN_IN,      // the profile signed in at start: A picks it
    SETTINGS_ROW_FTP,          // the FTP server, on or off
    SETTINGS_ROW_MANAGE_STORAGE, // the Storage page
    SETTINGS_ROW_EDIT_HOME,    // goes to Home and edits it
    SETTINGS_ROW_CREDITS         // where the Store's details and art come from
};

// Rescans with the library folders now in settings.txt.
// Read behind the page now, rather than over it: the label under the clock
// follows it, and a toast says what it found (issue #21).
static void RescanFolders(Library &lib, const char *gamesPath, SettingsOutcome &outcome)
{
    (void)lib;
    (void)gamesPath;
    outcome.rescanLibrary = true;
}

// The Apps and Homebrew pages read again from settings.txt - once the startup
// thread's first read is done, which usually it long is.
static void RescanShelves(const Library &lib)
{
    RenderStatusFrame(Tr(STR_SCANNING), Tr(STR_LOOKING_FOR_APPS_HOMEBREW_AND), NULL);
    while (!g_shelvesRead)
        Sleep(20);
    for (int s = 0; s < SHELF_COUNT; ++s)
    {
        ReadShelfFolders(g_shelves[s], s);
        ScanShelf(g_shelves[s]);
    }
    g_shelfPathsNewer = false; // a read that couldn't start may have set it
    RequestLibraryCovers(lib); // theirs are asked for after the library's
}

// Reads again whatever kind's folders feed.
static void RescanKind(FolderKind kind, Library &lib, const char *gamesPath, SettingsOutcome &outcome)
{
    if (kind == FOLDER_GAMES)
        RescanFolders(lib, gamesPath, outcome);
    else
        outcome.rescanShelves = true;
}

static void TooManyFolders(FolderKind kind)
{
    char detail[64];
    TrFormat(detail, sizeof(detail),
             kind == FOLDER_GAMES       ? STR_TOO_MANY_GAMES_FOLDERS
             : kind == FOLDER_HOMEBREW  ? STR_TOO_MANY_HOMEBREW_FOLDERS
             : kind == FOLDER_EMULATORS ? STR_TOO_MANY_EMULATORS_FOLDERS
                                        : STR_TOO_MANY_APPS_FOLDERS,
             TrNum(kind == FOLDER_GAMES ? MAX_MORE_GAMES_PATHS : MAX_SHELF_PATHS));
    detail[sizeof(detail) - 1] = '\0';
    ShowMessageUI(Tr(STR_TOO_MANY_FOLDERS), Tr(STR_REMOVE_ONE_OF_THEM_FIRST), detail);
}

// Scan depth, picked from a list: how many folders down from path games are
// looked for. -1 if B.
static int PickScanDepth(const char *path, int current)
{
    static char labels[FOLDER_GAME_DEPTH_MAX + 1][64];
    static char notes[FOLDER_GAME_DEPTH_MAX + 1][160];
    const char *labelPtrs[FOLDER_GAME_DEPTH_MAX + 1];
    const char *notePtrs[FOLDER_GAME_DEPTH_MAX + 1];
    for (int d = 0; d <= FOLDER_GAME_DEPTH_MAX; ++d)
    {
        if (d == current)
            TrFormat(labels[d], sizeof(labels[d]), STR_SCAN_DEPTH_CURRENT, TrNum(d));
        else
            _snprintf(labels[d], sizeof(labels[d]), "%d", d);
        labels[d][sizeof(labels[d]) - 1] = '\0';
        if (d == 0)
            TrFormat(notes[d], sizeof(notes[d]), STR_SCAN_DEPTH_0);
        else if (d == 1)
            TrFormat(notes[d], sizeof(notes[d]), STR_SCAN_DEPTH_1);
        else
            TrFormat(notes[d], sizeof(notes[d]), STR_SCAN_DEPTH_N, TrNum(d));
        notes[d][sizeof(notes[d]) - 1] = '\0';
        labelPtrs[d] = labels[d];
        notePtrs[d] = notes[d];
    }
    // A modal over the page, as the path's menu that opens it is.
    char heading[MAX_TEXT_LENGTH + 32];
    TrFormat(heading, sizeof(heading), STR_SCAN_DEPTH_FOR, path);
    heading[sizeof(heading) - 1] = '\0';
    const int picked = ShowAlertListExUI(heading, NULL, labelPtrs, notePtrs, FOLDER_GAME_DEPTH_MAX + 1,
                                         current >= 0 && current <= FOLDER_GAME_DEPTH_MAX ? current : 0, NULL, NULL,
                                         true);
    return (picked >= 0 && picked <= FOLDER_GAME_DEPTH_MAX) ? picked : -1;
}

// Sets path's scan depth - one of kind's, or where games install - and reads
// its kind again.
static void SetFolderDepth(FolderKind kind, const char *path, int current, Library &lib, const char *gamesPath,
                           SettingsOutcome &outcome)
{
    const int depth = PickScanDepth(path, current);
    if (depth < 0 || depth == current)
        return;

    // A kind's install folder that its key doesn't list: the depth goes on
    // its install key instead.
    bool listed = kind == FOLDER_GAMES;
    if (!listed)
    {
        static Shelf raw; // only its paths are filled in
        ReadShelfPaths(raw, kFolderKindKeys[kind]);
        for (int p = 0; p < raw.pathCount; ++p)
            listed = listed || SameFolder(raw.paths[p], path);
    }
    if (!listed)
    {
        char line[MAX_TEXT_LENGTH + 8];
        FormatScanDepth(path, depth, line, sizeof(line));
        if (!SetSettingsValue(kKindInstallKeys[kind], line))
            ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), path);
        else
            RescanKind(kind, lib, gamesPath, outcome);
        return;
    }

    const FolderEdit edit = { NULL, NULL, 0, path, depth };
    if (!WriteFolderKind(kind, gamesPath, edit))
    {
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), path);
        return;
    }
    dprintf("%s folder %s: scan depth %d, was %d\n", kFolderKindNames[kind], path, depth, current);
    if (kind == FOLDER_GAMES)
        ReadMoreGamesPaths(); // the depths, before the scan copies them
    RescanKind(kind, lib, gamesPath, outcome);
}

static void SavePendingFolderKind(bool now, const char *gamesPath, SettingsOutcome &outcome);
static FolderKind ShownFolderKind(const LibraryFolderRow &row);


// The folder's row as it is now: a step left or right not yet saved is
// saved first, so what's done to it is done under the key it's really in.
// X on a folder that's there whatever you do: why it can't go.
static void ExplainLockedFolder(const LibraryFolderRow &row)
{
    char message[256];
    if (row.installs != 0)
        TrFormat(message, sizeof(message), STR_FOLDER_INSTALL_LOCKED, Tr(kFolderKindPages[RowDepthKind(row)]));
    else
        TrFormat(message, sizeof(message), STR_FOLDER_CONTENT_LOCKED);
    message[sizeof(message) - 1] = '\0';
    ShowAlertUI(row.path, message, NULL, NULL, NULL); // a modal over the page
}

static bool CurrentFolderRow(int index, const char *gamesPath, SettingsOutcome &outcome, LibraryFolderRow *out)
{
    if (index < 0 || index >= g_folderRowCount)
        return false;
    *out = g_folderRows[index]; // a copy - the rescan rebuilds the list
    out->kind = ShownFolderKind(*out);
    SavePendingFolderKind(true, gamesPath, outcome);
    return true;
}

// X on a folder's row, or Remove in its menu: off the list, once asked.
// What's in it stays where it is (issue #23).
static void RemoveFolderRow(int index, Library &lib, const char *gamesPath, SettingsOutcome &outcome)
{
    LibraryFolderRow row;
    if (!CurrentFolderRow(index, gamesPath, outcome, &row))
        return;
    if (row.role != FOLDER_ROLE_ADDED)
    {
        ExplainLockedFolder(row);
        return;
    }
    char message[MAX_TEXT_LENGTH + 64];
    TrFormat(message, sizeof(message), STR_STOP_LOOKING_IN, row.path);
    message[sizeof(message) - 1] = '\0';
    if (!ShowConfirmUI(Tr(STR_FOLDER), message, Tr(STR_WHATS_IN_IT_STAYS_WHERE), Tr(STR_REMOVE)))
        return;
    FolderEdit edit = { row.path, NULL, 0, NULL, 0, NULL };
    if (!WriteFolderKind(row.kind, gamesPath, edit))
    {
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), row.path);
        return;
    }
    dprintf("%s folder %s removed\n", kFolderKindNames[row.kind], row.path);
    RescanKind(row.kind, lib, gamesPath, outcome);
}

// Change folder in its menu - below, after the folder picker.
static void ReplaceFolderRow(int index, Library &lib, const char *gamesPath, SettingsOutcome &outcome);

// A on a folder's row: what can be done with it - its scan depth, another
// folder in its place, or taking it off the list.
static void FolderRowMenu(int index, Library &lib, const char *gamesPath, SettingsOutcome &outcome)
{
    if (index < 0 || index >= g_folderRowCount)
        return;
    const LibraryFolderRow &row = g_folderRows[index];
    if (row.role == FOLDER_ROLE_ALWAYS)
    {
        // Only a kind's install folder's depth: where it is is changed under
        // "Where new things go", and a Content folder is the console's.
        if (row.installs != 0)
            SetFolderDepth(RowDepthKind(row), row.path, row.depth, lib, gamesPath, outcome);
        return;
    }

    char depthLabel[64];
    TrFormat(depthLabel, sizeof(depthLabel), STR_SCAN_DEPTH_VALUE, TrNum(row.depth));
    depthLabel[sizeof(depthLabel) - 1] = '\0';
    enum { MENU_DEPTH, MENU_CHANGE, MENU_REMOVE };
    const char *labels[3];
    int actions[3];
    int count = 0;
    labels[count] = depthLabel;
    actions[count++] = MENU_DEPTH;
    labels[count] = Tr(STR_CHANGE_FOLDER);
    actions[count++] = MENU_CHANGE;
    labels[count] = Tr(STR_REMOVE);
    actions[count++] = MENU_REMOVE;

    // Whatever it opens next is drawn over the page, not over this menu.
    HoldDialogBackdrop();
    const int picked = ShowAlertListExUI(row.path, NULL, labels, NULL, count, 0, NULL, NULL, false);
    const int action = (picked >= 0 && picked < count) ? actions[picked] : -1;
    if (action == MENU_DEPTH)
    {
        LibraryFolderRow current;
        if (CurrentFolderRow(index, gamesPath, outcome, &current))
            SetFolderDepth(current.kind, current.path, current.depth, lib, gamesPath, outcome);
    }
    else if (action == MENU_CHANGE)
        ReplaceFolderRow(index, lib, gamesPath, outcome);
    else if (action == MENU_REMOVE)
        RemoveFolderRow(index, lib, gamesPath, outcome);
    ReleaseDialogBackdrop();
}

// Left and right on a folder's row: what it holds. Stepping only changes
// what the row shows; it's saved - the folder moved to the other kind's key,
// keeping its depth, and both kinds read again - once you stop: a second
// after the last step, or when focus leaves the row. Saving every step read
// the drive between each, from Games through to Emulators.
#define FOLDER_KIND_SETTLE_MS 1000

struct PendingFolderKind
{
    bool active;
    char path[MAX_TEXT_LENGTH];
    FolderKind to;
    DWORD at;
};

static PendingFolderKind g_pendingKind = { false };

// What a folder's row shows it holding: the step not saved yet, if any.
static FolderKind ShownFolderKind(const LibraryFolderRow &row)
{
    if (g_pendingKind.active && _stricmp(g_pendingKind.path, row.path) == 0)
        return g_pendingKind.to;
    return row.kind;
}

// A step left or right. False past either end.
static bool StepFolderKind(int index, int step)
{
    if (index < 0 || index >= g_folderRowCount)
        return false;
    const LibraryFolderRow &row = g_folderRows[index];
    if (row.role != FOLDER_ROLE_ADDED)
        return false; // its kinds are fixed: where something installs, or the console's
    const int next = (int)ShownFolderKind(row) + step;
    if (next < 0 || next >= FOLDER_KIND_COUNT)
        return false;
    _snprintf(g_pendingKind.path, sizeof(g_pendingKind.path), "%s", row.path);
    g_pendingKind.path[sizeof(g_pendingKind.path) - 1] = '\0';
    g_pendingKind.to = (FolderKind)next;
    g_pendingKind.at = GetTickCount();
    g_pendingKind.active = (g_pendingKind.to != row.kind); // back where it was: nothing to save
    return true;
}

// Saves the pending step when it's due - now, if now is set. Reads again
// whichever kinds it touched, as outcome says.
static void SavePendingFolderKind(bool now, const char *gamesPath, SettingsOutcome &outcome)
{
    if (!g_pendingKind.active || (!now && GetTickCount() - g_pendingKind.at < FOLDER_KIND_SETTLE_MS))
        return;
    g_pendingKind.active = false;

    int index = 0;
    while (index < g_folderRowCount && _stricmp(g_folderRows[index].path, g_pendingKind.path) != 0)
        ++index;
    if (index == g_folderRowCount)
        return; // gone from the list meanwhile
    const LibraryFolderRow row = g_folderRows[index];
    const FolderKind kind = g_pendingKind.to;
    if (kind == row.kind)
        return;
    if (FolderKindRoom(kind) <= 0)
    {
        TooManyFolders(kind);
        return;
    }

    // Added under the new key first, so a write that fails leaves it under
    // one of them rather than neither.
    const FolderEdit add = { NULL, row.path, row.depth, NULL, 0 };
    const FolderEdit remove = { row.path, NULL, 0, NULL, 0 };
    if (!WriteFolderKind(kind, gamesPath, add) || !WriteFolderKind(row.kind, gamesPath, remove))
    {
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), row.path);
        return;
    }
    dprintf("Folder %s now holds %s, was %s\n", row.path, kFolderKindNames[kind], kFolderKindNames[row.kind]);

    if (row.kind == FOLDER_GAMES || kind == FOLDER_GAMES)
        outcome.rescanLibrary = true;
    if (row.kind != FOLDER_GAMES || kind != FOLDER_GAMES)
        outcome.rescanShelves = true;
}


// "Add folder": one typed, for a folder somewhere the list doesn't look -
// then what's in it, as Aurora asks.
// ---------------------------------------------------------------------------
// The folder picker
// ---------------------------------------------------------------------------
//
// Choosing a folder by going to it, rather than typing its path: the drives,
// then a drive's folders, then theirs. A opens a folder, or - on the first
// row - picks the one you're in; B goes back up, and out from the drives.
// FolderBrowse.h does the listing; this is the same list screen Settings'
// other choices use, shown again for each folder.
//
// The drives list ends with "Type a path", the on-screen keyboard as Add
// Folder had before, for a folder on a drive the list doesn't know.

#define FOLDER_PICKER_MAX 256

enum FolderPickResult
{
    FOLDER_PICKED,
    FOLDER_TYPED,    // the keyboard instead: out is what was typed, not checked
    FOLDER_CANCELLED
};

// Up a level, remembering the name of the folder - or the drive - left, to
// put the highlight back on.
static void GoUpFolder(char *path, size_t pathSize, char *cameFrom, size_t cameFromSize)
{
    const char *slash = strrchr(path, '\\');
    _snprintf(cameFrom, cameFromSize, "%s", slash != NULL ? slash + 1 : path);
    cameFrom[cameFromSize - 1] = '\0';
    FolderParent(path, path, pathSize);
}

// start, when it's a folder that's there, is where it opens - B still goes
// up from it to the drives. typeHint is the keyboard's line under its title
// for Type a path, which starts filled in with start (or "Usb0:\").
static FolderPickResult PickFolderSteps(const char *heading, const char *start, StringId typeHint, char *out,
                                        size_t outSize)
{
    static FolderEntry entries[FOLDER_PICKER_MAX];
    static const char *labels[FOLDER_PICKER_MAX + 1];
    static const char *notes[FOLDER_PICKER_MAX + 1];
    static int icons[FOLDER_PICKER_MAX + 1];
    char path[MAX_TEXT_LENGTH] = "";
    // Opened at the folder it's set to now - Change - so keeping it is one
    // press: "Use this folder" has focus there, and only there.
    bool atStart = false;
    if (start != NULL && start[0] != '\0' && FolderExists(start))
    {
        _snprintf(path, sizeof(path), "%s", start);
        path[sizeof(path) - 1] = '\0';
        atStart = true;
    }
    // The one just come back up out of, so the highlight lands on it rather
    // than back at the top: going up and down a branch is most of browsing.
    char cameFrom[FOLDER_ENTRY_NAME_SIZE] = "";

    for (;;)
    {
        int count = 0;
        int focus = 0;
        if (path[0] == '\0')
        {
            const int drives = ListDrives(entries, FOLDER_PICKER_MAX);
            for (int i = 0; i < drives; ++i)
            {
                if (_stricmp(entries[i].name, cameFrom) == 0)
                    focus = count;
                icons[count] = _strnicmp(entries[i].name, "Usb", 3) == 0 ? UI_ICON_USB : UI_ICON_DRIVE;
                labels[count] = entries[i].name;
                notes[count++] = DriveKind(entries[i].name);
            }
            icons[count] = UI_ICON_KEYBOARD;
            labels[count] = Tr(STR_TYPE_A_PATH);
            notes[count++] = NULL;

            const int chosen = ShowAlertListUI(heading, Tr(STR_CHOOSE_A_DRIVE), labels, notes, count, focus, icons);
            if (chosen < 0)
                return FOLDER_CANCELLED;
            if (chosen == drives)
            {
                WCHAR title[64];
                Utf8ToWideText(heading, title, 64);
                std::string typed;
                WCHAR typedStart[MAX_TEXT_LENGTH];
                Utf8ToWideText(start != NULL && start[0] != '\0' ? start : "Usb0:\\", typedStart, MAX_TEXT_LENGTH);
                if (OpenKeyboardToString(XUSER_INDEX_ANY, &typed, title, TrW(typeHint), typedStart) != ERROR_SUCCESS)
                    continue; // back to the drives
                _snprintf(out, outSize, "%s", typed.c_str());
                out[outSize - 1] = '\0';
                return FOLDER_TYPED;
            }
            _snprintf(path, sizeof(path), "%s", entries[chosen].name);
            path[sizeof(path) - 1] = '\0';
            cameFrom[0] = '\0';
            continue;
        }

        const int folders = ListFolder(path, false, entries, FOLDER_PICKER_MAX);
        if (folders < 0)
        {
            ShowMessageUI(Tr(STR_COULDNT_OPEN_THIS_FOLDER), path, NULL);
            GoUpFolder(path, sizeof(path), cameFrom, sizeof(cameFrom));
            continue;
        }

        // The first row picks the folder you're in; the rest go further in.
        // Focus starts on the first subfolder, so the A that opened this
        // folder can't also pick it by being pressed twice.
        if (folders > 0 && !atStart)
            focus = 1;
        atStart = false;
        icons[count] = UI_ICON_CHECK;
        labels[count] = Tr(STR_USE_THIS_FOLDER);
        notes[count++] = NULL;
        for (int i = 0; i < folders; ++i)
        {
            if (_stricmp(entries[i].name, cameFrom) == 0)
                focus = count;
            icons[count] = UI_ICON_FOLDER;
            labels[count] = entries[i].name;
            notes[count++] = NULL;
        }

        // B climbs a level; Y leaves from however deep it is.
        const int chosen = ShowAlertListCancelUI(heading, path, labels, notes, count, focus, icons);
        if (chosen == ALERT_LIST_CANCELLED)
            return FOLDER_CANCELLED;
        if (chosen < 0)
        {
            GoUpFolder(path, sizeof(path), cameFrom, sizeof(cameFrom)); // B: up a level
            continue;
        }
        if (chosen == 0)
        {
            _snprintf(out, outSize, "%s", path);
            out[outSize - 1] = '\0';
            return FOLDER_PICKED;
        }
        char child[MAX_TEXT_LENGTH];
        if (FolderChild(path, entries[chosen - 1].name, child, sizeof(child)))
            _snprintf(path, sizeof(path), "%s", child);
        path[sizeof(path) - 1] = '\0';
        cameFrom[0] = '\0';
    }
}

// Every level of the picker is drawn over the page it was opened from, so
// going back up a level leaves no dimmed copy of the one before behind it.
static FolderPickResult PickFolder(const char *heading, const char *start, StringId typeHint, char *out,
                                   size_t outSize)
{
    HoldDialogBackdrop();
    const FolderPickResult result = PickFolderSteps(heading, start, typeHint, out, outSize);
    ReleaseDialogBackdrop();
    return result;
}

static void AddLibraryFolder(Library &lib, const char *gamesPath, SettingsOutcome &outcome)
{
    char picked[MAX_TEXT_LENGTH];
    const FolderPickResult result =
        PickFolder(Tr(STR_ADD_FOLDER), NULL, STR_A_FOLDER_OF_GAMES_HOMEBREW, picked, sizeof(picked));
    if (result == FOLDER_CANCELLED)
        return;
    const std::string typed = picked;

    char newPath[MAX_TEXT_LENGTH];
    if (!NormaliseGamesPath(typed, newPath, sizeof(newPath)))
    {
        ShowMessageUI(Tr(STR_NOT_A_FOLDER_PATH), Tr(STR_INCLUDE_THE_DRIVE_LIKE_HDD1), typed.c_str());
        return;
    }
    if (!FolderExists(newPath))
    {
        ShowMessageUI(Tr(STR_FOLDER_NOT_FOUND), Tr(STR_THERE_IS_NO_FOLDER_AT), newPath);
        return;
    }

    const char *labels[FOLDER_KIND_COUNT] = { Tr(STR_NAV_GAMES), Tr(STR_NAV_HOMEBREW), Tr(STR_NAV_APPS),
                                              Tr(STR_NAV_EMULATORS) };
    const char *sublabels[FOLDER_KIND_COUNT] = {
        Tr(STR_FOLDER_GAMES_HELP),
        Tr(STR_FOLDER_HOMEBREW_HELP),
        Tr(STR_FOLDER_APPS_HELP),
        Tr(STR_FOLDER_EMULATORS_HELP),
    };
    // A modal, over the folder picker's page, rather than a page of its own.
    const int answer = ShowAlertListExUI(Tr(STR_WHATS_IN_THIS_FOLDER), newPath, labels, sublabels, FOLDER_KIND_COUNT, 0,
                                         NULL, NULL, true);
    const int chosen = (answer >= 0 && answer < FOLDER_KIND_COUNT) ? answer : -1;
    if (chosen < 0)
        return;
    const FolderKind kind = (FolderKind)chosen;
    if (FolderScannedFor(newPath, kind))
    {
        // Looked in for that already - but it can be for another kind too.
        ShowAlertUI(Tr(STR_ALREADY_ADDED), Tr(STR_THAT_FOLDER_IS_LOOKED_IN), newPath, NULL, NULL);
        return;
    }
    if (FolderKindRoom(kind) <= 0)
    {
        TooManyFolders(kind);
        return;
    }

    const FolderEdit edit = { NULL, newPath, FOLDER_GAME_DEPTH, NULL, 0 };
    if (!WriteFolderKind(kind, gamesPath, edit))
    {
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), newPath);
        return;
    }
    dprintf("%s folder %s added\n", kFolderKindNames[kind], newPath);
    RescanKind(kind, lib, gamesPath, outcome);
}

// Change folder in its menu: another path in its place, holding the same and
// at the same depth.
static void ReplaceFolderRow(int index, Library &lib, const char *gamesPath, SettingsOutcome &outcome)
{
    LibraryFolderRow row;
    if (!CurrentFolderRow(index, gamesPath, outcome, &row))
        return;
    char picked[MAX_TEXT_LENGTH];
    if (PickFolder(Tr(STR_CHANGE_FOLDER), row.path, STR_A_FOLDER_OF_GAMES_HOMEBREW, picked, sizeof(picked)) ==
        FOLDER_CANCELLED)
        return;
    const std::string typed = picked;
    char newPath[MAX_TEXT_LENGTH];
    if (!NormaliseGamesPath(typed, newPath, sizeof(newPath)))
    {
        ShowMessageUI(Tr(STR_NOT_A_FOLDER_PATH), Tr(STR_INCLUDE_THE_DRIVE_LIKE_HDD1), typed.c_str());
        return;
    }
    if (_stricmp(newPath, row.path) == 0)
        return; // the same one
    if (!FolderExists(newPath))
    {
        ShowMessageUI(Tr(STR_FOLDER_NOT_FOUND), Tr(STR_THERE_IS_NO_FOLDER_AT), newPath);
        return;
    }
    if (FolderScannedFor(newPath, row.kind))
    {
        ShowMessageUI(Tr(STR_ALREADY_ADDED), Tr(STR_THAT_FOLDER_IS_LOOKED_IN), newPath);
        return;
    }
    FolderEdit edit = { row.path, NULL, 0, NULL, 0, newPath };
    if (!WriteFolderKind(row.kind, gamesPath, edit))
    {
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), newPath);
        return;
    }
    dprintf("%s folder %s is now %s\n", kFolderKindNames[row.kind], row.path, newPath);
    RescanKind(row.kind, lib, gamesPath, outcome);
}

// Apps, Homebrew or Emulators, under "Where new things go": the folder the
// Homebrew store installs that kind to - the first of the kind's folders.
// One picked that isn't listed yet is added, first; one listed for this
// kind moves first; the one it was stays, as a folder you added.
static void ChangeKindInstallFolder(FolderKind kind, const char *gamesPath, SettingsOutcome &outcome)
{
    (void)gamesPath;
    char now[MAX_TEXT_LENGTH];
    int depth;
    bool isSet;
    KindInstallFolder(kind, now, sizeof(now), &depth, &isSet);
    char picked[MAX_TEXT_LENGTH];
    if (PickFolder(Tr(kFolderKindPages[kind]), now, STR_A_FOLDER_OF_GAMES_HOMEBREW, picked, sizeof(picked)) ==
        FOLDER_CANCELLED)
        return;
    const std::string typed = picked;
    char newPath[MAX_TEXT_LENGTH];
    if (!NormaliseGamesPath(typed, newPath, sizeof(newPath)))
    {
        ShowMessageUI(Tr(STR_NOT_A_FOLDER_PATH), Tr(STR_INCLUDE_THE_DRIVE_LIKE_HDD1), typed.c_str());
        return;
    }
    if (isSet && SameFolder(newPath, now))
        return; // where it is already
    if (!FolderExists(newPath))
    {
        ShowMessageUI(Tr(STR_FOLDER_NOT_FOUND), Tr(STR_THERE_IS_NO_FOLDER_AT), newPath);
        return;
    }
    // Any folder: it's looked in for this kind from now on, whatever else
    // it's looked in for. The one it was stays looked in only if it's listed.
    if (!SetSettingsValue(kKindInstallKeys[kind], newPath))
    {
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), newPath);
        return;
    }
    dprintf("%s install to %s now\n", kFolderKindNames[kind], newPath);
    outcome.rescanShelves = true;
}

// Arcade, DLC & updates, under "Where new things go": which drive's Content
// folder. The console only finds them in one, so it's a drive that's picked,
// not a folder.
static void ChangeAddOnsDrive(Library &lib, const char *gamesPath, SettingsOutcome &outcome)
{
    FolderEntry drives[16];
    const int found = ListDrives(drives, 16);
    static char names[16][16];
    static char paths[16][MAX_TEXT_LENGTH];
    const char *labels[16];
    const char *notes[16];
    int count = 0, current = 0;
    for (int d = 0; d < found && count < 16; ++d)
    {
        if (IsDiscPath(drives[d].name))
            continue;
        _snprintf(names[count], sizeof(names[count]), "%s", drives[d].name);
        names[count][sizeof(names[count]) - 1] = '\0';
        _snprintf(paths[count], sizeof(paths[count]), "%s" CONTENT_BASE_SUFFIX, drives[d].name);
        paths[count][sizeof(paths[count]) - 1] = '\0';
        if (SameFolder(paths[count], g_contentBase))
            current = count;
        labels[count] = names[count];
        notes[count] = paths[count];
        count++;
    }
    if (count == 0)
        return;
    const int picked =
        ShowAlertListExUI(Tr(STR_PLACE_ADDONS), Tr(STR_PLACE_ADDONS_HELP), labels, notes, count, current, NULL, NULL, true);
    if (picked < 0 || picked >= count || SameFolder(paths[picked], g_contentBase))
        return;

    // Made if it isn't there yet, so it can be looked in straight away.
    char contentDir[64];
    _snprintf(contentDir, sizeof(contentDir), "%s\\Content", names[picked]);
    contentDir[sizeof(contentDir) - 1] = '\0';
    CreateDirectoryA(contentDir, NULL);
    CreateDirectoryA(paths[picked], NULL);

    if (!SetSettingsValue(CONTENT_PATH_KEY, paths[picked]))
    {
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), paths[picked]);
        return;
    }
    _snprintf(g_contentBase, sizeof(g_contentBase), "%s", paths[picked]);
    g_contentBase[sizeof(g_contentBase) - 1] = '\0';
    SetDownloadQueueContentPath(g_contentBase);
    dprintf("Arcade, DLC and updates install to %s now\n", g_contentBase);
    RescanFolders(lib, gamesPath, outcome);
}

static void ChangeGamesFolder(Library &lib, char *gamesPath, size_t gamesPathSize, SettingsOutcome &outcome)
{
    // Picked, opening at the folder it is now; Type a path is still there,
    // filled in with it, for one the list doesn't reach.
    char picked[MAX_TEXT_LENGTH];
    if (PickFolder(Tr(STR_DOWNLOAD_LOCATION), gamesPath, STR_WHERE_YOUR_INSTALLED_GAMES_ARE, picked,
                   sizeof(picked)) == FOLDER_CANCELLED)
        return;
    const std::string typed = picked;

    char newPath[MAX_TEXT_LENGTH];
    if (!NormaliseGamesPath(typed, newPath, sizeof(newPath)) || strlen(newPath) >= gamesPathSize)
    {
        ShowMessageUI(Tr(STR_NOT_A_FOLDER_PATH), Tr(STR_INCLUDE_THE_DRIVE_LIKE_HDD1),
                      typed.c_str());
        return;
    }

    if (_stricmp(newPath, gamesPath) == 0)
        return; // unchanged - nothing to save or rescan

    // Checked before saving, so a typo is caught while the old, working path
    // is still in place rather than after it has been overwritten.
    if (!FolderExists(newPath))
    {
        ShowMessageUI(Tr(STR_FOLDER_NOT_FOUND), Tr(STR_THERE_IS_NO_FOLDER_AT), newPath);
        return;
    }

    // The games key's lines again: the new folder first, at the depth the
    // old one had; the old one kept as a folder you added, so the games in
    // it don't disappear - unless it's a Content folder, which is looked in
    // anyway.
    FolderEdit edit = { newPath, IsContentFolderPath(gamesPath) ? NULL : gamesPath, g_libraryDepths[0], NULL, 0,
                        NULL, NULL };
    bool saved = WriteFolderKind(FOLDER_GAMES, newPath, edit);
    dprintf("Games path changed to %s (%s)\n", newPath, saved ? "saved" : "NOT saved");

    // Used for this session either way - the user asked for it and the folder
    // exists. Only remembering it is in question if the write failed.
    memcpy(gamesPath, newPath, strlen(newPath) + 1);
    SetDiscWorkerGamesPath(gamesPath);
    SetGameInstallerGamesPath(gamesPath);

    // Downloads move with it. DLC, title updates and arcade and indie games
    // have to live in Content\0000000000000000 for the dashboard and Aurora
    // to see them, but that folder on the new drive - otherwise someone who
    // moves their library to a USB drive still has every download land on
    // the internal disk, which is the thing they were moving away from.
    GetContentBasePath(gamesPath, g_contentBase, sizeof(g_contentBase));
    SetDownloadQueueContentPath(g_contentBase);
    dprintf("Content path now %s\n", g_contentBase);

    RescanFolders(lib, gamesPath, outcome);

    if (!saved)
    {
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_USING_THIS_FOLDER_FOR_NOW),
                      Tr(STR_IT_WILL_GO_BACK_TO));
    }
}

static void ChangeKeys(SettingsOutcome &outcome)
{
    // Cancelling here needs no message - the user is already on the screen
    // that says what's saved. The same question as a first download, worded
    // for browsing; Use keys there is the old way in.
    if (SignInToArchiveOrg(false) == KEY_ENTRY_SAVED)
        outcome.keysChanged = true;
}

// The download's progress, drawn while InstallUpdate works.
static char g_updatingTo[32];

static void DrawUpdateProgress(unsigned long long done, unsigned long long total)
{
    char message[64], detail[96], doneText[32] = "", totalText[32] = "";
    TrFormat(message, sizeof(message), STR_DOWNLOADING_OMNI360, g_updatingTo);
    message[sizeof(message) - 1] = '\0';
    FormatBytes(done, doneText, sizeof(doneText));
    if (total > 0)
    {
        FormatBytes(total, totalText, sizeof(totalText));
        TrFormat(detail, sizeof(detail), STR_SIZE_OF_SIZE, doneText, totalText);
    }
    else
    {
        _snprintf(detail, sizeof(detail), "%s", doneText);
    }
    detail[sizeof(detail) - 1] = '\0';
    RenderStatusFrame(Tr(STR_UPDATING), message, detail);
}

// Restarting ends whatever's running, so updating waits for the Queue.
static bool AnythingQueued()
{
    return PendingDownloadCount() > 0 || PendingGameJobCount() > 0 || PendingDiscJobCount() > 0;
}

static void InstallUpdateAndRestart(const UpdateInfo &info, bool automatic);

// The Updates row: what's new in a newer version - and, for a signed one,
// installing it and restarting into it - or a check now.
static void ShowUpdate()
{
    UpdateInfo info;
    if (GetUpdateState(&info, NULL) != UPDATE_AVAILABLE)
    {
        StartUpdateCheck();
        ShowShellToast(Tr(STR_CHECKING_FOR_UPDATES), Tr(STR_ASKING_GITHUB_FOR_THE_LATEST), UI_TOAST_INFO);
        return;
    }

    char heading[64];
    TrFormat(heading, sizeof(heading), STR_OMNI360_VERSION, info.version);
    heading[sizeof(heading) - 1] = '\0';

    const bool installable = UpdateInstallable(info);
    const bool busy = AnythingQueued();
    char getItFrom[160];
    TrFormat(getItFrom, sizeof(getItFrom), STR_UPDATE_GET_IT_FROM, UPDATE_RELEASES_PAGE);
    const char *foot = !installable ? getItFrom
                     : busy        ? Tr(STR_UPDATE_BUSY)
                                   : Tr(STR_UPDATE_INSTALLS);
    if (!ShowNotesUI(heading, info.title, info.notes, foot, installable && !busy ? TrW(STR_UPDATE) : NULL))
        return;

    InstallUpdateAndRestart(info, false);
}

// Downloads and installs info, then restarts into it. automatic: found at
// start with "Install automatically" on - so no "press A" between, and a
// failure is a popup that lets the app carry on rather than a message to
// dismiss. Returns only if it didn't work.
static void InstallUpdateAndRestart(const UpdateInfo &info, bool automatic)
{
    _snprintf(g_updatingTo, sizeof(g_updatingTo), "%s", info.version);
    g_updatingTo[sizeof(g_updatingTo) - 1] = '\0';
    DrawUpdateProgress(0, info.xexSize);

    char xexPath[MAX_PATH + 16] = "";
    const UpdateInstallResult result = InstallUpdate(info, DrawUpdateProgress, xexPath, sizeof(xexPath));
    if (result != UPDATE_INSTALL_OK)
    {
        dprintf("[update] installing %s %s didn't work: %s\n", info.version, automatic ? "by itself" : "",
                UpdateInstallResultText(result));
        if (automatic)
            ShowShellToast(Tr(STR_COULDNT_UPDATE), UpdateInstallResultText(result), UI_TOAST_ERROR);
        else
            ShowMessageUI(Tr(STR_COULDNT_UPDATE), UpdateInstallResultText(result), Tr(STR_OMNI360_HASNT_CHANGED));
        return;
    }

    char message[96];
    if (automatic)
    {
        TrFormat(message, sizeof(message), STR_RESTARTING_INTO_OMNI360, info.version);
        message[sizeof(message) - 1] = '\0';
        RenderStatusFrame(Tr(STR_UPDATED), message, NULL);
        Sleep(1200); // long enough to read what's happening
    }
    else
    {
        TrFormat(message, sizeof(message), STR_OMNI360_INSTALLED, info.version);
        message[sizeof(message) - 1] = '\0';
        ShowMessageUI(Tr(STR_UPDATED), message, Tr(STR_IT_STARTS_WHEN_YOU_CONTINUE));
    }

    dprintf("Restarting into %s\n", xexPath);
    LogFlush();
    XLaunchNewImage(xexPath, 0);
}

// The disc read speed from settings.txt, 1 to 4; full when it isn't set.
static int DiscSpeedSetting()
{
    // Read here rather than by GetSettingsPath, which takes a value of three
    // characters or more - a path's - and so would never see "3".
    int speed = DISC_SPEED_FULL;
    SettingsIn fdCopy;
    SettingsIn *fd = OpenSettings(fdCopy) ? &fdCopy : NULL;
    if (fd != NULL)
    {
        char line[128];
        const size_t keyLen = strlen(DISC_SPEED_KEY);
        while (SettingsGets(line, sizeof(line), fd) != NULL)
        {
            if (line[0] != '#' && strncmp(line, DISC_SPEED_KEY, keyLen) == 0)
            {
                speed = atoi(line + keyLen);
                break;
            }
        }
    }
    if (speed < DISC_SPEED_SLOWEST || speed > DISC_SPEED_FULL)
        speed = DISC_SPEED_FULL;
    return speed;
}

static const char *DiscSpeedName(int speed)
{
    switch (speed)
    {
    case 1:  return Tr(STR_SPEED_SLOWEST);
    case 2:  return Tr(STR_SPEED_SLOW);
    case 3:  return Tr(STR_SPEED_FAST);
    default: return Tr(STR_SPEED_FULL);
    }
}

// Left and right on the disc speed's row: one slower or faster, saved.
static void StepDiscSpeed(int step)
{
    const int speed = DiscSpeedSetting() + step;
    if (speed < DISC_SPEED_SLOWEST || speed > DISC_SPEED_FULL)
        return;
    char value[8];
    _snprintf(value, sizeof(value), "%d", speed);
    value[sizeof(value) - 1] = '\0';
    if (!SetSettingsValue(DISC_SPEED_KEY, value))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    SetDiscReadSpeed(speed);
    dprintf("Disc read speed set to %d (%s)\n", speed, DiscSpeedName(speed));
}

// The language picked in Settings, or the console's own when none has been.
// Read by hand rather than with GetSettingsPath, which takes nothing shorter
// than three characters - and most codes are two.
static void LanguageSetting(char *out, size_t outSize)
{
    _snprintf(out, outSize, "%s", ConsoleLanguageCode());
    out[outSize - 1] = '\0';

    SettingsIn fdCopy;
    SettingsIn *fd = OpenSettings(fdCopy) ? &fdCopy : NULL;
    if (fd == NULL)
        return;
    char line[128];
    const size_t keyLen = strlen(LANGUAGE_KEY);
    while (SettingsGets(line, sizeof(line), fd) != NULL)
    {
        if (line[0] != '#' && strncmp(line, LANGUAGE_KEY, keyLen) == 0)
        {
            char *value = line + keyLen;
            value[strcspn(value, " \t\r\n")] = '\0';
            if (value[0] != '\0')
            {
                _snprintf(out, outSize, "%s", value);
                out[outSize - 1] = '\0';
            }
            break;
        }
    }
}

// A on a language's row: that one, in use at once and saved. Text already
// shown elsewhere - a finished job's result in the Queue - keeps the
// language it was written in.
// The clock's setting: "12" or "24" pins it; anything else, or none,
// follows the language.
static ClockStyle ClockSetting()
{
    ClockStyle style = CLOCK_FOLLOW_LANGUAGE;
    SettingsIn fdCopy;
    SettingsIn *fd = OpenSettings(fdCopy) ? &fdCopy : NULL;
    if (fd == NULL)
        return style;
    char line[64];
    const size_t keyLen = strlen(CLOCK_KEY);
    while (SettingsGets(line, sizeof(line), fd) != NULL)
    {
        if (line[0] != '#' && strncmp(line, CLOCK_KEY, keyLen) == 0)
        {
            const int hours = atoi(line + keyLen);
            style = hours == 12 ? CLOCK_12_HOUR : hours == 24 ? CLOCK_24_HOUR : CLOCK_FOLLOW_LANGUAGE;
            break;
        }
    }
    return style;
}

// Left and right on the clock's row: through language, 12-hour, 24-hour,
// stopping at either end like the disc speed.
static void StepClock(int step)
{
    const int next = (int)GetClockStyle() + step;
    if (next < 0 || next >= CLOCK_STYLE_COUNT)
        return;
    SetClockStyle((ClockStyle)next);
    const char *value = next == CLOCK_12_HOUR ? "12" : next == CLOCK_24_HOUR ? "24" : "language";
    if (!SetSettingsValue(CLOCK_KEY, value))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    dprintf("Clock set to %s\n", value);
}

static void PickLanguage(int index)
{
    if (index < 0 || index >= LanguageCount())
        return;
    const int now = SetLanguage(LanguageCode(index));
    SetStoreLocale(XboxLocaleForLanguage()); // game pages' synopsis and genres
    if (!SetSettingsValue(LANGUAGE_KEY, LanguageCode(now)))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    dprintf("Language set to %s (%s)\n", LanguageCode(now), LanguageName(now));
}

// Left and right on the text size's row: the next size, saved and shown at once.
static void StepTextSize(int step)
{
    const int size = TextSizeSetting() + step;
    if (size < 0 || size >= UI_TEXT_SIZE_COUNT)
        return;
    if (!SetSettingsValue(TEXT_SIZE_KEY, size == UI_TEXT_SMALL ? "" : kTextSizeNames[size]))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    UiSetTextSize(size);
    dprintf("Text size set to %s\n", kTextSizeNames[size]);
}

// Left and right on the tile style's row: the next style, saved and shown at
// once.
static void StepTileStyle(int step)
{
    const int style = TileStyleSetting() + step;
    if (style < 0 || style >= UI_TILE_STYLE_COUNT)
        return;
    if (!SetSettingsValue(TILE_STYLE_KEY, style == UI_TILE_SQUARE ? "" : kTileStyleNames[style]))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    UiSetTileStyle(style);
    dprintf("Tile style set to %s\n", kTileStyleNames[style]);
}

// ---------------------------------------------------------------------------
// The carousel's debug panel
// ---------------------------------------------------------------------------
//
// LT + RT + Y on Home opens a panel down one side of the screen with a row
// for each of the carousel's numbers: up and down to pick one, left and
// right to change it - the carousel changes as you do. LB and RB move the
// carousel along under it, X moves the panel to the other side, B closes it.
// Nothing is kept until Save, which writes the numbers to settings.txt as
// the carousel-* keys. It's how the theme's carousel options are being
// tried out; the theme editor will grow from it.

static void StepHomeView(int step); // further down
static bool CaseBannerSetting();
static void ToggleCaseBanner();

enum TunerSection
{
    TUNER_SECTION_CAROUSEL,
    TUNER_SECTION_LAYOUT,
    TUNER_SECTION_COUNT
};

// The carousel's rows; row 0 of every section is the section itself.
enum TunerRow
{
    TUNER_SECTION,
    // Games
    TUNER_VIEW,       // what Home's row shows
    TUNER_ART,        // the box cover, or the game's wallpaper
    TUNER_BANNER,     // the cover's banner: hidden, left or top
    TUNER_SPINE,      // a 3D case or a flat cover
    TUNER_PRESET,     // Presets: A picks one
    // Position
    TUNER_DIRECTION,  // a row across, or a column down
    TUNER_FOCUS,
    TUNER_PLACE,
    TUNER_SIZE,
    TUNER_FOCUS_SIZE,
    TUNER_ALIGN,
    TUNER_FOCUS_GAP,
    TUNER_PEEK,
    // Shape
    TUNER_ROTATION,
    TUNER_DEPTH,
    TUNER_SPACING,
    TUNER_PERSPECTIVE,
    TUNER_CORNERS,
    // Look
    TUNER_FADE,
    TUNER_REFLECTION,
    TUNER_FOCUS_STYLE,
    TUNER_FOCUS_COLOR,
    // Text
    TUNER_NAME,
    TUNER_COUNT,
    // Motion
    TUNER_SCROLL,
    TUNER_BOUNCE,
    TUNER_MOVING,     // the row slides, or the focus moves along it
    // Browsing
    TUNER_ENDS,
    TUNER_SHOW,
    TUNER_ORDER,
    TUNER_LIMIT,      // all of them, or only the first 1-10
    TUNER_ATTRACT,
    TUNER_SAVE,
    TUNER_ROW_COUNT
};

// The layout's.
enum TunerLayoutRow
{
    TUNER_L_SECTION,
    TUNER_L_PART,     // a widget's shown or hidden, one row each from here
    TUNER_L_PAD_SIDE = TUNER_L_PART + UI_HOME_PART_COUNT,
    TUNER_L_PAD_EDGE,
    TUNER_L_SAVE,
    TUNER_L_ROW_COUNT
};

static bool g_tunerOpen = false;
static int g_tunerSection = TUNER_SECTION_CAROUSEL;
static int g_tunerRow = 0;
static int g_tunerPreset = 0;
static int g_presetPick = -1; // the preset the Presets row shows, before A uses it; -1 the one in use
static bool g_tunerLeft = false;
static bool g_tunerSaved = false;

static const char *const kTunerSections[] = { "Carousel", "Layout" };
static const char *const kTunerAt[] = { "Left", "Centre", "Right" };
static const char *const kTunerName[] = { "On the tile", "Above", "Below", "Hidden" };
static const char *const kTunerNameDown[] = { "On the tile", "Beside, at its top", "Beside, at its foot", "Hidden" };
static const char *const kTunerDirection[] = { "Across", "Down" };
static const char *const kTunerPresets[UI_CAROUSEL_STYLE_COUNT] = { "Default", "NXE", "Coverflow", "Recent" };
static const char *const kTunerArt[] = { "Cover", "Wallpaper" };
static const char *const kTunerBanner[] = { "Hidden", "Left", "Top" };
static const char *const kTunerFocusStyles[] = { "Ring", "Glow", "Ring and glow", "None" };
static const char *const kTunerFocusColors[] = { "White", "Accent" };
static const char *const kTunerScroll[] = { "Slow", "Normal", "Fast", "Instant" };

static int TunerRowCount()
{
    return g_tunerSection == TUNER_SECTION_LAYOUT ? TUNER_L_ROW_COUNT : TUNER_ROW_COUNT;
}

static void TunerText(UiTunerRow &row, const char *label, const char *value)
{
    memset(&row, 0, sizeof(row));
    row.kind = UI_TUNER_CHOICE;
    row.label = label;
    strncpy(row.value, value, sizeof(row.value) - 1);
    row.value[sizeof(row.value) - 1] = '\0';
}

// A number, with a bar from lo to hi.
static void TunerNumber(UiTunerRow &row, const char *label, float value, const char *unit, float lo, float hi)
{
    char text[24];
    _snprintf(text, sizeof(text), "%d%s", (int)floorf(value + 0.5f), unit);
    text[sizeof(text) - 1] = '\0';
    TunerText(row, label, text);
    row.kind = UI_TUNER_NUMBER;
    row.fill = hi > lo ? (value - lo) / (hi - lo) : 0.0f;
}

static void TunerToggle(UiTunerRow &row, const char *label, bool on)
{
    TunerText(row, label, "");
    row.kind = UI_TUNER_TOGGLE;
    row.on = on;
}

static void TunerButton(UiTunerRow &row, const char *label, const char *value)
{
    TunerText(row, label, value != NULL ? value : "");
    row.kind = UI_TUNER_BUTTON;
}

static void FillCarouselRows(UiTunerRow *rows);

// A widget's row in a panel: shown or hidden.
static void TunerShown(UiTunerRow &row, const char *label, const UiHomeLayout &lay, int part)
{
    TunerToggle(row, label, !lay.hidden[part]);
}

// The rows as they stand, to the panel.
static void PublishTuner()
{
    if (!g_tunerOpen)
    {
        UiSetCarouselTuner(NULL, 0, 0, false, NULL, NULL);
        return;
    }
    static UiTunerRow rows[UI_TUNER_ROWS_MAX]; // static, off the stack; the most a panel has - EDIT_S_ROW_COUNT and TUNER_ROW_COUNT fit
    const char *save = g_tunerSaved ? "Saved" : "Save (A)";
    if (g_tunerSection == TUNER_SECTION_LAYOUT)
    {
        UiHomeLayout lay;
        UiGetHomeLayout(&lay);
        TunerText(rows[TUNER_L_SECTION], "Section", kTunerSections[g_tunerSection]);
        for (int i = 0; i < UI_HOME_PART_COUNT; ++i)
            TunerShown(rows[TUNER_L_PART + i], kHomePartNames[i], lay, i);
        {
            int mc, mr;
            UiHomeMargins(&mc, &mr);
            TunerNumber(rows[TUNER_L_PAD_SIDE], "Side margin", (float)mc, " col", 0.0f, (float)UI_HOME_MARGIN_MAX);
            TunerNumber(rows[TUNER_L_PAD_EDGE], "Top and bottom margin", (float)mr, " rows", 0.0f, (float)UI_HOME_MARGIN_MAX);
        }
        TunerButton(rows[TUNER_L_SAVE], save, "");
        UiSetCarouselTuner(rows, TUNER_L_ROW_COUNT, g_tunerRow, g_tunerLeft, "Home layout",
                           "Margins in grid columns and rows: 0 is the screen's edge");
        return;
    }
    FillCarouselRows(rows);
    TunerButton(rows[TUNER_SAVE], save, "");
    UiSetCarouselTuner(rows, TUNER_ROW_COUNT, g_tunerRow, g_tunerLeft, "Carousel",
                       "LB/RB move the carousel   X other side   B close");
}

// The carousel's rows, TUNER_SECTION to TUNER_SAVE, under their sections,
// each with a line saying what it does.
static void FillCarouselRows(UiTunerRow *rows)
{
    UiCarouselLook l;
    UiGetCarouselLook(&l);
    TunerText(rows[TUNER_SECTION], "Section", kTunerSections[g_tunerSection]);
    static const StringId kViewNames[HOME_VIEW_COUNT] = { STR_HOME_VIEW_GAMES, STR_HOME_VIEW_ALL };
    TunerText(rows[TUNER_VIEW], "Shows", Tr(kViewNames[g_homeView]));
    rows[TUNER_VIEW].section = "Games";
    rows[TUNER_VIEW].help = "Your games, or your games and then your apps. Browsing below picks which and how many.";
    TunerText(rows[TUNER_ART], "Art", kTunerArt[l.art]);
    rows[TUNER_ART].help = "The games' box covers, or their wallpapers with their logos on cards.";
    TunerText(rows[TUNER_BANNER], "Banner", l.art == 1 ? "-" : kTunerBanner[l.banner]);
    rows[TUNER_BANNER].help = "The cover's banner: hidden, down the left as on the cover, or across the top as on the case.";
    TunerToggle(rows[TUNER_SPINE], "Spine", l.spine);
    rows[TUNER_SPINE].help = "Show each cover as a 3D case, its spine with the game's name, or flat.";
    TunerText(rows[TUNER_PRESET], "Presets", kTunerPresets[g_presetPick >= 0 ? g_presetPick : g_tunerPreset]);
    rows[TUNER_PRESET].help = g_presetPick >= 0 && g_presetPick != g_tunerPreset
                                  ? "Press A to use this preset. It replaces the settings below."
                                  : "Start again from a ready-made carousel: pick one, then press A.";

    const bool down = l.direction == 1;
    TunerText(rows[TUNER_DIRECTION], "Direction", kTunerDirection[down ? 1 : 0]);
    rows[TUNER_DIRECTION].section = "Position";
    rows[TUNER_DIRECTION].help = "Whether the games run across the screen in a row, or down it in a column.";
    TunerText(rows[TUNER_FOCUS], "Focus position", kTunerAt[l.focusAt]);
    rows[TUNER_FOCUS].help = down ? "Where the column sits across the screen."
                           : l.moving == 1 ? "Where the row starts: the left, the middle or the right."
                                           : "Where the focused game sits across the screen.";
    TunerNumber(rows[TUNER_PLACE], "Vertical position", l.place, "%", 0.0f, 100.0f);
    rows[TUNER_PLACE].help = "Where the carousel sits in the room it has: 0% the top, 100% the bottom.";
    TunerNumber(rows[TUNER_SIZE], "Size", l.size, "%", 8.0f, 60.0f);
    rows[TUNER_SIZE].help = "How tall each game is, as a share of the screen's height.";
    TunerNumber(rows[TUNER_FOCUS_SIZE], "Focus size", l.focusSize, "%", 100.0f, 200.0f);
    rows[TUNER_FOCUS_SIZE].help = "How much bigger the focused game is than the rest.";
    TunerNumber(rows[TUNER_ALIGN], "Focus alignment", l.align, "%", 0.0f, 100.0f);
    rows[TUNER_ALIGN].help = down ? "Line the other games up with the focused one's left edge (0%), middle (50%) or right edge (100%)."
                                  : "Line the other games up with the focused one's top (0%), middle (50%) or foot (100%).";
    TunerNumber(rows[TUNER_FOCUS_GAP], "Focus gap", l.focusGap, "%", -50.0f, 100.0f);
    rows[TUNER_FOCUS_GAP].help = "Extra room either side of the focused game.";
    TunerToggle(rows[TUNER_PEEK], "Peek", l.peek);
    rows[TUNER_PEEK].help = "With the focus at an edge, show the game before it peeking in.";

    TunerNumber(rows[TUNER_ROTATION], "Rotation", l.rotation, "\xC2\xB0", -90.0f, 90.0f);
    rows[TUNER_ROTATION].section = "Shape";
    rows[TUNER_ROTATION].help = "How far the other games turn towards the focused one - or, below 0, away from it.";
    TunerNumber(rows[TUNER_DEPTH], "Depth", l.depth, "\xC2\xB0", -75.0f, 75.0f);
    rows[TUNER_DEPTH].help = "How steeply the row runs back into the screen - or, below 0, out towards you.";
    TunerNumber(rows[TUNER_SPACING], "Spacing", l.spacing, "%", -80.0f, 50.0f);
    rows[TUNER_SPACING].help = "The space between games. Below 0 they overlap into a stack.";
    TunerNumber(rows[TUNER_PERSPECTIVE], "Perspective", l.perspective, "", 0.0f, 100.0f);
    rows[TUNER_PERSPECTIVE].help = "How strong the 3D looks.";
    TunerNumber(rows[TUNER_CORNERS], "Corners", l.corners, "", 0.0f, 30.0f);
    rows[TUNER_CORNERS].help = "How round the games' corners are.";

    TunerNumber(rows[TUNER_FADE], "Fade", l.fade, "%", 0.0f, 100.0f);
    rows[TUNER_FADE].section = "Look";
    rows[TUNER_FADE].help = "How much darker the games get further from the focus.";
    TunerNumber(rows[TUNER_REFLECTION], "Reflection", l.reflection, "%", 0.0f, 100.0f);
    rows[TUNER_REFLECTION].help = "How strongly the games reflect in the floor under them.";
    TunerText(rows[TUNER_FOCUS_STYLE], "Focus", kTunerFocusStyles[l.focusStyle]);
    rows[TUNER_FOCUS_STYLE].help = "How the focused game is marked.";
    TunerText(rows[TUNER_FOCUS_COLOR], "Focus colour", kTunerFocusColors[l.focusColor]);
    rows[TUNER_FOCUS_COLOR].help = "The ring's and glow's colour: white, or your theme's accent.";

    TunerText(rows[TUNER_NAME], "Name", (down ? kTunerNameDown : kTunerName)[l.name]);
    rows[TUNER_NAME].section = "Text";
    rows[TUNER_NAME].help = "Where the focused game's name goes.";
    TunerToggle(rows[TUNER_COUNT], "Count", l.count);
    rows[TUNER_COUNT].help = "Show where you are in the list, as \"8 of 28\".";

    TunerText(rows[TUNER_SCROLL], "Scroll speed", kTunerScroll[l.scroll]);
    rows[TUNER_SCROLL].section = "Motion";
    rows[TUNER_SCROLL].help = "How quickly the carousel glides to the next game.";
    TunerNumber(rows[TUNER_BOUNCE], "Bounce", l.bounce, "%", 0.0f, 50.0f);
    rows[TUNER_BOUNCE].help = "How far it runs past the game and springs back, as a share of one step. 0 glides "
                              "straight there.";
    TunerText(rows[TUNER_MOVING], "Moving", kCarouselMovingNames[l.moving == 1 ? 1 : 0]);
    rows[TUNER_MOVING].help = "The row slides under a focus that stays put, or the games stay put and the focus "
                              "moves along them.";
    TunerText(rows[TUNER_ENDS], "Ends", kCarouselEndsNames[g_carouselEnds]);
    rows[TUNER_ENDS].section = "Browsing";
    rows[TUNER_ENDS].help = "Round from the last game to the first, or stop at either end.";
    TunerText(rows[TUNER_SHOW], "Show", kCarouselShowNames[g_carouselShow]);
    rows[TUNER_SHOW].help = "Every game, only one kind, or your favourites. Apps join only with everything.";
    TunerText(rows[TUNER_ORDER], "Order", kCarouselOrderNames[g_carouselOrder]);
    rows[TUNER_ORDER].help = "A to Z, the games you played last first, or the ones added last first. LT and RT "
                             "jump by letter.";
    char limit[8] = "All";
    if (g_carouselLimit > 0)
        _snprintf(limit, sizeof(limit), "%d", g_carouselLimit);
    TunerText(rows[TUNER_LIMIT], "Limit", limit);
    rows[TUNER_LIMIT].help = "All of them, or only the first few in this order - with Played lately, your last 6 "
                             "games, say.";
    TunerToggle(rows[TUNER_ATTRACT], "Glide when idle", g_carouselAttract);
    rows[TUNER_ATTRACT].help = "Left alone a minute, the carousel moves on by itself every few seconds, as a shop's "
                               "display would. Any press stops it.";
    TunerButton(rows[TUNER_SAVE], "Save", "");
}

static void OpenTuner()
{
    g_tunerOpen = true;
    g_tunerRow = 0;
    g_tunerPreset = CarouselStyleSetting();
    g_tunerSaved = false;
    PublishTuner();
}

static void StepChoice(int *value, int step, int count)
{
    *value = ((*value + step) % count + count) % count;
}

static void StepNumber(float *value, float step)
{
    *value = floorf((*value + step) / step + 0.5f) * step; // stays on the step
}

// Writes the look and the layout to settings.txt: the style the carousel
// started from and each number over it, and where each part of Home goes.
static void SaveTuner()
{
    UiCarouselLook l;
    UiGetCarouselLook(&l);
    static const char *const at[] = { "left", "centre", "right" };
    static const char *const name[] = { "tile", "above", "below", "hidden" };
    char text[16];
    bool ok = SetSettingsValue(CAROUSEL_STYLE_KEY,
                               g_tunerPreset == UI_CAROUSEL_DEFAULT ? "" : kCarouselStyleNames[g_tunerPreset]);
    ok = SetSettingsValue("carousel-direction: ", l.direction == 1 ? "down" : "across") && ok;
    ok = SetSettingsValue("carousel-focus: ", at[l.focusAt]) && ok;
    struct { const char *key; float value; } numbers[] = {
        { "carousel-place: ", l.place },
        { "carousel-align: ", l.align },
        { "carousel-size: ", l.size },
        { "carousel-focus-size: ", l.focusSize },
        { "carousel-focus-gap: ", l.focusGap },
        { "carousel-rotation: ", l.rotation },
        { "carousel-depth: ", l.depth },
        { "carousel-spacing: ", l.spacing },
        { "carousel-perspective: ", l.perspective },
        { "carousel-fade: ", l.fade },
        { "carousel-reflection: ", l.reflection },
        { "carousel-bounce: ", l.bounce },
        { "carousel-corners: ", l.corners },
    };
    for (int i = 0; i < (int)(sizeof(numbers) / sizeof(numbers[0])); ++i)
    {
        _snprintf(text, sizeof(text), "%d", (int)floorf(numbers[i].value + 0.5f));
        text[sizeof(text) - 1] = '\0';
        ok = SetSettingsValue(numbers[i].key, text) && ok;
    }
    ok = SetSettingsValue("carousel-peek: ", l.peek ? "on" : "off") && ok;
    ok = SetSettingsValue("carousel-name: ", name[l.name]) && ok;
    ok = SetSettingsValue("carousel-count: ", l.count ? "on" : "off") && ok;
    {
        static const char *const styles[] = { "ring", "glow", "ring-and-glow", "none" };
        static const char *const colors[] = { "white", "accent" };
        static const char *const speeds[] = { "slow", "normal", "fast", "instant" };
        ok = SetSettingsValue("carousel-focus-style: ", styles[l.focusStyle]) && ok;
        ok = SetSettingsValue("carousel-focus-colour: ", colors[l.focusColor]) && ok;
        ok = SetSettingsValue("carousel-scroll: ", speeds[l.scroll]) && ok;
        ok = SetSettingsValue("carousel-moving: ", kCarouselMovingKeys[l.moving == 1 ? 1 : 0]) && ok;
        ok = SetSettingsValue("carousel-ends: ", kCarouselEndsKeys[g_carouselEnds]) && ok;
        ok = SetSettingsValue("carousel-show: ", kCarouselShowKeys[g_carouselShow]) && ok;
        ok = SetSettingsValue("carousel-order: ", kCarouselOrderKeys[g_carouselOrder]) && ok;
        char limit[8] = "all";
        if (g_carouselLimit > 0)
            _snprintf(limit, sizeof(limit), "%d", g_carouselLimit);
        ok = SetSettingsValue("carousel-limit: ", limit) && ok;
        ok = SetSettingsValue("carousel-attract: ", g_carouselAttract ? "on" : "off") && ok;
        static const char *const arts[] = { "cover", "wallpaper" };
        static const char *const banners[] = { "hidden", "left", "top" };
        ok = SetSettingsValue("carousel-art: ", arts[l.art]) && ok;
        ok = SetSettingsValue("carousel-banner: ", banners[l.banner]) && ok;
        ok = SetSettingsValue("carousel-spine: ", l.spine ? "on" : "off") && ok;
    }

    UiHomeLayout lay;
    UiGetHomeLayout(&lay);
    for (int i = 0; i < UI_HOME_PART_COUNT; ++i)
    {
        char place[24];
        HomePlaceKey(lay, i, place, sizeof(place));
        ok = SetSettingsValue(kHomePartKeys[i], place) && ok;
    }
    {
        // The margins, worked out if they weren't set - the padding is no
        // longer read once they are.
        int mc, mr;
        UiHomeMargins(&mc, &mr);
        _snprintf(text, sizeof(text), "%d", mc);
        text[sizeof(text) - 1] = '\0';
        ok = SetSettingsValue("home-margin-side: ", text) && ok;
        _snprintf(text, sizeof(text), "%d", mr);
        text[sizeof(text) - 1] = '\0';
        ok = SetSettingsValue("home-margin-edge: ", text) && ok;
        ok = SetSettingsValue("home-pad-side: ", "") && ok;
        ok = SetSettingsValue("home-pad-edge: ", "") && ok;
    }
    {
        static const char *const buttons[] = { "theme", "jewel", "flat", "original-xbox", "design" };
        static const char *const icons[] = { "theme", "outline", "filled", "original-xbox" };
        static const char *const sounds[] = { "theme", "soft", "click", "classic" };
        ok = SetSettingsValue("home-buttons: ", lay.buttonsFile[0] != '\0' ? lay.buttonsFile : buttons[lay.buttons]) && ok;
        ok = SaveButtonDesign(lay.buttons == UI_BUTTONS_DESIGNED && lay.buttonsFile[0] == '\0' ? &lay.buttonDesign : NULL) && ok;
        ok = SetSettingsValue("home-icons: ", lay.iconsFile[0] != '\0' ? lay.iconsFile : icons[lay.icons]) && ok;
        ok = SetSettingsValue("home-sounds: ", lay.soundsFolder[0] != '\0' ? lay.soundsFolder : sounds[lay.sounds]) && ok;
        static const char *const floors[] = { "off", "grey", "dark", "theme" };
        ok = SetSettingsValue("home-floor: ", floors[lay.floor]) && ok;
        char number[16];
        _snprintf(number, sizeof(number), "%d", (int)floorf(lay.floorHeight + 0.5f));
        number[sizeof(number) - 1] = '\0';
        ok = SetSettingsValue("home-floor-height: ", number) && ok;
        _snprintf(number, sizeof(number), "%d", (int)floorf(lay.dim + 0.5f));
        number[sizeof(number) - 1] = '\0';
        ok = SetSettingsValue("home-dim: ", number) && ok;
        ok = SetSettingsValue("home-gradient: ", kGradientShapeKeys[lay.gradShape]) && ok;
        _snprintf(number, sizeof(number), "%d", (int)floorf(lay.gradAngle + 0.5f));
        number[sizeof(number) - 1] = '\0';
        ok = SetSettingsValue("home-gradient-angle: ", number) && ok;
        ok = SetSettingsValue("home-gradient-colours: ", lay.gradStops == 3 ? "3" : "2") && ok;
        for (int i = 0; i < 3; ++i)
        {
            char hsv[32];
            _snprintf(hsv, sizeof(hsv), "%d,%d,%d", (int)(lay.gradColor[i][0] + 0.5f), (int)(lay.gradColor[i][1] + 0.5f),
                      (int)(lay.gradColor[i][2] + 0.5f));
            hsv[sizeof(hsv) - 1] = '\0';
            ok = SetSettingsValue(kGradientColorKeys[i], hsv) && ok;
        }
        ok = SetSettingsValue("home-gradient-motion: ", kGradientMotionKeys[lay.gradMotion]) && ok;
        _snprintf(number, sizeof(number), "%d", (int)floorf(lay.gradSpeed + 0.5f));
        number[sizeof(number) - 1] = '\0';
        ok = SetSettingsValue("home-gradient-speed: ", number) && ok;
        {
            char hsv[32];
            _snprintf(hsv, sizeof(hsv), "%d,%d,%d", (int)(lay.solidColor[0] + 0.5f), (int)(lay.solidColor[1] + 0.5f),
                      (int)(lay.solidColor[2] + 0.5f));
            hsv[sizeof(hsv) - 1] = '\0';
            ok = SetSettingsValue("home-solid: ", hsv) && ok;
        }
        ok = SetSettingsValue("home-theme-motion: ", "") && ok; // the effects say it now
        ok = SetSettingsValue("home-fx-roll: ", lay.fxRoll ? "on" : "off") && ok;
        ok = SetSettingsValue("home-fx-stage-light: ", lay.fxStageLight ? "on" : "off") && ok;
        ok = SetSettingsValue("home-fx-glow: ", lay.fxGlow ? "on" : "off") && ok;
        ok = SetSettingsValue("home-fx-particles: ", lay.fxParticles ? "on" : "off") && ok;
        ok = SetSettingsValue("home-particles-style: ", kParticleStyleKeys[lay.particleStyle]) && ok;
        ok = SetSettingsValue("home-particles-colour: ", kParticleColorKeys[lay.particleColor ? 1 : 0]) && ok;
        _snprintf(number, sizeof(number), "%d", (int)floorf(lay.particleAmount + 0.5f));
        number[sizeof(number) - 1] = '\0';
        ok = SetSettingsValue("home-particles-amount: ", number) && ok;
        _snprintf(number, sizeof(number), "%d", (int)floorf(lay.particleSpeed + 0.5f));
        number[sizeof(number) - 1] = '\0';
        ok = SetSettingsValue("home-particles-speed: ", number) && ok;
    }
    for (int i = 0; i < HOME_OPTION_COUNT; ++i)
    {
        char word[32];
        HomeOptionWord(kHomeOptions[i].choices[lay.opt[kHomeOptions[i].opt]], word, sizeof(word));
        ok = SetSettingsValue(kHomeOptions[i].key, word) && ok;
    }
    ok = SaveCustomColors() && ok;
    ok = SetSettingsValue(FONT_KEY, g_fontSetting) && ok;
    for (int t = 0; t < UI_HOME_TILES_MAX; ++t)
    {
        char tileText[400];
        FormatTile(lay.tiles[t], tileText, sizeof(tileText));
        ok = SetSettingsValue(TileKey(t), tileText) && ok;
    }
    ok = SetSettingsValue("home-carousel: ", lay.carouselHidden ? "hidden" : "shown") && ok;
    if (lay.carouselRow >= 0)
    {
        char rowText[16];
        _snprintf(rowText, sizeof(rowText), "%d", lay.carouselRow);
        rowText[sizeof(rowText) - 1] = '\0';
        ok = SetSettingsValue("home-carousel-y: ", rowText) && ok;
    }
    if (lay.carouselCol >= 0)
    {
        char colText[16];
        _snprintf(colText, sizeof(colText), "%d", lay.carouselCol);
        colText[sizeof(colText) - 1] = '\0';
        ok = SetSettingsValue("home-carousel-x: ", colText) && ok;
    }
    ok = SetSettingsValue("home-image-file: ", lay.image) && ok;

    if (!ok)
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    UiSetCarouselStyle(g_tunerPreset);
    UiSetCarouselLook(l);
    g_tunerSaved = ok;
    dprintf("Carousel look and Home layout saved\n");
}

// A layout row's change.
static void StepLayoutRow(int row, int step)
{
    UiHomeLayout lay;
    UiGetHomeLayout(&lay);
    switch (row)
    {
    case TUNER_L_PAD_SIDE:
    case TUNER_L_PAD_EDGE:
    {
        int mc, mr;
        UiHomeMargins(&mc, &mr);
        if (row == TUNER_L_PAD_SIDE)
            mc = mc + step < 0 ? 0 : (mc + step > UI_HOME_MARGIN_MAX ? UI_HOME_MARGIN_MAX : mc + step);
        else
            mr = mr + step < 0 ? 0 : (mr + step > UI_HOME_MARGIN_MAX ? UI_HOME_MARGIN_MAX : mr + step);
        lay.marginCols = mc;
        lay.marginRows = mr;
        break;
    }
    default:
        if (row >= TUNER_L_PART && row < TUNER_L_PART + UI_HOME_PART_COUNT)
            lay.hidden[row - TUNER_L_PART] = !lay.hidden[row - TUNER_L_PART];
        break;
    }
    UiSetHomeLayout(lay);
}

// Presets: left and right pick one, A uses it - in place of the carousel's
// settings, though not of what the games are drawn as.
static void UseCarouselPreset()
{
    const int picked = g_presetPick >= 0 ? g_presetPick : g_tunerPreset;
    g_tunerPreset = picked;
    g_presetPick = -1;
    UiCarouselLook was, l;
    UiGetCarouselLook(&was);
    UiCarouselPreset(picked, &l);
    l.art = was.art; // a preset is the carousel's shape, not the games'
    l.banner = was.banner;
    l.spine = was.spine;
    l.direction = was.direction; // and which way it runs
    UiSetCarouselLook(l);
    if (picked == UI_CAROUSEL_RECENT)
    {
        // The old recent row's browsing too: the last eight played of every
        // kind, first to last.
        g_carouselShow = CAROUSEL_SHOW_ALL;
        g_carouselOrder = 1;
        g_carouselLimit = 8;
        g_carouselEnds = 1;
        g_carouselRefocus = true;
    }
}

// A carousel row's change.
static void StepCarouselRow(int row, int step)
{
    UiCarouselLook l;
    UiGetCarouselLook(&l);
    switch (row)
    {
    case TUNER_VIEW:        StepHomeView(step); break;
    case TUNER_PRESET:
        if (g_presetPick < 0)
            g_presetPick = g_tunerPreset;
        StepChoice(&g_presetPick, step, UI_CAROUSEL_STYLE_COUNT);
        break;
    case TUNER_DIRECTION:   StepChoice(&l.direction, step, 2); break;
    case TUNER_FOCUS:       StepChoice(&l.focusAt, step, 3); break;
    case TUNER_PLACE:       StepNumber(&l.place, 5.0f * step); break;
    case TUNER_SIZE:        StepNumber(&l.size, 1.0f * step); break;
    case TUNER_FOCUS_SIZE:  StepNumber(&l.focusSize, 5.0f * step); break;
    case TUNER_ALIGN:       StepNumber(&l.align, 5.0f * step); break;
    case TUNER_FOCUS_GAP:   StepNumber(&l.focusGap, 5.0f * step); break;
    case TUNER_ROTATION:    StepNumber(&l.rotation, 2.0f * step); break;
    case TUNER_DEPTH:       StepNumber(&l.depth, 5.0f * step); break;
    case TUNER_SPACING:     StepNumber(&l.spacing, 5.0f * step); break;
    case TUNER_PERSPECTIVE: StepNumber(&l.perspective, 5.0f * step); break;
    case TUNER_FADE:        StepNumber(&l.fade, 5.0f * step); break;
    case TUNER_REFLECTION:  StepNumber(&l.reflection, 5.0f * step); break;
    case TUNER_PEEK:        l.peek = !l.peek; break;
    case TUNER_NAME:        StepChoice(&l.name, step, 4); break;
    case TUNER_COUNT:       l.count = !l.count; break;
    case TUNER_FOCUS_STYLE: StepChoice(&l.focusStyle, step, 4); break;
    case TUNER_FOCUS_COLOR: StepChoice(&l.focusColor, step, 2); break;
    case TUNER_CORNERS:     StepNumber(&l.corners, 2.0f * step); break;
    case TUNER_SCROLL:      StepChoice(&l.scroll, step, 4); break;
    case TUNER_BOUNCE:
        StepNumber(&l.bounce, 5.0f * step);
        l.bounce = l.bounce < 0.0f ? 0.0f : (l.bounce > 50.0f ? 50.0f : l.bounce);
        break;
    case TUNER_ENDS:        StepChoice(&g_carouselEnds, step, 2); break;
    case TUNER_SHOW:        StepChoice(&g_carouselShow, step, CAROUSEL_SHOW_COUNT); g_carouselRefocus = true; break;
    case TUNER_ORDER:       StepChoice(&g_carouselOrder, step, 3); g_carouselRefocus = true; break;
    case TUNER_LIMIT:       StepChoice(&g_carouselLimit, step, CAROUSEL_LIMIT_MOST + 1); g_carouselRefocus = true; break;
    case TUNER_MOVING:      StepChoice(&l.moving, step, 2); break;
    case TUNER_ATTRACT:     g_carouselAttract = !g_carouselAttract; break;
    case TUNER_ART:         StepChoice(&l.art, step, 2); break;
    case TUNER_BANNER:      StepChoice(&l.banner, step, 3); break;
    case TUNER_SPINE:       l.spine = !l.spine; break;
    default:
        break;
    }
    UiSetCarouselLook(l);
}

// The panel's input, while it's open; *selected is Home's focused game,
// moved by LB and RB.
static void TunerInput(const UiInput &input, int *selected, int count)
{
    const WORD pressed = input.pressed;
    if (pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_Y))
    {
        g_tunerOpen = false;
        PublishTuner();
        return;
    }
    if (pressed & XINPUT_GAMEPAD_X)
        g_tunerLeft = !g_tunerLeft;
    if ((pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER)) && count > 0)
        *selected = (*selected + ((pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) ? 1 : -1) + count) % count;
    const int rows = TunerRowCount();
    if (input.nav == XINPUT_GAMEPAD_DPAD_UP)
        g_tunerRow = (g_tunerRow + rows - 1) % rows;
    else if (input.nav == XINPUT_GAMEPAD_DPAD_DOWN)
        g_tunerRow = (g_tunerRow + 1) % rows;

    int step = 0;
    if (input.nav == XINPUT_GAMEPAD_DPAD_LEFT)
        step = -1;
    else if (input.nav == XINPUT_GAMEPAD_DPAD_RIGHT)
        step = 1;
    const int saveRow = g_tunerSection == TUNER_SECTION_LAYOUT ? TUNER_L_SAVE : TUNER_SAVE;
    if ((pressed & XINPUT_GAMEPAD_A) && g_tunerRow == saveRow)
        SaveTuner();
    else if ((pressed & XINPUT_GAMEPAD_A) && g_tunerSection == TUNER_SECTION_CAROUSEL && g_tunerRow == TUNER_PRESET)
        UseCarouselPreset();
    else if (step != 0 && g_tunerRow == 0)
    {
        StepChoice(&g_tunerSection, step, TUNER_SECTION_COUNT);
    }
    else if (step != 0)
    {
        if (g_tunerSection == TUNER_SECTION_LAYOUT)
            StepLayoutRow(g_tunerRow, step);
        else
            StepCarouselRow(g_tunerRow, step);
        g_tunerSaved = false;
    }
    PublishTuner();
}

// ---------------------------------------------------------------------------
// Editing Home
// ---------------------------------------------------------------------------
static int HomeBackgroundSteps();
static void StepHomeBackground(int step);
static void RunWallpaperPicker();
//
// Home with every widget outlined: the D-pad picks one out, A opens its
// options in a panel on the far side of the screen, X picks it up to move it
// between the six slots - left and right along its edge, up and down to the
// other one - and Y opens the screen's own options, which is also where a
// hidden widget comes back from. B leaves, asking whether to keep the
// changes. The numbers underneath are the debug panel's; this is the way in
// that groups them by what they change.

enum EditPanel
{
    EDIT_PANEL_NONE = -1,
    EDIT_PANEL_SCREEN = UI_WIDGET_ALL // the others are the widget's own, tiles' too
};

// The screen panel's rows.
enum EditScreenRow
{
    EDIT_S_PART,      // a widget's shown or hidden, one row each from here
    EDIT_S_CAROUSEL = EDIT_S_PART + UI_HOME_PART_COUNT, // the games' row, shown or hidden
    EDIT_S_ADD_TILE, // a new tile: A adds it
    EDIT_S_BACKGROUND, // the game's art, the theme's, or a wallpaper
    EDIT_S_WALLPAPER, // the wallpaper picked: A picks another
    EDIT_S_DIM,       // the background darkened
    EDIT_S_FLOOR,     // NXE's floor over it
    EDIT_S_FLOOR_HEIGHT,
    EDIT_S_FX_ROLL,   // effects over the background, on any theme
    EDIT_S_FX_STAGE,
    EDIT_S_FX_GLOW,
    EDIT_S_FX_PARTICLES,  // particles, and their options while they're on
    EDIT_S_PART_STYLE,
    EDIT_S_PART_AMOUNT,
    EDIT_S_PART_COLOR,
    EDIT_S_PART_SPEED,
    EDIT_S_SOLID,       // the Solid colour background: hue, colourfulness, brightness - three rows
    EDIT_S_GRAD_SHAPE = EDIT_S_SOLID + 3, // the Gradient background: straight or round
    EDIT_S_GRAD_ANGLE,
    EDIT_S_GRAD_STOPS,  // two colours or three
    EDIT_S_GRAD_COLOR,  // each colour's hue, colourfulness, brightness: nine rows
    EDIT_S_GRAD_MOTION = EDIT_S_GRAD_COLOR + 9,
    EDIT_S_GRAD_SPEED,
    EDIT_S_BUTTONS,   // the controller buttons' style
    EDIT_S_BTN_SHAPE, // Your own design's: shown with it picked
    EDIT_S_BTN_COLOURS,
    EDIT_S_BTN_ONE,   // One colour: hue, colourfulness, brightness - three rows
    EDIT_S_BTN_OWN = EDIT_S_BTN_ONE + 3, // A colour each: A, B, X and Y's hues - four rows
    EDIT_S_BTN_FILL = EDIT_S_BTN_OWN + 4,
    EDIT_S_BTN_BORDER,
    EDIT_S_BTN_BORDER_COLOUR,
    EDIT_S_BTN_LETTER,
    EDIT_S_BTN_EFFECT,
    EDIT_S_BTN_OTHERS,
    EDIT_S_ICONS,     // the page icons'
    EDIT_S_SOUNDS,    // the sounds'
    EDIT_S_FONT,      // the typeface: the theme's, a preset, or one of yours
    EDIT_S_BG_HUE,    // the background's hue, saturation, brightness
    EDIT_S_BG_SAT,
    EDIT_S_BG_BRIGHT,
    EDIT_S_CONTRAST,  // how far surfaces stand from it
    EDIT_S_TEXT,      // the text: auto, light or dark
    EDIT_S_AC_HUE,    // the accent's hue, saturation, brightness
    EDIT_S_AC_SAT,
    EDIT_S_AC_BRIGHT,
    EDIT_S_PAD_SIDE,
    EDIT_S_PAD_EDGE,
    EDIT_S_RESET,     // padding, styles, floor and dimming back to the default
    EDIT_S_ROW_COUNT
};

// Every panel's rows fit the list they're built in - one more row too many
// wrote past its end and crashed.
typedef char EditScreenRowsFit[EDIT_S_ROW_COUNT <= UI_TUNER_ROWS_MAX ? 1 : -1];
typedef char CarouselRowsFit[TUNER_ROW_COUNT <= UI_TUNER_ROWS_MAX ? 1 : -1];

static bool g_editOpen = false;
static int g_editSel = UI_WIDGET_CAROUSEL;
static bool g_editHeld = false;
static float g_editHeldX = 0.0f, g_editHeldY = 0.0f; // where it was picked up from
static bool g_editFree = false; // moving freely, a percent at a time, rather than snapping to the grid
static int g_editPanel = EDIT_PANEL_NONE;
static int g_editRow = 0;
// As it all was before editing, for leaving without saving.
static UiCarouselLook g_editLook0;
static UiHomeLayout g_editLayout0;
static int g_editPreset0 = 0, g_editTiles0 = 0, g_editView0 = 0, g_editBackground0 = 0;
static bool g_editBanner0 = true;
static UiCustomColors g_editColors0;
static int g_editTheme0 = 0;
static char g_editAccent0[24] = ""; // as settings.txt had it: "" for the theme's own
static char g_editFont0[96] = "";


// Whether a Screen row applies to what's picked now: the wallpaper's only
// with a wallpaper behind Home, the gradient's only with the gradient - and
// within it, the angle only when it's straight, the third colour only with
// three, the speed only when it moves - and the floor's height only with a
// floor.
static bool ScreenRowShown(int row)
{
    UiHomeLayout lay;
    UiGetHomeLayout(&lay);
    const int bg = HomeBackgroundSetting();
    if (row == EDIT_S_WALLPAPER)
        return bg == UI_HOME_BG_CUSTOM;
    if (row >= EDIT_S_BTN_SHAPE && row <= EDIT_S_BTN_OTHERS)
    {
        const UiButtonDesign &d = lay.buttonDesign;
        if (lay.buttons != UI_BUTTONS_DESIGNED || lay.buttonsFile[0] != '\0')
            return false;
        if (row >= EDIT_S_BTN_ONE && row < EDIT_S_BTN_OWN)
            return d.colours == UI_BTN_COLOURS_ONE;
        if (row >= EDIT_S_BTN_OWN && row < EDIT_S_BTN_FILL)
            return d.colours == UI_BTN_COLOURS_OWN;
        if (row == EDIT_S_BTN_BORDER_COLOUR)
            return d.border > 0 || d.fill == UI_BTN_FILL_OUTLINE;
    }
    if (row == EDIT_S_FLOOR_HEIGHT)
        return lay.floor != 0;
    if (row >= EDIT_S_PART_STYLE && row <= EDIT_S_PART_SPEED)
        return lay.fxParticles;
    if (row >= EDIT_S_SOLID && row < EDIT_S_SOLID + 3)
        return bg == UI_HOME_BG_SOLID;
    if (row >= EDIT_S_GRAD_SHAPE && row <= EDIT_S_GRAD_SPEED)
    {
        if (bg != UI_HOME_BG_GRADIENT)
            return false;
        if (row == EDIT_S_GRAD_ANGLE)
            return lay.gradShape == UI_GRADIENT_LINEAR;
        if (row >= EDIT_S_GRAD_COLOR + 6 && row < EDIT_S_GRAD_MOTION)
            return lay.gradStops == 3;
        if (row == EDIT_S_GRAD_SPEED)
            return lay.gradMotion != UI_GRADIENT_STILL;
    }
    return true;
}

// The Screen rows shown, in order, as EDIT_S_*; their count.
static int ScreenRowsShown(int *rows)
{
    int n = 0;
    for (int r = 0; r < EDIT_S_ROW_COUNT; ++r)
        if (ScreenRowShown(r))
            rows[n++] = r;
    return n;
}

// The Screen row focused, as EDIT_S_*.
static int ScreenRowNow()
{
    int rows[EDIT_S_ROW_COUNT];
    const int n = ScreenRowsShown(rows);
    return rows[g_editRow < 0 ? 0 : (g_editRow < n ? g_editRow : n - 1)];
}

// Whether a Carousel row applies. With wallpaper art there's no banner or
// spine; with the focus in the middle nothing peeks in; with no focus mark,
// it has no colour; with the focus moving, there's no gap round it or peek.
static bool CarouselRowShown(int row)
{
    UiCarouselLook l;
    UiGetCarouselLook(&l);
    if (row == TUNER_BANNER || row == TUNER_SPINE)
        return l.art == 0;
    if (l.moving == 1 && (row == TUNER_FOCUS_GAP || row == TUNER_PEEK))
        return false;
    if (row == TUNER_PLACE)
        return false; // where it is is its grid row: X moves it
    if (row == TUNER_FOCUS && l.direction == 1)
        return false; // and a column's grid column too
    if (l.direction == 1 && (row == TUNER_PEEK || row == TUNER_ROTATION || row == TUNER_REFLECTION))
        return false; // a column doesn't turn, has no floor, and runs off the top and bottom
    if (row == TUNER_PEEK)
        return l.focusAt != UI_CAROUSEL_AT_CENTRE;
    if (row == TUNER_FOCUS_COLOR)
        return l.focusStyle != 3; // None
    if (row == TUNER_BOUNCE)
        return l.scroll != 3; // Instant has no glide to spring
    return true;
}

// The Carousel rows Edit Home shows, in order, as TUNER_*; their count.
static int CarouselRowsShown(int *rows)
{
    int n = 0;
    for (int r = TUNER_VIEW; r < TUNER_SAVE; ++r)
        if (CarouselRowShown(r))
            rows[n++] = r;
    return n;
}

// The Carousel row focused, as TUNER_*.
static int CarouselRowNow()
{
    int rows[TUNER_ROW_COUNT];
    const int n = CarouselRowsShown(rows);
    return rows[g_editRow < 0 ? 0 : (g_editRow < n ? g_editRow : n - 1)];
}

// Only the rows shown, into visible; a hidden row's heading passes to the
// next one shown. g_editRow is kept on one of them.
static int CompactTunerRows(const UiTunerRow *rows, const int *shown, int count, int first, int last,
                            UiTunerRow *visible)
{
    const char *heading = NULL;
    for (int r = first, k = 0; r < last; ++r)
    {
        if (k < count && shown[k] == r)
        {
            visible[k] = rows[r];
            if (visible[k].section == NULL)
                visible[k].section = heading;
            heading = NULL;
            ++k;
        }
        else if (rows[r].section != NULL)
            heading = rows[r].section;
    }
    if (g_editRow >= count)
        g_editRow = count - 1;
    return count;
}

// A tile's panel. Its game, which played-lately slot, its action and icon
// and name show only for the kinds that have them.
enum TileRow
{
    TILE_R_SHOWS,
    TILE_R_GAME,
    TILE_R_RECENT,
    TILE_R_ACTION,
    TILE_R_ICON,
    TILE_R_PICTURE,
    TILE_R_LABEL,
    TILE_R_LIVE,
    TILE_R_LOOK,
    TILE_R_NAME,
    TILE_R_SHAPE,
    TILE_R_SIZE,
    TILE_R_COLOR,
    TILE_R_FILL,
    TILE_R_DUPLICATE,
    TILE_R_REMOVE,
    TILE_R_COUNT
};

// The library Home was last drawn from - for Edit Home's game picker.
static const Library *g_tileLibrary = NULL;

static bool EditingTile()
{
    return g_editPanel >= UI_WIDGET_TILE0 && g_editPanel < UI_WIDGET_ALL;
}

static int TileRowsShown(int *rows)
{
    UiHomeLayout lay;
    UiGetHomeLayout(&lay);
    const UiHomeTile &tile = lay.tiles[EditingTile() ? g_editPanel - UI_WIDGET_TILE0 : 0];
    int n = 0;
    for (int r = 0; r < TILE_R_COUNT; ++r)
    {
        if (r == TILE_R_GAME && tile.kind != UI_TILE_KIND_GAME)
            continue;
        if (r == TILE_R_RECENT && tile.kind != UI_TILE_KIND_RECENT)
            continue;
        if ((r == TILE_R_ACTION || r == TILE_R_ICON) && tile.kind != UI_TILE_KIND_ACTION)
            continue;
        if (r == TILE_R_LABEL && tile.kind != UI_TILE_KIND_ACTION && tile.kind != UI_TILE_KIND_PICTURE)
            continue;
        if (r == TILE_R_PICTURE && tile.kind != UI_TILE_KIND_PICTURE)
            continue;
        if (r == TILE_R_LIVE && tile.kind != UI_TILE_KIND_GAME && tile.kind != UI_TILE_KIND_RECENT)
            continue;
        rows[n++] = r;
    }
    return n;
}

static int TileRowNow()
{
    int rows[TILE_R_COUNT];
    const int n = TileRowsShown(rows);
    return rows[g_editRow < 0 ? 0 : (g_editRow < n ? g_editRow : n - 1)];
}

// Whether a tile the size of `tile` fits at col, row without covering any
// other tile but `self`.
static bool TileFitsAt(const UiHomeLayout &lay, int self, const UiHomeTile &tile, int col, int row)
{
    const UiHomeGrid g = UiHomeGridNow();
    int cols, rows;
    UiHomeTileSpan(tile, &cols, &rows);
    if (col < 0 || row < 0 || col + cols > g.cols || row + rows > g.rows)
        return false;
    for (int o = 0; o < UI_HOME_TILES_MAX; ++o)
    {
        const UiHomeTile &other = lay.tiles[o];
        if (o == self || !other.used)
            continue;
        int oc, orr;
        UiHomeTileSpan(other, &oc, &orr);
        if (col < other.col + oc && other.col < col + cols && row < other.row + orr && other.row < row + rows)
            return false;
    }
    return true;
}

// A copy of tile t: to its right if there's room, else under it, to its
// left, over it - else the first free place. Its index, or -1 with no room
// for another tile.
static int DuplicateHomeTile(UiHomeLayout &lay, int t)
{
    int slot = -1;
    for (int i = 0; i < UI_HOME_TILES_MAX && slot < 0; ++i)
        if (!lay.tiles[i].used)
            slot = i;
    if (slot < 0)
        return -1;
    UiHomeTile copy = lay.tiles[t];
    int cols, rows;
    UiHomeTileSpan(copy, &cols, &rows);
    const int gap = 1; // a column or row between, as tiles are usually set
    const int tries[4][2] = { { copy.col + cols + gap, copy.row }, { copy.col, copy.row + rows + gap },
                              { copy.col - cols - gap, copy.row }, { copy.col, copy.row - rows - gap } };
    bool placed = false;
    for (int k = 0; k < 4 && !placed; ++k)
        if (TileFitsAt(lay, slot, copy, tries[k][0], tries[k][1]))
        {
            copy.col = tries[k][0];
            copy.row = tries[k][1];
            placed = true;
        }
    const UiHomeGrid g = UiHomeGridNow();
    for (int r = 0; r + rows <= g.rows && !placed; ++r)
        for (int col = 0; col + cols <= g.cols && !placed; ++col)
            if (TileFitsAt(lay, slot, copy, col, r))
            {
                copy.col = col;
                copy.row = r;
                placed = true;
            }
    lay.tiles[slot] = copy; // where the original is, if nowhere's free: X moves it
    return slot;
}

// A new tile: Customize home, square, in the first place on the grid it
// fits without covering another tile. Its index, or -1 with no room left.
static int AddHomeTile()
{
    UiHomeLayout lay;
    UiGetHomeLayout(&lay);
    int slot = -1;
    for (int i = 0; i < UI_HOME_TILES_MAX && slot < 0; ++i)
        if (!lay.tiles[i].used)
            slot = i;
    if (slot < 0)
        return -1;
    UiHomeTile &tile = lay.tiles[slot];
    memset(&tile, 0, sizeof(tile));
    tile.used = true;
    tile.look = UI_TILE_LOOK_SERIES;
    tile.shape = UI_TILE_SHAPE_1_1;
    tile.across = 6;
    tile.kind = UI_TILE_KIND_ACTION;
    tile.action = TILE_GO_EDIT_HOME;
    tile.icon = -1;
    tile.color = UI_TILE_COLOR_ACCENT;
    tile.fill = 3; // solid
    tile.nameMode = UI_TILE_NAME_ALWAYS;
    // Free: no other tile under it - scanning from the middle of the
    // screen's height down, then from its top, a tile's width at a time.
    const UiHomeGrid g = UiHomeGridNow();
    int cols, rows;
    UiHomeTileSpan(tile, &cols, &rows);
    bool placed = false;
    for (int pass = 0; pass < 2 && !placed; ++pass)
        for (int r = pass == 0 ? g.rows / 2 : 0; r + rows <= g.rows && !placed; ++r)
            for (int col = 0; col + cols <= g.cols && !placed; col += cols)
            {
                bool clear = true;
                for (int o = 0; o < UI_HOME_TILES_MAX && clear; ++o)
                {
                    const UiHomeTile &other = lay.tiles[o];
                    if (o == slot || !other.used)
                        continue;
                    int oc, orr;
                    UiHomeTileSpan(other, &oc, &orr);
                    if (col < other.col + oc && other.col < col + cols && r < other.row + orr && other.row < r + rows)
                        clear = false;
                }
                if (clear)
                {
                    tile.col = col;
                    tile.row = r;
                    placed = true;
                }
            }
    UiSetHomeLayout(lay);
    return slot;
}

// A on a tile's Game row: every game in the library in a list to pick from.
static void PickTileGame(UiHomeTile &tile)
{
    const Library *lib = g_tileLibrary;
    if (lib == NULL || lib->count == 0)
        return;
    static const char *names[MAX_INSTALLED_GAMES];
    int focus = 0;
    for (int g = 0; g < lib->count; ++g)
    {
        names[g] = ShownName(lib->games[g]);
        if (lib->games[g].titleId == tile.titleId)
            focus = g;
    }
    const int picked = ShowAlertListExUI("Pick a game", NULL, names, NULL, lib->count, focus, NULL, NULL, false);
    ResyncUiInput();
    if (picked >= 0 && picked < lib->count)
        tile.titleId = lib->games[picked].titleId;
}

static const char *TileGameName(unsigned long titleId)
{
    if (titleId == 0)
        return "None - press A";
    for (int g = 0; g_tileLibrary != NULL && g < g_tileLibrary->count; ++g)
        if (g_tileLibrary->games[g].titleId == titleId)
            return ShownName(g_tileLibrary->games[g]);
    return "Not installed";
}

// The image widget's and picture tiles' pictures, as its panel last listed them.
static char g_widgetImages[ART_CHOICES_MAX][128]; // "Name.png", or "Theme/Name.png" for a theme's
static int g_widgetImageCount = 0;

static void FillTileRows(UiTunerRow *rows, const UiHomeTile &tile)
{
    TunerText(rows[TILE_R_SHOWS], "Shows", kTileKindNames[tile.kind]);
    rows[TILE_R_SHOWS].section = "Tile";
    rows[TILE_R_SHOWS].help = "A game, your favourites, a game you played lately, or an icon that opens something.";
    TunerButton(rows[TILE_R_GAME], "Game", TileGameName(tile.titleId));
    rows[TILE_R_GAME].help = "Press A to pick from your games, or left and right to step through them.";
    {
        static char which[32];
        if (tile.recent == 0)
            _snprintf(which, sizeof(which), "The last played");
        else
            _snprintf(which, sizeof(which), "%d before that", tile.recent);
        which[sizeof(which) - 1] = '\0';
        TunerText(rows[TILE_R_RECENT], "Which game", which);
    }
    rows[TILE_R_RECENT].help = "The game you played last, or one before it. The tile changes as you play.";
    TunerText(rows[TILE_R_ACTION], "Opens", kTileActions[tile.action].name);
    rows[TILE_R_ACTION].help = "What A on the tile opens.";
    TunerText(rows[TILE_R_ICON], "Icon", tile.icon >= 0 ? kTileIconNames[tile.icon] : "Its own");
    rows[TILE_R_ICON].help = "The picture on the tile.";
    {
        static char pictureName[160];
        ArtFileName(tile.picture, pictureName, sizeof(pictureName));
        TunerText(rows[TILE_R_PICTURE], "Picture", tile.picture[0] != '\0' ? pictureName : "None");
    }
    rows[TILE_R_PICTURE].help = g_widgetImageCount > 0
                                    ? "Pick a picture from Omni360's Images folder, or a theme's."
                                    : "Put PNG or JPG pictures in Omni360's Images folder - over FTP, /Game/Images - to "
                                      "pick them here.";
    TunerButton(rows[TILE_R_LABEL], "Name",
                tile.label[0] != '\0' ? tile.label
                                       : (tile.kind == UI_TILE_KIND_PICTURE ? "None" : kTileActions[tile.action].name));
    rows[TILE_R_LABEL].help = tile.kind == UI_TILE_KIND_PICTURE
                                  ? "Press A to type a name for the picture, or leave it empty for none."
                                  : "Press A to type the tile's name. Leave it empty for what it opens.";
    TunerToggle(rows[TILE_R_LIVE], "Live", tile.live);
    rows[TILE_R_LIVE].help = "Turns now and then between the game's cover and its wallpaper - or, on a wide tile, "
                             "its logo - as the 360's live tiles did.";
    TunerText(rows[TILE_R_LOOK], "Corners", kTileLookNames[tile.look]);
    rows[TILE_R_LOOK].section = "Look";
    rows[TILE_R_LOOK].help = "Square and flat, as the 360's tiles - or rounded with a soft sheen, as the Series's.";
    TunerText(rows[TILE_R_SHAPE], "Shape", kTileShapeNames[tile.shape]);
    rows[TILE_R_SHAPE].help = "Square, 4:3 or wide. Wide game tiles show the game's wallpaper.";
    {
        char size[24];
        _snprintf(size, sizeof(size), tile.across == 1 ? "Full width" : "%d across", tile.across);
        size[sizeof(size) - 1] = '\0';
        TunerText(rows[TILE_R_SIZE], "Size", size);
    }
    rows[TILE_R_SIZE].help = "How many of it fill a row. Four wide, five 4:3 or six square tiles across line up "
                             "edge to edge.";
    TunerText(rows[TILE_R_COLOR], "Colour", kTileColorNames[tile.color]);
    rows[TILE_R_COLOR].help = "Behind its icon, or a game's cover until its art is here.";
    {
        static const char *const kFills[4] = { "25%", "50%", "75%", "100%" };
        TunerText(rows[TILE_R_FILL], "Colour opacity", kFills[tile.fill < 0 || tile.fill > 3 ? 3 : tile.fill]);
    }
    rows[TILE_R_FILL].help = "How solid its colour is - see-through lets the wallpaper show behind its icon.";
    TunerText(rows[TILE_R_NAME], "Name",
              kTileNameNames[tile.nameMode < 0 || tile.nameMode >= UI_TILE_NAME_COUNT ? 0 : tile.nameMode]);
    rows[TILE_R_NAME].help = "Where its name goes: on the tile at its foot, under it, under it only while it's "
                             "focused, or nowhere.";
    TunerButton(rows[TILE_R_DUPLICATE], "Duplicate tile", "");
    rows[TILE_R_DUPLICATE].help = "A copy of this tile - what it shows, its style, shape, size and colour - picked up "
                                  "to move where you want it.";
    TunerButton(rows[TILE_R_REMOVE], "Remove tile", "");
    rows[TILE_R_REMOVE].help = "Take this tile off Home.";
}

static int EditPanelRows()
{
    if (EditingTile())
    {
        int rows[TILE_R_COUNT];
        return TileRowsShown(rows);
    }
    if (g_editPanel == EDIT_PANEL_SCREEN)
    {
        int rows[EDIT_S_ROW_COUNT];
        return ScreenRowsShown(rows);
    }
    if (g_editPanel == UI_WIDGET_CAROUSEL)
    {
        int rows[TUNER_ROW_COUNT];
        return CarouselRowsShown(rows); // the debug panel's rows that apply, from Shows
    }
    int list[HOME_OPTION_COUNT];
    return HomeOptionsFor(g_editPanel, list) + 1 + (g_editPanel == UI_HOME_PART_IMAGE ? 1 : 0); // Image, Reset
}


// Whether a widget has options to open.
static bool EditHasOptions(int widget)
{
    int list[HOME_OPTION_COUNT];
    return widget == UI_WIDGET_CAROUSEL || (widget >= UI_WIDGET_TILE0 && widget < UI_WIDGET_ALL) ||
           (widget < UI_HOME_PART_COUNT && HomeOptionsFor(widget, list) > 0);
}

// Editing's buttons, for the bar along the screen's foot.
static void PublishEditControls()
{
    UiHint c[8];
    int n = 0;
    const WCHAR *moving = g_editFree ? TrW(STR_EDIT_MOVING_FREE) : TrW(STR_EDIT_MOVING_SNAP);
    if (g_editOpen && g_editPanel == EDIT_PANEL_SCREEN && ScreenRowNow() == EDIT_S_WALLPAPER)
    {
        n = AddHint(c, n, UI_BUTTON_A_SHOWN, TrW(STR_CHOOSE), NULL);
        n = AddHint(c, n, UI_BUTTON_B_SHOWN, TrW(STR_EDIT_CLOSE), NULL);
    }
    else if (g_editOpen && g_editPanel != EDIT_PANEL_NONE)
    {
        n = AddHint(c, n, UI_BUTTON_A_SHOWN, TrW(STR_SELECT), NULL);
        n = AddHint(c, n, UI_BUTTON_DPAD_LR, TrW(STR_EDIT_CHANGE), NULL);
        n = AddHint(c, n, UI_BUTTON_B_SHOWN, TrW(STR_EDIT_CLOSE), NULL);
    }
    else if (g_editOpen && g_editHeld)
    {
        n = AddHint(c, n, UI_BUTTON_A_SHOWN, TrW(STR_EDIT_PUT_DOWN), NULL);
        n = AddHint(c, n, UI_BUTTON_BACK, moving, NULL);
        n = AddHint(c, n, UI_BUTTON_B_SHOWN, TrW(STR_EDIT_CANCEL), NULL);
    }
    else if (g_editOpen)
    {
        if (EditHasOptions(g_editSel))
            n = AddHint(c, n, UI_BUTTON_A_SHOWN, TrW(STR_EDIT_OPTIONS), NULL);
        n = AddHint(c, n, UI_BUTTON_X, TrW(STR_EDIT_MOVE), NULL); // every widget moves
        n = AddHint(c, n, UI_BUTTON_Y, TrW(STR_EDIT_SCREEN), NULL);
        n = AddHint(c, n, UI_BUTTON_BACK, moving, NULL);
        n = AddHint(c, n, UI_BUTTON_B_SHOWN, TrW(STR_EDIT_DONE), NULL);
    }
    UiSetHomeEditControls(c, n);
}

static void PublishEdit()
{
    UiSetHomeEdit(g_editOpen, g_editSel, g_editHeld, !g_editFree);
    PublishEditControls();
    if (!g_editOpen || g_editPanel == EDIT_PANEL_NONE)
    {
        UiSetCarouselTuner(NULL, 0, 0, false, NULL, NULL);
        return;
    }
    // On the side away from what it changes, so that stays in view.
    bool onLeft = false;
    float x, y, w, h, sx, sy, sw, sh;
    if (g_editPanel < UI_WIDGET_ALL && UiHomeWidgetRect(g_editPanel, &x, &y, &w, &h) &&
        UiHomeWidgetRect(UI_WIDGET_CAROUSEL, &sx, &sy, &sw, &sh))
        onLeft = x + w * 0.5f > sx + sw * 0.5f; // the carousel's room is the screen's width, centred
    if (g_editPanel == UI_WIDGET_CAROUSEL)
    {
        // The carousel fills the width: away from its focused game.
        UiCarouselLook look;
        UiGetCarouselLook(&look);
        onLeft = look.focusAt == UI_CAROUSEL_AT_RIGHT;
    }
    UiHomeLayout lay;
    UiGetHomeLayout(&lay);
    static UiTunerRow rows[UI_TUNER_ROWS_MAX]; // static, off the stack; the most a panel has - EDIT_S_ROW_COUNT and TUNER_ROW_COUNT fit
    if (g_editPanel == EDIT_PANEL_SCREEN)
    {
        for (int i = 0; i < UI_HOME_PART_COUNT; ++i)
            TunerShown(rows[EDIT_S_PART + i], kHomePartNames[i], lay, i);
        rows[EDIT_S_PART].section = "Widgets";
        TunerToggle(rows[EDIT_S_CAROUSEL], "Carousel", !lay.carouselHidden);
        rows[EDIT_S_CAROUSEL].help = "The row of games. Off, Home is tiles and widgets only.";
        TunerButton(rows[EDIT_S_ADD_TILE], "Add a tile", "");
        rows[EDIT_S_ADD_TILE].help = "A tile for a game, your favourites, a game you played lately, or an icon "
                                     "that opens a page. Add as many as you like.";
        static const StringId kModeNames[UI_HOME_BG_COUNT] = { STR_HOME_BG_GAME, STR_HOME_BG_SOLID,
                                                               STR_HOME_BG_GRADIENT, STR_HOME_BG_CUSTOM };
        int shown = HomeBackgroundSetting();
        if (shown >= HomeBackgroundSteps())
            shown = UI_HOME_BG_SOLID;
        TunerText(rows[EDIT_S_BACKGROUND], "Background", Tr(kModeNames[shown]));
        rows[EDIT_S_BACKGROUND].section = "Background";
        rows[EDIT_S_BACKGROUND].help = "Behind Home: the focused game's art, a solid colour, a gradient, or a wallpaper.";
        char wallpaper[128];
        HomeWallpaperTitle(wallpaper, sizeof(wallpaper));
        TunerButton(rows[EDIT_S_WALLPAPER], "Wallpaper", wallpaper[0] != '\0' ? wallpaper : Tr(STR_WP_NONE));
        rows[EDIT_S_WALLPAPER].help = "Pick a wallpaper from xbox.com, or one of your own images.";
        TunerNumber(rows[EDIT_S_DIM], "Dim background", lay.dim, "%", 0.0f, 90.0f);
        rows[EDIT_S_DIM].help = "Darken the background, so what's over it reads better.";
        TunerText(rows[EDIT_S_FLOOR], "NXE floor", kArtFloor[lay.floor]);
        rows[EDIT_S_FLOOR].help = "A floor over the background, as the NXE dashboard had, for the games to stand on.";
        TunerNumber(rows[EDIT_S_FLOOR_HEIGHT], "Floor height", lay.floorHeight, "%", 20.0f, 90.0f);
        rows[EDIT_S_FLOOR_HEIGHT].help = "Where the floor's horizon is, down the screen.";
        TunerToggle(rows[EDIT_S_FX_ROLL], "Roll", lay.fxRoll);
        rows[EDIT_S_FX_ROLL].section = "Effects";
        rows[EDIT_S_FX_ROLL].help = "The Original Xbox's grid, rolling slowly with a wave of light, in your accent colour.";
        TunerToggle(rows[EDIT_S_FX_STAGE], "Stage light", lay.fxStageLight);
        rows[EDIT_S_FX_STAGE].help = "A soft light from above, swaying slowly, as on the Xbox 360.";
        TunerToggle(rows[EDIT_S_FX_GLOW], "Accent glow", lay.fxGlow);
        rows[EDIT_S_FX_GLOW].help = "A soft glow in your accent colour, drifting slowly around the screen.";
        TunerToggle(rows[EDIT_S_FX_PARTICLES], "Particles", lay.fxParticles);
        rows[EDIT_S_FX_PARTICLES].help = "Little lights floating over the background.";
        TunerText(rows[EDIT_S_PART_STYLE], "Particle style", kParticleStyleNames[lay.particleStyle]);
        rows[EDIT_S_PART_STYLE].help = "Specks: small dots rising and twinkling. Bokeh: big soft circles drifting. Rings: rings growing and fading, as on NXE.";
        TunerNumber(rows[EDIT_S_PART_AMOUNT], "Particle amount", lay.particleAmount, "%", 0.0f, 100.0f);
        rows[EDIT_S_PART_AMOUNT].help = "How many there are.";
        TunerText(rows[EDIT_S_PART_COLOR], "Particle colour", kParticleColorNames[lay.particleColor ? 1 : 0]);
        rows[EDIT_S_PART_COLOR].help = "White, or your accent colour.";
        TunerNumber(rows[EDIT_S_PART_SPEED], "Particle speed", lay.particleSpeed, "%", 0.0f, 100.0f);
        rows[EDIT_S_PART_SPEED].help = "How fast they move.";
        {
            static const char *const kLabels[3] = { "Hue", "Colourfulness", "Brightness" };
            static const char *const kUnits[3] = { "", "%", "%" };
            static const char *const kHelp[3] = { "The colour around the wheel: red, yellow, green, blue, purple.",
                                                  "From grey (0%) to the full colour (100%).",
                                                  "From black (0%) to the brightest it goes (100%)." };
            static const float kMax[3] = { 360.0f, 100.0f, 100.0f };
            const unsigned long swatch = UiHsv(lay.solidColor[0], lay.solidColor[1], lay.solidColor[2]);
            for (int k = 0; k < 3; ++k)
            {
                TunerNumber(rows[EDIT_S_SOLID + k], kLabels[k], lay.solidColor[k], kUnits[k], 0.0f, kMax[k]);
                rows[EDIT_S_SOLID + k].swatch = swatch;
                rows[EDIT_S_SOLID + k].help = kHelp[k];
            }
            rows[EDIT_S_SOLID].section = "Solid colour";
        }
        TunerText(rows[EDIT_S_GRAD_SHAPE], "Shape", kGradientShapeNames[lay.gradShape]);
        rows[EDIT_S_GRAD_SHAPE].section = "Gradient";
        rows[EDIT_S_GRAD_SHAPE].help = "Straight across the screen, or round from the middle. Shows with the Gradient background.";
        TunerNumber(rows[EDIT_S_GRAD_ANGLE], "Angle", lay.gradAngle, "", 0.0f, 360.0f);
        rows[EDIT_S_GRAD_ANGLE].help = "Which way a straight gradient runs: 0 the first colour at the top, 90 at the left.";
        TunerText(rows[EDIT_S_GRAD_STOPS], "Colours", lay.gradStops == 3 ? "3" : "2");
        rows[EDIT_S_GRAD_STOPS].help = "Two colours, or three with one in the middle.";
        {
            static const char *const kLabels[3][3] = {
                { "First colour hue", "First colour colourfulness", "First colour brightness" },
                { "Second colour hue", "Second colour colourfulness", "Second colour brightness" },
                { "Third colour hue", "Third colour colourfulness", "Third colour brightness" } };
            static const char *const kUnits[3] = { "", "%", "%" };
            static const float kMax[3] = { 360.0f, 100.0f, 100.0f };
            for (int c = 0; c < 3; ++c)
            {
                const unsigned long swatch = UiHsv(lay.gradColor[c][0], lay.gradColor[c][1], lay.gradColor[c][2]);
                for (int k = 0; k < 3; ++k)
                {
                    UiTunerRow &row = rows[EDIT_S_GRAD_COLOR + c * 3 + k];
                    TunerNumber(row, kLabels[c][k], lay.gradColor[c][k], kUnits[k], 0.0f, kMax[k]);
                    row.swatch = swatch;
                    if (c == 2)
                        row.help = "Only with three colours: the last one, with the second in the middle.";
                    else if (k == 0)
                        row.help = "The colour around the wheel: red, yellow, green, blue, purple.";
                    else if (k == 1)
                        row.help = "From grey (0%) to the full colour (100%).";
                    else
                        row.help = "From black (0%) to the brightest it goes (100%).";
                }
            }
        }
        TunerText(rows[EDIT_S_GRAD_MOTION], "Motion", kGradientMotionNames[lay.gradMotion]);
        rows[EDIT_S_GRAD_MOTION].help = "Still, or moving slowly: the colours flowing, the angle turning, or breathing in and out.";
        TunerNumber(rows[EDIT_S_GRAD_SPEED], "Speed", lay.gradSpeed, "%", 0.0f, 100.0f);
        rows[EDIT_S_GRAD_SPEED].help = "How fast it moves.";
        char artName[96];
        ArtFileName(lay.buttonsFile, artName, sizeof(artName));
        TunerText(rows[EDIT_S_BUTTONS], "Controller buttons", lay.buttonsFile[0] != '\0' ? artName : kArtButtons[lay.buttons]);
        rows[EDIT_S_BUTTONS].section = "Style";
        rows[EDIT_S_BUTTONS].help = "How the controller's buttons look. Custom is set up below; "
                                    "PNGs go in /Game/Buttons.";
        {
            const UiButtonDesign &d = lay.buttonDesign;
            TunerText(rows[EDIT_S_BTN_SHAPE], "Button shape", kBtnShapeNames[d.shape]);
            rows[EDIT_S_BTN_SHAPE].help = "The shape of A, B, X and Y. The others follow it.";
            TunerText(rows[EDIT_S_BTN_COLOURS], "Button colours", kBtnColourNames[d.colours]);
            rows[EDIT_S_BTN_COLOURS].help = "Green, red, blue and yellow; your accent colour; one colour for all; "
                                            "or a colour each.";
            static const char *const kOneLabels[3] = { "Button hue", "Button colourfulness", "Button brightness" };
            static const char *const kUnits[3] = { "", "%", "%" };
            static const float kMax[3] = { 360.0f, 100.0f, 100.0f };
            const unsigned long swatch = UiHsv(d.one[0], d.one[1], d.one[2]);
            for (int k = 0; k < 3; ++k)
            {
                TunerNumber(rows[EDIT_S_BTN_ONE + k], kOneLabels[k], d.one[k], kUnits[k], 0.0f, kMax[k]);
                rows[EDIT_S_BTN_ONE + k].swatch = swatch;
                rows[EDIT_S_BTN_ONE + k].help = "The one colour all the buttons are.";
            }
            static const char *const kOwnLabels[4] = { "A hue", "B hue", "X hue", "Y hue" };
            for (int k = 0; k < 4; ++k)
            {
                TunerNumber(rows[EDIT_S_BTN_OWN + k], kOwnLabels[k], d.own[k], "", 0.0f, 360.0f);
                rows[EDIT_S_BTN_OWN + k].swatch = UiHsv(d.own[k], 78.0f, 82.0f);
                rows[EDIT_S_BTN_OWN + k].help = "This button's colour, around the wheel.";
            }
            TunerText(rows[EDIT_S_BTN_FILL], "Button fill", kBtnFillNames[d.fill]);
            rows[EDIT_S_BTN_FILL].help = "One flat colour, light to dark, shiny like the 360's, or just an outline.";
            TunerText(rows[EDIT_S_BTN_BORDER], "Button border", kBtnBorderNames[d.border]);
            rows[EDIT_S_BTN_BORDER].help = "A line round the edge.";
            TunerText(rows[EDIT_S_BTN_BORDER_COLOUR], "Border colour", kBtnBorderColourNames[d.borderColour]);
            rows[EDIT_S_BTN_BORDER_COLOUR].help = "The border's colour.";
            TunerText(rows[EDIT_S_BTN_LETTER], "Button letters", kBtnLetterNames[d.letter]);
            rows[EDIT_S_BTN_LETTER].help = "The colour of A, B, X, Y and the other buttons' marks.";
            TunerText(rows[EDIT_S_BTN_EFFECT], "Button effect", kBtnEffectNames[d.effect]);
            rows[EDIT_S_BTN_EFFECT].help = "A soft shadow under them, or a glow of their colour round them.";
            TunerText(rows[EDIT_S_BTN_OTHERS], "Other buttons", kBtnOthersNames[d.shoulders]);
            rows[EDIT_S_BTN_OTHERS].help = "LB, RB, the triggers, Start and Back: grey, or coloured like the rest.";
        }
        ArtFileName(lay.iconsFile, artName, sizeof(artName));
        TunerText(rows[EDIT_S_ICONS], "Page icons", lay.iconsFile[0] != '\0' ? artName : kArtIcons[lay.icons]);
        rows[EDIT_S_ICONS].help = "How the page buttons' icons are drawn. Add your own: white PNGs laid out "
                                  "as the built-in ones, in /Game/Icons.";
        ArtFileName(lay.soundsFolder, artName, sizeof(artName));
        TunerText(rows[EDIT_S_SOUNDS], "Sounds", lay.soundsFolder[0] != '\0' ? artName : kArtSounds[lay.sounds]);
        rows[EDIT_S_SOUNDS].help = "The sounds as you move and pick things. Add your own: a folder in "
                                   "/Game/Sounds with move.wav, select.wav and back.wav.";
        {
            char fontName[96];
            FontDisplayName(g_fontSetting, fontName, sizeof(fontName));
            TunerText(rows[EDIT_S_FONT], "Font", fontName);
            rows[EDIT_S_FONT].help = "The font everywhere in the app. Add your own: put .ttf files in "
                                     "Omni360's Fonts folder - over FTP, /Game/Fonts.";
        }
        {
            // Colours: yours, or as they'd start from the theme's.
            UiCustomColors cc;
            UiGetCustomColors(&cc);
            if (!cc.on)
                UiCustomColorsFromTheme(&cc), cc.on = false;
            static const char *const texts[] = { "Auto", "Light", "Dark" };
            TunerNumber(rows[EDIT_S_BG_HUE], "Background hue", cc.bgH, "", 0.0f, 360.0f);
            rows[EDIT_S_BG_HUE].help = "The background's colour around the wheel: red, yellow, green, blue, purple.";
            rows[EDIT_S_BG_HUE].section = "Colours";
            TunerNumber(rows[EDIT_S_BG_SAT], "Background colourfulness", cc.bgS, "%", 0.0f, 100.0f);
            rows[EDIT_S_BG_SAT].help = "From grey (0%) to the full colour (100%).";
            TunerNumber(rows[EDIT_S_BG_BRIGHT], "Background brightness", cc.bgV, "%", 0.0f, 100.0f);
            rows[EDIT_S_BG_BRIGHT].help = "From black (0%) to the brightest it goes (100%).";
            TunerNumber(rows[EDIT_S_CONTRAST], "Surface contrast", cc.contrast, "%", 0.0f, 100.0f);
            rows[EDIT_S_CONTRAST].help = "How far rows, cards and panels stand out from the background.";
            TunerText(rows[EDIT_S_TEXT], "Text", texts[cc.text]);
            rows[EDIT_S_TEXT].help = "Auto picks white or black, whichever reads better on the background.";
            TunerNumber(rows[EDIT_S_AC_HUE], "Accent hue", cc.acH, "", 0.0f, 360.0f);
            rows[EDIT_S_AC_HUE].help = "The accent - focus, progress bars, highlights - around the wheel.";
            TunerNumber(rows[EDIT_S_AC_SAT], "Accent colourfulness", cc.acS, "%", 0.0f, 100.0f);
            TunerNumber(rows[EDIT_S_AC_BRIGHT], "Accent brightness", cc.acV, "%", 0.0f, 100.0f);
            // What each comes to, beside it - as it would be, while they're off.
            UiCustomColors was;
            UiGetCustomColors(&was);
            UiCustomColors shown = cc;
            shown.on = true;
            UiSetCustomColorsQuiet(shown);
            const unsigned long bg = UiCustomColor(0), surface = UiCustomColor(1), text = UiCustomColor(2),
                                accent = UiCustomColor(3);
            UiSetCustomColorsQuiet(was);
            rows[EDIT_S_BG_HUE].swatch = rows[EDIT_S_BG_SAT].swatch = rows[EDIT_S_BG_BRIGHT].swatch = bg;
            rows[EDIT_S_CONTRAST].swatch = surface;
            rows[EDIT_S_TEXT].swatch = text;
            rows[EDIT_S_AC_HUE].swatch = rows[EDIT_S_AC_SAT].swatch = rows[EDIT_S_AC_BRIGHT].swatch = accent;
        }
        {
            int mc, mr;
            UiHomeMargins(&mc, &mr);
            char side[24], edge[24];
            _snprintf(side, sizeof(side), mc == 1 ? "1 column" : "%d columns", mc);
            side[sizeof(side) - 1] = '\0';
            _snprintf(edge, sizeof(edge), mr == 1 ? "1 row" : "%d rows", mr);
            edge[sizeof(edge) - 1] = '\0';
            TunerText(rows[EDIT_S_PAD_SIDE], "Side margin", side);
            rows[EDIT_S_PAD_SIDE].section = "Edges";
            rows[EDIT_S_PAD_SIDE].help = "Grid columns left empty at each side. 0 is the screen's edge; some TVs cut "
                                         "off the first few.";
            TunerText(rows[EDIT_S_PAD_EDGE], "Top and bottom margin", edge);
            rows[EDIT_S_PAD_EDGE].help = "Grid rows left empty at the top and bottom. 0 is the screen's edge; some "
                                         "TVs cut off the first few.";
        }
        TunerButton(rows[EDIT_S_RESET], "Reset to default", "");
        rows[EDIT_S_RESET].help = "Put the background, style and edges back as they were at first.";
        int shownRows[EDIT_S_ROW_COUNT];
        const int count = ScreenRowsShown(shownRows);
        static UiTunerRow visible[UI_TUNER_ROWS_MAX]; // static: a few KB, off the stack
        CompactTunerRows(rows, shownRows, count, 0, EDIT_S_ROW_COUNT, visible);
        UiSetCarouselTuner(visible, count, g_editRow, onLeft, "Screen", NULL);
        return;
    }
    if (g_editPanel == UI_WIDGET_CAROUSEL)
    {
        FillCarouselRows(rows);
        int shownRows[TUNER_ROW_COUNT];
        const int count = CarouselRowsShown(shownRows);
        static UiTunerRow visible[UI_TUNER_ROWS_MAX]; // static: a few KB, off the stack
        CompactTunerRows(rows, shownRows, count, TUNER_VIEW, TUNER_SAVE, visible);
        UiSetCarouselTuner(visible, count, g_editRow, onLeft, "Carousel", NULL);
        return;
    }
    if (EditingTile())
    {
        g_widgetImageCount = ListArtChoices(ART_IMAGES, g_widgetImages, ART_CHOICES_MAX); // for a picture tile
        FillTileRows(rows, lay.tiles[g_editPanel - UI_WIDGET_TILE0]);
        int shownRows[TILE_R_COUNT];
        const int count = TileRowsShown(shownRows);
        static UiTunerRow visible[UI_TUNER_ROWS_MAX]; // static: a few KB, off the stack
        CompactTunerRows(rows, shownRows, count, 0, TILE_R_COUNT, visible);
        UiSetCarouselTuner(visible, count, g_editRow, onLeft, "Tile", NULL);
        return;
    }
    // A widget's own options.
    int list[HOME_OPTION_COUNT];
    const int n = HomeOptionsFor(g_editPanel, list);
    for (int k = 0; k < n; ++k)
    {
        const HomeOptionDef &def = kHomeOptions[list[k]];
        int value = lay.opt[def.opt];
        if (def.opt == UI_OPT_PROFILE_ALIGN && lay.opt[UI_OPT_PROFILE_LAYOUT] == 0 && value == 1)
            value = 0; // a row's Centre is drawn as Left - say so
        if (def.choices == kOptShown)
            TunerToggle(rows[k], def.label, value != 0);
        else
            TunerText(rows[k], def.label, def.choices[value]);
        if (def.opt == UI_OPT_PAGES_SHOW_GAMES)
            rows[k].section = "Buttons shown";
    }
    int extra = 0;
    if (g_editPanel == UI_HOME_PART_IMAGE)
    {
        // Which picture: the Images folder's, looked at again as the panel shows.
        g_widgetImageCount = ListArtChoices(ART_IMAGES, g_widgetImages, ART_CHOICES_MAX);
        static char imageName[160];
        ArtFileName(lay.image, imageName, sizeof(imageName));
        TunerText(rows[n], "Image", lay.image[0] != '\0' ? imageName : "None");
        rows[n].help = g_widgetImageCount > 0
                           ? "Pick a picture from Omni360's Images folder, or a theme's."
                           : "Put PNG or JPG pictures in Omni360's Images folder - over FTP, /Game/Images - to pick them here.";
        extra = 1;
    }
    TunerButton(rows[n + extra], "Reset to default", "");
    rows[n + extra].help = "Put this widget's options back as they were at first.";
    if (g_editRow > n + extra)
        g_editRow = n + extra; // rows went with an option changed
    UiSetCarouselTuner(rows, n + extra + 1, g_editRow, onLeft, kHomePartNames[g_editPanel], NULL);
}

static int g_editBrowse0[5]; // the carousel's browsing, as editing found it

static void OpenHomeEdit()
{
    g_editOpen = true;
    g_editSel = UI_WIDGET_CAROUSEL;
    g_editHeld = false;
    g_editPanel = EDIT_PANEL_NONE;
    g_editRow = 0;
    UiGetCarouselLook(&g_editLook0);
    UiGetHomeLayout(&g_editLayout0);
    g_editPreset0 = g_tunerPreset = CarouselStyleSetting();
    g_presetPick = -1;
    g_editTiles0 = TileStyleSetting();
    g_editView0 = g_homeView;
    g_editBrowse0[0] = g_carouselEnds;
    g_editBrowse0[1] = g_carouselShow;
    g_editBrowse0[2] = g_carouselOrder;
    g_editBrowse0[3] = g_carouselAttract ? 1 : 0;
    g_editBrowse0[4] = g_carouselLimit;
    g_editBackground0 = HomeBackgroundSetting();
    g_editBanner0 = CaseBannerSetting();
    UiGetCustomColors(&g_editColors0);
    g_editTheme0 = ThemeSetting();
    GetSettingsShort(ACCENT_KEY, g_editAccent0, sizeof(g_editAccent0));
    _snprintf(g_editFont0, sizeof(g_editFont0), "%s", g_fontSetting);
    PublishEdit();
}

// Edit Home, with the carousel's options open on Show: from the stand-in tile
// a Show that matches nothing leaves on Home.
static void OpenCarouselShowOptions()
{
    OpenHomeEdit();
    g_editSel = UI_WIDGET_CAROUSEL;
    g_editPanel = UI_WIDGET_CAROUSEL;
    g_editRow = 0;
    int rows[TUNER_ROW_COUNT];
    const int n = CarouselRowsShown(rows);
    for (int i = 0; i < n; ++i)
        if (rows[i] == TUNER_SHOW)
            g_editRow = i;
    PublishEdit();
}

static void CloseHomeEdit(bool keep)
{
    if (keep)
        SaveTuner();
    else
    {
        UiSetCarouselStyle(g_editPreset0);
        UiSetCarouselLook(g_editLook0);
        UiSetHomeLayout(g_editLayout0);
        if (TileStyleSetting() != g_editTiles0)
            StepTileStyle(g_editTiles0 - TileStyleSetting());
        if (g_homeView != g_editView0)
            StepHomeView(g_editView0 - g_homeView);
        g_carouselEnds = g_editBrowse0[0];
        g_carouselShow = g_editBrowse0[1];
        g_carouselOrder = g_editBrowse0[2];
        g_carouselAttract = g_editBrowse0[3] != 0;
        g_carouselLimit = g_editBrowse0[4];
        g_carouselRefocus = true;
        if (HomeBackgroundSetting() != g_editBackground0)
            StepHomeBackground(g_editBackground0 - HomeBackgroundSetting());
        if (CaseBannerSetting() != g_editBanner0)
            ToggleCaseBanner();
        if (ThemeSetting() != g_editTheme0)
            SetSettingsValue(THEME_KEY, kThemeNames[g_editTheme0]);
        SetSettingsValue(ACCENT_KEY, g_editAccent0);
        UiSetCustomColors(g_editColors0);
        UiSetTheme(ThemeSetting(), AccentSetting());
        ApplyFontValue(g_editFont0);
    }
    g_editOpen = false;
    g_editPanel = EDIT_PANEL_NONE;
    PublishEdit();
}

// ---------------------------------------------------------------------------
// Themes
// ---------------------------------------------------------------------------
//
// A theme is a whole look: its colours, its carousel, where its widgets are
// and how they look, its background - every setting Edit Home changes. It's
// a folder, game:\Themes\<name>, holding theme.txt - those settings as
// settings.txt has them, after a name, an author and a version - and the
// pictures it uses: its wallpaper, and its image widget's picture. Series,
// Xbox 360, Original Xbox and Light are built in. Using one puts its
// settings in place of the look's in settings.txt - any it leaves out going
// back to the default - and its pictures where Home looks for them; Edit
// Home then changes it from there, and can save the look as a theme of its
// own.

#define THEMES_DIR "game:\\Themes"
// theme.txt's "format:" - how its folder is laid out and what it may say.
// None is 1 (fonts and pictures loose at the top). 2: a folder per kind -
// Wallpapers, Fonts, Sounds, Buttons, Icons, Images. Bump it when a theme
// may say something an older app can't show; older apps still load it.
#define THEME_FORMAT 2
#define THEME_FORMAT_TEXT "2"
#define THEME_NAME_KEY "theme-name: " // the theme in use, by name
#define THEME_FOLDER_KEY "theme-folder: " // its folder in Themes; unset for a built-in
static bool SignedInGamertag(char *out, size_t outSize);
#define MAX_THEMES 32

// Whether a settings line is part of the look: what a theme sets.
static bool IsLookSetting(const char *line)
{
    if (strncmp(line, "home-view: ", 11) == 0)
        return false; // what Home's row shows is yours, not the theme's
    static const char *const kPrefixes[] = { "theme: ", "accent: ", "carousel-", "home-", "colors", "tile-style: ",
                                             "case-banner: ", "font: ", THEME_NAME_KEY, THEME_FOLDER_KEY };
    for (int i = 0; i < (int)(sizeof(kPrefixes) / sizeof(kPrefixes[0])); ++i)
        if (strncmp(line, kPrefixes[i], strlen(kPrefixes[i])) == 0)
            return true;
    return false;
}

// The theme's own name and folder: settings.txt's, never in a theme.txt.
static bool IsThemeOwnKey(const char *line)
{
    return strncmp(line, THEME_NAME_KEY, strlen(THEME_NAME_KEY)) == 0 ||
           strncmp(line, THEME_FOLDER_KEY, strlen(THEME_FOLDER_KEY)) == 0;
}

// Tells the wallpapers which theme folder's Wallpapers to list.
static void PublishThemeFolder()
{
    char name[64];
    GetSettingsShort(THEME_FOLDER_KEY, name, sizeof(name));
    char folder[128] = "";
    if (name[0] != '\0')
    {
        _snprintf(folder, sizeof(folder), THEMES_DIR "\\%s", name);
        folder[sizeof(folder) - 1] = '\0';
    }
    SetThemeWallpaperFolder(folder);
}

struct ThemeEntry
{
    char name[64];
    char author[64];
    char folder[64]; // under THEMES_DIR; "" for a built-in
    char description[256];
    char version[32];
    char preview[200]; // its preview picture's path, or "" for none
    int format;      // theme.txt's "format:", 1 if it hasn't one
    bool newerApp;   // its "min-app:" is newer than this Omni360
    int builtIn;     // UI_THEME_* for one; -1 for a folder's
};

// This Omni360's version as a theme's "min-app:" has it: numbers only,
// "0.29.0" for "0.29.0-beta".
static void ThemeAppVersion(char *out, size_t size)
{
    _snprintf(out, size, "%s", CURRENT_VERSION);
    out[size - 1] = '\0';
    out[strcspn(out, "-+ ")] = '\0';
}

// Whether a settings line says anything: "accent: " with nothing after it
// reads the same as no line at all, so a theme.txt leaves it out.
static bool LineHasValue(const char *line)
{
    const char *colon = strchr(line, ':');
    if (colon == NULL)
        return false;
    for (const char *c = colon + 1; *c != '\0'; ++c)
        if (*c != ' ' && *c != '\t' && *c != '\r' && *c != '\n')
            return true;
    return false;
}

static const char *const kBuiltInThemeNames[UI_THEME_COUNT] = { "Series", "Xbox 360", "Original Xbox", "Light" };

static bool ReadFileText(const char *path, std::string &out, size_t most)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return false;
    char chunk[4096];
    size_t got;
    out.clear();
    while ((got = fread(chunk, 1, sizeof(chunk), f)) > 0 && out.size() < most)
        out.append(chunk, got);
    fclose(f);
    return true;
}

static bool CopyWholeFile(const char *from, const char *to)
{
    std::string bytes;
    if (!ReadFileText(from, bytes, 16 * 1024 * 1024))
        return false;
    FILE *f = fopen(to, "wb");
    if (f == NULL)
        return false;
    bool ok = fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
    ok = (fclose(f) == 0) && ok;
    return ok;
}

// A theme.txt's value for key, "" if it hasn't one.
static void ThemeValue(const std::string &text, const char *key, char *out, size_t size)
{
    out[0] = '\0';
    const size_t keyLen = strlen(key);
    size_t at = 0;
    while (at < text.size())
    {
        size_t end = text.find('\n', at);
        if (end == std::string::npos)
            end = text.size();
        if (text.compare(at, keyLen, key) == 0)
        {
            std::string value = text.substr(at + keyLen, end - at - keyLen);
            while (!value.empty() && (value[value.size() - 1] == '\r' || value[value.size() - 1] == ' '))
                value.erase(value.size() - 1);
            _snprintf(out, size, "%s", value.c_str());
            out[size - 1] = '\0';
            return;
        }
        at = end + 1;
    }
}

// Every file in from matching pattern ("*.png") copied into to, made if
// need be.
static void CopyFilesInto(const char *from, const char *pattern, const char *to)
{
    char find[260];
    _snprintf(find, sizeof(find), "%s\\%s", from, pattern);
    find[sizeof(find) - 1] = '\0';
    WIN32_FIND_DATAA found;
    HANDLE h = FindFirstFileA(find, &found);
    if (h == INVALID_HANDLE_VALUE)
        return;
    CreateDirectoryA(to, NULL);
    do
    {
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        char src[260], dst[260];
        _snprintf(src, sizeof(src), "%s\\%s", from, found.cFileName);
        src[sizeof(src) - 1] = '\0';
        _snprintf(dst, sizeof(dst), "%s\\%s", to, found.cFileName);
        dst[sizeof(dst) - 1] = '\0';
        CopyWholeFile(src, dst);
    } while (FindNextFileA(h, &found));
    FindClose(h);
}

// Saving a look as a theme: each file of yours it uses - loose, or another
// theme's - copied into the theme's folder (fonts with their bold, sounds
// as their folder), so it travels whole.
static void CopyArtIntoTheme(const char *themeFolder)
{
    UiHomeLayout lay;
    UiGetHomeLayout(&lay);
    const char *values[ART_KIND_COUNT] = { lay.buttonsFile, lay.iconsFile, lay.soundsFolder, g_fontSetting, lay.image };
    for (int kind = 0; kind < ART_KIND_COUNT; ++kind)
    {
        const char *value = values[kind];
        if (value[0] == '\0' || (kind == ART_FONTS && strchr(value, '.') == NULL))
            continue; // a built-in style or a preset font
        char fromDir[260], toDir[260];
        const char *name = ArtSplit(kind, value, fromDir, sizeof(fromDir));
        _snprintf(toDir, sizeof(toDir), "%s\\%s", themeFolder, kArtSub[kind]);
        toDir[sizeof(toDir) - 1] = '\0';
        if (_stricmp(fromDir, toDir) == 0)
            continue; // already this theme's
        CreateDirectoryA(toDir, NULL);
        char from[300], to[300];
        if (kind == ART_SOUNDS)
        {
            _snprintf(from, sizeof(from), "%s\\%s", fromDir, name);
            from[sizeof(from) - 1] = '\0';
            _snprintf(to, sizeof(to), "%s\\%s", toDir, name);
            to[sizeof(to) - 1] = '\0';
            CopyFilesInto(from, "*.wav", to);
            continue;
        }
        char bold[96] = "";
        if (kind == ART_FONTS)
            FontBoldSibling(fromDir, name, bold, sizeof(bold));
        const char *files[2] = { name, bold };
        for (int i = 0; i < 2; ++i)
        {
            if (files[i][0] == '\0')
                continue;
            _snprintf(from, sizeof(from), "%s\\%s", fromDir, files[i]);
            from[sizeof(from) - 1] = '\0';
            _snprintf(to, sizeof(to), "%s\\%s", toDir, files[i]);
            to[sizeof(to) - 1] = '\0';
            CopyWholeFile(from, to);
        }
    }
}

// A look line as a theme.txt has it: buttons, icons, sounds and font by
// their own name, as they sit in the theme's folder.
static std::string ThemeArtLine(const char *line)
{
    static const char *const kKeys[] = { "home-buttons: ", "home-icons: ", "home-sounds: ", FONT_KEY,
                                         "home-image-file: " };
    for (int i = 0; i < (int)(sizeof(kKeys) / sizeof(kKeys[0])); ++i)
    {
        const size_t len = strlen(kKeys[i]);
        if (strncmp(line, kKeys[i], len) == 0)
        {
            const char *slash = strchr(line + len, '/');
            if (slash != NULL)
                return std::string(kKeys[i]) + (slash + 1);
        }
    }
    return line;
}

// Using a theme: its theme.txt names its own buttons, icons, sounds and font
// plainly; in settings.txt they're the theme's - "Theme/Name.png" - read
// from its folder where they are.
static void PointArtAtTheme(const char *themeFolderName)
{
    static const char *const kKeys[ART_KIND_COUNT] = { "home-buttons: ", "home-icons: ", "home-sounds: ", FONT_KEY,
                                                       "home-image-file: " };
    for (int kind = 0; kind < ART_KIND_COUNT; ++kind)
    {
        char value[128];
        GetSettingsShort(kKeys[kind], value, sizeof(value));
        if (value[0] == '\0' || strchr(value, '/') != NULL)
            continue;
        char dir[260];
        if (!ThemeArtDir(kind, themeFolderName, strlen(themeFolderName), value, dir, sizeof(dir)))
            continue; // a built-in style's word, a preset, or a loose file
        char pointed[200];
        _snprintf(pointed, sizeof(pointed), "%s/%s", themeFolderName, value);
        pointed[sizeof(pointed) - 1] = '\0';
        SetSettingsValue(kKeys[kind], pointed);
    }
}

// Omni360's own themes are theme folders like anyone's, written into Themes
// by the app: a theme.txt of settings any theme can have. Written when one is
// missing, or when it's Omni360's and older than this version - never over
// a theme of yours, even one of the same name.
#define BUILT_IN_THEMES_VERSION 3 // 2: buttons, icons and sounds spelled out; 3: format 2

static void EnsureBuiltInThemes()
{
    CreateDirectoryA(THEMES_DIR, NULL);
    for (int i = 0; i < UI_THEME_COUNT; ++i)
    {
        char folder[160], path[200];
        _snprintf(folder, sizeof(folder), THEMES_DIR "\\%s", kBuiltInThemeNames[i]);
        folder[sizeof(folder) - 1] = '\0';
        _snprintf(path, sizeof(path), "%s\\theme.txt", folder);
        path[sizeof(path) - 1] = '\0';
        std::string old;
        if (ReadFileText(path, old, 256 * 1024))
        {
            char author[64], version[16];
            ThemeValue(old, "author: ", author, sizeof(author));
            ThemeValue(old, "version: ", version, sizeof(version));
            if (strcmp(author, "Omni360") != 0 || atoi(version) >= BUILT_IN_THEMES_VERSION)
                continue;
        }
        char head[256];
        _snprintf(head, sizeof(head),
                  "# An Omni360 theme - see docs/themes.md.\n"
                  "format: " THEME_FORMAT_TEXT "\nname: %s\nauthor: Omni360\nversion: %d\ntheme: %s\n",
                  kBuiltInThemeNames[i], BUILT_IN_THEMES_VERSION, kThemeNames[i]);
        head[sizeof(head) - 1] = '\0';
        const std::string text = std::string(head) + kThemeLooks[i];
        CreateDirectoryA(folder, NULL);
        FILE *f = fopen(path, "wb");
        if (f == NULL)
            continue;
        fwrite(text.data(), 1, text.size(), f);
        fclose(f);
        dprintf("[themes] wrote %s\n", path);
    }
}

// A theme's preview picture: its preview.jpg or .png, or else the wallpaper
// it starts with, or else the first in its Wallpapers. "" for none.
static void ThemePreviewPath(const char *folderName, const std::string &text, char *out, size_t size)
{
    char folder[160];
    _snprintf(folder, sizeof(folder), THEMES_DIR "\\%s", folderName);
    folder[sizeof(folder) - 1] = '\0';
    char wallpaper[96];
    ThemeValue(text, "wallpaper: ", wallpaper, sizeof(wallpaper));
    char tries[4][260];
    _snprintf(tries[0], 260, "%s\\preview.jpg", folder);
    _snprintf(tries[1], 260, "%s\\preview.png", folder);
    _snprintf(tries[2], 260, "%s\\Wallpapers\\%s", folder, wallpaper);
    _snprintf(tries[3], 260, "%s\\%s", folder, wallpaper);
    for (int i = 0; i < 4; ++i)
    {
        tries[i][259] = '\0';
        if (i >= 2 && wallpaper[0] == '\0')
            break;
        if (FileExists(tries[i]))
        {
            _snprintf(out, size, "%s", tries[i]);
            out[size - 1] = '\0';
            return;
        }
    }
    out[0] = '\0';
    char find[260];
    _snprintf(find, sizeof(find), "%s\\Wallpapers\\*", folder);
    find[sizeof(find) - 1] = '\0';
    WIN32_FIND_DATAA found;
    HANDLE h = FindFirstFileA(find, &found);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do
    {
        const char *dot = strrchr(found.cFileName, '.');
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 && dot != NULL &&
            (_stricmp(dot, ".jpg") == 0 || _stricmp(dot, ".jpeg") == 0 || _stricmp(dot, ".png") == 0))
        {
            _snprintf(out, size, "%s\\Wallpapers\\%s", folder, found.cFileName);
            out[size - 1] = '\0';
            break;
        }
    } while (FindNextFileA(h, &found));
    FindClose(h);
}

// The Themes folder's: Omni360's own first, in their order, then the rest
// A to Z.
static int ListThemes(ThemeEntry *out, int max)
{
    int count = 0;
    EnsureBuiltInThemes();
    WIN32_FIND_DATAA found;
    HANDLE find = FindFirstFileA(THEMES_DIR "\\*", &found);
    if (find == INVALID_HANDLE_VALUE)
        return count;
    const int firstFolder = 0;
    do
    {
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 || found.cFileName[0] == '.' || count >= max ||
            strlen(found.cFileName) >= 64)
            continue;
        char path[160];
        _snprintf(path, sizeof(path), THEMES_DIR "\\%s\\theme.txt", found.cFileName);
        path[sizeof(path) - 1] = '\0';
        std::string text;
        if (!ReadFileText(path, text, 256 * 1024))
            continue;
        ThemeEntry e;
        memset(&e, 0, sizeof(e));
        e.builtIn = -1;
        _snprintf(e.folder, sizeof(e.folder), "%s", found.cFileName);
        ThemeValue(text, "name: ", e.name, sizeof(e.name));
        if (e.name[0] == '\0')
            _snprintf(e.name, sizeof(e.name), "%s", found.cFileName);
        ThemeValue(text, "author: ", e.author, sizeof(e.author));
        ThemeValue(text, "description: ", e.description, sizeof(e.description));
        ThemeValue(text, "version: ", e.version, sizeof(e.version));
        ThemePreviewPath(found.cFileName, text, e.preview, sizeof(e.preview));
        char format[16];
        ThemeValue(text, "format: ", format, sizeof(format));
        e.format = atoi(format) > 0 ? atoi(format) : 1;
        char minApp[32], app[32];
        ThemeValue(text, "min-app: ", minApp, sizeof(minApp));
        ThemeAppVersion(app, sizeof(app));
        e.newerApp = minApp[0] != '\0' && CompareVersions(minApp, app) > 0;
        int k = count++;
        while (k > firstFolder && _stricmp(out[k - 1].name, e.name) > 0)
        {
            out[k] = out[k - 1];
            --k;
        }
        out[k] = e;
    } while (FindNextFileA(find, &found));
    FindClose(find);

    // Omni360's own to the front.
    int front = 0;
    for (int b = 0; b < UI_THEME_COUNT; ++b)
        for (int k = front; k < count; ++k)
            if (_stricmp(out[k].folder, kBuiltInThemeNames[b]) == 0 && strcmp(out[k].author, "Omni360") == 0)
            {
                const ThemeEntry e = out[k];
                for (int j = k; j > front; --j)
                    out[j] = out[j - 1];
                out[front++] = e;
                break;
            }
    return count;
}

// The look's settings put back as Edit Home and startup read them.
static void ReloadLook()
{
    MigrateThemeBackground();
    ReadCustomColors();
    UiSetTheme(ThemeSetting(), AccentSetting());
    ApplyFontSetting();
    UiSetHomeBackground(HomeBackgroundSetting());
    UiSetCarouselStyle(CarouselStyleSetting());
    ApplyCarouselLook();
    ApplyHomeLayout();
    RequestHomeWallpaper();
}

// Uses a theme: its settings in place of the look's, its pictures where
// Home looks for them. False if settings.txt couldn't be written.
static bool UseTheme(const ThemeEntry &theme)
{
    std::string look;
    char folder[160] = "";
    if (theme.builtIn >= 0)
    {
        look = std::string("theme: ") + kThemeNames[theme.builtIn] + "\n" + kThemeLooks[theme.builtIn];
    }
    else
    {
        _snprintf(folder, sizeof(folder), THEMES_DIR "\\%s", theme.folder);
        folder[sizeof(folder) - 1] = '\0';
        char path[200];
        _snprintf(path, sizeof(path), "%s\\theme.txt", folder);
        path[sizeof(path) - 1] = '\0';
        if (!ReadFileText(path, look, 256 * 1024))
            return false;
    }

    // settings.txt without the look's lines, then the theme's - one write.
    std::string contents;
    SettingsIn in;
    if (OpenSettings(in))
    {
        char line[512];
        while (SettingsGets(line, sizeof(line), &in))
            if (line[0] == '#' || !IsLookSetting(line))
                contents += line;
        if (!contents.empty() && contents[contents.size() - 1] != '\n')
            contents += "\n";
    }
    size_t at = 0;
    while (at < look.size())
    {
        size_t end = look.find('\n', at);
        if (end == std::string::npos)
            end = look.size();
        std::string line = look.substr(at, end - at);
        while (!line.empty() && line[line.size() - 1] == '\r')
            line.erase(line.size() - 1);
        if (!line.empty() && IsLookSetting(line.c_str()) && !IsThemeOwnKey(line.c_str()))
            contents += line + "\n";
        at = end + 1;
    }
    contents += std::string(THEME_NAME_KEY) + theme.name + "\n";
    if (theme.builtIn < 0)
        contents += std::string(THEME_FOLDER_KEY) + theme.folder + "\n";
    SetThemeWallpaperFolder(folder);

    FILE *out = fopen(SETTINGS_TEMP_FILE, "w");
    if (out == NULL)
        return false;
    bool ok = fwrite(contents.data(), 1, contents.size(), out) == contents.size();
    ok = (fclose(out) == 0) && ok;
    if (!ok)
    {
        remove(SETTINGS_TEMP_FILE);
        return false;
    }
    remove(SETTINGS_FILE);
    ok = rename(SETTINGS_TEMP_FILE, SETTINGS_FILE) == 0;
    ForgetSettingsCache();

    // Its wallpaper as Home's - from its Wallpapers, or (format 1) its top -
    // and its buttons, icons, sounds, font and picture where they are.
    if (theme.builtIn < 0)
    {
        char file[96], from[260];
        ThemeValue(look, "wallpaper: ", file, sizeof(file));
        if (file[0] != '\0')
        {
            // Its title as the picker's Theme tab names it - the file's name -
            // or, loose at the top, the theme's.
            char title[96];
            _snprintf(title, sizeof(title), "%s", file);
            title[sizeof(title) - 1] = '\0';
            char *dot = strrchr(title, '.');
            if (dot != NULL)
                *dot = '\0';
            _snprintf(from, sizeof(from), "%s\\Wallpapers\\%s", folder, file);
            from[sizeof(from) - 1] = '\0';
            if (!FileExists(from))
            {
                _snprintf(from, sizeof(from), "%s\\%s", folder, file);
                from[sizeof(from) - 1] = '\0';
                _snprintf(title, sizeof(title), "%s", theme.name);
                title[sizeof(title) - 1] = '\0';
            }
            UseWallpaperFile(from, title);
        }
        PointArtAtTheme(theme.folder);
    }
    ReloadLook();
    dprintf("[themes] using \"%s\"\n", theme.name);
    return ok;
}

// The theme in use, by name: the one last used or saved, or the built-in
// one the look's based on.
static void ThemeInUse(char *out, size_t size)
{
    GetSettingsShort(THEME_NAME_KEY, out, size);
    if (out[0] == '\0')
        _snprintf(out, size, "%s", kBuiltInThemeNames[ThemeSetting()]);
    out[size - 1] = '\0';
}

// Saves the look - as Edit Home has it now, saved first - as a theme of its
// own: asks its name, and makes its folder with its settings and pictures.
static bool SaveLookAsTheme()
{
    char current[64];
    ThemeInUse(current, sizeof(current));
    WCHAR suggested[64];
    Utf8ToWideText(current, suggested, 64);
    std::string typed;
    if (OpenKeyboardToString(XUSER_INDEX_ANY, &typed, TrW(STR_THEME_SAVE_AS), TrW(STR_THEME_NAME_HELP), suggested) !=
        ERROR_SUCCESS)
        return false;
    TrimInPlace(typed);
    if (typed.empty())
        return false;

    // Its folder: the name, without what a file name can't have.
    char folderName[48];
    size_t n = 0;
    for (size_t i = 0; i < typed.size() && n + 1 < sizeof(folderName); ++i)
    {
        const char ch = typed[i];
        if (strchr("\\/:*?\"<>|", ch) == NULL && (unsigned char)ch >= 32)
            folderName[n++] = ch;
    }
    folderName[n] = '\0';
    if (n == 0)
        return false;
    char folder[160];
    _snprintf(folder, sizeof(folder), THEMES_DIR "\\%s", folderName);
    folder[sizeof(folder) - 1] = '\0';
    CreateDirectoryA(THEMES_DIR, NULL);
    CreateDirectoryA(folder, NULL);

    SaveTuner(); // what Edit Home has, in settings.txt
    char author[XUSER_NAME_SIZE] = "";
    SignedInGamertag(author, sizeof(author));
    // Saved over a theme: its version, description and tags kept.
    char version[32] = "1", description[256] = "", tags[256] = "";
    {
        char oldPath[200];
        _snprintf(oldPath, sizeof(oldPath), "%s\\theme.txt", folder);
        oldPath[sizeof(oldPath) - 1] = '\0';
        std::string old;
        if (ReadFileText(oldPath, old, 256 * 1024))
        {
            char was[32];
            ThemeValue(old, "version: ", was, sizeof(was));
            if (was[0] != '\0')
                strcpy(version, was);
            ThemeValue(old, "description: ", description, sizeof(description));
            ThemeValue(old, "tags: ", tags, sizeof(tags));
        }
    }
    std::string text = "# An Omni360 theme - see docs/themes.md.\n";
    text += "format: " THEME_FORMAT_TEXT "\n";
    text += "name: " + typed + "\n";
    text += std::string("author: ") + author + "\n";
    text += std::string("version: ") + version + "\n";
    if (description[0] != '\0')
        text += std::string("description: ") + description + "\n";
    if (tags[0] != '\0')
        text += std::string("tags: ") + tags + "\n";
    char app[32];
    ThemeAppVersion(app, sizeof(app));
    text += std::string("min-app: ") + app + "\n"; // what it was made with: older apps may miss some of it
    SettingsIn in;
    if (OpenSettings(in))
    {
        char line[512];
        while (SettingsGets(line, sizeof(line), &in))
            if (line[0] != '#' && IsLookSetting(line) && !IsThemeOwnKey(line) && LineHasValue(line))
            {
                text += ThemeArtLine(line);
                if (text[text.size() - 1] != '\n')
                    text += "\n";
            }
    }

    // Home's wallpaper, when the background is it, into its Wallpapers by
    // its title - the one it starts with; the rest there are alternates.
    if (HomeBackgroundSetting() == UI_HOME_BG_CUSTOM)
    {
        char title[96], name[64];
        HomeWallpaperTitle(title, sizeof(title));
        size_t k = 0;
        for (size_t i = 0; title[i] != '\0' && k + 1 < sizeof(name); ++i)
            if (strchr("\\/:*?\"<>|.", title[i]) == NULL && (unsigned char)title[i] >= 32)
                name[k++] = title[i];
        name[k] = '\0';
        if (k == 0)
            strcpy(name, "Wallpaper");
        char walls[200], wallpaper[96];
        _snprintf(walls, sizeof(walls), "%s\\Wallpapers", folder);
        walls[sizeof(walls) - 1] = '\0';
        CreateDirectoryA(walls, NULL);
        if (CopyHomeWallpaper(walls, name, wallpaper, sizeof(wallpaper)))
            text += std::string("wallpaper: ") + wallpaper + "\n";
    }
    CopyArtIntoTheme(folder); // buttons, icons, sounds, font and picture of yours it uses

    char path[200];
    _snprintf(path, sizeof(path), "%s\\theme.txt", folder);
    path[sizeof(path) - 1] = '\0';
    FILE *f = fopen(path, "wb");
    if (f == NULL)
        return false;
    bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = (fclose(f) == 0) && ok;
    if (ok)
    {
        SetSettingsValue(THEME_NAME_KEY, typed.c_str());
        SetSettingsValue(THEME_FOLDER_KEY, folderName);
        char more[200];
        _snprintf(more, sizeof(more), "%s\\Wallpapers", folder);
        more[sizeof(more) - 1] = '\0';
        CreateDirectoryA(more, NULL);
        SetThemeWallpaperFolder(folder);
        ShowShellToast(Tr(STR_THEME_SAVED), typed.c_str(), UI_TOAST_SUCCESS);
        dprintf("[themes] saved the look as \"%s\"\n", typed.c_str());
    }
    return ok;
}

// Omni360's own themes: written back whenever they're missing, so never
// deleted.
static bool IsBuiltInTheme(const ThemeEntry &theme)
{
    if (strcmp(theme.author, "Omni360") != 0)
        return false;
    for (int b = 0; b < UI_THEME_COUNT; ++b)
        if (_stricmp(theme.folder, kBuiltInThemeNames[b]) == 0)
            return true;
    return false;
}

// Deletes path and everything in it. False if anything couldn't be.
static bool DeleteFolderTree(const char *path, int depth)
{
    if (depth > 16)
        return false;
    bool ok = true;
    char pattern[300];
    _snprintf(pattern, sizeof(pattern), "%s\\*", path);
    pattern[sizeof(pattern) - 1] = '\0';
    WIN32_FIND_DATAA found;
    HANDLE h = FindFirstFileA(pattern, &found);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (strcmp(found.cFileName, ".") == 0 || strcmp(found.cFileName, "..") == 0)
                continue;
            char child[300];
            _snprintf(child, sizeof(child), "%s\\%s", path, found.cFileName);
            child[sizeof(child) - 1] = '\0';
            if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                ok = DeleteFolderTree(child, depth + 1) && ok;
            else
            {
                SetFileAttributesA(child, FILE_ATTRIBUTE_NORMAL);
                ok = DeleteFileA(child) != FALSE && ok;
            }
        } while (FindNextFileA(h, &found));
        FindClose(h);
    }
    return RemoveDirectoryA(path) != FALSE && ok;
}

// Personalize's Theme: the Themes page - every theme down the left, the
// focused one's preview and details on the right. A uses one, X deletes
// one (not a built-in one, nor the one in use).
static void PickTheme()
{
    static ThemeEntry themes[MAX_THEMES];
    const char *names[MAX_THEMES];
    const char *authors[MAX_THEMES];
    int count = 0, selected = -1, scroll = 0, inUse = -1;
    bool relist = true;
    int shownPreview = -2;     // the theme whose preview is up
    DWORD settledSince = 0;    // when the focus last moved: previews load once it rests
    ResyncUiInput();

    for (;;)
    {
        if (relist)
        {
            char wanted[64] = "";
            if (selected >= 0 && selected < count)
                strcpy(wanted, themes[selected].folder[0] != '\0' ? themes[selected].folder : themes[selected].name);
            count = ListThemes(themes, MAX_THEMES);
            char current[64];
            ThemeInUse(current, sizeof(current));
            inUse = -1;
            int found = -1;
            for (int i = 0; i < count; ++i)
            {
                names[i] = themes[i].name;
                authors[i] = themes[i].author;
                if (inUse < 0 && strcmp(themes[i].name, current) == 0)
                    inUse = i;
                if (wanted[0] != '\0' && _stricmp(themes[i].folder, wanted) == 0)
                    found = i;
            }
            selected = found >= 0 ? found : (selected < 0 ? (inUse >= 0 ? inUse : 0) : min(selected, count - 1));
            if (selected < 0)
                selected = 0;
            shownPreview = -2;
            settledSince = 0;
            relist = false;
        }

        const UiInput input = PollUiInput();
        const bool focusOk = selected >= 0 && selected < count;
        const bool canDelete = focusOk && selected != inUse && !IsBuiltInTheme(themes[selected]);
        if (input.pressed & XINPUT_GAMEPAD_B)
        {
            PlayUiSound(UI_SOUND_BACK);
            break;
        }
        int moved = selected;
        if (input.nav == XINPUT_GAMEPAD_DPAD_UP)
            moved = selected - 1;
        else if (input.nav == XINPUT_GAMEPAD_DPAD_DOWN)
            moved = selected + 1;
        else if (input.pressed & XINPUT_GAMEPAD_LEFT_SHOULDER)
            moved = selected - 6;
        else if (input.pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER)
            moved = selected + 6;
        if (moved >= count) moved = count - 1;
        if (moved < 0) moved = 0;
        if (moved != selected)
        {
            PlayUiSound(UI_SOUND_MOVE);
            selected = moved;
            settledSince = GetTickCount();
        }
        else if ((input.pressed & XINPUT_GAMEPAD_A) && focusOk)
        {
            const ThemeEntry &theme = themes[selected];
            if (ShowConfirmUI(theme.name, Tr(STR_THEME_USE_HELP), NULL, Tr(STR_THEME_USE)))
            {
                if (!UseTheme(theme))
                    ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
                else
                    ShowShellToast(Tr(STR_THEME_IN_USE), theme.name, UI_TOAST_SUCCESS);
                relist = true;
            }
            ResyncUiInput();
            continue;
        }
        else if ((input.pressed & XINPUT_GAMEPAD_X) && canDelete)
        {
            const ThemeEntry theme = themes[selected];
            if (ShowConfirmUI(theme.name, Tr(STR_THEME_DELETE_HELP), NULL, Tr(STR_THEME_DELETE)))
            {
                char folder[160];
                _snprintf(folder, sizeof(folder), THEMES_DIR "\\%s", theme.folder);
                folder[sizeof(folder) - 1] = '\0';
                UiForgetThemePreviews();
                const bool ok = DeleteFolderTree(folder, 0);
                dprintf("[themes] deleted \"%s\" (%s)%s\n", theme.name, folder, ok ? "" : " - some files stayed");
                if (ok)
                    ShowShellToast(Tr(STR_THEME_DELETED), theme.name, UI_TOAST_SUCCESS);
                else
                    ShowMessageUI(Tr(STR_THEME_DELETE), Tr(STR_THEME_NOT_DELETED), NULL);
                relist = true;
            }
            ResyncUiInput();
            continue;
        }

        // The preview: at once the first time, then once the focus rests.
        if (selected != shownPreview && (shownPreview == -2 || GetTickCount() - settledSince > 180))
        {
            UiSetThemePreview(focusOk ? themes[selected].preview : "");
            shownPreview = selected;
        }

        char byLine[128] = "";
        if (focusOk)
        {
            const ThemeEntry &t = themes[selected];
            if (t.author[0] != '\0' && t.version[0] != '\0' && !IsBuiltInTheme(t))
            {
                char version[48];
                TrFormat(version, sizeof(version), STR_HOMEBREW_VERSION, t.version);
                _snprintf(byLine, sizeof(byLine), "%s  \xC2\xB7  %s", t.author, version);
            }
            else
                _snprintf(byLine, sizeof(byLine), "%s", t.author);
            byLine[sizeof(byLine) - 1] = '\0';
        }

        UiHint hints[3];
        int hintCount = 0;
        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_THEME_USE), NULL);
        if (canDelete)
            hintCount = AddHint(hints, hintCount, UI_BUTTON_X, TrW(STR_THEME_DELETE), NULL);
        hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_BUTTON_BACK), NULL);

        ThemePageView view;
        view.title = Tr(STR_THEMES);
        view.names = names;
        view.authors = authors;
        view.count = count;
        view.selected = selected;
        view.scroll = scroll;
        view.inUse = inUse;
        view.byLine = byLine;
        view.description = focusOk ? themes[selected].description : "";
        view.note = focusOk && (themes[selected].format > THEME_FORMAT || themes[selected].newerApp) ? Tr(STR_THEME_NEWER) : "";
        view.inUseLabel = Tr(STR_THEME_IN_USE_BADGE);
        RenderThemePageFrame(view, hints, hintCount);
        scroll = view.scroll;
        PaceFrame();
    }
    ResyncUiInput();
}

// The nearest widget from the picked one in a direction - the one most
// nearly straight that way, then nearest.
static int EditWidgetToward(int from, int dx, int dy)
{
    float fx, fy, fw, fh;
    if (!UiHomeWidgetRect(from, &fx, &fy, &fw, &fh))
        return from;
    const float cx = fx + fw * 0.5f, cy = fy + fh * 0.5f;
    int best = from;
    float bestScore = 1e9f;
    for (int i = 0; i < UI_WIDGET_ALL; ++i)
    {
        float x, y, w, h;
        if (i == from || !UiHomeWidgetRect(i, &x, &y, &w, &h))
            continue;
        const float ox = x + w * 0.5f - cx, oy = y + h * 0.5f - cy;
        const float along = ox * dx + oy * dy, across = fabsf(ox * dy) + fabsf(oy * dx);
        if (along <= 1.0f)
            continue;
        const float score = along + across * 2.0f;
        if (score < bestScore)
        {
            bestScore = score;
            best = i;
        }
    }
    return best;
}

// The snap grid's lines: every tenth, across and down - fine enough to set
// things close together without going freestyle.
#define EDIT_SNAP_X 5.0f
#define EDIT_SNAP_Y 5.0f

// The next line from v, every `every`, the way of step - with no step, the
// nearest, so the other way snaps too.
static float NextSnap(float v, int step, float every)
{
    if (step > 0)
    {
        const float next = (floorf(v / every + 0.01f) + 1.0f) * every;
        return next > 100.0f ? 100.0f : next;
    }
    if (step < 0)
    {
        const float prev = (ceilf(v / every - 0.01f) - 1.0f) * every;
        return prev < 0.0f ? 0.0f : prev;
    }
    return floorf(v / every + 0.5f) * every;
}

// Moves a held part: snapping, to the next place on the grid that way;
// freestyle, a percent that way.
//
// Never onto another widget: snapping, it skips past a place that's taken
// to the next free one that way, or stays; freestyle, it stops against what
// it meets - unless it's already overlapping something, from before, when
// it can move off.
static void EditMoveHeld(int dx, int dy)
{
    UiHomeLayout lay;
    UiGetHomeLayout(&lay);
    if (g_editSel == UI_WIDGET_CAROUSEL)
    {
        // The games' row: up and down a grid row at a time, as tiles move.
        // A row spans the screen, so there's no sideways; a column moves
        // sideways a grid column at a time too. The layout keeps it on.
        if (lay.carouselRow < 0)
            lay.carouselRow = 0;
        lay.carouselRow += dy;
        if (lay.carouselRow > UiHomeCarouselRowMax())
            lay.carouselRow = UiHomeCarouselRowMax();
        if (lay.carouselRow < 0)
            lay.carouselRow = 0;
        if (UiCarouselDown())
        {
            if (lay.carouselCol < UiHomeCarouselColMin())
                lay.carouselCol = UiHomeCarouselColMin();
            lay.carouselCol += dx;
            if (lay.carouselCol > UiHomeCarouselColMax())
                lay.carouselCol = UiHomeCarouselColMax();
            if (lay.carouselCol < UiHomeCarouselColMin())
                lay.carouselCol = UiHomeCarouselColMin();
        }
        UiSetHomeLayout(lay);
        return;
    }
    if (g_editSel >= UI_WIDGET_TILE0 && g_editSel < UI_WIDGET_ALL)
    {
        // A tile: a cell at a time, kept on the screen (the layout keeps its
        // far edge on).
        UiHomeTile &tile = lay.tiles[g_editSel - UI_WIDGET_TILE0];
        const UiHomeGrid g = UiHomeGridNow();
        int cols, rows;
        UiHomeTileSpan(tile, &cols, &rows);
        // A column or row at a time, snapping or not: every one is a grid
        // line, evenly spaced, and every tile size's edges are on them.
        tile.col += dx;
        tile.row += dy;
        if (tile.col + cols > g.cols) tile.col = g.cols - cols;
        if (tile.row + rows > g.rows) tile.row = g.rows - rows;
        if (tile.col < 0) tile.col = 0;
        if (tile.row < 0) tile.row = 0;
        UiSetHomeLayout(lay);
        return;
    }
    const int part = g_editSel;
    float x = lay.x[part], y = lay.y[part];
    const bool stuck = !UiHomePlaceFree(part, x, y);
    if (g_editFree)
    {
        x = floorf(x + 0.5f) + (float)dx;
        y = floorf(y + 0.5f) + (float)dy;
        if (x < 0.0f || x > 100.0f || y < 0.0f || y > 100.0f || (!stuck && !UiHomePlaceFree(part, x, y)))
            return;
    }
    else
    {
        x = NextSnap(x, dx, EDIT_SNAP_X);
        y = NextSnap(y, dy, EDIT_SNAP_Y);
        for (int tries = 0; !stuck && !UiHomePlaceFree(part, x, y); ++tries)
        {
            const float nx = NextSnap(x, dx, EDIT_SNAP_X), ny = NextSnap(y, dy, EDIT_SNAP_Y);
            if (tries > 10 || (nx == x && ny == y))
                return; // nowhere free that way
            x = nx;
            y = ny;
        }
    }
    lay.x[part] = x;
    lay.y[part] = y;
    UiSetHomeLayout(lay);
}

// Somewhere free for a widget coming back: where it was if that's free,
// otherwise the nearest free snap place.
static void EditFindRoom(UiHomeLayout &lay, int part)
{
    if (UiHomePlaceFree(part, lay.x[part], lay.y[part]))
        return;
    float bestX = lay.x[part], bestY = lay.y[part], best = 1e9f;
    for (int i = 0; i * EDIT_SNAP_X <= 100.0f; ++i)
        for (int k = 0; k * EDIT_SNAP_Y <= 100.0f; ++k)
        {
            const float x = i * EDIT_SNAP_X, y = k * EDIT_SNAP_Y;
            const float d = (x - lay.x[part]) * (x - lay.x[part]) + (y - lay.y[part]) * (y - lay.y[part]);
            if (d < best && UiHomePlaceFree(part, x, y))
            {
                best = d;
                bestX = x;
                bestY = y;
            }
        }
    lay.x[part] = bestX;
    lay.y[part] = bestY;
}

static bool EditPanelPress();
static bool EditPanelPressRow();

static float Clamp100(float v)
{
    return v < 0.0f ? 0.0f : (v > 100.0f ? 100.0f : v);
}

static void EditPanelStep(int step)
{
    if (g_editPanel == UI_WIDGET_CAROUSEL)
    {
        StepCarouselRow(CarouselRowNow(), step);
        return;
    }
    UiHomeLayout lay;
    UiGetHomeLayout(&lay);
    if (EditingTile())
    {
        UiHomeTile &tile = lay.tiles[g_editPanel - UI_WIDGET_TILE0];
        switch (TileRowNow())
        {
        case TILE_R_SHOWS:  StepChoice(&tile.kind, step, UI_TILE_KIND_COUNT); break;
        case TILE_R_RECENT: tile.recent = tile.recent + step < 0 ? 0 : (tile.recent + step > 9 ? 9 : tile.recent + step); break;
        case TILE_R_ACTION: StepChoice(&tile.action, step, TILE_GO_COUNT); break;
        case TILE_R_ICON:
        {
            int icon = tile.icon + 1; // 0 its own, then each
            StepChoice(&icon, step, UI_NAVICON_COUNT + 1);
            tile.icon = icon - 1;
            break;
        }
        case TILE_R_LOOK:   StepChoice(&tile.look, step, UI_TILE_LOOK_COUNT); break;
        case TILE_R_SHAPE:  StepChoice(&tile.shape, step, UI_TILE_SHAPE_COUNT); break;
        case TILE_R_SIZE:
        {
            // Right: smaller - more across.
            int at = 0;
            for (int a = 0; a < UI_TILE_ACROSS_COUNT; ++a)
                if (kUiTileAcross[a] == tile.across)
                    at = a;
            at += step;
            if (at < 0) at = 0;
            if (at >= UI_TILE_ACROSS_COUNT) at = UI_TILE_ACROSS_COUNT - 1;
            tile.across = kUiTileAcross[at];
        }
            break;
        case TILE_R_COLOR:  StepChoice(&tile.color, step, UI_TILE_COLOR_COUNT); break;
        case TILE_R_FILL:   StepChoice(&tile.fill, step, 4); break;
        case TILE_R_NAME:
        {
            // On the tile, under it, under it when focused, never - round.
            static const int kOrder[4] = { UI_TILE_NAME_ALWAYS, UI_TILE_NAME_UNDER, UI_TILE_NAME_FOCUSED,
                                           UI_TILE_NAME_NEVER };
            int at = 0;
            for (int k = 0; k < 4; ++k)
                if (kOrder[k] == tile.nameMode)
                    at = k;
            StepChoice(&at, step, 4);
            tile.nameMode = kOrder[at];
            break;
        }
        case TILE_R_LIVE:   tile.live = !tile.live; break;
        case TILE_R_PICTURE:
            if (g_widgetImageCount > 0)
            {
                // The next picture in the folder - or none, past either end.
                int at = -1;
                for (int i = 0; i < g_widgetImageCount; ++i)
                    if (strcmp(g_widgetImages[i], tile.picture) == 0)
                        at = i;
                at += step;
                if (at < -1)
                    at = g_widgetImageCount - 1;
                if (at >= g_widgetImageCount)
                    at = -1;
                if (at < 0)
                    tile.picture[0] = '\0';
                else
                {
                    strncpy(tile.picture, g_widgetImages[at], sizeof(tile.picture) - 1);
                    tile.picture[sizeof(tile.picture) - 1] = '\0';
                }
            }
            break;
        case TILE_R_GAME:
            if (g_tileLibrary != NULL && g_tileLibrary->count > 0)
            {
                int at = -1;
                for (int g = 0; g < g_tileLibrary->count; ++g)
                    if (g_tileLibrary->games[g].titleId == tile.titleId)
                        at = g;
                at = at < 0 ? 0 : ((at + step) % g_tileLibrary->count + g_tileLibrary->count) % g_tileLibrary->count;
                tile.titleId = g_tileLibrary->games[at].titleId;
            }
            break;
        default:
            break;
        }
        UiSetHomeLayout(lay);
        return;
    }
    if (g_editPanel == EDIT_PANEL_SCREEN)
    {
        const int srow = ScreenRowNow();
        if (srow == EDIT_S_BACKGROUND)
            StepHomeBackground(step);

        else if (srow == EDIT_S_BUTTONS)
            StepArtOrFile(&lay.buttons, lay.buttonsFile, sizeof(lay.buttonsFile), ART_BUTTONS, step, 4);
        else if (srow >= EDIT_S_BTN_SHAPE && srow <= EDIT_S_BTN_OTHERS)
        {
            UiButtonDesign &d = lay.buttonDesign;
            if (srow == EDIT_S_BTN_SHAPE)
                StepChoice(&d.shape, step, UI_BTN_SHAPE_COUNT);
            else if (srow == EDIT_S_BTN_COLOURS)
                StepChoice(&d.colours, step, UI_BTN_COLOURS_COUNT);
            else if (srow >= EDIT_S_BTN_ONE && srow < EDIT_S_BTN_OWN)
            {
                float *v = &d.one[srow - EDIT_S_BTN_ONE];
                *v = srow == EDIT_S_BTN_ONE ? fmodf(*v + 10.0f * step + 360.0f, 360.0f) : Clamp100(*v + 5.0f * step);
            }
            else if (srow >= EDIT_S_BTN_OWN && srow < EDIT_S_BTN_FILL)
            {
                float *v = &d.own[srow - EDIT_S_BTN_OWN];
                *v = fmodf(*v + 10.0f * step + 360.0f, 360.0f);
            }
            else if (srow == EDIT_S_BTN_FILL)
                StepChoice(&d.fill, step, UI_BTN_FILL_COUNT);
            else if (srow == EDIT_S_BTN_BORDER)
                StepChoice(&d.border, step, 3);
            else if (srow == EDIT_S_BTN_BORDER_COLOUR)
                StepChoice(&d.borderColour, step, UI_BTN_BORDER_COLOUR_COUNT);
            else if (srow == EDIT_S_BTN_LETTER)
                StepChoice(&d.letter, step, UI_BTN_LETTER_COUNT);
            else if (srow == EDIT_S_BTN_EFFECT)
                StepChoice(&d.effect, step, UI_BTN_EFFECT_COUNT);
            else
                d.shoulders = d.shoulders ? 0 : 1;
        }
        else if (srow == EDIT_S_DIM)
            StepNumber(&lay.dim, 5.0f * step);
        else if (srow == EDIT_S_FLOOR)
            StepChoice(&lay.floor, step, 4);
        else if (srow == EDIT_S_FLOOR_HEIGHT)
            StepNumber(&lay.floorHeight, 1.0f * step);
        else if (srow == EDIT_S_CAROUSEL)
            lay.carouselHidden = !lay.carouselHidden;
        else if (srow == EDIT_S_FX_ROLL)
            lay.fxRoll = !lay.fxRoll;
        else if (srow == EDIT_S_FX_STAGE)
            lay.fxStageLight = !lay.fxStageLight;
        else if (srow == EDIT_S_FX_GLOW)
            lay.fxGlow = !lay.fxGlow;
        else if (srow == EDIT_S_FX_PARTICLES)
            lay.fxParticles = !lay.fxParticles;
        else if (srow == EDIT_S_PART_STYLE)
            StepChoice(&lay.particleStyle, step, UI_PARTICLES_STYLE_COUNT);
        else if (srow == EDIT_S_PART_AMOUNT)
            lay.particleAmount = Clamp100(lay.particleAmount + 5.0f * step);
        else if (srow == EDIT_S_PART_COLOR)
            lay.particleColor = lay.particleColor ? 0 : 1;
        else if (srow == EDIT_S_PART_SPEED)
            lay.particleSpeed = Clamp100(lay.particleSpeed + 5.0f * step);
        else if (srow >= EDIT_S_SOLID && srow < EDIT_S_SOLID + 3)
        {
            float *v = &lay.solidColor[srow - EDIT_S_SOLID];
            *v = srow == EDIT_S_SOLID ? fmodf(*v + 10.0f * step + 360.0f, 360.0f) : Clamp100(*v + 5.0f * step);
        }
        else if (srow == EDIT_S_GRAD_SHAPE)
            StepChoice(&lay.gradShape, step, UI_GRADIENT_SHAPE_COUNT);
        else if (srow == EDIT_S_GRAD_ANGLE)
            lay.gradAngle = fmodf(lay.gradAngle + 15.0f * step + 360.0f, 360.0f);
        else if (srow == EDIT_S_GRAD_STOPS)
            lay.gradStops = lay.gradStops == 3 ? 2 : 3;
        else if (srow >= EDIT_S_GRAD_COLOR && srow < EDIT_S_GRAD_MOTION)
        {
            float *v = &lay.gradColor[(srow - EDIT_S_GRAD_COLOR) / 3][(srow - EDIT_S_GRAD_COLOR) % 3];
            if ((srow - EDIT_S_GRAD_COLOR) % 3 == 0)
                *v = fmodf(*v + 10.0f * step + 360.0f, 360.0f);
            else
                *v = Clamp100(*v + 5.0f * step);
        }
        else if (srow == EDIT_S_GRAD_MOTION)
            StepChoice(&lay.gradMotion, step, UI_GRADIENT_MOTION_COUNT);
        else if (srow == EDIT_S_GRAD_SPEED)
            lay.gradSpeed = Clamp100(lay.gradSpeed + 5.0f * step);
        else if (srow == EDIT_S_ICONS)
            StepArtOrFile(&lay.icons, lay.iconsFile, sizeof(lay.iconsFile), ART_ICONS, step);
        else if (srow == EDIT_S_FONT)
            StepFont(step);
        else if (srow == EDIT_S_SOUNDS)
        {
            StepArtOrFile(&lay.sounds, lay.soundsFolder, sizeof(lay.soundsFolder), ART_SOUNDS, step);
            UiSetHomeLayout(lay);
            PlayUiSound(UI_SOUND_SELECT); // to hear it
            return;
        }
        else if (srow >= EDIT_S_BG_HUE && srow <= EDIT_S_AC_BRIGHT)
        {
            UiCustomColors cc;
            UiGetCustomColors(&cc);
            {
                if (!cc.on)
                    UiCustomColorsFromTheme(&cc);
                switch (srow)
                {
                case EDIT_S_BG_HUE:    cc.bgH = fmodf(cc.bgH + 10.0f * step + 360.0f, 360.0f); break;
                case EDIT_S_BG_SAT:    cc.bgS = Clamp100(cc.bgS + 5.0f * step); break;
                case EDIT_S_BG_BRIGHT: cc.bgV = Clamp100(cc.bgV + 5.0f * step); break;
                case EDIT_S_CONTRAST:  cc.contrast = Clamp100(cc.contrast + 5.0f * step); break;
                case EDIT_S_TEXT:      StepChoice(&cc.text, step, 3); break;
                case EDIT_S_AC_HUE:    cc.acH = fmodf(cc.acH + 10.0f * step + 360.0f, 360.0f); break;
                case EDIT_S_AC_SAT:    cc.acS = Clamp100(cc.acS + 5.0f * step); break;
                case EDIT_S_AC_BRIGHT: cc.acV = Clamp100(cc.acV + 5.0f * step); break;
                default: break;
                }
            }
            UiSetCustomColors(cc);
        }
        else if (srow == EDIT_S_PAD_SIDE)
        {
            int mc, mr;
            UiHomeMargins(&mc, &mr);
            lay.marginCols = mc + step < 0 ? 0 : (mc + step > UI_HOME_MARGIN_MAX ? UI_HOME_MARGIN_MAX : mc + step);
            lay.marginRows = mr;
        }
        else if (srow == EDIT_S_PAD_EDGE)
        {
            int mc, mr;
            UiHomeMargins(&mc, &mr);
            lay.marginCols = mc;
            lay.marginRows = mr + step < 0 ? 0 : (mr + step > UI_HOME_MARGIN_MAX ? UI_HOME_MARGIN_MAX : mr + step);
        }
        else if (srow < UI_HOME_PART_COUNT)
        {
            lay.hidden[srow] = !lay.hidden[srow];
            if (!lay.hidden[srow])
                EditFindRoom(lay, srow);
        }
    }
    else
    {
        int list[HOME_OPTION_COUNT];
        const int n = HomeOptionsFor(g_editPanel, list);
        if (g_editRow < n)
        {
            const HomeOptionDef &def = kHomeOptions[list[g_editRow]];
            StepChoice(&lay.opt[def.opt], step, def.count);
            // The profile's row has no middle - only a column's Centre: a
            // row's Alignment is Left or Right, stepping past Centre.
            const bool row = lay.opt[UI_OPT_PROFILE_LAYOUT] == 0;
            if (def.opt == UI_OPT_PROFILE_ALIGN && row && lay.opt[def.opt] == 1)
                StepChoice(&lay.opt[def.opt], step, def.count);
            if (def.opt == UI_OPT_PROFILE_LAYOUT && row && lay.opt[UI_OPT_PROFILE_ALIGN] == 1)
                lay.opt[UI_OPT_PROFILE_ALIGN] = 0;
        }
        else if (g_editPanel == UI_HOME_PART_IMAGE && g_editRow == n && g_widgetImageCount > 0)
        {
            // The next picture in the folder - or none, past either end.
            int at = -1;
            for (int i = 0; i < g_widgetImageCount; ++i)
                if (strcmp(g_widgetImages[i], lay.image) == 0)
                    at = i;
            at += step;
            if (at < -1)
                at = g_widgetImageCount - 1;
            if (at >= g_widgetImageCount)
                at = -1;
            if (at < 0)
                lay.image[0] = '\0';
            else
            {
                strncpy(lay.image, g_widgetImages[at], sizeof(lay.image) - 1);
                lay.image[sizeof(lay.image) - 1] = '\0';
            }
        }
    }
    UiSetHomeLayout(lay);
}

// A on a panel's row: a button does its thing, a switch flips. False for a
// row A means nothing on - it then closes the panel.
static bool EditPanelPressRow()
{
    UiHomeLayout lay;
    UiGetHomeLayout(&lay);
    if (g_editPanel == UI_WIDGET_CAROUSEL)
    {
        const int row = CarouselRowNow();
        if (row == TUNER_PRESET)
        {
            UseCarouselPreset();
            return true;
        }
        if (row == TUNER_PEEK || row == TUNER_COUNT || row == TUNER_SPINE || row == TUNER_MOVING)
        {
            StepCarouselRow(row, 1);
            return true;
        }
        return false;
    }
    if (EditingTile())
    {
        const int t = g_editPanel - UI_WIDGET_TILE0;
        UiHomeTile &tile = lay.tiles[t];
        switch (TileRowNow())
        {
        case TILE_R_GAME:
            PickTileGame(tile);
            UiSetHomeLayout(lay);
            return true;
        case TILE_R_LABEL:
        {
            WCHAR start[48];
            Utf8ToWideText(tile.label, start, 48);
            std::string typed;
            if (OpenKeyboardToString(XUSER_INDEX_ANY, &typed, L"Tile name", L"Leave it empty for what it opens.",
                                     start) == ERROR_SUCCESS)
            {
                TrimInPlace(typed);
                _snprintf(tile.label, sizeof(tile.label), "%s", typed.c_str());
                tile.label[sizeof(tile.label) - 1] = '\0';
                UiSetHomeLayout(lay);
            }
            ResyncUiInput();
            return true;
        }
        case TILE_R_DUPLICATE:
        {
            const int copy = DuplicateHomeTile(lay, t);
            if (copy >= 0)
            {
                UiSetHomeLayout(lay);
                // The copy picked up, as X would: the D-pad takes it where
                // it's wanted and A puts it down - beside the original if
                // there was room, over it if there wasn't.
                g_editSel = UI_WIDGET_TILE0 + copy;
                g_editPanel = EDIT_PANEL_NONE;
                g_editHeldX = (float)lay.tiles[copy].col;
                g_editHeldY = (float)lay.tiles[copy].row;
                g_editHeld = true;
            }
            return true;
        }
        case TILE_R_REMOVE:
            memset(&tile, 0, sizeof(tile));
            UiSetHomeLayout(lay);
            g_editPanel = EDIT_PANEL_NONE;
            g_editSel = UI_WIDGET_CAROUSEL;
            return true;
        default:
            return false;
        }
    }
    if (g_editPanel == EDIT_PANEL_SCREEN)
    {
        const int srow = ScreenRowNow();
        if (srow == EDIT_S_ADD_TILE)
        {
            const int t = AddHomeTile();
            if (t >= 0)
            {
                g_editSel = UI_WIDGET_TILE0 + t;
                g_editPanel = g_editSel;
                g_editRow = 0;
            }
            return true;
        }
        if (srow == EDIT_S_WALLPAPER)
        {
            RunWallpaperPicker();
            ResyncUiInput();
            return true;
        }

        if (srow == EDIT_S_RESET)
        {
            UiHomeLayout def;
            UiHomeLayoutDefault(&def);
            lay.padSide = def.padSide;
            lay.padEdge = def.padEdge;
            lay.marginCols = def.marginCols; // the TV-safe area, worked out again
            lay.marginRows = def.marginRows;
            lay.buttons = def.buttons;
            lay.icons = def.icons;
            lay.sounds = def.sounds;
            lay.buttonsFile[0] = lay.iconsFile[0] = lay.soundsFolder[0] = '\0';
            lay.buttonDesign = def.buttonDesign;
            UiResolveArtChoices(&lay); // the defaults are the theme's: what it draws
            lay.dim = def.dim;
            lay.floor = def.floor;
            lay.floorHeight = def.floorHeight;
            memcpy(lay.solidColor, def.solidColor, sizeof(lay.solidColor));
            lay.gradShape = def.gradShape;
            lay.gradAngle = def.gradAngle;
            lay.gradStops = def.gradStops;
            memcpy(lay.gradColor, def.gradColor, sizeof(lay.gradColor));
            lay.gradMotion = def.gradMotion;
            lay.gradSpeed = def.gradSpeed;
            lay.fxRoll = def.fxRoll;
            lay.fxStageLight = def.fxStageLight;
            lay.fxGlow = def.fxGlow;
            lay.fxParticles = def.fxParticles;
            ApplyFontValue("");
            lay.particleStyle = def.particleStyle;
            lay.particleAmount = def.particleAmount;
            lay.particleColor = def.particleColor;
            lay.particleSpeed = def.particleSpeed;
            UiSetHomeLayout(lay);
            UiCustomColors cc;
            UiGetCustomColors(&cc);
            cc.on = false;
            UiSetCustomColors(cc);
            return true;
        }
        if (srow < UI_HOME_PART_COUNT || srow == EDIT_S_CAROUSEL || srow == EDIT_S_FX_ROLL || srow == EDIT_S_FX_STAGE ||
            srow == EDIT_S_FX_GLOW ||
            srow == EDIT_S_FX_PARTICLES)
        {
            EditPanelStep(1);
            return true;
        }
        return false;
    }
    int list[HOME_OPTION_COUNT];
    const int n = HomeOptionsFor(g_editPanel, list);
    const int resetRow = n + (g_editPanel == UI_HOME_PART_IMAGE ? 1 : 0);
    if (g_editRow == resetRow)
    {
        // This widget's options as they were at first.
        UiHomeLayout def;
        UiHomeLayoutDefault(&def);
        for (int k = 0; k < n; ++k)
            lay.opt[kHomeOptions[list[k]].opt] = def.opt[kHomeOptions[list[k]].opt];
        UiSetHomeLayout(lay);
        return true;
    }
    if (g_editRow < n && kHomeOptions[list[g_editRow]].choices == kOptShown)
    {
        EditPanelStep(1);
        return true;
    }
    return false;
}

// A on any row: a button does its thing; a switch flips and a choice steps
// on, as right would - A is what a thumb reaches for; a slider stays put.
// None of them close the panel: B does that.
static bool EditPanelPress()
{
    if (EditPanelPressRow())
        return true;
    const int kind = UiTunerRowKind(g_editRow);
    if (kind == UI_TUNER_TOGGLE || kind == UI_TUNER_CHOICE)
    {
        EditPanelStep(1);
        return true;
    }
    return kind == UI_TUNER_NUMBER;
}

// The focused panel row's own name (TUNER_*, EDIT_S_* or TILE_R_*), for the
// panels whose rows come and go with what's set; -1 for the others.
static int EditRowId()
{
    if (g_editPanel == UI_WIDGET_CAROUSEL)
        return CarouselRowNow();
    if (g_editPanel == EDIT_PANEL_SCREEN)
        return ScreenRowNow();
    if (EditingTile())
        return TileRowNow();
    return -1;
}

// After a change that shows or hides rows above it - Moving, Art, a tile's
// Shows - the focus stays on the row it was on, not on whatever row now has
// its place in the list.
static void KeepEditRow(int panel, int id)
{
    if (id < 0 || g_editPanel != panel)
        return;
    int rows[TUNER_ROW_COUNT + EDIT_S_ROW_COUNT + TILE_R_COUNT];
    int n = 0;
    if (panel == UI_WIDGET_CAROUSEL)
        n = CarouselRowsShown(rows);
    else if (panel == EDIT_PANEL_SCREEN)
        n = ScreenRowsShown(rows);
    else if (EditingTile())
        n = TileRowsShown(rows);
    for (int i = 0; i < n; ++i)
        if (rows[i] == id)
            g_editRow = i;
}

// Edit mode's input; *selected is Home's focused game, moved by LB and RB.
static void HomeEditInput(const UiInput &input, int *selected, int count)
{
    const WORD pressed = input.pressed;
    int dx = 0, dy = 0;
    if (input.nav == XINPUT_GAMEPAD_DPAD_LEFT) dx = -1;
    else if (input.nav == XINPUT_GAMEPAD_DPAD_RIGHT) dx = 1;
    else if (input.nav == XINPUT_GAMEPAD_DPAD_UP) dy = -1;
    else if (input.nav == XINPUT_GAMEPAD_DPAD_DOWN) dy = 1;

    if ((pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER)) && count > 0)
        *selected = (*selected + ((pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) ? 1 : -1) + count) % count;

    if (g_editPanel != EDIT_PANEL_NONE)
    {
        // A panel: up and down its rows, left and right to change one.
        const int rows = EditPanelRows();
        const int panel = g_editPanel, rowId = EditRowId();
        if ((pressed & XINPUT_GAMEPAD_A) && EditPanelPress())
            KeepEditRow(panel, rowId);
        else if (pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_A))
            g_editPanel = EDIT_PANEL_NONE;
        else if (dy != 0)
            g_editRow = (g_editRow + dy + rows) % rows;
        else if (dx != 0 && !(g_editPanel == EDIT_PANEL_SCREEN &&
                              (ScreenRowNow() == EDIT_S_WALLPAPER || ScreenRowNow() == EDIT_S_RESET ||
                               ScreenRowNow() == EDIT_S_ADD_TILE)) &&
                 !(EditingTile() && (TileRowNow() == TILE_R_LABEL || TileRowNow() == TILE_R_REMOVE ||
                                     TileRowNow() == TILE_R_DUPLICATE)))
        {
            EditPanelStep(dx);
            KeepEditRow(panel, rowId);
        }
    }
    else if (g_editHeld)
    {
        // Held: the D-pad moves it, A or X puts it down, B puts it back.
        if (pressed & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_X))
            g_editHeld = false;
        else if (pressed & XINPUT_GAMEPAD_B)
        {
            UiHomeLayout lay;
            UiGetHomeLayout(&lay);
            if (g_editSel == UI_WIDGET_CAROUSEL)
            {
                lay.carouselRow = (int)g_editHeldY;
                lay.carouselCol = (int)g_editHeldX;
            }
            else if (g_editSel >= UI_WIDGET_TILE0 && g_editSel < UI_WIDGET_ALL)
            {
                lay.tiles[g_editSel - UI_WIDGET_TILE0].col = (int)g_editHeldX;
                lay.tiles[g_editSel - UI_WIDGET_TILE0].row = (int)g_editHeldY;
            }
            else
            {
                lay.x[g_editSel] = g_editHeldX;
                lay.y[g_editSel] = g_editHeldY;
            }
            UiSetHomeLayout(lay);
            g_editHeld = false;
        }
        else if (pressed & XINPUT_GAMEPAD_BACK)
            g_editFree = !g_editFree;
        else if (dx != 0 || dy != 0)
            EditMoveHeld(dx, dy);
    }
    else if ((pressed & XINPUT_GAMEPAD_A) && EditHasOptions(g_editSel))
    {
        g_editPanel = g_editSel;
        g_editRow = 0;
    }
    else if (pressed & XINPUT_GAMEPAD_Y)
    {
        g_editPanel = EDIT_PANEL_SCREEN;
        g_editRow = 0;
    }
    else if (pressed & XINPUT_GAMEPAD_BACK)
        g_editFree = !g_editFree;
    else if ((pressed & XINPUT_GAMEPAD_X) && g_editSel < UI_HOME_PART_COUNT)
    {
        UiHomeLayout lay;
        UiGetHomeLayout(&lay);
        g_editHeldX = lay.x[g_editSel];
        g_editHeldY = lay.y[g_editSel];
        g_editHeld = true;
    }
    else if ((pressed & XINPUT_GAMEPAD_X) && g_editSel == UI_WIDGET_CAROUSEL)
    {
        UiHomeLayout lay;
        UiGetHomeLayout(&lay);
        g_editHeldX = (float)lay.carouselCol;
        g_editHeldY = (float)lay.carouselRow;
        g_editHeld = true;
    }
    else if ((pressed & XINPUT_GAMEPAD_X) && g_editSel >= UI_WIDGET_TILE0 && g_editSel < UI_WIDGET_ALL)
    {
        UiHomeLayout lay;
        UiGetHomeLayout(&lay);
        g_editHeldX = (float)lay.tiles[g_editSel - UI_WIDGET_TILE0].col;
        g_editHeldY = (float)lay.tiles[g_editSel - UI_WIDGET_TILE0].row;
        g_editHeld = true;
    }
    else if (pressed & XINPUT_GAMEPAD_B)
    {
        const char *labels[] = { Tr(STR_EDIT_SAVE_CHANGES), Tr(STR_THEME_SAVE_AS), Tr(STR_EDIT_DONT_SAVE) };
        const int picked = ShowAlertListExUI(Tr(STR_EDIT_LEAVE), NULL, labels, NULL, 3, 0, NULL, NULL, false);
        if (picked == 1)
        {
            // Saved as it is, then as a theme - cancelling the name keeps
            // editing.
            ResyncUiInput();
            if (SaveLookAsTheme())
                CloseHomeEdit(true);
        }
        else if (picked >= 0)
            CloseHomeEdit(picked == 0);
        ResyncUiInput();
    }
    else if (dx != 0 || dy != 0)
        g_editSel = EditWidgetToward(g_editSel, dx, dy);

    // A widget hidden from its panel: the carousel is picked instead.
    float x, y, w, h;
    if (!UiHomeWidgetRect(g_editSel, &x, &y, &w, &h) && g_editPanel != g_editSel && !g_editHeld)
    {
        g_editSel = UI_WIDGET_CAROUSEL;
        for (int i = 0; i < UI_WIDGET_ALL && !UiHomeWidgetRect(g_editSel, &x, &y, &w, &h); ++i)
            g_editSel = i;
    }
    PublishEdit();
}

// Left and right on the Home view's row: the next one, saved and used at once.
static void StepHomeView(int step)
{
    const int view = g_homeView + step;
    if (view < 0 || view >= HOME_VIEW_COUNT)
        return;
    if (!SetSettingsValue(HOME_VIEW_KEY, kHomeViewNames[view]))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    g_homeView = view;
    dprintf("Home view set to %s\n", kHomeViewNames[view]);
}

// Left and right on the carousel style's row: the next, saved and shown at once.
static void StepCarouselStyle(int step)
{
    const int style = CarouselStyleSetting() + step;
    if (style < 0 || style >= UI_CAROUSEL_STYLE_COUNT)
        return;
    if (!SetSettingsValue(CAROUSEL_STYLE_KEY, style == UI_CAROUSEL_DEFAULT ? "" : kCarouselStyleNames[style]))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    UiSetCarouselStyle(style);
    ApplyCarouselLook();
    dprintf("Carousel style set to %s\n", kCarouselStyleNames[style]);
}

// Left and right on the theme's row: the next theme, saved and shown at once.
// A new theme brings its own accent - Original Xbox is lime - so the accent
// picked before is dropped.
static void StepTheme(int step)
{
    const int theme = ThemeSetting() + step;
    if (theme < 0 || theme >= UI_THEME_COUNT)
        return;
    if (!SetSettingsValue(THEME_KEY, kThemeNames[theme]) || !SetSettingsValue(ACCENT_KEY, ""))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    UiSetTheme(theme, -1);
    dprintf("Theme set to %s\n", kThemeNames[theme]);
}

// Left and right on the accent's row.
static void StepAccent(int step)
{
    const int accent = AccentSetting() + step;
    if (accent < 0 || accent >= UI_ACCENT_COUNT)
        return;
    if (!SetSettingsValue(ACCENT_KEY, kAccentNames[accent]))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    UiSetTheme(ThemeSetting(), accent);
    dprintf("Accent set to %s\n", kAccentNames[accent]);
}

// Left, right or A on the install type's row: the other one, saved.
static void ToggleInstallType()
{
    const bool asFolder = !InstallAsFolderSetting();
    if (!SetSettingsValue(INSTALL_TYPE_KEY, asFolder ? "folder" : "god"))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    SetGameInstallAsFolder(asFolder);
    dprintf("Game installs set to %s\n", asFolder ? "folder games" : "Games on Demand");
}

// Asks the helper to pair, and waits while the user allows it on the PC - the
// same code on both screens shows it's this console asking.
// Finding and pairing the helper happen in a dialog over Settings, not on a
// screen of their own: progress in the card, then the outcome as an OK. Each
// wait blocks while the helper answers, so there's no button to show.
static void HelperProgress(const char *heading, const char *line, const char *detail, float fraction)
{
    RenderProgressDialog(heading, line, detail, fraction, UI_BUTTON_A, NULL);
}

static void HelperOutcome(const char *heading, const char *message, const char *detail)
{
    EndProgressDialog();
    ShowAlertUI(heading, message, detail, NULL, NULL);
}

// One /pair/wait at a time, on a thread of its own so B can cancel while the
// helper holds the request open (up to 20 s). A wait left behind by a cancel
// finishes into these buffers on its own; the next pairing waits for it.
struct PairWait
{
    char requestId[40];
    char token[64], id[32], message[128];
    PcHelperPairResult result;
    volatile LONG done;
    HANDLE thread;
};
static PairWait g_pairWait;

static DWORD WINAPI PairWaitEntry(LPVOID)
{
    PairWait &w = g_pairWait;
    w.result = PcHelperWaitPair(w.requestId, w.token, sizeof(w.token), w.id, sizeof(w.id), w.message,
                                sizeof(w.message));
    InterlockedExchange(&w.done, 1);
    return 0;
}

static void FinishPairWait()
{
    if (g_pairWait.thread != NULL)
    {
        WaitForSingleObject(g_pairWait.thread, INFINITE);
        CloseHandle(g_pairWait.thread);
        g_pairWait.thread = NULL;
    }
}

static void PairPcHelperInDialog()
{
    FinishPairWait(); // one cancelled earlier, still out
    BeginProgressDialog();
    HelperProgress(Tr(STR_PAIRING), Tr(STR_TALKING_TO_YOUR_PC), NULL, -1.0f);
    char requestId[40], code[8], token[64], id[32], message[128];
    if (!PcHelperRequestPair(requestId, sizeof(requestId), code, sizeof(code), message, sizeof(message)))
    {
        HelperOutcome(Tr(STR_NOT_PAIRED), message, NULL);
        return;
    }

    char detail[64];
    TrFormat(detail, sizeof(detail), STR_PAIR_CODE, code);
    detail[sizeof(detail) - 1] = '\0';
    PcHelperPairResult result = PAIR_WAITING;
    const DWORD started = GetTickCount();
    const DWORD giveUpMs = 130 * 1000; // the helper gives up after 2 minutes
    ResyncUiInput();
    while (result == PAIR_WAITING && GetTickCount() - started < giveUpMs)
    {
        _snprintf(g_pairWait.requestId, sizeof(g_pairWait.requestId), "%s", requestId);
        g_pairWait.requestId[sizeof(g_pairWait.requestId) - 1] = '\0';
        g_pairWait.done = 0;
        g_pairWait.thread = CreateThread(NULL, 256 * 1024, PairWaitEntry, NULL, 0, NULL);
        // The housekeeping core, clear of the UI's core 0.
        if (g_pairWait.thread != NULL)
            XSetThreadProcessor(g_pairWait.thread, 5);
        if (g_pairWait.thread == NULL)
        {
            result = PcHelperWaitPair(requestId, token, sizeof(token), id, sizeof(id), message, sizeof(message));
            break;
        }

        bool cancelled = false;
        while (!g_pairWait.done)
        {
            // The bar is the time the PC has left to answer.
            const float f = (float)(GetTickCount() - started) / (float)giveUpMs;
            RenderProgressDialog(Tr(STR_ALLOW_IT_ON_YOUR_PC), Tr(STR_CHECK_YOUR_PC_SHOWS_THE), detail,
                                 f > 1.0f ? 1.0f : f, UI_BUTTON_B, TrW(STR_BUTTON_CANCEL));
            if (PollUiInput().pressed & XINPUT_GAMEPAD_B)
            {
                cancelled = true;
                break;
            }
            PaceFrame();
        }
        if (cancelled)
        {
            // The PC's prompt runs out on its own; nothing to say here.
            EndProgressDialog();
            ResyncUiInput();
            return;
        }
        FinishPairWait();
        result = g_pairWait.result;
        if (result == PAIR_ALLOWED)
        {
            _snprintf(token, sizeof(token), "%s", g_pairWait.token);
            _snprintf(id, sizeof(id), "%s", g_pairWait.id);
            token[sizeof(token) - 1] = id[sizeof(id) - 1] = '\0';
        }
        else if (result == PAIR_FAILED)
        {
            _snprintf(message, sizeof(message), "%s", g_pairWait.message);
            message[sizeof(message) - 1] = '\0';
        }
    }
    if (result != PAIR_ALLOWED)
    {
        HelperOutcome(Tr(STR_NOT_PAIRED), result == PAIR_WAITING ? Tr(STR_NOBODY_ANSWERED_ON_YOUR_PC) : message, NULL);
        return;
    }
    if (!SetSettingsValue(HELPER_ID_KEY, id) || !SetSettingsValue(HELPER_TOKEN_KEY, token))
    {
        HelperOutcome(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
        return;
    }
    ApplyPcHelperSettings();
    SavePcHelperUrl();
    HelperOutcome(Tr(STR_PAIRED), Tr(STR_STORE_DOWNLOADS_GO_THROUGH_YOUR), NULL);
}

static void PairPcHelper()
{
    HoldDialogBackdrop(); // Settings stays behind every card of it
    PairPcHelperInDialog();
    ReleaseDialogBackdrop();
}

static void UnpairPcHelper()
{
    if (!SetSettingsValue(HELPER_ID_KEY, "") || !SetSettingsValue(HELPER_TOKEN_KEY, "") ||
        !SetSettingsValue(HELPER_URL_KEY, ""))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    ApplyPcHelperSettings();
}

// Finding the paired PC again by itself. A PC's address can change (DHCP),
// and then the helper's saved address answers nothing: before, it stayed
// "not running" until Find PC was pressed. Once the paired helper has been
// quiet for a minute, with nothing downloading - a scan holds 24 of XNet's 32
// sockets - the same scan Find PC does runs once on a thread of its own, and
// again at most every ten minutes while it stays missing. Settings' row and
// the clock's icon follow the helper's status, so they update when it's found.
#define HELPER_AUTO_SCAN_QUIET_MS 60000
#define HELPER_AUTO_SCAN_EVERY_MS 600000

static volatile LONG g_helperAutoScanRunning = 0;
static volatile LONG g_helperAutoScanFound = 0;

static DWORD WINAPI HelperAutoScanEntry(LPVOID)
{
    char id[32], name[64];
    if (PcHelperScan(id, sizeof(id), name, sizeof(name), NULL) == SCAN_FOUND)
        InterlockedExchange(&g_helperAutoScanFound, 1);
    InterlockedExchange(&g_helperAutoScanRunning, 0);
    return 0;
}

// Each pass of the main loop.
static void PumpHelperAutoScan()
{
    static DWORD quietSince = 0, lastScan = 0;

    // Saved here, on the UI thread, which is the one that writes settings.txt.
    if (InterlockedCompareExchange(&g_helperAutoScanFound, 0, 1) == 1)
    {
        dprintf("[helper] found the paired PC again by itself\n");
        SavePcHelperUrl();
    }

    char name[64];
    const DWORD now = GetTickCount();
    if (GetPcHelperStatus(name, sizeof(name)) != PC_HELPER_PAIRED_OFFLINE || !PcHelperUseSetting())
    {
        quietSince = 0;
        return;
    }
    if (quietSince == 0)
        quietSince = now;
    if (now - quietSince < HELPER_AUTO_SCAN_QUIET_MS)
        return;
    if (lastScan != 0 && now - lastScan < HELPER_AUTO_SCAN_EVERY_MS)
        return;
    if (g_helperAutoScanRunning != 0 || RunnableDownloadCount() > 0)
        return;

    lastScan = now;
    InterlockedExchange(&g_helperAutoScanRunning, 1);
    HANDLE thread = CreateThread(NULL, 0, HelperAutoScanEntry, NULL, 0, NULL);
    // The housekeeping core, clear of the UI's core 0.
    if (thread != NULL)
        XSetThreadProcessor(thread, 5);
    if (thread == NULL)
        InterlockedExchange(&g_helperAutoScanRunning, 0);
    else
        CloseHandle(thread);
}

static void ScanProgress(int done, int total)
{
    char detail[64];
    TrFormat(detail, sizeof(detail), STR_CHECKED_ADDRESSES, TrNum(done), TrNum(total));
    detail[sizeof(detail) - 1] = '\0';
    HelperProgress(Tr(STR_LOOKING_FOR_YOUR_PC), Tr(STR_LOOKING_FOR_OMNI360_HELPER_ON), detail,
                   total > 0 ? (float)done / (float)total : -1.0f);
}

// Scan, in Settings: looks for the helper rather than waiting to hear it, and
// goes straight on to pairing with what it finds - unless it is the PC this
// console is already paired with, which just reconnects.
static void ScanForPcHelperInDialog()
{
    BeginProgressDialog();
    ScanProgress(0, 253);
    // Not two scans at once: they'd need more sockets than XNet has.
    while (g_helperAutoScanRunning != 0)
    {
        ScanProgress(0, 253);
        Sleep(50);
    }
    char id[32], name[64];
    const PcHelperScanResult result = PcHelperScan(id, sizeof(id), name, sizeof(name), ScanProgress);
    if (result == SCAN_NO_NETWORK)
    {
        HelperOutcome(Tr(STR_NO_HELPER_FOUND), Tr(STR_CHECK_THE_CONSOLES_NETWORK_CONNECTION), NULL);
        return;
    }
    if (result == SCAN_NOT_FOUND)
    {
        HelperOutcome(Tr(STR_NO_HELPER_FOUND), Tr(STR_MAKE_SURE_OMNI360_HELPER_IS_RUNNING),
                      Tr(STR_IF_IT_IS_ALLOW_IT_THROUGH));
        return;
    }
    EndProgressDialog();

    char pairedId[32];
    GetSettingsPath(HELPER_ID_KEY, "", pairedId, sizeof(pairedId));
    if (pairedId[0] != '\0' && strcmp(pairedId, id) == 0)
    {
        SavePcHelperUrl();
        char message[128];
        TrFormat(message, sizeof(message), STR_CONNECTED_TO_AGAIN, name);
        message[sizeof(message) - 1] = '\0';
        ShowAlertUI(Tr(STR_FOUND_YOUR_PC), message, NULL, NULL, NULL);
        return;
    }
    PairPcHelperInDialog();
}

static void ScanForPcHelper()
{
    HoldDialogBackdrop(); // Settings stays behind every card of it
    ScanForPcHelperInDialog();
    ReleaseDialogBackdrop();
}

static void TogglePcHelperUse()
{
    if (!SetSettingsValue(HELPER_USE_KEY, PcHelperUseSetting() ? "off" : "yes"))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    ApplyPcHelperSettings();
}

// On loads the plugin now, and says whether it's there; off can't take it
// out of the system again, so it says it goes when the console restarts.
static void ToggleGuideHome()
{
    const bool on = !GuideHomeOn();
    if (!SetSettingsValue(GUIDE_HOME_KEY, on ? "yes" : "off"))
    {
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
        return;
    }
    if (!on)
    {
        ShowShellToast(Tr(STR_GUIDE_HOME_OFF), Tr(STR_GUIDE_HOME_OFF_DETAIL), UI_TOAST_INFO);
        return;
    }
    switch (LoadGuidePlugin())
    {
    case GUIDE_PLUGIN_LOADED:
    case GUIDE_PLUGIN_ALREADY:
        ShowShellToast(Tr(STR_GUIDE_HOME_ON), Tr(STR_GUIDE_HOME_ON_DETAIL), UI_TOAST_SUCCESS);
        break;
    case GUIDE_PLUGIN_NOVA:
        ShowAlertUI(Tr(STR_GUIDE_HOME), Tr(STR_GUIDE_HOME_NOVA), NULL, NULL, NULL);
        break;
    case GUIDE_PLUGIN_NO_DASHLAUNCH:
        ShowAlertUI(Tr(STR_GUIDE_HOME), Tr(STR_GUIDE_HOME_NO_DASHLAUNCH), NULL, NULL, NULL);
        break;
    default:
        ShowAlertUI(Tr(STR_GUIDE_HOME), Tr(STR_GUIDE_HOME_FAILED), NULL, NULL, NULL);
        break;
    }
}

static void ToggleAutoScan()
{
    if (!SetSettingsValue(AUTOSCAN_KEY, AutoScanOn() ? "off" : "yes"))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
}

static void ToggleEjectAfterInstall()
{
    const bool on = !EjectAfterInstallSetting();
    if (!SetSettingsValue(EJECT_KEY, on ? "yes" : "off"))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    SetEjectAfterInstall(on);
}

// Left and right on Home's background row. The picked wallpaper is one of
// the steps once there is one.
static int HomeBackgroundSteps()
{
    return UI_HOME_BG_COUNT; // Wallpaper too before one's picked: its row picks one
}

static void StepHomeBackground(int step)
{
    int mode = HomeBackgroundSetting();
    if (mode >= HomeBackgroundSteps())
        mode = UI_HOME_BG_SOLID; // its wallpaper has gone; it showed the solid colour
    mode += step;
    if (mode < 0 || mode >= HomeBackgroundSteps())
        return;
    if (!SetSettingsValue(HOME_BACKGROUND_KEY, kHomeBackgroundNames[mode]))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    UiSetHomeBackground(mode);
    if (mode == UI_HOME_BG_CUSTOM)
        RequestHomeWallpaper();
}

static void ToggleCaseBanner()
{
    const bool on = !CaseBannerSetting();
    if (!SetSettingsValue(CASE_BANNER_KEY, on ? "" : "off"))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    UiSetCaseBanner(on);
}

static void ToggleUiSounds()
{
    const bool on = !UiSoundsSetting();
    if (!SetSettingsValue(SOUNDS_KEY, on ? "yes" : "off"))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    SetUiSoundsOn(on);
}


// Left and right on "Updates at start": don't check, check, install -
// stopping at either end, like the clock. Kept as the two lines
// settings.txt already had, check-updates and auto-update.
static void StepUpdatesAtStart(int step)
{
    const int next = UpdatesAtStart() + step;
    if (next < 0 || next >= UPDATES_AT_START_COUNT)
        return;
    bool saved = SetSettingsValue(UPDATE_CHECK_KEY, next != UPDATES_AT_START_OFF ? "yes" : "off");
    saved = SetSettingsValue(AUTO_UPDATE_KEY, next == UPDATES_AT_START_INSTALL ? "yes" : "off") && saved;
    if (!saved)
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
}

static void ToggleFtp()
{
    const bool on = !FtpSetting();
    if (!SetSettingsValue(FTP_KEY, on ? "yes" : "off"))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    if (!on)
        StopFtpServer(3000);
    else if (!StartFtpFromSettings())
        ShowMessageUI(Tr(STR_FTP_DIDNT_START), Tr(STR_PORT_21_MAY_BE_IN_USE), NULL);
}

static void SetClockNow();

// At start, on or off - and on sets it now too, as there's no Set now beside
// it any more.
static void ToggleClockSync()
{
    const bool on = !ClockSyncAtStart();
    if (!SetSettingsValue(CLOCK_SYNC_KEY, on ? "yes" : "off"))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
    else if (on)
        SetClockNow();
}

#define MAX_SIGN_IN_PROFILES 32

// A in Settings: Off, or one of the profiles on the console's drives.
static void PickSignInProfile()
{
    static ProfileEntry profiles[MAX_SIGN_IN_PROFILES];
    const int count = ListProfiles(profiles, MAX_SIGN_IN_PROFILES);
    if (count == 0)
    {
        ShowMessageUI(Tr(STR_NO_PROFILES_FOUND), Tr(STR_CREATE_A_PROFILE_FROM_THE_GUIDE), NULL);
        return;
    }

    const unsigned long long current = SignInProfileSetting();
    const char *labels[MAX_SIGN_IN_PROFILES + 1];
    int icons[MAX_SIGN_IN_PROFILES + 1];
    labels[0] = Tr(STR_SIGN_IN_OFF);
    int focus = 0;
    for (int i = 0; i < count; ++i)
    {
        labels[i + 1] = profiles[i].gamertag;
        if (profiles[i].xuid == current)
            focus = i + 1;
    }
    // A tick on the current choice, as Language has.
    for (int i = 0; i <= count; ++i)
        icons[i] = (i == focus) ? UI_ICON_CHECK : UI_ICON_NONE;

    const int picked = ShowAlertListUI(Tr(STR_SIGN_IN_AT_START), Tr(STR_THIS_PROFILE_IS_SIGNED_IN), labels, NULL,
                                       count + 1, focus, icons);
    if (picked < 0)
        return;

    char value[32];
    if (picked == 0)
        strcpy(value, "off");
    else
        _snprintf(value, sizeof(value), "%016llX", profiles[picked - 1].xuid);
    value[sizeof(value) - 1] = '\0';
    if (!SetSettingsValue(SIGN_IN_KEY, value))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
}

// What the Settings row's button says: the profile's gamertag, or Off - or
// the XUID itself for one no longer on any drive, so it isn't mistaken for
// Off while it still sits in settings.txt.
static void SignInProfileLabel(char *out, size_t outSize)
{
    const unsigned long long xuid = SignInProfileSetting();
    if (xuid == 0)
    {
        _snprintf(out, outSize, "%s", Tr(STR_SIGN_IN_OFF));
        out[outSize - 1] = '\0';
        return;
    }
    static ProfileEntry profiles[MAX_SIGN_IN_PROFILES];
    const int count = ListProfiles(profiles, MAX_SIGN_IN_PROFILES);
    for (int i = 0; i < count; ++i)
    {
        if (profiles[i].xuid == xuid)
        {
            _snprintf(out, outSize, "%s", profiles[i].gamertag);
            out[outSize - 1] = '\0';
            return;
        }
    }
    _snprintf(out, outSize, "%016llX", xuid);
    out[outSize - 1] = '\0';
}

// How far the clock was out, in the largest unit that reads naturally.
static void FormatClockOffset(char *out, size_t outSize, long long offset)
{
    long long size = offset < 0 ? -offset : offset;
    StringId unit = STR_CLOCK_SECONDS;
    if (size >= 2 * 86400)
    {
        size /= 86400;
        unit = STR_CLOCK_DAYS;
    }
    else if (size >= 2 * 3600)
    {
        size /= 3600;
        unit = STR_CLOCK_HOURS;
    }
    else if (size >= 2 * 60)
    {
        size /= 60;
        unit = STR_CLOCK_MINUTES;
    }
    char amount[48];
    TrFormat(amount, sizeof(amount), unit, TrNum((long)size));
    amount[sizeof(amount) - 1] = '\0';
    TrFormat(out, outSize, offset > 0 ? STR_CLOCK_WAS_BEHIND : STR_CLOCK_WAS_AHEAD, amount);
    out[outSize - 1] = '\0';
}

// Set now, in Settings: asks while a status frame is up - a few seconds at
// most - and says what happened.
static void SetClockNow()
{
    RenderStatusFrame(Tr(STR_SETTING_THE_CLOCK), Tr(STR_ASKING_POOL_NTP_ORG), NULL);
    long long offset = 0;
    switch (SyncClock(&offset))
    {
    case CLOCK_SYNC_ALREADY_RIGHT:
        ShowMessageUI(Tr(STR_CLOCK_IS_RIGHT), Tr(STR_THE_CLOCK_WAS_ALREADY_RIGHT), NULL);
        break;
    case CLOCK_SYNC_SET:
    {
        char message[96];
        FormatClockOffset(message, sizeof(message), offset);
        ShowMessageUI(Tr(STR_CLOCK_SET), message, NULL);
        break;
    }
    case CLOCK_SYNC_NO_ANSWER:
        ShowMessageUI(Tr(STR_CLOCK_NOT_SET), Tr(STR_THE_TIME_SERVER_DIDNT_ANSWER),
                      Tr(STR_CHECK_THE_CONSOLES_NETWORK_CONNECTION));
        break;
    default:
        ShowMessageUI(Tr(STR_CLOCK_NOT_SET), Tr(STR_THE_CONSOLE_REFUSED_THE_NEW_TIME), NULL);
        break;
    }
}

static void RemoveKeys(SettingsOutcome &outcome)
{
    if (!ShowConfirmUI(Tr(STR_SIGN_OUT_QUESTION), Tr(STR_SIGN_OUT_HELP), NULL, Tr(STR_SIGN_OUT)))
        return;

    ForgetSavedKeys();
    if (remove(CREDENTIALS_FILE) != 0)
    {
        ShowMessageUI(Tr(STR_COULD_NOT_REMOVE), Tr(STR_ARCHIVEORGKEYS_TXT_COULD_NOT_BE_2), NULL);
        return;
    }

    dprintf("Signed out of archive.org: saved keys removed\n");
    outcome.keysChanged = true;
    ShowShellToast(Tr(STR_SIGNED_OUT), Tr(STR_SIGN_IN_BANNER), UI_TOAST_INFO);
}

// The settings page, as GameListUI's SettingsRowView rows: the library
// folders under a heading with Add folder and Change install folder, then
// one line a setting. Rebuilt whenever something may have changed it, rather
// than every frame - each rebuild reads the keys file.
#define MAX_SETTINGS_ROWS (12 + MAX_FOLDER_ROWS)
#define SETTINGS_MIDDOT "  \xC2\xB7  "

struct SettingsPage
{
    int count;
    SettingsRowView rows[MAX_SETTINGS_ROWS];
    SettingsRow actions[MAX_SETTINGS_ROWS][SETTINGS_MAX_CONTROLS]; // what A on each control does
    int args[MAX_SETTINGS_ROWS]; // a library folder row's index into g_folderRows

    char placeStatus[5][MAX_TEXT_LENGTH + 64]; // "Where new things go": each kind's folder
    char folderLabel[MAX_FOLDER_ROWS][64];     // a Content folder's row: "Hdd1 · Content folder"
    char folderKinds[MAX_FOLDER_ROWS][48];     // an automatic folder's kinds, in the column a picker has
    char subtitle[128];                        // under the section's name, or empty
    char folderStatus[MAX_FOLDER_ROWS][96];
    char folderHelp[MAX_FOLDER_ROWS][128];
    char keysStatus[64];
    char helperStatus[96];
    int helperShown;     // the PcHelperStatus helperStatus was made from, and
    char helperName[64]; // the PC's name then - see SettingsHelperChanged
    char ftpStatus[128];
    char ftpHelp[320];
    char updatesStatus[96];
    char updatesHelp[96];
    char cacheStatus[48];
    LONG cacheShown; // the g_cacheGeneration cacheStatus was made from

    int section;  // a SettingsSection: which one the rows are
    int focusRow;
    int focusCol;
    float scroll;
};

static SettingsRowView &AddSettingsRow(SettingsPage &page, SettingsRowKind kind, const char *label)
{
    SettingsRowView &row = page.rows[page.count];
    memset(&row, 0, sizeof(row));
    row.kind = kind;
    row.label = label;
    for (int c = 0; c < SETTINGS_MAX_CONTROLS; ++c)
        page.actions[page.count][c] = SETTINGS_ROW_NONE;
    page.args[page.count] = -1;
    page.count++;
    return row;
}

static void AddSettingsControl(SettingsPage &page, SettingsControlKind kind, const char *label, SettingsRow action,
                               const char *help)
{
    SettingsRowView &row = page.rows[page.count - 1];
    if (row.controlCount >= SETTINGS_MAX_CONTROLS)
        return;
    SettingsControlView &c = row.controls[row.controlCount];
    memset(&c, 0, sizeof(c));
    c.kind = kind;
    c.label = label;
    c.help = help;
    page.actions[page.count - 1][row.controlCount] = action;
    row.controlCount++;
}

// A row the D-pad stops on: anything but a heading with nothing on it.
// A row with nothing to press - a heading, or a line that only tells you
// something (Console software) - is passed over. A folder row always takes
// focus: A on it scans or stops scanning.
static bool SettingsRowFocusable(const SettingsRowView &row)
{
    return row.kind == SETTINGS_VIEW_FOLDER || row.controlCount > 0;
}

// Settings' sections, down its sidebar. Each one's rows are built on their own.
enum SettingsSection
{
    SETTINGS_SECTION_GENERAL,
    SETTINGS_SECTION_PERSONALIZE,
    SETTINGS_SECTION_ASSETS,
    SETTINGS_SECTION_STORAGE,
    SETTINGS_SECTION_LANGUAGE,
    SETTINGS_SECTION_ABOUT,
    SETTINGS_SECTION_COUNT
};

static const StringId kSettingsSectionIds[SETTINGS_SECTION_COUNT] =
{
    STR_SETTINGS_GENERAL,
    STR_SETTINGS_PERSONALIZE,
    STR_SETTINGS_ASSETS,
    STR_SETTINGS_STORAGE,
    STR_SETTINGS_LANGUAGE,
    STR_SETTINGS_ABOUT
};
// Looked up when the sidebar is drawn, so they follow the language.
static const char *kSettingsSectionNames[SETTINGS_SECTION_COUNT];

// Something not built yet: its name, "Coming soon", and nothing to press.
static void AddComingSoonRow(SettingsPage &page, const char *label, const char *help)
{
    SettingsRowView &row = AddSettingsRow(page, SETTINGS_VIEW_LINE, label);
    row.status = Tr(STR_COMING_SOON);
    row.help = help;
}

static void FormatKernelVersion(char *out, size_t outSize); // with the System popup

// ---------------------------------------------------------------------------
// Storage: sizes per title per drive, read on a thread (StorageScan.h)
// ---------------------------------------------------------------------------

// The library's folders and folder games, handed to the scan. False if one
// is already running.
static void FillStorageRequest(const Library &lib, const char *gamesPath, StorageScanRequest &request)
{
    memset(&request, 0, sizeof(request));
    _snprintf(request.roots[request.rootCount++], sizeof(request.roots[0]), "%s", gamesPath);
    for (int p = 0; p < g_moreGamesPathCount && request.rootCount < STORAGE_MAX_ROOTS; ++p)
        _snprintf(request.roots[request.rootCount++], sizeof(request.roots[0]), "%s", g_moreGamesPaths[p]);
    for (int i = 0; i < lib.count && request.folderCount < STORAGE_MAX_FOLDERS; ++i)
    {
        if (!lib.games[i].folder)
            continue;
        StorageFolderGame &f = request.folders[request.folderCount++];
        f.titleId = lib.games[i].titleId;
        _snprintf(f.path, sizeof(f.path), "%s", lib.games[i].packagePath);
        f.path[sizeof(f.path) - 1] = '\0';
    }
}

static bool BeginStorageScan(const Library &lib, const char *gamesPath)
{
    static StorageScanRequest request; // too big for the stack
    FillStorageRequest(lib, gamesPath, request);
    return StartStorageScan(request);
}

// The library's folders handed to StorageScan whenever the library changes,
// so a game page can look for its game before Storage was ever opened.
static void NoteStorageFolders(const Library &lib, const char *gamesPath)
{
    static int noted = -1;
    if (noted == g_libraryGeneration)
        return;
    noted = g_libraryGeneration;
    static StorageScanRequest request;
    FillStorageRequest(lib, gamesPath, request);
    SetStorageScanFolders(request);
}

// A title's name for the scan's log: the library's - which names Original
// Xbox games too - then the bundled list's.
static const Library *g_storageNamesFrom = NULL;
static const char *StorageTitleName(unsigned long titleId)
{
    for (int i = 0; g_storageNamesFrom != NULL && i < g_storageNamesFrom->count; ++i)
    {
        if (g_storageNamesFrom->games[i].titleId == titleId)
            return g_storageNamesFrom->games[i].displayName;
    }
    return LookupTitleName(titleId);
}

// A finished scan, into the log once - for checking it against the drive
// before there's a page to show it.
static void PollStorageScan(const Library &lib)
{
    static int logged = 0;
    const StorageSnapshot *snap = StorageSnapshotAcquire();
    const int generation = snap != NULL ? snap->generation : 0;
    if (snap != NULL)
        StorageSnapshotRelease();
    if (generation != 0 && generation != logged)
    {
        logged = generation;
        g_storageNamesFrom = &lib;
        LogStorageSnapshot(StorageTitleName);
        g_storageNamesFrom = NULL;
    }
}

// A games folder's status while the library is read: the one being read
// says how many it's found so far; the rest only that a read is going, as
// their counts are the last read's until it's done.
static void ScanningRowStatus(const ScanProgressSnapshot &progress, const char *path, char *out, size_t outSize)
{
    if (progress.running && progress.apps)
        TrFormat(out, outSize, STR_SCANNING_ELLIPSIS);
    else if (progress.running && _stricmp(progress.path, path) == 0)
    {
        char games[48];
        TrCount(games, sizeof(games), STR_COUNT_GAME, STR_COUNT_GAMES, progress.folderGames);
        games[sizeof(games) - 1] = '\0';
        TrFormat(out, outSize, STR_SCANNING_SO_FAR, games);
    }
    else
        TrFormat(out, outSize, STR_SCANNING_ELLIPSIS);
    out[outSize - 1] = '\0';
}

// ---------------------------------------------------------------------------
// The art cache: Settings > Library > Clear cache
// ---------------------------------------------------------------------------
//
// Box art in game:\Covers, and the Store's pictures and catalog entries in
// game:\Store - everything there but Installed.txt, which says which version
// of each game Omni360 installed, and featured.json. All of it downloads
// again as it's needed. Wallpapers stay: the one picked for Home is there.

static const char *const kCacheDirs[] = { "game:\\Covers", "game:\\Store" };

// Whether a file in a cache folder is cache, not a record kept there.
static bool IsCacheFile(const char *name)
{
    return _stricmp(name, "Installed.txt") != 0 && _stricmp(name, "featured.json") != 0;
}

// Every cache file's size, or - with remove - each removed, adding up what it
// freed. Only files straight in the folders: there are no others.
static unsigned long long WalkCache(bool remove)
{
    unsigned long long total = 0;
    for (int d = 0; d < sizeof(kCacheDirs) / sizeof(kCacheDirs[0]); ++d)
    {
        char pattern[64];
        _snprintf(pattern, sizeof(pattern), "%s\\*", kCacheDirs[d]);
        pattern[sizeof(pattern) - 1] = '\0';
        WIN32_FIND_DATAA found;
        HANDLE h = FindFirstFileA(pattern, &found);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        do
        {
            if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !IsCacheFile(found.cFileName))
                continue;
            const unsigned long long size = ((unsigned long long)found.nFileSizeHigh << 32) | found.nFileSizeLow;
            if (remove)
            {
                char path[300];
                _snprintf(path, sizeof(path), "%s\\%s", kCacheDirs[d], found.cFileName);
                path[sizeof(path) - 1] = '\0';
                if (!DeleteFileA(path))
                    continue; // in use - a picture being saved right now
            }
            total += size;
        } while (FindNextFileA(h, &found));
        FindClose(h);
    }
    return total;
}

// Measured off the UI thread - a few thousand files - and shown when it's
// done: g_cacheGeneration goes up each time, which rebuilds the row.
static unsigned long long g_cacheBytes = 0;
static volatile LONG g_cacheGeneration = 0; // 0: never measured
static volatile LONG g_cacheMeasuring = 0;
static DWORD g_cacheMeasuredAt = 0;

static DWORD WINAPI MeasureCacheEntry(LPVOID)
{
    const unsigned long long bytes = WalkCache(false);
    g_cacheBytes = bytes;
    g_cacheMeasuredAt = GetTickCount();
    InterlockedIncrement(&g_cacheGeneration);
    InterlockedExchange(&g_cacheMeasuring, 0);
    return 0;
}

// Measures again, unless it's measuring now or measured in the last half
// minute - the row asks each time it's built. force: after clearing it.
static void MeasureCache(bool force)
{
    if (g_cacheMeasuring != 0 ||
        (!force && g_cacheGeneration != 0 && GetTickCount() - g_cacheMeasuredAt < 30000))
        return;
    InterlockedExchange(&g_cacheMeasuring, 1);
    HANDLE thread = CreateThread(NULL, 64 * 1024, MeasureCacheEntry, NULL, 0, NULL);
    if (thread == NULL)
        InterlockedExchange(&g_cacheMeasuring, 0);
    else
        CloseHandle(thread);
}

// The Clear button: asked first, as everything comes down again after.
static void ClearArtCache()
{
    char size[32] = "", message[256];
    FormatBytes(g_cacheBytes, size, sizeof(size));
    TrFormat(message, sizeof(message), STR_CLEAR_CACHE_MESSAGE, size);
    if (!ShowConfirmUI(Tr(STR_CLEAR_CACHE_QUESTION), message, NULL, Tr(STR_CLEAR)))
        return;

    RenderStatusFrame(Tr(STR_CLEARING_CACHE), NULL, NULL);
    const unsigned long long freed = WalkCache(true);
    dprintf("[cache] cleared %I64u bytes\n", freed);
    FormatBytes(freed, size, sizeof(size));
    TrFormat(message, sizeof(message), STR_STORAGE_FREED, size);
    ShowShellToast(Tr(STR_CACHE_CLEARED), message, UI_TOAST_SUCCESS);
    MeasureCache(true);
}

static void BuildSettingsPage(SettingsPage &page, const Library &lib, const char *gamesPath)
{
    std::string accessKey, secretKey;
    const bool haveKeys = LoadSavedKeys(accessKey, secretKey);
    page.count = 0;
    page.subtitle[0] = '\0';
    if (page.section < 0 || page.section >= SETTINGS_SECTION_COUNT)
        page.section = SETTINGS_SECTION_GENERAL;

    // On every rebuild, as before the sections: the folder list stays current
    // whichever section is showing.
    BuildLibraryFolders(gamesPath);
    FindLibraryFolders(lib);

    if (page.section == SETTINGS_SECTION_STORAGE)
    {
        // No rows: the Storage page itself is drawn in the section's place
        // (the Settings branch of the draw and input code).
    }

    // Library: the folders it's read from, then Refresh below.
    if (page.section == SETTINGS_SECTION_ASSETS)
    {
        {
            int apps = 0;
            for (int sh = 0; sh < SHELF_COUNT && g_shelvesRead; ++sh)
                apps += g_shelves[sh].count;
            char games[48], appsText[48];
            TrCount(games, sizeof(games), STR_COUNT_GAME, STR_COUNT_GAMES, lib.count);
            TrCount(appsText, sizeof(appsText), STR_COUNT_APP, STR_COUNT_APPS, apps);
            games[sizeof(games) - 1] = appsText[sizeof(appsText) - 1] = '\0';
            _snprintf(page.subtitle, sizeof(page.subtitle), "%s" SETTINGS_MIDDOT "%s", games, appsText);
            page.subtitle[sizeof(page.subtitle) - 1] = '\0';
        }

        // --- Where new things go ---
        // One row a kind, always all of them: where the Store, disc installs
        // and the Homebrew store put what they bring. A is Change.
        AddSettingsRow(page, SETTINGS_VIEW_HEADING, Tr(STR_WHERE_NEW_THINGS_GO));
        {
            FolderDisplayName(gamesPath, page.placeStatus[0], sizeof(page.placeStatus[0]));
            AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_NAV_GAMES)).status = page.placeStatus[0];
            AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_CHANGE), SETTINGS_ROW_GAMES_FOLDER,
                               Tr(STR_PLACE_GAMES_HELP));

            // A drive's what's picked, so a drive's what it shows.
            DriveOfPath(g_contentBase, page.placeStatus[1], sizeof(page.placeStatus[1]));
            page.placeStatus[1][strcspn(page.placeStatus[1], ":")] = '\0';
            AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_PLACE_ADDONS)).status = page.placeStatus[1];
            AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_CHANGE), SETTINGS_ROW_ADDONS_DRIVE,
                               Tr(STR_PLACE_ADDONS_HELP));

            static const FolderKind kinds[3] = { FOLDER_APPS, FOLDER_HOMEBREW, FOLDER_EMULATORS };
            for (int k = 0; k < 3; ++k)
            {
                char *status = page.placeStatus[2 + k];
                char install[MAX_TEXT_LENGTH];
                int depth;
                bool isSet;
                KindInstallFolder(kinds[k], install, sizeof(install), &depth, &isSet);
                if (FolderExistsRecently(install))
                    FolderDisplayName(install, status, sizeof(page.placeStatus[0]));
                else
                    TrFormat(status, sizeof(page.placeStatus[0]), STR_MADE_ON_FIRST_INSTALL, install);
                status[sizeof(page.placeStatus[0]) - 1] = '\0';
                AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(kFolderKindPages[kinds[k]])).status = status;
                AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_CHANGE), SETTINGS_ROW_KIND_INSTALL,
                                   Tr(STR_PLACE_KIND_HELP));
                page.args[page.count - 1] = kinds[k];
            }
        }
        for (int i = 0; i < 5; ++i)
            page.placeStatus[i][sizeof(page.placeStatus[i]) - 1] = '\0';

        // --- Where Omni360 looks ---
        // As Aurora's Manage Paths: adding one, reading them all again, and
        // whether that happens at start. A folder's own things - its scan
        // depth, another in its place, removing it - are A on its row.
        AddSettingsRow(page, SETTINGS_VIEW_HEADING, Tr(STR_WHERE_OMNI360_LOOKS));
        AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_ADD_PATH), SETTINGS_ROW_ADD_FOLDER,
                           Tr(STR_PICK_ANOTHER_FOLDER_OF_GAMES));
        AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_SCAN_NOW), SETTINGS_ROW_SCAN_NOW,
                           Tr(STR_SCAN_NOW_HELP));
        AddSettingsControl(page, SETTINGS_CONTROL_CHECK, Tr(STR_AUTOSCAN), SETTINGS_ROW_AUTOSCAN,
                           Tr(STR_AUTOSCAN_HELP));
        page.rows[page.count - 1].controls[2].on = AutoScanOn();

        ScanProgressSnapshot progress;
        ScanProgressGet(&progress);

        // Every folder looked in. The ones that are there whatever you do -
        // where a kind installs, a drive's Content folder - say why, in blue,
        // and can't be removed or changed here.
        for (int i = 0; i < g_folderRowCount; ++i)
        {
            const LibraryFolderRow &folder = g_folderRows[i];
            char *status = page.folderStatus[i];
            const size_t statusSize = sizeof(page.folderStatus[i]);
            char *help = page.folderHelp[i];
            const size_t helpSize = sizeof(page.folderHelp[i]);
            const FolderKind shownKind = ShownFolderKind(folder);
            const char *kindName = Tr(kFolderKindPages[shownKind]);
            FolderDisplayName(folder.path, page.folderLabel[i], sizeof(page.folderLabel[i]));
            SettingsRowView &row = AddSettingsRow(page, SETTINGS_VIEW_FOLDER,
                                                  folder.content ? page.folderLabel[i] : folder.path);
            page.args[page.count - 1] = i;
            if (folder.role == FOLDER_ROLE_ADDED || folder.installs != 0)
                page.actions[page.count - 1][0] = SETTINGS_ROW_LIBRARY_FOLDER;

            // Its counts, a kind at a time - a folder can be looked in for
            // games and apps both.
            status[0] = '\0';
            bool scanning = false;
            for (int k = 0; k < FOLDER_KIND_COUNT; ++k)
            {
                const int found = folder.counts[k];
                if (found == FOLDER_COUNT_NONE)
                    continue;
                if (found < 0 || (progress.running && (k == FOLDER_GAMES) != progress.apps))
                {
                    scanning = true;
                    continue;
                }
                char part[48];
                if (k == FOLDER_GAMES)
                    TrCount(part, sizeof(part), STR_COUNT_GAME, STR_COUNT_GAMES, found);
                else if (k == FOLDER_EMULATORS)
                    TrCount(part, sizeof(part), STR_COUNT_EMULATOR, STR_COUNT_EMULATORS, found);
                else // apps and homebrew: apps, as their pages show them
                    TrCount(part, sizeof(part), STR_COUNT_APP, STR_COUNT_APPS, found);
                part[sizeof(part) - 1] = '\0';
                const size_t used = strlen(status);
                _snprintf(status + used, statusSize - used, "%s%s", used > 0 ? SETTINGS_MIDDOT : "", part);
            }
            if (scanning)
                ScanningRowStatus(progress, folder.path, status, statusSize);
            TrFormat(help, helpSize, STR_FOLDER_SHOWN_HELP, Tr(kFolderKindPages[folder.kind]));

            if (!folder.exists)
            {
                TrFormat(status, statusSize, STR_NOT_FOUND);
                row.missing = true;
                TrFormat(help, helpSize, STR_FOLDER_GONE_HELP);
            }
            else if (folder.role == FOLDER_ROLE_ALWAYS)
            {
                // Looked in whatever you do: it says so, and the help line
                // says why - a kind installs there, or it's the console's.
                char counts[96];
                _snprintf(counts, sizeof(counts), "%s", status);
                counts[sizeof(counts) - 1] = '\0';
                // Quietly: most rows are this, so it's the ordinary case,
                // not the one to look at.
                _snprintf(status, statusSize, "%s%s%s", Tr(STR_ALWAYS_LOOKED_IN), counts[0] ? SETTINGS_MIDDOT : "",
                          counts);
                if (folder.installs & 1u)
                    TrFormat(help, helpSize, STR_GAMES_FOLDER_LOCKED_HELP);
                else if (folder.installs != 0)
                    TrFormat(help, helpSize, STR_KIND_FOLDER_LOCKED_HELP, Tr(kFolderKindPages[RowDepthKind(folder)]));
                else
                    TrFormat(help, helpSize, STR_CONTENT_FOLDER_HELP_PATH, folder.path);
            }
            if (folder.depth != FOLDER_GAME_DEPTH && !folder.content)
            {
                // Its depth after the count, when it isn't the usual one.
                char depth[32];
                TrFormat(depth, sizeof(depth), STR_DEPTH_N, TrNum(folder.depth));
                depth[sizeof(depth) - 1] = '\0';
                const size_t used = strlen(status);
                _snprintf(status + used, statusSize - used, SETTINGS_MIDDOT "%s", depth);
            }
            status[statusSize - 1] = '\0';
            help[helpSize - 1] = '\0';
            row.status = status;
            row.help = help;

            // What it holds, beside it, as Disc read speed's value is. A
            // folder that's looked in whatever you do shows its kinds there
            // too, fixed - so every row's counts and kinds line up.
            if (folder.role != FOLDER_ROLE_ADDED)
            {
                char *kinds = page.folderKinds[i];
                kinds[0] = '\0';
                for (int k = 0; k < FOLDER_KIND_COUNT; ++k)
                {
                    if (folder.counts[k] == FOLDER_COUNT_NONE)
                        continue;
                    const size_t used = strlen(kinds);
                    _snprintf(kinds + used, sizeof(page.folderKinds[i]) - used, "%s%s", used > 0 ? " + " : "",
                              Tr(kFolderKindPages[k]));
                }
                kinds[sizeof(page.folderKinds[i]) - 1] = '\0';
                SettingsControlView &fixed = row.controls[0];
                memset(&fixed, 0, sizeof(fixed));
                fixed.kind = SETTINGS_CONTROL_VALUE;
                fixed.label = kinds;
                fixed.fixedValue = true;
                fixed.compact = true;
                row.controlCount = 1;
                continue;
            }
            SettingsControlView &c = row.controls[0];
            memset(&c, 0, sizeof(c));
            c.kind = SETTINGS_CONTROL_VALUE;
            c.label = kindName;
            c.valueIndex = shownKind;
            c.valueCount = FOLDER_KIND_COUNT;
            c.compact = true;
            row.controlCount = 1;
        }
    }

    // Personalize: the theme, its accent, and Home's wallpaper. Left and
    // right change the first two, and the page changes with them.
    if (page.section == SETTINGS_SECTION_PERSONALIZE)
    {
        {
            // The theme and its accent are in Edit Home, with the colours
            // that start from them.

            const StringId sizeNames[UI_TEXT_SIZE_COUNT] = { STR_TEXT_SIZE_SMALL, STR_TEXT_SIZE_MEDIUM,
                                                             STR_TEXT_SIZE_LARGE };
            const int size = TextSizeSetting();
            AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_TEXT_SIZE));
            AddSettingsControl(page, SETTINGS_CONTROL_VALUE, Tr(sizeNames[size]), SETTINGS_ROW_TEXT_SIZE,
                               Tr(STR_TEXT_SIZE_HELP));
            {
                SettingsControlView &c = page.rows[page.count - 1].controls[0];
                c.valueIndex = size;
                c.valueCount = UI_TEXT_SIZE_COUNT;
            }

            // What the games are drawn as is Home's, in Edit Home; Games + Apps
            // has covers, as the Store does.
        }

        // The theme: a whole look, picked from a list - Edit Home changes it
        // from there.
        {
            // Static: the row keeps this pointer and draws from it later.
            static char inUse[64];
            ThemeInUse(inUse, sizeof(inUse));
            AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_THEME));
            AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, inUse, SETTINGS_ROW_THEME, Tr(STR_THEMES_HELP));
        }

        // Everything about Home itself - its games, its background, what's
        // round its edges - is in Edit Home, on Home.
        AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_EDIT_HOME));
        AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_EDIT_HOME_BUTTON), SETTINGS_ROW_EDIT_HOME,
                           Tr(STR_EDIT_HOME_HELP));


        AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_NAVIGATION_SOUNDS));
        AddSettingsControl(page, SETTINGS_CONTROL_CHECK, NULL, SETTINGS_ROW_SOUNDS,
                           Tr(STR_A_SOFT_TICK_AS_YOU));
        page.rows[page.count - 1].controls[0].on = UiSoundsSetting();
    }

    if (page.section == SETTINGS_SECTION_GENERAL)
    {
        // In three groups, under headings as Library's rows are.
        AddSettingsRow(page, SETTINGS_VIEW_HEADING, Tr(STR_HEADING_ACCOUNT));
        // Signed in or not - however the keys got there. Neither key is shown.
        TrFormat(page.keysStatus, sizeof(page.keysStatus), haveKeys ? STR_SIGNED_IN_STATUS : STR_NOT_SIGNED_IN_STATUS);
        page.keysStatus[sizeof(page.keysStatus) - 1] = '\0';
        AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_ARCHIVE_ORG_ROW)).status = page.keysStatus;
        AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, haveKeys ? Tr(STR_CHANGE) : Tr(STR_SIGN_IN), SETTINGS_ROW_KEYS,
                           haveKeys ? Tr(STR_CHANGE_ACCOUNT_HELP) : Tr(STR_SIGN_IN_ROW_HELP));
        if (haveKeys)
            AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_SIGN_OUT), SETTINGS_ROW_REMOVE_KEYS,
                               Tr(STR_SIGN_OUT_HELP));

        {
            static char signInLabel[32];
            SignInProfileLabel(signInLabel, sizeof(signInLabel));
            // The profile as the row's status, and a button that says
            // what it does - not one labelled with the value.
            AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_SIGN_IN_AT_START)).status = signInLabel;
            AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_CHANGE), SETTINGS_ROW_SIGN_IN,
                               Tr(STR_SIGNS_THIS_PROFILE_IN_WHEN));
        }


        AddSettingsRow(page, SETTINGS_VIEW_HEADING, Tr(STR_HEADING_DISCS));
        // How fast a disc install reads: left and right change it.
        const char *const speedNames[DISC_SPEED_FULL] = { Tr(STR_SPEED_SLOWEST), Tr(STR_SPEED_SLOW), Tr(STR_SPEED_FAST),
                                                           Tr(STR_SPEED_FULL) };
        const int speed = DiscSpeedSetting();
        AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_DISC_READ_SPEED));
        AddSettingsControl(page, SETTINGS_CONTROL_VALUE, speedNames[speed - 1], SETTINGS_ROW_NONE,
                           speed == DISC_SPEED_FULL
                               ? Tr(STR_THE_FASTEST_IF_A_DISC)
                               : Tr(STR_SLOWER_AND_GENTLER_ON_A));
        {
            SettingsControlView &c = page.rows[page.count - 1].controls[0];
            c.valueIndex = speed - 1;
            c.valueCount = DISC_SPEED_FULL;
        }

        // How a Store download or a disc installs: left and right change it.
        const bool asFolder = InstallAsFolderSetting();
        AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_INSTALL_GAMES_AS));
        AddSettingsControl(page, SETTINGS_CONTROL_VALUE, asFolder ? Tr(STR_FOLDER_DEFAULT_XEX) : Tr(STR_GAMES_ON_DEMAND),
                           SETTINGS_ROW_INSTALL_TYPE, Tr(STR_STORE_AND_DISCS_OG_ALWAYS_GOD));
        {
            SettingsControlView &c = page.rows[page.count - 1].controls[0];
            c.valueIndex = asFolder ? 1 : 0;
            c.valueCount = 2;
        }

        AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_EJECT_DISC_AFTER_INSTALL));
        AddSettingsControl(page, SETTINGS_CONTROL_CHECK, NULL, SETTINGS_ROW_EJECT,
                           Tr(STR_OPENS_THE_TRAY_ONCE_A));
        page.rows[page.count - 1].controls[0].on = EjectAfterInstallSetting();


        AddSettingsRow(page, SETTINGS_VIEW_HEADING, Tr(STR_HEADING_NETWORK));
        // The PC helper: what's running, and pairing with it.
        {
            char pcName[64];
            const PcHelperStatus helper = GetPcHelperStatus(pcName, sizeof(pcName));
            page.helperShown = helper;
            strncpy(page.helperName, pcName, sizeof(page.helperName) - 1);
            page.helperName[sizeof(page.helperName) - 1] = '\0';
            switch (helper)
            {
            case PC_HELPER_PAIRED_ONLINE:
                TrFormat(page.helperStatus, sizeof(page.helperStatus), STR_HELPER_PAIRED_ONLINE, pcName);
                break;
            case PC_HELPER_PAIRED_OFFLINE:
                TrFormat(page.helperStatus, sizeof(page.helperStatus), STR_HELPER_PAIRED_OFFLINE);
                break;
            case PC_HELPER_FOUND:
                TrFormat(page.helperStatus, sizeof(page.helperStatus), STR_HELPER_FOUND, pcName);
                break;
            case PC_HELPER_UPDATE_HELPER:
                TrFormat(page.helperStatus, sizeof(page.helperStatus), STR_HELPER_UPDATE_HELPER, pcName);
                break;
            case PC_HELPER_UPDATE_APP:
                TrFormat(page.helperStatus, sizeof(page.helperStatus), STR_HELPER_UPDATE_APP, pcName);
                break;
            default:
                TrFormat(page.helperStatus, sizeof(page.helperStatus), STR_NOT_FOUND);
                break;
            }
            page.helperStatus[sizeof(page.helperStatus) - 1] = '\0';
            // A helper on another protocol keeps Use and Unpair when it's the
            // paired one; it comes back by itself once the older side updates.
            const bool paired = helper == PC_HELPER_PAIRED_ONLINE || helper == PC_HELPER_PAIRED_OFFLINE ||
                                ((helper == PC_HELPER_UPDATE_HELPER || helper == PC_HELPER_UPDATE_APP) &&
                                 PcHelperIsPaired());
            AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_PC_HELPER)).status = page.helperStatus;
            if (paired)
            {
                AddSettingsControl(page, SETTINGS_CONTROL_CHECK, Tr(STR_USE), SETTINGS_ROW_HELPER_USE,
                                   Tr(STR_STORE_DOWNLOADS_GO_THROUGH_YOUR_2));
                page.rows[page.count - 1].controls[0].on = PcHelperUseSetting();
                AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_UNPAIR), SETTINGS_ROW_HELPER_UNPAIR,
                                   Tr(STR_STOPS_USING_THIS_PC_YOU));
                // Paired, but nothing heard: its address may have changed.
                if (helper == PC_HELPER_PAIRED_OFFLINE)
                    AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_FIND_PC), SETTINGS_ROW_HELPER_SCAN,
                                       Tr(STR_LOOKS_FOR_YOUR_PC_AGAIN));
            }
            else if (helper == PC_HELPER_FOUND)
            {
                AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_PAIR), SETTINGS_ROW_HELPER_PAIR,
                                   Tr(STR_RUN_OMNI360_HELPER_ON_YOUR));
            }
            else
            {
                // Nothing heard, so nothing to pair with yet - go and look.
                AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_FIND_PC), SETTINGS_ROW_HELPER_SCAN,
                                   Tr(STR_LOOKS_FOR_OMNI360_HELPER_ON_YOUR));
            }
        }

        // FTP: where to point a PC, and what to sign in with, while it runs.
        {
            char user[64], password[64];
            FtpCredentials(user, sizeof(user), password, sizeof(password));
            char address[32] = "";
            XNADDR xna;
            memset(&xna, 0, sizeof(xna));
            const DWORD flags = XNetGetTitleXnAddr(&xna);
            if (flags != XNET_GET_XNADDR_PENDING && !(flags & XNET_GET_XNADDR_NONE) && xna.ina.s_addr != 0)
                XNetInAddrToString(xna.ina, address, sizeof(address));
            if (!FtpServerRunning())
                TrFormat(page.ftpStatus, sizeof(page.ftpStatus), FtpSetting() ? STR_FTP_NOT_RUNNING : STR_FTP_OFF);
            else if (address[0] == '\0')
                TrFormat(page.ftpStatus, sizeof(page.ftpStatus), STR_SYSTEM_NOT_CONNECTED);
            // The address on the row; what to sign in with only in the help
            // line, while the row has focus - first, so it's what's read.
            _snprintf(page.ftpHelp, sizeof(page.ftpHelp), "%s", Tr(STR_FTP_HELP));
            if (FtpServerRunning() && address[0] != '\0')
            {
                TrFormat(page.ftpStatus, sizeof(page.ftpStatus), STR_FTP_URL, address);
                TrFormat(page.ftpHelp, sizeof(page.ftpHelp), STR_FTP_HELP_SIGN_IN, user, password, Tr(STR_FTP_HELP));
            }
            page.ftpStatus[sizeof(page.ftpStatus) - 1] = '\0';
            page.ftpHelp[sizeof(page.ftpHelp) - 1] = '\0';
            AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_FTP_SERVER)).status = page.ftpStatus;
            AddSettingsControl(page, SETTINGS_CONTROL_CHECK, NULL, SETTINGS_ROW_FTP, page.ftpHelp);
            page.rows[page.count - 1].controls[0].on = FtpSetting();
        }
        // One control: at start. Turning it on sets the clock now as well,
        // so there's no separate Set now beside it.
        AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_SET_CLOCK_FROM_INTERNET));
        AddSettingsControl(page, SETTINGS_CONTROL_CHECK, NULL, SETTINGS_ROW_CLOCK_SYNC, Tr(STR_SETS_THE_CLOCK_EACH_TIME));
        page.rows[page.count - 1].controls[0].on = ClockSyncAtStart();

        AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_SPEED_TEST));
        AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_RUN_TEST), SETTINGS_ROW_SPEED_TEST,
                           Tr(STR_CHECKS_HOW_FAST_YOUR_INTERNET));

        // The Xbox Guide's Xbox Home, as Omni360 Home.
        AddSettingsRow(page, SETTINGS_VIEW_HEADING, Tr(STR_HEADING_XBOX_GUIDE));
        AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_GUIDE_HOME));
        AddSettingsControl(page, SETTINGS_CONTROL_CHECK, NULL, SETTINGS_ROW_GUIDE_HOME, Tr(STR_GUIDE_HOME_HELP));
        page.rows[page.count - 1].controls[0].on = GuideHomeOn();
    }

    if (page.section == SETTINGS_SECTION_ASSETS)
    {
        AddSettingsRow(page, SETTINGS_VIEW_HEADING, Tr(STR_HEADING_GAME_ICONS));
        AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_MISSING_GAME_ICONS));
        AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_GET_ICONS), SETTINGS_ROW_RESYNC_LIBRARY,
                           Tr(STR_GET_ICONS_HELP));

        // The art saved on the console, and how much of the drive it takes.
        MeasureCache(false);
        page.cacheShown = g_cacheGeneration;
        if (page.cacheShown == 0)
            _snprintf(page.cacheStatus, sizeof(page.cacheStatus), "%s", Tr(STR_CACHE_MEASURING));
        else
            FormatBytes(g_cacheBytes, page.cacheStatus, sizeof(page.cacheStatus));
        page.cacheStatus[sizeof(page.cacheStatus) - 1] = '\0';
        AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_CACHE)).status = page.cacheStatus;
        AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_CLEAR_CACHE), SETTINGS_ROW_CLEAR_CACHE,
                           Tr(STR_CLEAR_CACHE_HELP));
    }

    if (page.section == SETTINGS_SECTION_LANGUAGE)
    {
        // The clock first, since the list below can run long: what the
        // language says, or 12- or 24-hour pinned. Left and right change it.
        {
            static const StringId clockNames[CLOCK_STYLE_COUNT] = { STR_CLOCK_FOLLOW_LANGUAGE, STR_CLOCK_12_HOUR,
                                                                    STR_CLOCK_24_HOUR };
            const ClockStyle style = GetClockStyle();
            AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_CLOCK_SETTING));
            AddSettingsControl(page, SETTINGS_CONTROL_VALUE, Tr(clockNames[style]), SETTINGS_ROW_CLOCK,
                               Tr(STR_CLOCK_HELP));
            SettingsControlView &c = page.rows[page.count - 1].controls[0];
            c.valueIndex = (int)style;
            c.valueCount = CLOCK_STYLE_COUNT;
        }

        // A heading with Refresh - for files copied beside Omni360 since it
        // started - then every language on a row of its own, as Aurora lists
        // them: its name, who translated it, and a tick on the one in use.
        AddSettingsRow(page, SETTINGS_VIEW_HEADING, Tr(STR_LANGUAGES_HEADING));
        AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_LANGUAGE_REFRESH), SETTINGS_ROW_LANGUAGE_REFRESH,
                           Tr(STR_LANGUAGE_REFRESH_HELP));

        static char help[200];
        const int current = CurrentLanguage();
        if (current > 0 && TranslatedCount() < (int)STR_COUNT)
        {
            char done[16], all[16];
            _snprintf(done, sizeof(done), "%d", TranslatedCount());
            done[sizeof(done) - 1] = '\0';
            _snprintf(all, sizeof(all), "%d", (int)STR_COUNT);
            all[sizeof(all) - 1] = '\0';
            TrFormat(help, sizeof(help), STR_LANGUAGE_PARTIAL_HELP, done, all);
        }
        else
            TrFormat(help, sizeof(help), STR_LANGUAGE_IN_USE_HELP);

        for (int i = 0; i < LanguageCount() && page.count < MAX_SETTINGS_ROWS; ++i)
        {
            SettingsRowView &row = AddSettingsRow(page, SETTINGS_VIEW_LINE, LanguageName(i));
            row.flag = LanguageFlag(i); // "" for none keeps the names lined up all the same
            const char *contributor = LanguageContributor(i);
            if (LanguageMachineTranslated(i))
                row.status = Tr(STR_MACHINE_TRANSLATED);
            else if (contributor[0] != '\0')
                row.status = contributor;
            page.args[page.count - 1] = i;
            AddSettingsControl(page, SETTINGS_CONTROL_CHECK, NULL, SETTINGS_ROW_LANGUAGE,
                               i == current ? help : Tr(STR_LANGUAGE_PICK_HELP));
            page.rows[page.count - 1].controls[0].on = (i == current);
            page.rows[page.count - 1].controls[0].radio = true; // one language at a time
        }
    }

    if (page.section == SETTINGS_SECTION_ABOUT)
    {
        // The version, and whether there's a newer one.
        UpdateInfo update;
        const UpdateState state = GetUpdateState(&update, NULL);
        switch (state)
        {
        case UPDATE_AVAILABLE:
            TrFormat(page.updatesStatus, sizeof(page.updatesStatus), STR_UPDATES_AVAILABLE_STATUS, CURRENT_VERSION,
                     update.version);
            TrFormat(page.updatesHelp, sizeof(page.updatesHelp), STR_UPDATES_AVAILABLE_HELP, update.version);
            break;
        case UPDATE_CHECKING:
            TrFormat(page.updatesStatus, sizeof(page.updatesStatus), STR_UPDATES_CHECKING_STATUS, CURRENT_VERSION);
            break;
        case UPDATE_CURRENT:
            TrFormat(page.updatesStatus, sizeof(page.updatesStatus), STR_UPDATES_CURRENT_STATUS, CURRENT_VERSION);
            break;
        case UPDATE_FAILED:
            TrFormat(page.updatesStatus, sizeof(page.updatesStatus), STR_UPDATES_FAILED_STATUS, CURRENT_VERSION);
            break;
        default:
            _snprintf(page.updatesStatus, sizeof(page.updatesStatus), "%s", CURRENT_VERSION);
            break;
        }
        page.updatesStatus[sizeof(page.updatesStatus) - 1] = '\0';
        page.updatesHelp[sizeof(page.updatesHelp) - 1] = '\0';
        AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_UPDATES)).status = page.updatesStatus;
        if (state == UPDATE_AVAILABLE)
            AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_WHATS_NEW), SETTINGS_ROW_UPDATES, page.updatesHelp);
        else
            AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_CHECK_NOW), SETTINGS_ROW_UPDATES,
                               Tr(STR_ASKS_GITHUB_FOR_THE_LATEST));

        // What happens at start, on a row of its own - three checkboxes on
        // the Updates row were too many.
        {
            static const StringId atStartNames[UPDATES_AT_START_COUNT] = {
                STR_UPDATES_AT_START_OFF, STR_UPDATES_AT_START_CHECK, STR_UPDATES_AT_START_INSTALL };
            const int mode = UpdatesAtStart();
            AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_UPDATES_AT_START));
            AddSettingsControl(page, SETTINGS_CONTROL_VALUE, Tr(atStartNames[mode]), SETTINGS_ROW_UPDATES_AT_START,
                               Tr(STR_UPDATES_AT_START_HELP));
            SettingsControlView &c = page.rows[page.count - 1].controls[0];
            c.valueIndex = mode;
            c.valueCount = UPDATES_AT_START_COUNT;
        }

        {
            static char versionInfo[96];
            char kernel[32];
            FormatKernelVersion(kernel, sizeof(kernel));
            // Omni360's own version is on the Updates row above.
            _snprintf(versionInfo, sizeof(versionInfo), "%s", kernel);
            versionInfo[sizeof(versionInfo) - 1] = '\0';
            SettingsRowView &row = AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_SYSTEM_KERNEL));
            row.status = versionInfo;
            row.help = Tr(STR_BACK_ON_HOME_SHOWS_MORE);
        }

        // Where the Store's details and art come from - LaunchBox's and
        // MobCat's are community work, and say so here.
        {
            SettingsRowView &row = AddSettingsRow(page, SETTINGS_VIEW_LINE, Tr(STR_GAME_INFO_FROM));
            row.status = "Xbox Live  \xC2\xB7  LaunchBox  \xC2\xB7  MobCat  \xC2\xB7  XboxUnity";
            AddSettingsControl(page, SETTINGS_CONTROL_BUTTON, Tr(STR_VIEW), SETTINGS_ROW_CREDITS,
                               Tr(STR_GAME_INFO_VIEW_HELP));
        }
    }

    // The focus where it was, on a row that's still there.
    if (page.focusRow > page.count - 1)
        page.focusRow = page.count - 1;
    if (page.focusRow < 0)
        page.focusRow = 0;
    while (page.focusRow < page.count - 1 && !SettingsRowFocusable(page.rows[page.focusRow]))
        page.focusRow++;
    while (page.focusRow > 0 && !SettingsRowFocusable(page.rows[page.focusRow]))
        page.focusRow--; // the last row only tells you something
    const int controls = page.rows[page.focusRow].controlCount;
    if (page.focusCol > controls - 1)
        page.focusCol = controls > 0 ? controls - 1 : 0;
}

// Up and down: the next row that takes focus.
static void StepSettingsRow(SettingsPage &page, int direction)
{
    for (int i = page.focusRow + direction; i >= 0 && i < page.count; i += direction)
    {
        if (SettingsRowFocusable(page.rows[i]))
        {
            page.focusRow = i;
            page.focusCol = 0;
            return;
        }
    }
}

// Whether the PC helper has started, stopped or changed since General's
// rows were made - its row and buttons follow it while the page is open.
static bool SettingsHelperChanged(const SettingsPage &page)
{
    // The cache's size, once it's been measured.
    if (page.section == SETTINGS_SECTION_ASSETS)
        return page.cacheShown != g_cacheGeneration;
    if (page.section != SETTINGS_SECTION_GENERAL)
        return false;
    char pcName[64];
    const PcHelperStatus helper = GetPcHelperStatus(pcName, sizeof(pcName));
    return helper != page.helperShown || strcmp(pcName, page.helperName) != 0;
}

// LB and RB, or up and down its sidebar: the next section, built now so the
// rows under the highlight are that section's this frame. Stays put at
// either end, as the pages' sidebar does.
static void StepSettingsSection(SettingsPage &page, int direction, const Library &lib, const char *gamesPath)
{
    const int next = page.section + direction;
    if (next < 0 || next >= SETTINGS_SECTION_COUNT)
        return;
    page.section = next;
    page.focusRow = 0;
    page.focusCol = 0;
    page.scroll = 0.0f;
    BuildSettingsPage(page, lib, gamesPath);
}

// Settings' speed test, with the saved keys if there are any - without them
// it leaves archive.org out rather than asking for them.
static void RunSpeedTest(const char *gamesPath)
{
    std::string accessKey, secretKey;
    char header[IAS3_AUTH_HEADER_MAX];
    const bool keys = LoadSavedKeys(accessKey, secretKey) &&
                      BuildIas3AuthHeader(accessKey, secretKey, header, sizeof(header));
    RunSpeedTestUI(keys ? header : NULL, gamesPath);
}

static void StartIconSync(const InstalledGame *games, int count);

// ---------------------------------------------------------------------------
// The wallpaper picker
// ---------------------------------------------------------------------------

// Xbox's wallpapers from xbox.com, a grid of previews over Settings. A picks
// one: it's downloaded, saved, and Home's background set to it. B leaves.
// It moves as the library does: up off the first row is the category row,
// where left and right change the category and down or A goes back into the
// grid; LB and RB jump a screenful.
static void RunWallpaperPicker()
{
    static int items[1024];
    static const char *names[1024];
    const char *filterNames[1 + WALLPAPER_CATEGORY_COUNT] = { Tr(STR_WP_ALL),     Tr(STR_WP_GAMES),
                                                              Tr(STR_WP_COMMUNITY), Tr(STR_WP_DEVICES),
                                                              Tr(STR_WP_EVENTS),    Tr(STR_WP_YOURS),
                                                              Tr(STR_WP_THEME) };
    const UiHint gridHints[] = {
        { UI_BUTTON_A, TrW(STR_WP_SET_AS), NULL },
        { UI_BUTTON_B, TrW(STR_BUTTON_BACK), NULL },
        { UI_BUTTON_LBRB, TrW(STR_PAGE), NULL },
    };
    const UiHint filterHints[] = {
        { UI_BUTTON_B, TrW(STR_BUTTON_BACK), NULL },
    };

    RequestWallpaperList();
    // Your images, looked at again: new ones in the folder since.
    if (RefreshOwnWallpapers())
        UiForgetWallpaperPreviews(OwnWallpapersStart());
    ResyncUiInput();

    int filter = 0, selected = 0, scroll = 0, count = 0, current = -1;
    bool built = false, onFilters = false;
    char currentTitle[128];
    HomeWallpaperTitle(currentTitle, sizeof(currentTitle));

    for (;;)
    {
        const WallpaperListState state = WallpaperListStatus();
        if (state == WALLPAPER_LIST_READY && !built)
        {
            count = 0;
            current = -1;
            for (int i = 0; i < WallpaperCount() && count < 1024; ++i)
            {
                const WallpaperEntry *e = WallpaperAt(i);
                if (currentTitle[0] != '\0' && current < 0 && strcmp(e->title, currentTitle) == 0)
                    current = i;
                if (filter == 0 || e->category == filter - 1)
                {
                    items[count] = i;
                    names[count] = e->title;
                    count++;
                }
            }
            built = true;
        }

        const UiInput input = PollUiInput();
        const int cols = WallpaperGridColumns();
        const int rows = WallpaperGridRows();

        if (input.pressed & XINPUT_GAMEPAD_B)
        {
            PlayUiSound(UI_SOUND_BACK);
            break;
        }
        if (onFilters || count == 0)
        {
            // The category row: the grid follows at once, as the library's.
            const int step = input.nav == XINPUT_GAMEPAD_DPAD_RIGHT ? 1 : input.nav == XINPUT_GAMEPAD_DPAD_LEFT ? -1 : 0;
            if (step != 0 && filter + step >= 0 && filter + step <= WALLPAPER_CATEGORY_COUNT)
            {
                PlayUiSound(UI_SOUND_MOVE);
                filter += step;
                selected = 0;
                scroll = 0;
                built = false;
            }
            else if ((input.nav == XINPUT_GAMEPAD_DPAD_DOWN || (input.pressed & XINPUT_GAMEPAD_A)) && count > 0)
            {
                PlayUiSound(UI_SOUND_MOVE);
                onFilters = false;
            }
        }
        else if (input.nav == XINPUT_GAMEPAD_DPAD_UP && selected < cols)
        {
            PlayUiSound(UI_SOUND_MOVE);
            onFilters = true; // up off the first row
        }
        else if (input.nav != 0 || (input.pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER)))
        {
            int moved = selected;
            if (input.nav == XINPUT_GAMEPAD_DPAD_LEFT && selected % cols > 0)
                moved = selected - 1;
            else if (input.nav == XINPUT_GAMEPAD_DPAD_RIGHT && selected % cols < cols - 1 && selected + 1 < count)
                moved = selected + 1;
            else if (input.nav == XINPUT_GAMEPAD_DPAD_UP && selected >= cols)
                moved = selected - cols;
            else if (input.nav == XINPUT_GAMEPAD_DPAD_DOWN)
            {
                if (selected + cols < count)
                    moved = selected + cols;
                else if (selected / cols < (count - 1) / cols)
                    moved = count - 1; // the last row is short: its last one
            }
            // A screenful at a time, as the library's shoulders.
            if (input.pressed & XINPUT_GAMEPAD_LEFT_SHOULDER)
                moved -= rows * cols;
            if (input.pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER)
                moved += rows * cols;
            if (moved > count - 1) moved = count - 1;
            if (moved < 0) moved = 0;
            if (moved != selected)
            {
                PlayUiSound(UI_SOUND_MOVE);
                selected = moved;
            }
        }
        else if ((input.pressed & XINPUT_GAMEPAD_A) && count > 0 && selected < count)
        {
            PlayUiSound(UI_SOUND_SELECT);
            const int index = items[selected];
            RequestWallpaperPick(index);
            BeginProgressDialog();
            while (WallpaperPickStatus() == WALLPAPER_PICK_WORKING)
            {
                PollUiInput();
                RenderProgressDialog(Tr(STR_WALLPAPER), Tr(STR_WP_DOWNLOADING), names[selected], -1.0f, UI_BUTTON_B,
                                     NULL);
                PaceFrame();
            }
            EndProgressDialog();
            const bool ok = WallpaperPickStatus() == WALLPAPER_PICK_DONE;
            ResetWallpaperPick();
            if (ok)
            {
                if (!SetSettingsValue(HOME_BACKGROUND_KEY, kHomeBackgroundNames[UI_HOME_BG_CUSTOM]))
                    ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
                UiSetHomeBackground(UI_HOME_BG_CUSTOM);
                ShowShellToast(Tr(STR_WP_SET), names[selected], UI_TOAST_SUCCESS);
                break;
            }
            ShowAlertUI(Tr(STR_WP_COULDNT), Tr(STR_WP_COULDNT_HELP), NULL, NULL, NULL);
            ResyncUiInput();
        }

        // The focused row on screen.
        if (count > 0)
        {
            const int row = selected / cols;
            if (row < scroll)
                scroll = row;
            if (row >= scroll + rows)
                scroll = row - rows + 1;
        }

        WallpaperPageView view;
        view.title = Tr(STR_WALLPAPERS);
        view.filters = filterNames;
        view.filterCount = 1 + WALLPAPER_CATEGORY_COUNT;
        view.filter = filter;
        view.items = items;
        view.names = names;
        view.count = built ? count : 0;
        view.selected = selected;
        view.scroll = scroll;
        view.current = current;
        view.focused = !onFilters;
        view.filterFocused = onFilters || (built && count == 0);
        view.message = state == WALLPAPER_LIST_FAILED  ? Tr(STR_WP_FAILED)
                       : state != WALLPAPER_LIST_READY ? Tr(STR_WP_LOADING)
                       : filter == 1 + WALLPAPER_YOURS ? Tr(STR_WP_YOURS_EMPTY)
                       : filter == 1 + WALLPAPER_THEME ? Tr(STR_WP_THEME_EMPTY)
                                                       : Tr(STR_WP_EMPTY);
        if (view.filterFocused)
            RenderWallpaperFrame(view, filterHints, 1);
        else
            RenderWallpaperFrame(view, gridHints, 3);
        scroll = view.scroll;

        // Paced as the main loop is.
        PaceFrame();
    }
    ResyncUiInput();
}

static SettingsOutcome RunSettingsRow(SettingsRow row, int arg, Library &lib, char *gamesPath, size_t gamesPathSize)
{
    SettingsOutcome outcome = {false, false};

    switch (row)
    {
    case SETTINGS_ROW_GAMES_FOLDER: ChangeGamesFolder(lib, gamesPath, gamesPathSize, outcome); break;
    case SETTINGS_ROW_ADDONS_DRIVE: ChangeAddOnsDrive(lib, gamesPath, outcome); break;
    case SETTINGS_ROW_KIND_INSTALL:
        if (arg > FOLDER_GAMES && arg < FOLDER_KIND_COUNT)
            ChangeKindInstallFolder((FolderKind)arg, gamesPath, outcome);
        break;
    case SETTINGS_ROW_SCAN_NOW:
        // Every folder read again, behind the page.
        outcome.rescanShelves = true;
        RescanFolders(lib, gamesPath, outcome);
        break;
    case SETTINGS_ROW_AUTOSCAN:     ToggleAutoScan(); break;
    case SETTINGS_ROW_GUIDE_HOME:   ToggleGuideHome(); break;
    case SETTINGS_ROW_KEYS:         ChangeKeys(outcome); break;
    case SETTINGS_ROW_REMOVE_KEYS:  RemoveKeys(outcome); break;
    case SETTINGS_ROW_UPDATES:      ShowUpdate(); break;
    case SETTINGS_ROW_CREDITS:
    {
        const char *ok[1] = { Tr(STR_BUTTON_OK) };
        ShowAlertButtonsUI(Tr(STR_GAME_INFO_FROM), Tr(STR_GAME_INFO_FROM_HELP), NULL, ok, 1, 10, 0);
        break;
    }
    case SETTINGS_ROW_LIBRARY_FOLDER: FolderRowMenu(arg, lib, gamesPath, outcome); break;
    case SETTINGS_ROW_ADD_FOLDER:   AddLibraryFolder(lib, gamesPath, outcome); break;
    case SETTINGS_ROW_SOUNDS:       ToggleUiSounds(); break;
    case SETTINGS_ROW_CASE_BANNER:  ToggleCaseBanner(); break;
    case SETTINGS_ROW_WALLPAPER:    RunWallpaperPicker(); break;
    case SETTINGS_ROW_INSTALL_TYPE: ToggleInstallType(); break;
    case SETTINGS_ROW_EJECT:        ToggleEjectAfterInstall(); break;
    case SETTINGS_ROW_CLOCK_SYNC_NOW: SetClockNow(); break;
    case SETTINGS_ROW_CLOCK_SYNC:   ToggleClockSync(); break;
    case SETTINGS_ROW_SIGN_IN:      PickSignInProfile(); break;
    case SETTINGS_ROW_FTP:          ToggleFtp(); break;
    case SETTINGS_ROW_MANAGE_STORAGE: outcome.openStorage = true; break;
    case SETTINGS_ROW_EDIT_HOME:    outcome.editHome = true; break;
    case SETTINGS_ROW_THEME:        PickTheme(); break;
    case SETTINGS_ROW_HELPER_PAIR:  PairPcHelper(); break;
    case SETTINGS_ROW_HELPER_UNPAIR: UnpairPcHelper(); break;
    case SETTINGS_ROW_HELPER_SCAN:  ScanForPcHelper(); break;
    case SETTINGS_ROW_HELPER_USE:   TogglePcHelperUse(); break;
    case SETTINGS_ROW_SPEED_TEST:   RunSpeedTest(gamesPath); break;
    case SETTINGS_ROW_LANGUAGE:     PickLanguage(arg); break;
    case SETTINGS_ROW_LANGUAGE_REFRESH:
        // Files copied in since Omni360 started - and the current one read
        // again, so an edited file shows without picking another first.
        FindLanguages();
        SetLanguage(LanguageCode(CurrentLanguage()));
        SetStoreLocale(XboxLocaleForLanguage());
        break;
    case SETTINGS_ROW_RESYNC_LIBRARY:
        StartIconSync(lib.games, lib.count);
        RescanFolders(lib, gamesPath, outcome);
        break;
    case SETTINGS_ROW_CLEAR_CACHE:  ClearArtCache(); break;
    default:                        break;
    }

    return outcome;
}

// ---------------------------------------------------------------------------
// Installing a disc as Games on Demand
// ---------------------------------------------------------------------------

// UTF-8 into the keyboard's WCHAR default text. Characters outside the BMP
// become '?'.
static void Utf8ToWideText(const char *in, WCHAR *out, int outSize)
{
    int n = 0;
    const unsigned char *s = (const unsigned char *)in;
    while (*s != 0 && n < outSize - 1)
    {
        unsigned long c = *s++;
        int extra = (c >= 0xF0) ? 3 : (c >= 0xE0) ? 2 : (c >= 0xC0) ? 1 : 0;
        if (extra > 0)
            c &= (0x3F >> extra);
        else if (c >= 0x80)
            c = '?';
        for (; extra > 0 && (*s & 0xC0) == 0x80; --extra)
            c = (c << 6) | (*s++ & 0x3F);
        out[n++] = (extra > 0 || c > 0xFFFF) ? L'?' : (WCHAR)c;
    }
    out[n] = L'\0';
}

// What OpenKeyboardToString hands back for text: one byte per character, and
// '?' for anything past U+00FF. Used to tell whether a name came back from
// the keyboard unchanged.
static std::string Utf8AsKeyboardText(const char *utf8)
{
    WCHAR wide[128];
    Utf8ToWideText(utf8, wide, 128);
    std::string out;
    for (int i = 0; wide[i] != L'\0'; ++i)
        out += (wide[i] <= 0xFF) ? (char)wide[i] : '?';
    return out;
}

static std::string Latin1ToUtf8(const std::string &in)
{
    std::string out;
    for (size_t i = 0; i < in.length(); ++i)
    {
        unsigned char c = (unsigned char)in[i];
        if (c < 0x80)
            out += (char)c;
        else
        {
            out += (char)(0xC0 | (c >> 6));
            out += (char)(0x80 | (c & 0x3F));
        }
    }
    return out;
}

static WORD AnyPadButtons()
{
    WORD buttons = 0;
    for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
    {
        XINPUT_STATE state;
        ZeroMemory(&state, sizeof(state));
        if (XInputGetState(i, &state) == ERROR_SUCCESS)
            buttons |= state.Gamepad.wButtons;
    }
    return buttons;
}

// At startup: if the last install never finished, take its partial package
// away. A package whose files already add up to the full size did finish -
// the app just ended before it could clear the marker - and is kept.
static void CleanUpInterruptedInstall()
{
    FILE *f = fopen(INSTALL_MARKER_FILE, "r");
    if (f == NULL)
        return;

    char root[MAX_TEXT_LENGTH] = "", idLine[32] = "", mediaLine[32] = "", sizeLine[32] = "", name[256] = "";
    bool ok = fgets(root, sizeof(root), f) && fgets(idLine, sizeof(idLine), f) &&
              fgets(mediaLine, sizeof(mediaLine), f) && fgets(sizeLine, sizeof(sizeLine), f);
    if (ok && fgets(name, sizeof(name), f) == NULL)
        name[0] = '\0';
    fclose(f);

    root[strcspn(root, "\r\n")] = '\0';
    name[strcspn(name, "\r\n")] = '\0';

    unsigned long titleId = strtoul(idLine, NULL, 16);
    unsigned long mediaId = strtoul(mediaLine, NULL, 16);
    unsigned long long expected = _strtoui64(sizeLine, NULL, 10);

    if (!ok || root[0] == '\0' || titleId == 0)
    {
        dprintf("[disc] %s is unreadable; removing it\n", INSTALL_MARKER_FILE);
        ClearInstallMarker();
        return;
    }

    // Its drive isn't here - a USB drive that has been unplugged. Kept for a
    // launch where it is, rather than forgetting the partial copy on it.
    if (!FolderExists(root))
    {
        dprintf("[disc] an unfinished install of \"%s\" is on %s, which isn't available; will retry next launch\n",
                name, root);
        return;
    }

    unsigned long long onDisk = GodPackageSizeOnDisk(root, titleId, mediaId);
    if (expected > 0 && onDisk == expected)
    {
        dprintf("[disc] \"%s\" had finished installing (%I64u bytes); keeping it\n", name, onDisk);
        ClearInstallMarker();
        return;
    }

    dprintf("[disc] removing the unfinished install of \"%s\" (%08lX, media %08lX) from %s\n",
            name, titleId, mediaId, root);
    RenderStatusFrame(Tr(STR_CLEANING_UP), Tr(STR_REMOVING_A_GAME_INSTALL_THAT), name);
    GodRemovePackage(root, titleId, mediaId);
    ClearInstallMarker();
}

// The name the dashboard will show for a disc about to be installed. The
// bundled list only suggests one - its names are community-edited - so when
// there's no listed name the keyboard asks, with "Title XXXXXXXX" filled in.
// False if the keyboard was cancelled.
static bool AskDiscName(const char *suggested, unsigned int discNumber, unsigned int discCount, std::string &name)
{
    WCHAR wideSuggested[128];
    Utf8ToWideText(suggested, wideSuggested, 128);

    WCHAR description[160];
    if (discCount > 1)
    {
        char line[160];
        TrFormat(line, sizeof(line), STR_GAME_NAME_HELP_DISC, TrNum((long)discNumber), TrNum((long)discCount));
        Utf8ToWideText(line, description, 160);
    }
    else
        Utf8ToWideText(Tr(STR_GAME_NAME_HELP), description, 160);

    std::string typed;
    if (OpenKeyboardToString(XUSER_INDEX_ANY, &typed, TrW(STR_GAME_NAME), description, wideSuggested) != ERROR_SUCCESS)
        return false;
    TrimInPlace(typed);

    // Unchanged, the original is kept: the keyboard hands text back one byte
    // per character, which would turn a name like "Modern WarfareÂ® 3" or a
    // Japanese title into question marks.
    if (typed.empty() || typed == Utf8AsKeyboardText(suggested))
        name = suggested;
    else
        name = Latin1ToUtf8(typed);
    return true;
}

// ---------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------

static void WaitForExit()
{
    dprintf("\nPress B to exit\n");

    for (;;)
    {
        if (AnyPadButtons() & XINPUT_GAMEPAD_B)
            break;
        Sleep(50);
    }
}

// ---------------------------------------------------------------------------
// The shell: a sidebar of pages, and one loop driving it
// ---------------------------------------------------------------------------

// Downloads and disc installs, on one Queue page.
#define MAX_QUEUE_ROWS (MAX_QUEUE_JOBS + MAX_DISC_JOBS + MAX_GAME_JOBS + 64) // 64: FileJobs.cpp's MAX_FILE_JOBS

// One tile of the Queue page's "Recently installed" row. The name is kept
// rather than pointed at, because the job it came from is removed the
// moment the tile is - see Shell::queueRecents.
struct QueueRecent
{
    int id;
    unsigned long titleId;
    unsigned long coverKey; // an indie game's own cover, by its name; 0 otherwise
    char name[128];
};

// The Store's sections with A-Z pages of their own - the arcade's and the
// indie games' lists (ArcadeSet), and the Original Xbox's discs.
#define SECTION_XBLA  ARCADE_XBLA
#define SECTION_XBLIG ARCADE_XBLIG
#define SECTION_XBOX  2
#define SECTION_COUNT 3

struct Shell
{
    ShellPage page;

    // The sidebar has focus rather than the page. Home draws no sidebar and
    // uses homeFocus instead, so this is held false while it's the page -
    // see the Home branch in the input loop, and SidebarShown below.
    bool sidebarFocused;

    // Home: which of its two rows has focus (HOME_FOCUS_*), and where it is
    // in each.
    int homeFocus;
    int homeTile; // with HOME_FOCUS_TILE: which
    int homeReturnTile; // the tile a page was opened from, to come back to; -1 none
    int homeNavFocus;
    int homeSelected;

    // Where Home's focus goes back to. homeReturnToNav: the page was opened
    // from the nav row, so coming back lands on that icon, not the shelf.
    // gameFromHome: the game page was opened from Home's shelf, so B goes
    // back there rather than to the Games grid it is drawn over.
    bool homeReturnToNav;
    bool gameFromHome;

    // The System popup (Back on Home) is up, over the page. It takes all
    // input while it is - see SystemPopupInput.
    bool systemPopup;

    int librarySelected;
    int libraryScroll; // -1 until placed - see LibraryPageView

    SettingsPage settings;

    // The queue as of this frame, copied out of DownloadQueue at the top of
    // each pass, and the row text built from it. The selection is held as a
    // job id as well as a row, because the rows reorder as jobs start and
    // finish - and pressing X should act on the job you were looking at.
    QueueJobSnapshot queueJobs[MAX_QUEUE_ROWS];
    int queueCount;
    int queueSelected;
    int queueSelectedId;
    int queueScroll;
    QueueRowView queueRows[MAX_QUEUE_ROWS];
    char queueStatus[MAX_QUEUE_ROWS][256];
    char queueNumbers[MAX_QUEUE_ROWS][128];

    // What installed, as the row across the top of the Queue page. Kept
    // across frames rather than rebuilt from the snapshot, because nothing
    // records when a job finished: a job is put at the front the frame it
    // first reads as installed, so the row is in the order they finished.
    // The id ties a tile back to its job - removing the tile removes the
    // job, and a job removed any other way drops out of the row with it.
    QueueRecent queueRecents[MAX_QUEUE_ROWS];
    QueueRecentView queueRecentRows[MAX_QUEUE_ROWS];
    int queueRecentCount;
    int queueRecentFocus;
    int queueRecentScroll;
    bool queueOnRecents; // the row has the focus, not the cards below it

    // Storage: which column (0 the actions, 1 the drives) and row, and where
    // B goes back to. sidebarOnStorage: the sidebar has focus on its storage
    // ring rather than a page - cleared whenever the sidebar loses focus.
    int storageColumn;
    int storageRow;
    ShellPage storageReturn;
    bool storageFromRing;
    bool sidebarOnStorage;

    // Storage's list in place of the overview: which list (StorageListMode),
    // the drive for one drive's, and where it is.
    bool storageList;
    int storageListMode;
    int storageListDrive;
    int storageListSelected;
    int storageListScroll;

    // One game's parts over the list (START on a row): whose, on which
    // drive, and where it is.
    bool storageParts;
    unsigned long storagePartsTitle;
    int storagePartsDrive;
    int storagePartsSelected;
    int storagePartsScroll;
    bool storageFromGame; // opened by a game page's Manage: B goes back to it

    // The file manager, in Storage's place while it's open: two folders side
    // by side ("" is the list of drives), which side has focus, and where
    // each is. filesStale lists them again - after a copy or move finishes.
    bool filesOpen;
    bool filesStale;
    int filesPane;
    char filesPath[2][MAX_TEXT_LENGTH];
    int filesSelected[2];
    int filesScroll[2];

    // The disc in the drive, as the library's first tile - see UpdateDisc.
    // librarySelected counts it: with a disc, 0 is the disc and game i is
    // item i + 1.
    DiscInfo disc;
    bool hasDisc;
    bool discInstalled;
    char discName[128];

    // A disc install finished: read the library again at the top of the
    // next pass, so the game is in it.
    bool rescanLibrary;
    bool announceScan; // the read rescanLibrary asks for was asked for in Settings: a toast says how it went
    bool rescanShelves; // likewise the Apps, Homebrew and Emulators pages, for a homebrew install

    // The Store's Homebrew page, open over the front page: the ConsoleMods
    // repo's apps, homebrew and emulators, a row of tiles each.
    bool storeInHomebrew;
    int homebrewRow;
    int homebrewPlace;
    int homebrewRowScroll[HOMEBREW_KIND_COUNT]; // each row's first tile shown
    float homebrewScroll;                       // pixels the page has moved up

    // What takes a file read or a drive query to find out, so it's refreshed
    // only when something may have changed it - on the way back from any
    // action, or when a download finishes - rather than on every frame.
    bool stale;
    bool settingsStale; // only the Settings page needs building again
    bool keysSaved;
    StorageStatus storage;

    // The Store's front page: which tile has focus (STORE_FOCUS_*), how far
    // it has scrolled, and whether its wallpapers have been asked for yet.
    int storeFocus;
    bool storeOnSignIn; // the sign-in banner over it has focus instead
    float storeScroll;
    int storeRowScroll[STORE_ROWS_MAX]; // each row of games' first shown
    int storeCardScroll[STORE_CARD_ROWS]; // each row of cards' first shown
    bool storeArtRequested;

    // A section's A-Z page - Xbox Live Arcade's, the Indie Games' or the
    // Original Xbox's - open over the front page, and which letter has focus
    // on each. A letter's grid and a game's page open over it in turn.
    bool storeInSection;
    int storeSection;      // SECTION_*
    int sectionFocus[SECTION_COUNT];
    // A section's rows under its letters - the Arcade's: sectionRow -1 while
    // focus is on the letters, else the row and the place along it.
    int sectionRow;
    int sectionPlace;
    int sectionRowScroll[STORE_ROWS_MAX];
    float sectionScroll;

    // A letter's games, while one is open over the front page - or over a
    // section's page, storeLetterSection; an arcade or indie letter's games
    // are in g_arcadeGames (storeLetterArcade), others in g_storeGames.
    bool storeInLetter;
    bool storeLetterArcade;
    int storeLetterSection; // SECTION_*, or -1 for the front page's
    char storeLetter;
    int storeGameCount; // in g_storeGames

    // Or a collection's games, in g_storeGames, oldest first.
    bool storeInCollection;
    int storeCollection;

    // Or a search's results, in g_searchHits - any list's games - with what
    // was typed.
    bool storeSearch;
    char storeQuery[64];
    int storeSelected;
    int storeLetterScroll;

    // The Filter and sort panel, open over a letter of disc games: its
    // focused row (FILTER_ROW_*), and whether a filter changed - saved to
    // settings.txt when it closes.
    bool storeFilterOpen;
    int storeFilterFocus;
    bool storeFilterChanged;

    // A game's page, open over the letter or the front page - or over the
    // library, with libraryInGame. The page is the same either way.
    bool storeInGame;
    bool libraryInGame;
    // The library's page showing only the favourites - Favourites in the
    // sidebar. librarySelected counts its tiles then, not the library's.
    bool libraryFavourites;
    // Games' filters across the top (LibraryFilter): which is chosen, and
    // whether the row has focus rather than the grid.
    int libraryFilter;
    bool libraryOnFilters;
    int storeGameFocus;     // STORE_GAME_FOCUS_*
    int storeVersionChosen; // the one Install installs - the Versions button picks another (ChooseStoreVersion)
    bool storeShotsAsked;   // its screenshots, once its details came
    int storeSimilarScroll; // More like this's first game shown
    float storeGameScroll;  // how far the page has moved up, to show it
};

// One letter's games and their tiles - or the All tile's, every game of a
// list: as many as the biggest list has.
#define MAX_OF(a, b) ((a) > (b) ? (a) : (b))
#define MAX_STORE_GAMES MAX_OF(MAX_OF(STORE_GAME_COUNT, XBOX_GAME_COUNT), MAX_OF(XBLA_GAME_COUNT, XBLIG_GAME_COUNT))
// A search shows the best this many - as many as the biggest letter has.
#define MAX_SEARCH_HITS MAX_OF(STORE_MAX_LETTER_GAMES, ARCADE_MAX_LETTER_GAMES)
static StoreGame g_storeGames[MAX_STORE_GAMES];
static const XblaGame *g_arcadeGames[MAX_STORE_GAMES];
static StoreTileView g_storeTiles[MAX_STORE_GAMES];
static StoreHit g_searchHits[MAX_SEARCH_HITS];
static int g_searchTotal = 0; // every match, of which the first MAX_SEARCH_HITS are shown
// How many games each letter of a section has, counted when its page first
// opens - a letter with none is drawn faded. By SECTION_*.
static int g_sectionLetterCounts[SECTION_COUNT][STORE_LETTER_COUNT];
static bool g_sectionCounted[SECTION_COUNT] = { false, false, false };

// The game whose page is open, and its version rows - the labels are the
// table's, the sizes formatted here.
static StoreGame g_storeGame;
static StoreVersionView g_storeVersions[STORE_MAX_VERSIONS];
static char g_storeVersionSize[STORE_MAX_VERSIONS][24];
static char g_storeVersionDetail[STORE_MAX_VERSIONS][160]; // a detail with the slow-install note added
static char g_storeVersionFriendly[STORE_MAX_VERSIONS][160]; // the generator's detail with languages as words

// Its More like this row, and the row's tiles.
static StoreGame g_similarGames[STORE_SIMILAR_MAX];
static StoreTileView g_similarTiles[STORE_SIMILAR_MAX];
static int g_similarCount = 0;
static StoreDetails g_storeDetails;
static char g_storeMeta[256];

// The arcade or indie game whose page is open, or NULL for a disc's. Its one
// version row is the RAR - the game, and anything packed with it.
static const XblaGame *g_storeArcade = NULL;

// Static rather than on main's stack: the queue's snapshot alone is tens of KB.
static Shell g_shell;

// An empty Queue has nothing to choose - on it, the sidebar keeps focus. One
// with only its row of recent installs has that row.
static bool PageTakesFocus(const Shell &shell, ShellPage page)
{
    if (page == SHELL_PAGE_QUEUE)
        return shell.queueCount > 0 || shell.queueRecentCount > 0;
    ShelfKind shelf;
    return page == SHELL_PAGE_HOME || page == SHELL_PAGE_LIBRARY || ShelfForPage(page, &shelf) ||
           page == SHELL_PAGE_STORE || page == SHELL_PAGE_SETTINGS;
}

// The sidebar is this group's own navigation, not the app's: Games, the
// three shelves and the Queue share it, and it lists only them. Settings
// draws the same sidebar listing its own sections instead. Home and the
// Store draw full width and are reached from Home's nav row, so
// shell.sidebarFocused means nothing on them and is held false.
static bool SidebarShown(const Shell &shell)
{
    ShelfKind shelf;
    return shell.page == SHELL_PAGE_LIBRARY || shell.page == SHELL_PAGE_SETTINGS ||
           shell.page == SHELL_PAGE_QUEUE || ShelfForPage(shell.page, &shelf);
}

// Left out of a page's first column goes to the sidebar - where the page has
// one. On the pages that don't, the press does nothing.
static void FocusSidebar(Shell &shell)
{
    if (SidebarShown(shell))
        shell.sidebarFocused = true;
}

// Not in the sidebar. It lists its own group and nothing else: Games, Apps,
// Homebrew or Emulators while each has folders set, and below a divider the
// Queue - where what's installing into them is. Home, the Store and Settings
// are reached from Home's nav row instead (the Queue is there too).
static bool PageHidden(ShellPage page)
{
    ShelfKind shelf;
    if (ShelfForPage(page, &shelf))
        return g_shelves[shelf].pathCount == 0;
    // Favourites is listed even with none, so there's somewhere that says
    // how to make one.
    return page != SHELL_PAGE_LIBRARY && page != SHELL_PAGE_FAVOURITES && page != SHELL_PAGE_QUEUE;
}

// What the sidebar highlights: Favourites is the library's page in its
// favourites mode, never a page of its own.
static ShellPage SidebarPage(const Shell &shell)
{
    if (shell.page == SHELL_PAGE_LIBRARY && shell.libraryFavourites)
        return SHELL_PAGE_FAVOURITES;
    return shell.page;
}

// The other way: to a page as the sidebar lists it. Switching between Games
// and Favourites starts the grid at the top, as their tiles differ.
static void ShowSidebarPage(Shell &shell, ShellPage page)
{
    if (page == SHELL_PAGE_FAVOURITES || page == SHELL_PAGE_LIBRARY)
    {
        const bool favourites = (page == SHELL_PAGE_FAVOURITES);
        if (shell.page != SHELL_PAGE_LIBRARY || shell.libraryFavourites != favourites)
        {
            shell.librarySelected = 0;
            shell.libraryScroll = 0;
            // A game's page belongs to the list it was opened from: another
            // list shows its grid, not the same game under a new heading.
            shell.libraryInGame = false;
            shell.gameFromHome = false;
        }
        shell.page = SHELL_PAGE_LIBRARY;
        shell.libraryFavourites = favourites;
        return;
    }
    if (shell.page == SHELL_PAGE_LIBRARY && shell.gameFromHome)
    {
        // Opened from Home and left by the sidebar: done with, or coming
        // back to Games would find the same game where its grid should be.
        shell.libraryInGame = false;
        shell.gameFromHome = false;
    }
    shell.page = page;
}

// Up or down the sidebar, past the pages it leaves out. Stays put at either end.
static ShellPage NextShownPage(ShellPage page, int step)
{
    for (int p = (int)page + step; p >= 0 && p < SHELL_PAGE_COUNT; p += step)
    {
        if (!PageHidden((ShellPage)p))
            return (ShellPage)p;
    }
    return page;
}

// Moves to a page and puts focus where that page expects it: Home on its
// recents row, everything else on the sidebar it was reached from.
static void EnterPage(Shell &shell, ShellPage page, bool fromSidebar)
{
    ShowSidebarPage(shell, page);
    if (page == SHELL_PAGE_HOME)
    {
        shell.sidebarFocused = false;
        shell.homeFocus = shell.homeReturnToNav ? HOME_FOCUS_NAV : HOME_FOCUS_RECENTS;
        shell.homeReturnToNav = false;
        if (shell.homeReturnTile >= 0)
        {
            shell.homeFocus = HOME_FOCUS_TILE;
            shell.homeTile = shell.homeReturnTile;
        }
        shell.homeReturnTile = -1;
        // Games starts on its grid when it's next opened from here, not on
        // whichever game's page was last left open in it.
        shell.libraryInGame = false;
        shell.gameFromHome = false;
    }
    else
    {
        shell.sidebarFocused = fromSidebar;
        // A Queue with no cards: its row of recent installs, or with none of
        // those either, the sidebar - nothing on the page to stand on.
        if (page == SHELL_PAGE_QUEUE && !fromSidebar && shell.queueCount == 0)
        {
            if (shell.queueRecentCount > 0)
                shell.queueOnRecents = true;
            else
                shell.sidebarFocused = true;
        }
    }
}

// ---------------------------------------------------------------------------
// The Store's front page
// ---------------------------------------------------------------------------

#define STORE_MIDDOT "  \xC2\xB7  "

// The featured games, from featured.json in the repository - an event's, or
// the week's - as Featured.h has them. Picked up each frame; the details
// under the large tile are the Xbox Live catalog's.
static FeaturedSet g_featured;
static unsigned long g_featuredChanges = (unsigned long)-1;
static StoreFeaturedView g_featuredTiles[STORE_FEATURED_MAX];
static int g_featuredCount = 0;
static char g_featuredDetail[192];

static void AppendText(char *out, size_t outSize, const char *separator, const char *text);

// The latest set; true if it changed since the last call.
static bool RefreshFeatured()
{
    unsigned long changes = 0;
    FeaturedSet set;
    GetFeatured(&set, &changes);
    if (changes == g_featuredChanges)
        return false;
    g_featuredChanges = changes;
    g_featured = set;
    g_featuredCount = set.count < STORE_FEATURED_MAX ? set.count : STORE_FEATURED_MAX;
    for (int i = 0; i < g_featuredCount; ++i)
    {
        StoreGame game;
        g_featuredTiles[i].titleId = set.titleIds[i];
        g_featuredTiles[i].name = StoreGameByTitleId(set.titleIds[i], &game) ? game.name : "";
        g_featuredTiles[i].detail = NULL;
    }
    RequestStoreDetails(set.titleIds[0]);
    return true;
}

// The other ways in - those still to come marked SOON. DLC and title updates
// are on each game's page instead.
// The Store's Homebrew page. ConsoleMods let Omni360 through their bot
// protection on 2026-11-01, with the user agent Derf asked for - see
// UserAgentFor in downloadFile.cpp. False draws the button faded, marked
// SOON, as it was until then.
#define HOMEBREW_STORE_OPEN true

// Search is Y, anywhere on the front page.
static const StoreButtonView kStoreButtons[STORE_BUTTON_COUNT] = {
    { "Homebrew", !HOMEBREW_STORE_OPEN },
    { "XBLA", false },
    { "XBLIG", false },
    { "Original Xbox", false },
};

// What each will be, for the toast when one's pressed before then.
#define STORE_BUTTON_HOMEBREW 0
#define STORE_BUTTON_XBLA  1
#define STORE_BUTTON_XBLIG 2
#define STORE_BUTTON_XBOX  3
static const StringId kStoreButtonsSoon[STORE_BUTTON_COUNT] = {
    STR_STORE_SOON_HOMEBREW,
    STR_STORE_SOON_XBLA,
    STR_STORE_SOON_XBLIG,
    STR_STORE_SOON_XBOX,
};
// The buttons' labels, looked up as they're shown.
static const StringId kStoreButtonNames[STORE_BUTTON_COUNT] = {
    STR_STORE_BUTTON_HOMEBREW, STR_STORE_BUTTON_XBLA, STR_STORE_BUTTON_XBLIG, STR_SECTION_XBOX,
};

static const char kStoreLetters[] = "*#ABCDEFGHIJKLMNOPQRSTUVWXYZ"; // STORE_LETTER_ALL first

// A to Z tile's hint: "Browse B", "Browse 0-9", or for All just "Browse",
// as the category buttons say.
static void BrowseHint(WCHAR *out, int outSize, char letter)
{
    if (letter == STORE_LETTER_ALL)
        _snwprintf(out, outSize, L"%s", TrW(STR_BROWSE));
    else
    {
        char one[2] = { letter, '\0' }, line[64];
        TrFormat(line, sizeof(line), STR_BROWSE_LETTER, letter == '#' ? Tr(STR_STORE_DIGITS) : one);
        Utf8ToWideText(line, out, outSize);
    }
    out[outSize - 1] = L'\0';
}

// A genre from the Xbox Live catalog in the words the Store's own rows use:
// "Action & Adventure" reads "Action and adventure". English only - the
// catalog's other languages have their own conventions.
static const char *TidyGenre(const char *genre)
{
    static char out[96];
    const char *locale = XboxLocaleForLanguage();
    if (locale == NULL || _strnicmp(locale, "en", 2) != 0)
        return genre;

    size_t o = 0;
    bool wordStart = true, firstWord = true;
    for (const char *p = genre; *p != '\0' && o + 4 < sizeof(out); ++p)
    {
        if (p[0] == ' ' && p[1] == '&' && p[2] == ' ')
        {
            memcpy(out + o, " and ", 5);
            o += 5;
            p += 2;
            wordStart = true;
            continue;
        }
        char c = *p;
        if (c == ',')
            firstWord = true; // each genre in a list starts with a capital
        else if (wordStart && c != ' ')
        {
            // A capitalised word after the first goes lower case; one in
            // capitals throughout (RPG) is a name and stays as it is.
            if (!firstWord && c >= 'A' && c <= 'Z' && p[1] >= 'a' && p[1] <= 'z')
                c = (char)(c - 'A' + 'a');
            firstWord = false;
        }
        wordStart = (c == ' ' || c == ',');
        out[o++] = c;
    }
    out[o] = '\0';
    return out;
}

// The rows under the A to Z - Popular, Top rated, a genre each - as
// StoreRows.h has them, looked up once.
static StoreGame g_rowGames[STORE_ROWS_MAX][STORE_ROW_TILES_MAX];
static StoreTileView g_rowTiles[STORE_ROWS_MAX][STORE_ROW_TILES_MAX];
static int g_rowCounts[STORE_ROWS_MAX];
static int g_rowCount = 0;

// The rows of cards - the Collections, then the Publishers - a card each, as
// StoreCollections.h has them. Only rows with cards, from the top.
struct StoreCardRow
{
    StringId name; // looked up as the view is made, so it follows the language
    StoreCollectionView cards[STORE_COLLECTIONS_MAX];
    int ids[STORE_COLLECTIONS_MAX]; // each card's, for StoreCollectionGames
    int count;
};
static StoreCardRow g_cardRows[STORE_CARD_ROWS];
static int g_cardRowCount = 0;

// Adds a card for collection `id` to a row, if the Store has any of its
// games - publisher `publisher`'s, drawn with its logos, or -1.
static void AddStoreCard(StoreCardRow &row, int id, int publisher)
{
    if (id < 0 || row.count >= STORE_COLLECTIONS_MAX)
        return;
    StoreGame games[STORE_ROW_TILES_MAX];
    StoreCollectionView &card = row.cards[row.count];
    memset(&card, 0, sizeof(card));
    card.count = StoreCollectionGames(id, games, STORE_ROW_TILES_MAX);
    if (card.count == 0)
        return;
    card.name = StoreCollectionName(id);
    card.art = StoreCollectionArt(id);
    card.logos[0] = card.logos[1] = -1;
    if (publisher >= 0 && StorePublisherStyleOf(publisher, &card.tint, &card.shade, card.logos))
    {
        card.publisher = true;
        card.art = 0; // no wallpaper to fetch
    }
    row.ids[row.count++] = id;
}

// The spotlight - "Only on Xbox 360" - over them, a collection of its own;
// count 0 when there's none.
static StoreCollectionView g_spotlight;
static int g_spotlightId = -1;

static void BuildStoreRows()
{
    memset(&g_spotlight, 0, sizeof(g_spotlight));
    g_spotlightId = StoreSpotlightCollection();
    if (g_spotlightId >= 0)
    {
        StoreGame games[STORE_ROW_TILES_MAX];
        g_spotlight.count = StoreCollectionGames(g_spotlightId, games, STORE_ROW_TILES_MAX);
        g_spotlight.name = StoreCollectionName(g_spotlightId);
        g_spotlight.art = StoreCollectionArt(g_spotlightId);
    }

    g_cardRowCount = 0;
    {
        StoreCardRow &row = g_cardRows[g_cardRowCount];
        row.name = STR_STORE_COLLECTIONS;
        row.count = 0;
        for (int c = 0; c < StoreCollectionCount(); ++c)
            AddStoreCard(row, c, -1);
        if (row.count > 0)
            g_cardRowCount++;
    }
    {
        StoreCardRow &row = g_cardRows[g_cardRowCount];
        row.name = STR_STORE_PUBLISHERS;
        row.count = 0;
        for (int p = 0; p < StorePublisherCount(); ++p)
            AddStoreCard(row, StorePublisherCollection(p), p);
        if (row.count > 0)
            g_cardRowCount++;
    }

    g_rowCount = 0;
    const int rows = StoreRowCount() < STORE_ROWS_MAX ? StoreRowCount() : STORE_ROWS_MAX;
    for (int r = 0; r < rows; ++r)
    {
        int n = StoreRowGames(r, g_rowGames[g_rowCount], STORE_ROW_TILES_MAX);
        // One tile per name: regional copies (Scene It's) share an English
        // name and would show twice, the same cover side by side.
        {
            StoreGame *games = g_rowGames[g_rowCount];
            int kept = 0;
            for (int i = 0; i < n; ++i)
            {
                bool seen = false;
                for (int j = 0; j < kept && !seen; ++j)
                    seen = _stricmp(games[j].name, games[i].name) == 0;
                if (!seen)
                    games[kept++] = games[i];
            }
            n = kept;
        }
        if (n == 0)
            continue;
        for (int i = 0; i < n; ++i)
        {
            StoreTileView &tile = g_rowTiles[g_rowCount][i];
            tile.titleId = StoreCoverKey(g_rowGames[g_rowCount][i].titleId, g_rowGames[g_rowCount][i].name);
            tile.name = g_rowGames[g_rowCount][i].name;
            tile.letter = g_rowGames[g_rowCount][i].letter;
            tile.indie = false;
            tile.gameTitleId = g_rowGames[g_rowCount][i].titleId;
            tile.installed = false;
        }
        g_rowCounts[g_rowCount++] = n;
    }
}

// Where focus is on a row: its game at `place`, kept to the row.
static int StoreRowFocus(int row, int place)
{
    if (place >= g_rowCounts[row])
        place = g_rowCounts[row] - 1;
    if (place < 0)
        place = 0;
    return STORE_FOCUS_ROWS + row * STORE_ROW_TILES_MAX + place;
}

static StorePageView MakeStoreView(const Shell &shell)
{
    StorePageView view;
    memset(&view, 0, sizeof(view));
    // Not signed in: the banner that asks, over everything - the Store is
    // where downloading starts.
    if (!shell.keysSaved)
    {
        view.signIn = Tr(STR_SIGN_IN_BANNER);
        view.signInButton = Tr(STR_SIGN_IN);
        view.signInFocused = shell.storeOnSignIn;
    }
    view.featuredLabel = g_featured.label;
    view.featuredCount = g_featuredCount;
    view.spotlight = g_spotlight;
    if (g_spotlightId >= 0)
        view.spotlight.name = StoreCollectionName(g_spotlightId);
    view.spotlightDetail = Tr(STR_STORE_SPOTLIGHT_DETAIL);
    view.cardRowCount = g_cardRowCount;
    for (int cr = 0; cr < g_cardRowCount; ++cr)
    {
        StoreCardRowView &cards = view.cardRows[cr];
        cards.name = Tr(g_cardRows[cr].name);
        cards.count = g_cardRows[cr].count;
        for (int c = 0; c < cards.count; ++c)
        {
            cards.cards[c] = g_cardRows[cr].cards[c];
            cards.cards[c].name = StoreCollectionName(g_cardRows[cr].ids[c]);
        }
        cards.scroll = shell.storeCardScroll[cr];
    }
    view.rowCount = g_rowCount;
    for (int r = 0; r < g_rowCount; ++r)
    {
        view.rows[r].name = StoreRowName(r);
        view.rows[r].tiles = g_rowTiles[r];
        view.rows[r].count = g_rowCounts[r];
        view.rows[r].scroll = shell.storeRowScroll[r];
    }
    for (int i = 0; i < g_featuredCount; ++i)
        view.featured[i] = g_featuredTiles[i];

    // Who made the large tile's game, and what it is, once the catalog says.
    static StoreDetails details;
    if (GetStoreDetails(g_featuredTiles[0].titleId, &details) == STORE_DETAILS_READY)
    {
        g_featuredDetail[0] = '\0';
        AppendText(g_featuredDetail, sizeof(g_featuredDetail), "", details.developer);
        if (details.genre[0] != '\0')
            AppendText(g_featuredDetail, sizeof(g_featuredDetail), STORE_MIDDOT, TidyGenre(details.genre));
        view.featured[0].detail = g_featuredDetail[0] != '\0' ? g_featuredDetail : NULL;
    }
    for (int i = 0; i < STORE_BUTTON_COUNT; ++i)
    {
        view.buttons[i] = kStoreButtons[i];
        view.buttons[i].label = Tr(kStoreButtonNames[i]);
    }
    view.letters = kStoreLetters;
    view.focus = shell.storeFocus;
    view.scroll = shell.storeScroll;
    view.focused = !shell.sidebarFocused;
    return view;
}

// The featured tile next to tile f in the D-pad's direction - the nearest
// whose side faces it, its middle closest in line - or -1 for none.
static int NextFeaturedTile(int f, WORD nav)
{
    float ax, ay, aw, ah;
    StoreFeaturedTileRect(g_featuredCount, f, &ax, &ay, &aw, &ah);
    const float acx = ax + aw * 0.5f, acy = ay + ah * 0.5f, slack = 2.0f;
    int best = -1;
    float bestScore = 0.0f;
    for (int j = 0; j < g_featuredCount; ++j)
    {
        if (j == f)
            continue;
        float bx, by, bw, bh;
        StoreFeaturedTileRect(g_featuredCount, j, &bx, &by, &bw, &bh);
        const float bcx = bx + bw * 0.5f, bcy = by + bh * 0.5f;
        float along, across;
        if (nav == XINPUT_GAMEPAD_DPAD_RIGHT && bx >= ax + aw - slack)
            along = bx - (ax + aw), across = fabsf(bcy - acy);
        else if (nav == XINPUT_GAMEPAD_DPAD_LEFT && bx + bw <= ax + slack)
            along = ax - (bx + bw), across = fabsf(bcy - acy);
        else if (nav == XINPUT_GAMEPAD_DPAD_DOWN && by >= ay + ah - slack)
            along = by - (ay + ah), across = fabsf(bcx - acx);
        else if (nav == XINPUT_GAMEPAD_DPAD_UP && by + bh <= ay + slack)
            along = ay - (by + bh), across = fabsf(bcx - acx);
        else
            continue;
        const float score = along + across * 2.0f;
        if (best < 0 || score < bestScore)
        {
            best = j;
            bestScore = score;
        }
    }
    return best;
}

// Where focus is on a row of cards: card `place`, kept to the row.
static int StoreCardFocus(int cardRow, int place)
{
    if (place >= g_cardRows[cardRow].count)
        place = g_cardRows[cardRow].count - 1;
    if (place < 0)
        place = 0;
    return STORE_FOCUS_COLLECTIONS + cardRow * STORE_COLLECTIONS_MAX + place;
}

// The letter in the A to Z's last row under about the same place as one of
// `across` things on screen.
static int LastLetterRowFocus(int onScreen, int across)
{
    const int perRow = StoreLettersPerRow();
    int l = ((STORE_LETTER_COUNT - 1) / perRow) * perRow + onScreen * perRow / across;
    if (l > STORE_LETTER_COUNT - 1)
        l = STORE_LETTER_COUNT - 1;
    return STORE_FOCUS_LETTERS + l;
}

// The D-pad on the front page. The featured tiles are a large one and up to
// four beside it, gone between by where they are; the buttons are one row
// under them; the letters wrap, perRow to a row; the Collections and the
// rows of games under them go sideways. Left from the first column goes to
// the sidebar.
static void StepStoreFocus(WORD nav, Shell &shell)
{
    const int perRow = StoreLettersPerRow();
    int i = shell.storeFocus;

    if (i < STORE_FOCUS_BUTTONS)
    {
        const int f = i - STORE_FOCUS_FEATURED;
        const int next = NextFeaturedTile(f, nav);
        if (next >= 0)
            i = STORE_FOCUS_FEATURED + next;
        else if (nav == XINPUT_GAMEPAD_DPAD_LEFT)
            FocusSidebar(shell);
        else if (nav == XINPUT_GAMEPAD_DPAD_DOWN)
        {
            // The button under it: the first for the large tile, else the
            // one under its middle.
            float x, y, w, h;
            StoreFeaturedTileRect(g_featuredCount, f, &x, &y, &w, &h);
            const float under = (f == 0) ? x + 1.0f : x + w * 0.5f;
            int b = 0;
            for (int k = 0; k < STORE_BUTTON_COUNT; ++k)
            {
                float bx, by, bw, bh;
                StoreButtonRect(k, &bx, &by, &bw, &bh);
                if (under >= bx)
                    b = k;
            }
            i = STORE_FOCUS_BUTTONS + b;
        }
    }
    else if (i < STORE_FOCUS_LETTERS)
    {
        const int b = i - STORE_FOCUS_BUTTONS;
        if (nav == XINPUT_GAMEPAD_DPAD_RIGHT && b + 1 < STORE_BUTTON_COUNT)
            i++;
        else if (nav == XINPUT_GAMEPAD_DPAD_LEFT)
        {
            if (b == 0)
                FocusSidebar(shell);
            else
                i--;
        }
        else if (nav == XINPUT_GAMEPAD_DPAD_UP)
        {
            // The lowest featured tile over the button's middle.
            float bx, by, bw, bh;
            StoreButtonRect(b, &bx, &by, &bw, &bh);
            const float mid = bx + bw * 0.5f;
            int best = 0;
            float bestBottom = -1.0f;
            for (int k = 0; k < g_featuredCount; ++k)
            {
                float x, y, w, h;
                StoreFeaturedTileRect(g_featuredCount, k, &x, &y, &w, &h);
                if (mid >= x && mid <= x + w && y + h > bestBottom)
                {
                    best = k;
                    bestBottom = y + h;
                }
            }
            i = STORE_FOCUS_FEATURED + best;
        }
        else if (nav == XINPUT_GAMEPAD_DPAD_DOWN)
            i = STORE_FOCUS_LETTERS + (b * perRow * 2 + STORE_BUTTON_COUNT) / (STORE_BUTTON_COUNT * 2);
    }
    else if (i < STORE_FOCUS_SPOTLIGHT)
    {
        const int l = i - STORE_FOCUS_LETTERS;
        const int col = l % perRow;
        if (nav == XINPUT_GAMEPAD_DPAD_RIGHT && col + 1 < perRow && l + 1 < STORE_LETTER_COUNT)
            i++;
        else if (nav == XINPUT_GAMEPAD_DPAD_LEFT)
        {
            if (col == 0)
                FocusSidebar(shell);
            else
                i--;
        }
        else if (nav == XINPUT_GAMEPAD_DPAD_UP)
        {
            if (l >= perRow)
                i -= perRow;
            else
                i = STORE_FOCUS_BUTTONS + col * STORE_BUTTON_COUNT / perRow;
        }
        else if (nav == XINPUT_GAMEPAD_DPAD_DOWN && l / perRow < (STORE_LETTER_COUNT - 1) / perRow)
        {
            // Down onto a shorter last row lands on its last letter.
            i = (l + perRow < STORE_LETTER_COUNT) ? i + perRow : STORE_FOCUS_LETTERS + STORE_LETTER_COUNT - 1;
        }
        else if (nav == XINPUT_GAMEPAD_DPAD_DOWN && g_spotlight.count > 0)
            i = STORE_FOCUS_SPOTLIGHT;
        else if (nav == XINPUT_GAMEPAD_DPAD_DOWN && g_cardRowCount > 0)
        {
            // Onto the Collections, under about the same place.
            i = StoreCardFocus(0, shell.storeCardScroll[0] + col * StoreCollectionsAcross() / perRow);
        }
        else if (nav == XINPUT_GAMEPAD_DPAD_DOWN && g_rowCount > 0)
        {
            // Into the first row of games, under about the same place.
            i = StoreRowFocus(0, shell.storeRowScroll[0] + col * StoreRowTilesAcross() / perRow);
        }
    }
    else if (i == STORE_FOCUS_SPOTLIGHT)
    {
        // The spotlight, across the page: up to the letters' last row, down
        // to the Collections or the games.
        if (nav == XINPUT_GAMEPAD_DPAD_LEFT)
            FocusSidebar(shell);
        else if (nav == XINPUT_GAMEPAD_DPAD_UP)
            i = LastLetterRowFocus(0, 1);
        else if (nav == XINPUT_GAMEPAD_DPAD_DOWN && g_cardRowCount > 0)
            i = StoreCardFocus(0, shell.storeCardScroll[0]);
        else if (nav == XINPUT_GAMEPAD_DPAD_DOWN && g_rowCount > 0)
            i = StoreRowFocus(0, shell.storeRowScroll[0]);
    }
    else if (i < STORE_FOCUS_ROWS)
    {
        // A row of cards: along it, up to the row of cards above or the
        // spotlight or the letters, down to the next or the games.
        const int cr = (i - STORE_FOCUS_COLLECTIONS) / STORE_COLLECTIONS_MAX;
        const int place = (i - STORE_FOCUS_COLLECTIONS) % STORE_COLLECTIONS_MAX;
        const int onScreen = place - shell.storeCardScroll[cr];
        if (nav == XINPUT_GAMEPAD_DPAD_RIGHT && place + 1 < g_cardRows[cr].count)
            i++;
        else if (nav == XINPUT_GAMEPAD_DPAD_LEFT)
        {
            if (place == 0)
                FocusSidebar(shell);
            else
                i--;
        }
        else if (nav == XINPUT_GAMEPAD_DPAD_UP && cr > 0)
            i = StoreCardFocus(cr - 1, shell.storeCardScroll[cr - 1] + onScreen);
        else if (nav == XINPUT_GAMEPAD_DPAD_UP && g_spotlight.count > 0)
            i = STORE_FOCUS_SPOTLIGHT;
        else if (nav == XINPUT_GAMEPAD_DPAD_UP)
            i = LastLetterRowFocus(onScreen, StoreCollectionsAcross());
        else if (nav == XINPUT_GAMEPAD_DPAD_DOWN && cr + 1 < g_cardRowCount)
            i = StoreCardFocus(cr + 1, shell.storeCardScroll[cr + 1] + onScreen);
        else if (nav == XINPUT_GAMEPAD_DPAD_DOWN && g_rowCount > 0)
            i = StoreRowFocus(0, shell.storeRowScroll[0] + onScreen * StoreRowTilesAcross() / StoreCollectionsAcross());
    }
    else
    {
        // A row of games: along it, or to the same place on screen in the
        // row above or below.
        const int r = (i - STORE_FOCUS_ROWS) / STORE_ROW_TILES_MAX;
        const int place = (i - STORE_FOCUS_ROWS) % STORE_ROW_TILES_MAX;
        const int onScreen = place - shell.storeRowScroll[r];
        if (nav == XINPUT_GAMEPAD_DPAD_RIGHT && place + 1 < g_rowCounts[r])
            i++;
        else if (nav == XINPUT_GAMEPAD_DPAD_LEFT)
        {
            if (place == 0)
                FocusSidebar(shell);
            else
                i--;
        }
        else if (nav == XINPUT_GAMEPAD_DPAD_DOWN && r + 1 < g_rowCount)
            i = StoreRowFocus(r + 1, shell.storeRowScroll[r + 1] + onScreen);
        else if (nav == XINPUT_GAMEPAD_DPAD_UP && r > 0)
            i = StoreRowFocus(r - 1, shell.storeRowScroll[r - 1] + onScreen);
        else if (nav == XINPUT_GAMEPAD_DPAD_UP && g_cardRowCount > 0)
        {
            // Back up to the last row of cards, under about the same place.
            const int last = g_cardRowCount - 1;
            i = StoreCardFocus(last, shell.storeCardScroll[last] +
                                         onScreen * StoreCollectionsAcross() / StoreRowTilesAcross());
        }
        else if (nav == XINPUT_GAMEPAD_DPAD_UP && g_spotlight.count > 0)
            i = STORE_FOCUS_SPOTLIGHT;
        else if (nav == XINPUT_GAMEPAD_DPAD_UP)
        {
            // Back up to the letters' last row, under about the same place.
            i = LastLetterRowFocus(onScreen, StoreRowTilesAcross());
        }
    }

    shell.storeFocus = i;
}

// A featured slot the current set doesn't fill - after featured.json brought
// fewer games - isn't somewhere focus can be.
static void KeepStoreFocusOnATile(Shell &shell)
{
    if (shell.storeFocus >= STORE_FOCUS_FEATURED + g_featuredCount && shell.storeFocus < STORE_FOCUS_BUTTONS)
        shell.storeFocus = STORE_FOCUS_FEATURED;
}

// A section's name, for its page and its letters' headers.
static const char *SectionName(int section)
{
    switch (section)
    {
    case SECTION_XBLIG: return Tr(STR_SECTION_XBLIG);
    case SECTION_XBOX:  return Tr(STR_SECTION_XBOX);
    default:            return Tr(STR_SECTION_XBLA);
    }
}

// The Store letters' filters and order, chosen on the Filter and sort panel -
// Y on a letter of disc games. The regions, language and order are someone's
// preferences, kept in settings.txt, as is whether to show the games nobody
// has uploaded; genre and rating are what they're looking for now, and are
// cleared when they leave the Store.
// Arcade and indie games have nothing to filter by, so their letters show
// everything, A to Z - and the Original Xbox's have no genres or ratings.
enum StoreSort
{
    STORE_SORT_AZ,
    STORE_SORT_POPULAR, // by how many people rated it on Xbox Live
    STORE_SORT_RATED,   // by its stars
    STORE_SORT_COUNT
};
static const char *const kSortKeys[STORE_SORT_COUNT] = { "a-z", "popular", "rated" };
static const StringId kSortNames[STORE_SORT_COUNT] = { STR_SORT_A_TO_Z, STR_SORT_POPULAR, STR_SORT_RATED };

// The region checkboxes; none ticked is every region. A region-free (World)
// game is under every one.
static const struct { const char *key; StringId name; unsigned short mask; } kFilterRegions[] =
{
    { "usa",  STR_REGION_USA,    STORE_REGIONS_USA },
    { "eur",  STR_REGION_EUROPE, STORE_REGIONS_EUR },
    { "jpn",  STR_REGION_JAPAN,  STORE_REGIONS_JPN },
    { "asia", STR_REGION_ASIA,   STORE_REGIONS_ASIA },
};
#define FILTER_REGION_COUNT (int)(sizeof(kFilterRegions) / sizeof(kFilterRegions[0]))

// Genre's values: Any, the main genres, then the two tags with rows of their
// own on the front page.
#define FILTER_GENRE_FAMILY (STORE_GENRE_COUNT + 1)
#define FILTER_GENRE_KINECT (STORE_GENRE_COUNT + 2)
#define FILTER_GENRE_VALUES (STORE_GENRE_COUNT + 3)

static const StringId kRatingNames[] = { STR_ANY, STR_RATING_3_UP, STR_RATING_4_UP };
#define FILTER_RATING_VALUES 3

// Top rated puts games fewer people rated than this after the rest - five
// stars from three people isn't top rated.
#define TOP_RATED_MIN_RATINGS 100

struct StoreFilter
{
    int sort;              // STORE_SORT_*
    unsigned int regions;  // bits of kFilterRegions; 0 for every region
    int genre;             // 0 for any; a main genre, 1 to STORE_GENRE_COUNT; or FILTER_GENRE_FAMILY/KINECT
    int language;          // 0 for any, else 1 + StoreLanguageName's
    int rating;            // into kRatingNames: at least 2 + rating stars
    bool showMissing;      // the games nobody has uploaded too, faded and unselectable
};
static StoreFilter g_filter;
static bool g_filterRead = false;

static const char *GenreValueName(int genre)
{
    if (genre == FILTER_GENRE_FAMILY)
        return Tr(STR_GENRE_FAMILY);
    if (genre == FILTER_GENRE_KINECT)
        return Tr(STR_GENRE_KINECT);
    return genre > 0 ? StoreGenreName(genre) : Tr(STR_ANY);
}

// "name=" in settings.txt's line, up to the next ';', into out.
static void FilterPart(const char *line, const char *name, char *out, size_t outSize)
{
    out[0] = '\0';
    const size_t nameLen = strlen(name);
    for (const char *at = line; at != NULL && *at != '\0'; at = strchr(at, ';'), at = at ? at + 1 : NULL)
    {
        if (strncmp(at, name, nameLen) == 0 && at[nameLen] == '=')
        {
            const char *value = at + nameLen + 1;
            size_t len = strcspn(value, ";");
            if (len > outSize - 1)
                len = outSize - 1;
            memcpy(out, value, len);
            out[len] = '\0';
            return;
        }
    }
}

static const StoreFilter &Filter()
{
    if (g_filterRead)
        return g_filter;
    g_filterRead = true;
    memset(&g_filter, 0, sizeof(g_filter));

    char line[256], part[64];
    GetSettingsPath(STORE_FILTER_KEY, "sort=a-z;missing=1", line, sizeof(line));

    FilterPart(line, "sort", part, sizeof(part));
    for (int i = 0; i < STORE_SORT_COUNT; ++i)
    {
        if (_stricmp(part, kSortKeys[i]) == 0)
            g_filter.sort = i;
    }
    FilterPart(line, "regions", part, sizeof(part));
    for (int i = 0; i < FILTER_REGION_COUNT; ++i)
    {
        if (strstr(part, kFilterRegions[i].key) != NULL)
            g_filter.regions |= 1u << i;
    }
    FilterPart(line, "language", part, sizeof(part));
    for (int l = 0; l < STORE_LANGUAGE_COUNT && part[0] != '\0'; ++l)
    {
        if (_stricmp(part, StoreLanguageName(l)) == 0)
            g_filter.language = 1 + l;
    }
    // On unless it was turned off. It shipped off behind a warning while the
    // list was the Xbox Live catalog minus the Store - 312 rows, a third of
    // them duplicates, PC games and test products. Every row has since been
    // read by hand (tools/data/missing-games.txt), which left 32 games that
    // really did come out and really aren't on archive.org, so they belong on
    // the letter pages by default. An older settings.txt that says missing=0 is someone
    // who didn't want them, and still doesn't.
    FilterPart(line, "missing", part, sizeof(part));
    g_filter.showMissing = (part[0] != '0');
    return g_filter;
}

static void SaveFilter()
{
    const StoreFilter &f = Filter();
    char regions[32] = "";
    for (int i = 0; i < FILTER_REGION_COUNT; ++i)
    {
        if (f.regions & (1u << i))
            AppendText(regions, sizeof(regions), regions[0] != '\0' ? "," : "", kFilterRegions[i].key);
    }
    char line[256];
    _snprintf(line, sizeof(line), "sort=%s;regions=%s;language=%s;missing=%d", kSortKeys[f.sort], regions,
              f.language > 0 ? StoreLanguageName(f.language - 1) : "", f.showMissing ? 1 : 0);
    line[sizeof(line) - 1] = '\0';
    if (!SetSettingsValue(STORE_FILTER_KEY, line))
        ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_SETTINGS_TXT_COULD_NOT_BE), NULL);
}

// Whether anything but the order is chosen.
static bool FilterNarrows(const StoreFilter &f)
{
    return f.regions != 0 || f.genre != 0 || f.language != 0 || f.rating != 0;
}

// Clears genre and rating. True if either was set.
static bool ClearSessionFilters()
{
    Filter(); // read before it's changed
    if (g_filter.genre == 0 && g_filter.rating == 0)
        return false;
    g_filter.genre = 0;
    g_filter.rating = 0;
    return true;
}

// Whether a section's letters can be sorted and filtered by rating: the
// front page's (-1) and the Arcade's, from Xbox Live's catalog, and the
// Original Xbox's, from LaunchBox's - not indie games', hardly any of which
// LaunchBox's users have rated. Every section takes a genre.
static bool SectionHasInfo(int section)
{
    return section != SECTION_XBLIG;
}

// Whether a section's games come in regions and languages: discs do - the
// front page's and the Original Xbox's - and Arcade and indie games don't.
static bool SectionHasRegions(int section)
{
    return section == -1 || section == SECTION_XBOX;
}

// Whether a section's letters can show the games nobody has uploaded:
// CatalogTitles.h is the 360's retail discs, so only the front page's.
static bool SectionHasMissing(int section)
{
    return section == -1;
}

// The filters as they apply to a section's letters: section as
// OpenStoreLetter's.
static StoreFilter FilterFor(int section)
{
    StoreFilter f = Filter();
    if (!SectionHasInfo(section))
    {
        // Indie games: a genre, from LaunchBox, but nothing to rank by.
        f.sort = STORE_SORT_AZ;
        f.rating = 0;
    }
    if (!SectionHasRegions(section))
    {
        f.regions = 0;
        f.language = 0;
    }
    if (!SectionHasMissing(section))
        f.showMissing = false;
    return f;
}

// The regions ticked, as STORE_REGION_* bits, World included; 0 for every
// region.
static unsigned short FilterRegionMask(const StoreFilter &f)
{
    unsigned short mask = 0;
    for (int i = 0; i < FILTER_REGION_COUNT; ++i)
    {
        if (f.regions & (1u << i))
            mask |= kFilterRegions[i].mask;
    }
    return mask != 0 ? (unsigned short)(mask | STORE_REGION_WORLD) : 0;
}

static bool FilterLets(const StoreFilter &f, const StoreGame &game, const StoreGameInfo *info)
{
    const unsigned short regions = FilterRegionMask(f);
    if (regions != 0 && !(game.regions & regions))
        return false;
    if (f.genre != 0)
    {
        if (info == NULL)
            return false;
        if (f.genre == FILTER_GENRE_FAMILY ? !(info->tags & STORE_TAG_FAMILY)
            : f.genre == FILTER_GENRE_KINECT ? !(info->tags & STORE_TAG_KINECT)
            : info->genre != f.genre)
            return false;
    }
    // A missing game has no versions, so no languages either - the language
    // filter would hide every one of them rather than narrow them down.
    if (f.language != 0 && !StoreGameMissing(game) &&
        !(StoreGameLanguages(&game) & (1UL << (f.language - 1))))
        return false;
    if (f.rating != 0 && (info == NULL || info->stars < (f.rating + 2) * 10))
        return false;
    return true;
}

// Whether a goes before b in the sort - both have info or not as given; a
// game the catalog hasn't got goes last.
static bool SortsBefore(int sort, const StoreGameInfo &a, bool aKnown, const StoreGameInfo &b, bool bKnown)
{
    if (aKnown != bKnown)
        return aKnown;
    if (!aKnown)
        return false;
    if (sort == STORE_SORT_RATED)
    {
        const bool aMany = a.ratings >= TOP_RATED_MIN_RATINGS, bMany = b.ratings >= TOP_RATED_MIN_RATINGS;
        if (aMany != bMany)
            return aMany;
        if (a.stars != b.stars)
            return a.stars > b.stars;
    }
    return a.ratings > b.ratings;
}

// What CompareForSort sorts by: qsort takes no context of its own.
static const StoreGameInfo *g_sortInfo;
static const bool *g_sortKnown;
static int g_sortBy;

// For qsort, of positions into g_sortInfo: by SortsBefore, then position.
static int CompareForSort(const void *a, const void *b)
{
    const int i = *(const int *)a, j = *(const int *)b;
    if (SortsBefore(g_sortBy, g_sortInfo[i], g_sortKnown[i], g_sortInfo[j], g_sortKnown[j]))
        return -1;
    if (SortsBefore(g_sortBy, g_sortInfo[j], g_sortKnown[j], g_sortInfo[i], g_sortKnown[i]))
        return 1;
    return i - j;
}

// A disc letter's games that the filters let through, in the chosen order,
// into g_storeGames - the front page's, or the Original Xbox's with section
// SECTION_XBOX.
static int FilteredGamesForLetter(char letter, int section)
{
    int all = (section == SECTION_XBOX) ? XboxGamesForLetter(letter, g_storeGames, MAX_STORE_GAMES)
                                        : StoreGamesForLetter(letter, g_storeGames, MAX_STORE_GAMES);
    const StoreFilter f = FilterFor(section);

    // The games nobody has uploaded, merged in by name. Both lists are in
    // the Store's order already, so it's the one pass.
    if (f.showMissing)
    {
        static StoreGame gone[CATALOG_TITLE_COUNT];
        static StoreGame merged[MAX_STORE_GAMES];
        const int goneCount = CatalogTitlesForLetter(letter, gone, CATALOG_TITLE_COUNT);
        if (goneCount > 0 && all + goneCount <= MAX_STORE_GAMES)
        {
            int i = 0, j = 0, n = 0;
            while (i < all || j < goneCount)
            {
                if (j >= goneCount ||
                    (i < all && CompareStoreNames(g_storeGames[i].name, gone[j].name) <= 0))
                    merged[n++] = g_storeGames[i++];
                else
                    merged[n++] = gone[j++];
            }
            memcpy(g_storeGames, merged, n * sizeof(merged[0]));
            all = n;
        }
    }

    if (!FilterNarrows(f) && f.sort == STORE_SORT_AZ)
        return all;

    static StoreGameInfo info[MAX_STORE_GAMES];
    static bool known[MAX_STORE_GAMES];
    static int order[MAX_STORE_GAMES];
    static StoreGame sorted[MAX_STORE_GAMES];
    int count = 0;
    for (int i = 0; i < all; ++i)
    {
        StoreGameInfo gi;
        // A missing game's genre and rating are the catalog's, not
        // StoreRows.h's, which covers only what the Store can download.
        const bool has = StoreGameMissing(g_storeGames[i])
                             ? CatalogInfoOf(g_storeGames[i].titleId, &gi)
                             : StoreGameInfoOf(g_storeGames[i].titleId, &gi);
        if (!FilterLets(f, g_storeGames[i], has ? &gi : NULL))
            continue;
        g_storeGames[count] = g_storeGames[i];
        info[count] = gi;
        known[count] = has;
        count++;
    }

    if (f.sort == STORE_SORT_AZ)
        return count;

    // Sorted by position, then put back in that order: equals keep their
    // place, A to Z, which qsort alone doesn't promise.
    for (int i = 0; i < count; ++i)
        order[i] = i;
    g_sortInfo = info;
    g_sortKnown = known;
    g_sortBy = f.sort;
    qsort(order, count, sizeof(order[0]), CompareForSort);
    for (int i = 0; i < count; ++i)
        sorted[i] = g_storeGames[order[i]];
    memcpy(g_storeGames, sorted, count * sizeof(sorted[0]));
    return count;
}

// An Arcade or indie letter's games that the genre and rating let through,
// in the order chosen - from the same table as the 360's: an Arcade game's
// by title ID (Xbox Live's), an indie game's by its name's key
// (LaunchBox's). Returns how many are left in games.
static int FilterArcadeGames(const XblaGame **games, int all, const StoreFilter &f, bool indie)
{
    if (!FilterNarrows(f) && f.sort == STORE_SORT_AZ)
        return all;

    static StoreGameInfo info[MAX_STORE_GAMES];
    static bool known[MAX_STORE_GAMES];
    static int order[MAX_STORE_GAMES];
    static const XblaGame *sorted[MAX_STORE_GAMES];
    int count = 0;
    for (int i = 0; i < all; ++i)
    {
        StoreGameInfo gi;
        // An indie game by its name's key: they all share one title ID.
        const bool has = StoreGameInfoOf(indie ? IndieGameKey(games[i]->name) : games[i]->titleId, &gi);
        if (f.genre != 0)
        {
            if (!has)
                continue;
            if (f.genre == FILTER_GENRE_FAMILY ? !(gi.tags & STORE_TAG_FAMILY)
                : f.genre == FILTER_GENRE_KINECT ? !(gi.tags & STORE_TAG_KINECT)
                : gi.genre != f.genre)
                continue;
        }
        if (f.rating != 0 && (!has || gi.stars < (f.rating + 2) * 10))
            continue;
        games[count] = games[i];
        info[count] = gi;
        known[count] = has;
        count++;
    }

    if (f.sort == STORE_SORT_AZ)
        return count;

    for (int i = 0; i < count; ++i)
        order[i] = i;
    g_sortInfo = info;
    g_sortKnown = known;
    g_sortBy = f.sort;
    qsort(order, count, sizeof(order[0]), CompareForSort);
    for (int i = 0; i < count; ++i)
        sorted[i] = games[order[i]];
    memcpy(games, sorted, count * sizeof(sorted[0]));
    return count;
}

// What's chosen for a section's letters - "USA, Europe, Shooters, Top
// rated"; NULL for nothing but A to Z. With full false, for the header: two
// at most, then how many more.
static const char *FilterSummary(int section, bool full)
{
    const StoreFilter f = FilterFor(section);
    const char *parts[FILTER_REGION_COUNT + 5]; // genre, language, rating, missing, sort
    int n = 0;
    for (int i = 0; i < FILTER_REGION_COUNT; ++i)
    {
        if (f.regions & (1u << i))
            parts[n++] = Tr(kFilterRegions[i].name);
    }
    if (f.genre != 0)
        parts[n++] = GenreValueName(f.genre);
    if (f.language != 0)
        parts[n++] = StoreLanguageName(f.language - 1);
    if (f.rating != 0)
        parts[n++] = Tr(kRatingNames[f.rating]);
    if (f.showMissing)
        parts[n++] = Tr(STR_FILTER_MISSING_SHOWN);
    if (f.sort != STORE_SORT_AZ)
        parts[n++] = Tr(kSortNames[f.sort]);
    if (n == 0)
        return NULL;

    static char summaries[2][160];
    char *summary = summaries[full ? 1 : 0];
    const size_t summarySize = sizeof(summaries[0]);
    const int shown = full ? n : 2;
    summary[0] = '\0';
    for (int i = 0; i < n && i < shown; ++i)
        AppendText(summary, summarySize, ", ", parts[i]);
    if (n > shown)
    {
        char more[16];
        _snprintf(more, sizeof(more), " +%d", n - 2);
        more[sizeof(more) - 1] = '\0';
        AppendText(summary, summarySize, "", more);
    }
    return summary;
}

// Of a game's versions, the one that best fits the filters: in a region
// ticked, and in the language chosen. The first, if none fits better - the
// versions are USA and World first already.
static int BestVersionForFilter(const StoreGame &game)
{
    const StoreFilter &f = Filter();
    const unsigned short regions = FilterRegionMask(f);
    int best = 0, bestScore = 0;
    for (int v = 0; (regions != 0 || f.language != 0) && v < game.versionCount; ++v)
    {
        const StoreRelease *release = StoreReleaseOf(&game, v);
        int score = 0;
        if (regions != 0 && (StoreReleaseRegions(release) & regions))
            score++;
        if (f.language != 0 && (StoreReleaseLanguages(release) & (1UL << (f.language - 1))))
            score++;
        if (score > bestScore)
        {
            best = v;
            bestScore = score;
        }
    }
    return best;
}

// A section's games under one letter, counted - for its A-Z page's faded
// letters.
static int SectionGamesForLetter(int section, char letter)
{
    if (section == SECTION_XBOX)
        return XboxGamesForLetter(letter, g_storeGames, MAX_STORE_GAMES);
    static const XblaGame *scratch[MAX_STORE_GAMES];
    return ArcadeGamesForLetter((ArcadeSet)section, letter, scratch, MAX_STORE_GAMES);
}

// A letter's grid - the front page's discs, or with section >= 0 that
// section's: the arcade's or indie games' lists, or the Original Xbox's
// discs, which are disc games like the front page's.
static void OpenStoreLetter(Shell &shell, char letter, int section)
{
    const bool arcade = (section == SECTION_XBLA || section == SECTION_XBLIG);
    if (arcade)
    {
        // Indie games have no covers to ask for: they're drawn with the
        // indie banner and their names instead (see IndieTile).
        const bool indie = (section == SECTION_XBLIG);
        shell.storeGameCount = ArcadeGamesForLetter((ArcadeSet)section, letter, g_arcadeGames, MAX_STORE_GAMES);
        shell.storeGameCount = FilterArcadeGames(g_arcadeGames, shell.storeGameCount, FilterFor(section), indie);
        for (int i = 0; i < shell.storeGameCount; ++i)
        {
            g_storeTiles[i].titleId = indie ? IndieCoverKey(g_arcadeGames[i]->name) : g_arcadeGames[i]->titleId;
            g_storeTiles[i].name = g_arcadeGames[i]->name;
            g_storeTiles[i].letter = g_arcadeGames[i]->letter;
            g_storeTiles[i].indie = indie;
            g_storeTiles[i].unavailable = false;
            g_storeTiles[i].gameTitleId = indie ? 0 : g_arcadeGames[i]->titleId; // the library doesn't list indie games
            g_storeTiles[i].installed = false;
        }
    }
    else
    {
        shell.storeGameCount = FilteredGamesForLetter(letter, section);
        for (int i = 0; i < shell.storeGameCount; ++i)
        {
            g_storeTiles[i].titleId = StoreCoverKey(g_storeGames[i].titleId, g_storeGames[i].name);
            g_storeTiles[i].name = g_storeGames[i].name;
            g_storeTiles[i].letter = g_storeGames[i].letter;
            g_storeTiles[i].indie = false;
            g_storeTiles[i].unavailable = StoreGameMissing(g_storeGames[i]);
            g_storeTiles[i].gameTitleId = g_storeGames[i].titleId;
            g_storeTiles[i].installed = false;
        }
    }
    shell.storeLetterArcade = arcade;
    shell.storeLetterSection = section;
    shell.storeSearch = false;
    shell.storeInCollection = false;
    shell.storeLetter = letter;
    shell.storeSelected = 0;
    shell.storeLetterScroll = 0;
    shell.storeInLetter = true;
    shell.storeFilterOpen = false;
}

// A collection's games, oldest first, in a letter's grid - unfiltered, as
// it's a series to see whole.
static void OpenStoreCollection(Shell &shell, int collection)
{
    shell.storeGameCount = StoreCollectionGames(collection, g_storeGames, MAX_STORE_GAMES);
    for (int i = 0; i < shell.storeGameCount; ++i)
    {
        g_storeTiles[i].titleId = StoreCoverKey(g_storeGames[i].titleId, g_storeGames[i].name);
        g_storeTiles[i].name = g_storeGames[i].name;
        g_storeTiles[i].letter = g_storeGames[i].letter;
        g_storeTiles[i].indie = false;
        g_storeTiles[i].unavailable = false; // a collection is games the Store has
        g_storeTiles[i].gameTitleId = g_storeGames[i].titleId;
        g_storeTiles[i].installed = false;
    }
    shell.storeLetterArcade = false;
    shell.storeLetterSection = -1;
    shell.storeSearch = false;
    shell.storeInCollection = true;
    shell.storeCollection = collection;
    shell.storeLetter = '\0';
    shell.storeSelected = 0;
    shell.storeLetterScroll = 0;
    shell.storeInLetter = true;
    shell.storeFilterOpen = false;
}

// Whether the open grid is a letter's that the Filter and sort panel
// applies to: not a search's or a collection's. Every section's letters
// take a genre at least - what else, FilterFor says.
static bool LetterFilterable(const Shell &shell)
{
    return !shell.storeSearch && !shell.storeInCollection;
}

// The open letter's games again, after the filters changed - on the same
// game if it's still there.
static void RefilterLetter(Shell &shell)
{
    const char *was = (shell.storeGameCount > 0) ? g_storeTiles[shell.storeSelected].name : NULL;
    const bool panelOpen = shell.storeFilterOpen;
    OpenStoreLetter(shell, shell.storeLetter, shell.storeLetterSection);
    shell.storeFilterOpen = panelOpen;
    for (int i = 0; was != NULL && i < shell.storeGameCount; ++i)
    {
        if (g_storeTiles[i].name == was)
        {
            shell.storeSelected = i;
            break;
        }
    }
}

// Whether the filters left the open letter with nothing - X resets them.
static bool LetterFiltersEmptied(const Shell &shell)
{
    return shell.storeGameCount == 0 && LetterFilterable(shell) && FilterNarrows(FilterFor(shell.storeLetterSection));
}

// The Filter and sort panel's rows.
enum
{
    FILTER_ROW_SORT,
    FILTER_ROW_REGIONS, // a checkbox a region, FILTER_REGION_COUNT of them
    FILTER_ROW_GENRE = FILTER_ROW_REGIONS + FILTER_REGION_COUNT,
    FILTER_ROW_LANGUAGE,
    FILTER_ROW_RATING,
    FILTER_ROW_SHOW_MISSING,
    FILTER_ROW_RESET,
    FILTER_ROW_COUNT
};

static void FilterValueRow(StoreFilterRowView &row, const char *label, const char *value, int index, int count)
{
    row.kind = STORE_FILTER_VALUE;
    row.label = label;
    row.value = value;
    row.canDown = index > 0;
    row.canUp = index + 1 < count;
}

static void FilterCheckRow(StoreFilterRowView &row, const char *label, bool on)
{
    row.kind = STORE_FILTER_CHECK;
    row.label = label;
    row.on = on;
}

// Whether a row does nothing on this letter: sorting, genre and rating on
// the Original Xbox's.
static bool FilterRowDisabled(const Shell &shell, int row)
{
    if (row == FILTER_ROW_SHOW_MISSING)
        return !SectionHasMissing(shell.storeLetterSection);
    if (!SectionHasRegions(shell.storeLetterSection) &&
        ((row >= FILTER_ROW_REGIONS && row < FILTER_ROW_REGIONS + FILTER_REGION_COUNT) || row == FILTER_ROW_LANGUAGE))
        return true;
    return !SectionHasInfo(shell.storeLetterSection) && (row == FILTER_ROW_SORT || row == FILTER_ROW_RATING);
}

static const StoreFilterView *MakeFilterPanel(const Shell &shell)
{
    static StoreFilterRowView rows[FILTER_ROW_COUNT];
    static StoreFilterView panel;
    const StoreFilter f = FilterFor(shell.storeLetterSection);
    memset(rows, 0, sizeof(rows));

    FilterValueRow(rows[FILTER_ROW_SORT], Tr(STR_SORT_BY), Tr(kSortNames[f.sort]), f.sort, STORE_SORT_COUNT);
    for (int i = 0; i < FILTER_REGION_COUNT; ++i)
        FilterCheckRow(rows[FILTER_ROW_REGIONS + i], Tr(kFilterRegions[i].name), (f.regions & (1u << i)) != 0);
    rows[FILTER_ROW_REGIONS].heading = Tr(STR_FILTER_REGIONS);
    FilterValueRow(rows[FILTER_ROW_GENRE], Tr(STR_GENRE), GenreValueName(f.genre), f.genre, FILTER_GENRE_VALUES);
    rows[FILTER_ROW_GENRE].heading = Tr(STR_FILTER_SHOW_ONLY);
    FilterValueRow(rows[FILTER_ROW_LANGUAGE], Tr(STR_LANGUAGE), f.language > 0 ? StoreLanguageName(f.language - 1) : Tr(STR_ANY),
                   f.language, 1 + STORE_LANGUAGE_COUNT);
    FilterValueRow(rows[FILTER_ROW_RATING], Tr(STR_RATING), Tr(kRatingNames[f.rating]), f.rating, FILTER_RATING_VALUES);
    // Says why they're in the grid rather than whose fault it is. The row has
    // about 424 design pixels for a label at this size, so it can't be the
    // full "not available for download" without being truncated.
    FilterCheckRow(rows[FILTER_ROW_SHOW_MISSING], Tr(STR_SHOW_GAMES_YOU_CANT_DOWNLOAD), f.showMissing);
    rows[FILTER_ROW_RESET].kind = STORE_FILTER_BUTTON;
    rows[FILTER_ROW_RESET].label = Tr(STR_RESET_FILTERS);
    static char notFor[64];
    if (shell.storeLetterSection >= 0)
        TrFormat(notFor, sizeof(notFor), STR_FILTER_NOT_FOR, SectionName(shell.storeLetterSection));
    else
        notFor[0] = '\0';
    notFor[sizeof(notFor) - 1] = '\0';
    for (int r = 0; r < FILTER_ROW_COUNT; ++r)
    {
        if (!FilterRowDisabled(shell, r))
            continue;
        rows[r].disabled = true;
        rows[r].canDown = rows[r].canUp = false;
        if (r != FILTER_ROW_SORT)
            rows[r].value = notFor;
    }

    panel.rows = rows;
    panel.count = FILTER_ROW_COUNT;
    panel.focus = shell.storeFilterFocus;
    return &panel;
}

// A value stepped by step: round from one end to the other with wrap (A),
// else stopping at the ends. False if it didn't move.
static bool StepFilterValue(int &value, int count, int step, bool wrap)
{
    int next = value + step;
    if (next < 0 || next >= count)
    {
        if (!wrap)
            return false;
        next = (next + count) % count;
    }
    value = next;
    return true;
}

// The D-pad and A on the panel. True if a filter changed.
static bool StepFilterPanel(const UiInput &input, Shell &shell)
{
    int &focus = shell.storeFilterFocus;
    if (input.nav == XINPUT_GAMEPAD_DPAD_UP || input.nav == XINPUT_GAMEPAD_DPAD_DOWN)
    {
        // To the next row that does something here.
        const int step = (input.nav == XINPUT_GAMEPAD_DPAD_UP) ? -1 : 1;
        for (int r = focus + step; r >= 0 && r < FILTER_ROW_COUNT; r += step)
        {
            if (!FilterRowDisabled(shell, r))
            {
                focus = r;
                break;
            }
        }
        return false;
    }
    if (FilterRowDisabled(shell, focus))
        return false;

    int step = 0;
    const bool a = (input.pressed & XINPUT_GAMEPAD_A) != 0;
    if (input.nav == XINPUT_GAMEPAD_DPAD_LEFT)
        step = -1;
    else if (input.nav == XINPUT_GAMEPAD_DPAD_RIGHT || a)
        step = 1;
    if (step == 0)
        return false;

    Filter(); // read before it's changed
    StoreFilter &f = g_filter;
    switch (focus)
    {
    case FILTER_ROW_SORT:
        return StepFilterValue(f.sort, STORE_SORT_COUNT, step, a);
    case FILTER_ROW_GENRE:
        return StepFilterValue(f.genre, FILTER_GENRE_VALUES, step, a);
    case FILTER_ROW_LANGUAGE:
        return StepFilterValue(f.language, 1 + STORE_LANGUAGE_COUNT, step, a);
    case FILTER_ROW_RATING:
        return StepFilterValue(f.rating, FILTER_RATING_VALUES, step, a);
    case FILTER_ROW_SHOW_MISSING:
        if (!a)
            return false;
        // No alert any more: it warned that the list was the whole Xbox Live
        // marketplace - duplicates, demos, test products - which was true of
        // the 312 rows it drew and isn't of the 32 left. The row says what it
        // does, and the tiles it brings in are faded and unselectable.
        f.showMissing = !f.showMissing;
        return true;
    case FILTER_ROW_RESET:
        if (!a || (!FilterNarrows(f) && f.sort == STORE_SORT_AZ))
            return false;
        memset(&f, 0, sizeof(f));
        f.showMissing = true; // back to the default, which is on - not to off
        return true;
    default:
        if (!a)
            return false;
        f.regions ^= 1u << (focus - FILTER_ROW_REGIONS);
        return true;
    }
}

// The filters, for FocusSignature: a change is a press that did something.
static int FilterSignature()
{
    const StoreFilter &f = Filter();
    return f.sort | (f.regions << 2) | (f.genre << 6) | (f.language << 11) | (f.rating << 16) |
           ((f.showMissing ? 1 : 0) << 18);
}

// Search on the front page: the keyboard, then every list's games that
// match, in a letter's grid. Nothing changes if it's cancelled or nothing
// matches. True if the keyboard was shown.
static bool OpenStoreSearch(Shell &shell)
{
    WCHAR typedBefore[64];
    NarrowToWide(shell.storeQuery, typedBefore, 64);
    std::string typed;
    if (OpenKeyboardToString(XUSER_INDEX_ANY, &typed, TrW(STR_SEARCH_THE_STORE),
                             TrW(STR_A_GAMES_NAME_OR_PART), typedBefore) != ERROR_SUCCESS)
        return true; // cancelled
    TrimInPlace(typed);
    if (typed.empty())
        return true;

    const int shown = SearchStore(typed.c_str(), g_searchHits, MAX_SEARCH_HITS, &g_searchTotal);
    dprintf("[store] search \"%s\": %d match(es)\n", typed.c_str(), g_searchTotal);
    _snprintf(shell.storeQuery, sizeof(shell.storeQuery), "%s", typed.c_str());
    shell.storeQuery[sizeof(shell.storeQuery) - 1] = '\0';
    if (shown == 0)
    {
        ShowShellToast(Tr(STR_LIB_NO_GAMES), shell.storeQuery, UI_TOAST_INFO);
        return true;
    }

    for (int i = 0; i < shown; ++i)
    {
        const StoreHit &hit = g_searchHits[i];
        StoreTileView &tile = g_storeTiles[i];
        tile.unavailable = false; // a search looks through what the Store has
        tile.installed = false;
        if (hit.game != NULL)
        {
            tile.gameTitleId = hit.game->titleId;
            tile.titleId = StoreCoverKey(hit.game->titleId, hit.game->name);
            tile.name = hit.game->name;
            tile.letter = hit.game->letter;
            tile.indie = false;
        }
        else
        {
            tile.indie = (hit.kind == STORE_HIT_XBLIG);
            tile.gameTitleId = tile.indie ? 0 : hit.arcade->titleId;
            tile.titleId = tile.indie ? IndieCoverKey(hit.arcade->name) : hit.arcade->titleId;
            tile.name = hit.arcade->name;
            tile.letter = hit.arcade->letter;
        }
    }
    shell.storeGameCount = shown;
    shell.storeLetterArcade = false;
    shell.storeLetterSection = -1;
    shell.storeSearch = true;
    shell.storeInCollection = false;
    shell.storeSelected = 0;
    shell.storeLetterScroll = 0;
    shell.storeInLetter = true;
    return true;
}

// Whether LT and RT jump a letter: on All games, in A to Z order.
static bool LetterJumps(const Shell &shell)
{
    return shell.storeLetter == STORE_LETTER_ALL && !shell.storeSearch && shell.storeGameCount > 0 &&
           FilterFor(shell.storeLetterSection).sort == STORE_SORT_AZ;
}

static StoreLetterView MakeStoreLetterView(const Shell &shell)
{
    StoreLetterView view;
    view.letter = shell.storeLetter;
    view.title = NULL;
    view.section = shell.storeLetterSection >= 0 ? SectionName(shell.storeLetterSection) : NULL;
    if (shell.storeSearch)
    {
        static char title[96], section[48];
        _snprintf(title, sizeof(title), "\xE2\x80\x9C%s\xE2\x80\x9D", shell.storeQuery); // in curly quotes
        title[sizeof(title) - 1] = '\0';
        if (g_searchTotal > shell.storeGameCount)
            TrFormat(section, sizeof(section), STR_SEARCH_BEST_OF, TrNum(shell.storeGameCount), TrNum(g_searchTotal));
        else
            TrFormat(section, sizeof(section), STR_SEARCH);
        section[sizeof(section) - 1] = '\0';
        view.title = title;
        view.section = section;
    }
    else if (shell.storeInCollection)
    {
        view.title = StoreCollectionName(shell.storeCollection);
        view.section = (shell.storeCollection >= StoreCollectionCount() &&
                        shell.storeCollection != StoreSpotlightCollection()) ? Tr(STR_STORE_PUBLISHER) : Tr(STR_STORE_COLLECTION);
    }
    const bool filtered = LetterFilterable(shell);
    view.filter = filtered ? FilterSummary(shell.storeLetterSection, false) : NULL;
    view.filterAll = filtered ? FilterSummary(shell.storeLetterSection, true) : NULL;
    view.panel = shell.storeFilterOpen ? MakeFilterPanel(shell) : NULL;
    view.letterJumps = LetterJumps(shell);
    view.tiles = g_storeTiles;
    view.count = shell.storeGameCount;
    view.selected = shell.storeSelected;
    view.scroll = shell.storeLetterScroll;
    view.focused = !shell.sidebarFocused;
    return view;
}

// LT and RT: to the first game of the letter before or after the focused
// one's, its row at the top. LT on a letter's later games goes to its first.
static void JumpLetter(Shell &shell, int step)
{
    const int count = shell.storeGameCount;
    int &sel = shell.storeSelected;
    const char at = g_storeTiles[sel].letter;
    int i = sel;
    if (step > 0)
    {
        while (i < count && g_storeTiles[i].letter == at)
            i++;
        if (i >= count)
            return;
    }
    else
    {
        while (i > 0 && g_storeTiles[i - 1].letter == at)
            i--;
        if (i == sel && i > 0)
        {
            const char before = g_storeTiles[i - 1].letter;
            while (i > 0 && g_storeTiles[i - 1].letter == before)
                i--;
        }
    }
    sel = i;
    shell.storeLetterScroll = sel / StoreGridColumns();
}

// The D-pad and shoulders on a letter's grid, as on the library's - and on
// All games, the triggers.
static void StepStoreLetter(const UiInput &input, Shell &shell)
{
    if (LetterJumps(shell) && input.triggers != 0)
    {
        JumpLetter(shell, (input.triggers & UI_TRIGGER_RIGHT) ? 1 : -1);
        return;
    }

    // The Store's grid, not the library's: a letter's page runs the full
    // width with no sidebar beside it, so it fits six tiles across where
    // the library fits five. Counting in fives here sent Up and Down
    // diagonally and put the sidebar one tile into the row.
    const int cols = StoreGridColumns();
    const int count = shell.storeGameCount;
    int &sel = shell.storeSelected;

    if (input.nav == XINPUT_GAMEPAD_DPAD_LEFT)
    {
        if (sel % cols == 0)
            FocusSidebar(shell);
        else
            sel--;
    }
    else if (input.nav == XINPUT_GAMEPAD_DPAD_RIGHT)
    {
        if (sel % cols < cols - 1 && sel + 1 < count)
            sel++;
    }
    else if (input.nav == XINPUT_GAMEPAD_DPAD_UP)
    {
        if (sel >= cols)
            sel -= cols;
    }
    else if (input.nav == XINPUT_GAMEPAD_DPAD_DOWN)
    {
        if (sel + cols < count)
            sel += cols;
        else if (sel / cols < (count - 1) / cols)
            sel = count - 1;
    }

    if (input.pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER))
    {
        const int jump = StoreLetterVisibleRows() * cols;
        if (input.pressed & XINPUT_GAMEPAD_LEFT_SHOULDER)
            sel -= jump;
        if (input.pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER)
            sel += jump;
        if (sel > count - 1) sel = count - 1;
        if (sel < 0) sel = 0;
    }
}

// A letter's first screenful of covers, asked for as its tile takes focus, so
// they're arriving before it's opened. The letter's page asks again for what
// it shows once it is. section is as OpenStoreLetter's. Indie games have
// none. Skipped while a download runs: the console can't fetch covers for
// every letter scrolled past and keep the UI smooth at the same time.
static void PrefetchLetterCovers(char letter, int section)
{
    unsigned long ids[24];
    int idCount = 0;
    if (section == SECTION_XBLIG || RunnableDownloadCount() > 0)
        return;
    if (section == SECTION_XBLA)
    {
        const int n = ArcadeGamesForLetter(ARCADE_XBLA, letter, g_arcadeGames, 24);
        for (int i = 0; i < n; ++i)
            ids[idCount++] = g_arcadeGames[i]->titleId;
    }
    else
    {
        const int n = FilteredGamesForLetter(letter, section);
        for (int i = 0; i < n && idCount < 24; ++i)
        {
            if (g_storeGames[i].titleId != 0)
                ids[idCount++] = g_storeGames[i].titleId;
        }
    }
    RequestStoreCoverArt(ids, idCount);
}

// A section's rows under its A to Z - Popular, Top rated, a genre each - as
// StoreRows.h has them, looked up once: the Arcade's games are XblaGames,
// the Original Xbox's discs StoreGames, as each's letter pages hold them.
struct SectionRowSet
{
    bool built;
    int count;
    int counts[STORE_ROWS_MAX];
    int source[STORE_ROWS_MAX]; // each row's in StoreRows.h, for its name in the language shown
    StoreTileView tiles[STORE_ROWS_MAX][STORE_ROW_TILES_MAX];
    const XblaGame *arcade[STORE_ROWS_MAX][STORE_ROW_TILES_MAX]; // the Arcade's
    StoreGame discs[STORE_ROWS_MAX][STORE_ROW_TILES_MAX];        // the Original Xbox's
};
static SectionRowSet g_sectionRows[SECTION_COUNT];

static SectionRowSet &SectionRows(int section)
{
    SectionRowSet &set = g_sectionRows[section];
    if (set.built)
        return set;
    set.built = true;
    set.count = 0;
    const bool arcade = (section == SECTION_XBLA);
    int rows = arcade ? XblaRowCount() : section == SECTION_XBOX ? XboxRowCount() : 0;
    if (rows > STORE_ROWS_MAX)
        rows = STORE_ROWS_MAX;
    for (int r = 0; r < rows; ++r)
    {
        const int row = set.count;
        const int n = arcade ? XblaRowGames(r, set.arcade[row], STORE_ROW_TILES_MAX)
                             : XboxRowGames(r, set.discs[row], STORE_ROW_TILES_MAX);
        if (n == 0)
            continue;
        for (int i = 0; i < n; ++i)
        {
            StoreTileView &tile = set.tiles[row][i];
            memset(&tile, 0, sizeof(tile));
            if (arcade)
            {
                tile.titleId = set.arcade[row][i]->titleId; // an arcade game's cover is by its own title ID
                tile.name = set.arcade[row][i]->name;
                tile.letter = set.arcade[row][i]->letter;
                tile.gameTitleId = set.arcade[row][i]->titleId;
            }
            else
            {
                const StoreGame &game = set.discs[row][i];
                tile.titleId = StoreCoverKey(game.titleId, game.name);
                tile.name = game.name;
                tile.letter = game.letter;
                tile.gameTitleId = game.titleId;
            }
        }
        set.source[row] = r;
        set.counts[set.count++] = n;
    }
    return set;
}

static const char *SectionRowName(int section, int row)
{
    const int source = SectionRows(section).source[row];
    return section == SECTION_XBLA ? XblaRowName(source) : XboxRowName(source);
}

// Whether a section has rows under its letters: the Arcade's and the
// Original Xbox's.
static bool SectionHasRows(int section)
{
    if (section != SECTION_XBLA && section != SECTION_XBOX)
        return false;
    return SectionRows(section).count > 0;
}

// A section's A-Z page, over the front page - on its letters.
static void OpenSection(Shell &shell, int section)
{
    if (!g_sectionCounted[section])
    {
        for (int i = 0; i < STORE_LETTER_COUNT; ++i)
            g_sectionLetterCounts[section][i] = SectionGamesForLetter(section, kStoreLetters[i]);
        g_sectionCounted[section] = true;
    }
    shell.storeSection = section;
    shell.storeInSection = true;
    shell.sectionRow = -1;
    shell.sectionPlace = 0;
    shell.sectionScroll = 0.0f;
    memset(shell.sectionRowScroll, 0, sizeof(shell.sectionRowScroll));
    PrefetchLetterCovers(kStoreLetters[shell.sectionFocus[section]], section);
}

// A count with thousands separated, as the lists' "1 of 3,458" has them.
static const char *Thousands(unsigned long n)
{
    static char out[4][24];
    static int next = 0;
    char *o = out[next];
    next = (next + 1) % 4;
    char digits[16];
    _snprintf(digits, sizeof(digits), "%lu", n);
    digits[sizeof(digits) - 1] = '\0';
    const int len = (int)strlen(digits);
    int k = 0;
    for (int i = 0; i < len; ++i)
    {
        if (i > 0 && (len - i) % 3 == 0)
            o[k++] = ',';
        o[k++] = digits[i];
    }
    o[k] = '\0';
    return o;
}

static StoreSectionView MakeSectionView(const Shell &shell)
{
    const int set = shell.storeSection;
    static char subtitle[96];
    if (set == SECTION_XBOX)
        TrFormat(subtitle, sizeof(subtitle), STR_XBOX_SECTION_SUBTITLE, Thousands(XBOX_GAME_COUNT));
    else
        TrFormat(subtitle, sizeof(subtitle), STR_SECTION_SUBTITLE,
                 Thousands(set == SECTION_XBLIG ? XBLIG_GAME_COUNT : XBLA_GAME_COUNT));
    subtitle[sizeof(subtitle) - 1] = '\0';

    StoreSectionView view;
    view.title = SectionName(set);
    view.subtitle = subtitle;
    view.letters = kStoreLetters;
    view.counts = g_sectionLetterCounts[set];
    view.focus = shell.sectionFocus[set];
    view.focused = !shell.sidebarFocused;
    return view;
}

// A section with rows - the Arcade's: its letters over them, on one page
// that scrolls as the front page does.
static StoreRowsView MakeSectionRowsView(const Shell &shell)
{
    const StoreSectionView section = MakeSectionView(shell);
    StoreRowsView view;
    memset(&view, 0, sizeof(view));
    view.title = section.title;
    view.subtitle = section.subtitle;
    view.letters = section.letters;
    view.letterCounts = section.counts;
    view.letterFocus = shell.sectionRow < 0 ? section.focus : -1;
    const SectionRowSet &set = SectionRows(shell.storeSection);
    for (int r = 0; r < set.count; ++r)
    {
        StoreRowView &row = view.rows[r];
        row.name = SectionRowName(shell.storeSection, r);
        row.tiles = set.tiles[r];
        row.count = set.counts[r];
        row.scroll = shell.sectionRowScroll[r];
    }
    view.rowCount = set.count;
    view.focusRow = shell.sectionRow < 0 ? 0 : shell.sectionRow;
    view.focusPlace = shell.sectionPlace;
    view.scroll = shell.sectionScroll;
    view.focused = !shell.sidebarFocused;
    return view;
}

// The D-pad on a section's rows. Up from the first goes back to the letters.
static void StepSectionRows(WORD nav, Shell &shell)
{
    int &row = shell.sectionRow;
    int &place = shell.sectionPlace;
    const SectionRowSet &set = SectionRows(shell.storeSection);
    // Up and down keep the place on screen, not in the row - each row
    // scrolls on its own - as the front page's rows do.
    const int onScreen = row >= 0 ? place - shell.sectionRowScroll[row] : 0;
    if (nav == XINPUT_GAMEPAD_DPAD_UP)
    {
        if (row == 0)
            row = -1; // on the letter it was last on
        else
        {
            row--;
            place = shell.sectionRowScroll[row] + (onScreen > 0 ? onScreen : 0);
        }
    }
    else if (nav == XINPUT_GAMEPAD_DPAD_DOWN && row + 1 < set.count)
    {
        row++;
        place = shell.sectionRowScroll[row] + (onScreen > 0 ? onScreen : 0);
    }
    else if (nav == XINPUT_GAMEPAD_DPAD_LEFT)
    {
        if (place == 0)
            FocusSidebar(shell);
        else
            place--;
    }
    else if (nav == XINPUT_GAMEPAD_DPAD_RIGHT && place + 1 < set.counts[row])
        place++;
    if (row >= 0 && place >= set.counts[row])
        place = set.counts[row] - 1;
}

// The D-pad on a section's letters, as on the front page's.
static void StepSectionFocus(WORD nav, Shell &shell)
{
    const int perRow = StoreLettersPerRow();
    int &l = shell.sectionFocus[shell.storeSection];
    const int col = l % perRow;
    if (nav == XINPUT_GAMEPAD_DPAD_RIGHT && col + 1 < perRow && l + 1 < STORE_LETTER_COUNT)
        l++;
    else if (nav == XINPUT_GAMEPAD_DPAD_LEFT)
    {
        if (col == 0)
            FocusSidebar(shell);
        else
            l--;
    }
    else if (nav == XINPUT_GAMEPAD_DPAD_UP && l >= perRow)
        l -= perRow;
    else if (nav == XINPUT_GAMEPAD_DPAD_DOWN && l / perRow < (STORE_LETTER_COUNT - 1) / perRow)
        l = (l + perRow < STORE_LETTER_COUNT) ? l + perRow : STORE_LETTER_COUNT - 1; // a shorter last row
    else if (nav == XINPUT_GAMEPAD_DPAD_DOWN && SectionHasRows(shell.storeSection))
    {
        // Off the last letters, onto the rows under them - under about the
        // same place, as on the front page.
        const SectionRowSet &set = SectionRows(shell.storeSection);
        int place = shell.sectionRowScroll[0] + col * StoreRowTilesAcross() / perRow;
        if (place >= set.counts[0])
            place = set.counts[0] - 1;
        shell.sectionRow = 0;
        shell.sectionPlace = place < 0 ? 0 : place;
    }
}

// The wallpapers for the featured tiles - again on the way back to the front
// page, as a game page may have pushed them out.
static void RequestFeaturedArt()
{
    for (int i = 0; i < g_featuredCount; ++i)
        RequestStoreArt(g_featuredTiles[i].titleId, STORE_ART_BACKGROUND);
}

static void AppendText(char *out, size_t outSize, const char *separator, const char *text)
{
    size_t used = strlen(out);
    _snprintf(out + used, outSize - used, "%s%s", used > 0 ? separator : "", text);
    out[outSize - 1] = '\0';
}

// Whether the page showing is a game's page, from the Store or the library.
static bool GamePageOpen(const Shell &shell)
{
    return (shell.page == SHELL_PAGE_STORE && shell.storeInGame) ||
           (shell.page == SHELL_PAGE_LIBRARY && shell.libraryInGame);
}

// Whether any disc of a version is a compressed RAR (STORE_FLAG_UNPACKS),
// unpacked on the console as it downloads. That's slow - Deadpool took 64
// minutes to download and unpack, then 7 to install - so the page says so,
// and Install asks first. Without a time: past one, people take a slow
// install for a stuck one.
static bool ReleaseUnpacks(const StoreRelease *release)
{
    if (release == NULL)
        return false;
    for (int d = 0; d < release->discCount; ++d)
    {
        const StoreDisc *disc = StoreReleaseDisc(release, d);
        if (disc != NULL && (disc->flags & STORE_FLAG_UNPACKS))
            return true;
    }
    return false;
}

// Opens a game's page over the current page - the Store's, or the library's.
// Redump's language codes ("En, Ja, Fr") as words. Up to three are named;
// past that, the first two and how many more - six two-letter codes in dim
// small text said very little.
static const char *LanguageWord(const char *code)
{
    static const char *const kCodes[][2] = {
        { "En", "English" }, { "Ja", "Japanese" }, { "Fr", "French" },   { "De", "German" },
        { "Es", "Spanish" }, { "It", "Italian" },  { "Nl", "Dutch" },    { "Pt", "Portuguese" },
        { "Sv", "Swedish" }, { "No", "Norwegian" }, { "Da", "Danish" },  { "Fi", "Finnish" },
        { "Pl", "Polish" },  { "Ru", "Russian" },  { "Ko", "Korean" },   { "Zh", "Chinese" },
        { "Cs", "Czech" },   { "Hu", "Hungarian" }, { "El", "Greek" },   { "Tr", "Turkish" },
        { "Ar", "Arabic" },
    };
    for (int i = 0; i < (int)(sizeof(kCodes) / sizeof(kCodes[0])); ++i)
        if (strcmp(code, kCodes[i][0]) == 0)
            return kCodes[i][1];
    return code;
}

// One part of a version's detail: languages turned into words, anything else
// as it was.
static void AppendVersionDetailPart(char *out, size_t outSize, const char *part, size_t len)
{
    // "En" or "En, Fr, De": two letters, a capital then a small one, by ", ".
    bool languages = len >= 2;
    int codes = 0;
    for (size_t i = 0; languages && i < len; i += 4)
    {
        languages = i + 2 <= len && isupper((unsigned char)part[i]) && islower((unsigned char)part[i + 1]) &&
                    (i + 2 == len || (i + 4 <= len && part[i + 2] == ',' && part[i + 3] == ' '));
        codes++;
    }
    char piece[160];
    if (!languages)
    {
        _snprintf(piece, sizeof(piece), "%.*s", (int)len, part);
    }
    else
    {
        char code[3] = "";
        piece[0] = '\0';
        const int named = codes <= 3 ? codes : 2;
        for (int c = 0; c < named; ++c)
        {
            code[0] = part[c * 4];
            code[1] = part[c * 4 + 1];
            code[2] = '\0';
            const size_t at = strlen(piece);
            _snprintf(piece + at, sizeof(piece) - at, "%s%s",
                      c == 0 ? "" : (c == codes - 1 ? " and " : ", "), LanguageWord(code));
        }
        if (codes > 3)
        {
            const size_t at = strlen(piece);
            _snprintf(piece + at, sizeof(piece) - at, " and %d more", codes - 2);
        }
    }
    piece[sizeof(piece) - 1] = '\0';
    AppendText(out, outSize, STORE_MIDDOT, piece);
}

static void FriendlyVersionDetail(const char *detail, char *out, size_t outSize)
{
    out[0] = '\0';
    const char *at = detail;
    const size_t sepLen = strlen(STORE_MIDDOT);
    while (at != NULL && *at != '\0')
    {
        const char *sep = strstr(at, STORE_MIDDOT);
        const size_t len = sep != NULL ? (size_t)(sep - at) : strlen(at);
        AppendVersionDetailPart(out, outSize, at, len);
        at = sep != NULL ? sep + sepLen : NULL;
    }
}

// The Store's game pages walked through More like this, so B goes back
// through them before leaving - Search → Sonic → Sonic Generations, then B
// is Sonic again. Opening a page any other way starts it afresh.
#define STORE_GAME_BACK_MAX 8
static StoreGame g_storeGameBack[STORE_GAME_BACK_MAX];
static int g_storeGameBackFocus[STORE_GAME_BACK_MAX][2]; // the focus and More like this's scroll it was left with
static int g_storeGameBackCount = 0;
static bool g_openingFromSimilar = false;

static int RecordedStoreVersion(); // with the install states

static void OpenStoreGame(Shell &shell, const StoreGame &game)
{
    if (!g_openingFromSimilar)
        g_storeGameBackCount = 0;
    g_storeGame = game;
    g_storeArcade = NULL; // OpenArcadeGame sets it after
    for (int v = 0; v < g_storeGame.versionCount; ++v)
    {
        // The labels are the generator's; only the size is formatted here -
        // and, for one unpacked on the console, a word that it's slow.
        const StoreRelease *release = StoreReleaseOf(&g_storeGame, v);
        g_storeVersionSize[v][0] = '\0';
        if (release != NULL)
            FormatBytes(release->size, g_storeVersionSize[v], sizeof(g_storeVersionSize[v]));
        g_storeVersions[v].label = release != NULL ? release->label : "";
        FriendlyVersionDetail(release != NULL ? release->detail : "", g_storeVersionFriendly[v],
                              sizeof(g_storeVersionFriendly[v]));
        g_storeVersions[v].detail = g_storeVersionFriendly[v];
        g_storeVersions[v].size = g_storeVersionSize[v];

        if (ReleaseUnpacks(release))
        {
            const char *detail = g_storeVersions[v].detail;
            _snprintf(g_storeVersionDetail[v], sizeof(g_storeVersionDetail[v]), "%s%sSlow install: a compressed .rar",
                      detail, detail[0] != '\0' ? "  \xC2\xB7  " : "");
            g_storeVersionDetail[v][sizeof(g_storeVersionDetail[v]) - 1] = '\0';
            g_storeVersions[v].detail = g_storeVersionDetail[v];
        }
        else if (release != NULL && release->discCount > 0 && StoreReleaseDisc(release, 0) != NULL &&
                 IsCompilationDisc(StoreReleaseDisc(release, 0)->titleId))
        {
            const char *detail = g_storeVersions[v].detail;
            _snprintf(g_storeVersionDetail[v], sizeof(g_storeVersionDetail[v]), "%s%sInstalls each game separately",
                      detail, detail[0] != '\0' ? "  \xC2\xB7  " : "");
            g_storeVersionDetail[v][sizeof(g_storeVersionDetail[v]) - 1] = '\0';
            g_storeVersions[v].detail = g_storeVersionDetail[v];
        }
    }

    if (shell.page == SHELL_PAGE_LIBRARY)
        shell.libraryInGame = true;
    else
        shell.storeInGame = true;
    shell.storeGameFocus = STORE_GAME_FOCUS_BUTTONS;
    // The version installed, where Omni360 installed one - Install says
    // Play for it - or else the best for the filters.
    const int installedVersion = RecordedStoreVersion();
    shell.storeVersionChosen = installedVersion >= 0 ? installedVersion : BestVersionForFilter(g_storeGame);
    shell.storeShotsAsked = false;
    shell.storeSimilarScroll = 0;
    shell.storeGameScroll = 0.0f;

    // More like this. Its covers are asked for as they come into view.
    g_similarCount = StoreSimilarGames(g_storeGame.titleId, g_similarGames, STORE_SIMILAR_MAX);
    // One tile per name, as the front page's rows: regional copies (Bully's)
    // otherwise sit side by side with the same cover.
    {
        int kept = 0;
        for (int i = 0; i < g_similarCount; ++i)
        {
            bool seen = false;
            for (int j = 0; j < kept && !seen; ++j)
                seen = _stricmp(g_similarGames[j].name, g_similarGames[i].name) == 0;
            if (!seen)
                g_similarGames[kept++] = g_similarGames[i];
        }
        g_similarCount = kept;
    }
    for (int i = 0; i < g_similarCount; ++i)
    {
        g_similarTiles[i].titleId = StoreCoverKey(g_similarGames[i].titleId, g_similarGames[i].name);
        g_similarTiles[i].name = g_similarGames[i].name;
        g_similarTiles[i].letter = g_similarGames[i].letter;
        g_similarTiles[i].indie = false;
    }

    // The details first - the screenshots wait on them - then the art.
    const unsigned long titleId = g_storeGame.titleId;
    if (titleId != 0)
    {
        // Xbox Live's catalog has nothing for an Original Xbox game; its
        // cover comes from xboxunity, its wallpaper from LaunchBox.
        if (game.system != STORE_SYSTEM_XBOX)
        {
            RequestStoreDetails(titleId);
            RequestStoreArt(titleId, STORE_ART_BACKGROUND);
        }
        else if (HasLaunchBoxBackground(titleId))
            RequestStoreArt(titleId, STORE_ART_BACKGROUND);
        RequestStoreCoverArt(&titleId, 1);
    }
}

// Whether the page open is an indie game's.
// Whether the page open is an Original Xbox game's.
static bool StoreGameIsXbox()
{
    return g_storeArcade == NULL && g_storeGame.system == STORE_SYSTEM_XBOX;
}

static bool StoreGameIsIndie()
{
    return g_storeArcade != NULL && ArcadeSetOf(g_storeArcade) == ARCADE_XBLIG;
}

// An arcade or indie game's page: a disc game's, with one version - its RAR.
// An indie game's has no title ID of its own to find art or details by -
// every indie game shares one - so it's opened without.
static void OpenArcadeGame(Shell &shell, const XblaGame &game)
{
    const bool indie = (ArcadeSetOf(&game) == ARCADE_XBLIG);
    StoreGame page;
    memset(&page, 0, sizeof(page));
    page.name = game.name;
    page.titleId = indie ? 0 : game.titleId;
    OpenStoreGame(shell, page);

    static char detail[48];
    detail[0] = '\0';
    if (game.packages > 1)
    {
        if (indie)
            TrFormat(detail, sizeof(detail), STR_COUNT_PACKAGES, TrNum((long)game.packages));
        else
            TrCount(detail, sizeof(detail), STR_WITH_ADD_ON, STR_WITH_ADD_ONS, (long)game.packages - 1);
        detail[sizeof(detail) - 1] = '\0';
    }
    FormatBytes(game.size, g_storeVersionSize[0], sizeof(g_storeVersionSize[0]));
    g_storeVersions[0].label = indie ? Tr(STR_INDIE_GAME) : Tr(STR_SECTION_XBLA);
    g_storeVersions[0].detail = detail;
    g_storeVersions[0].size = g_storeVersionSize[0];
    g_storeArcade = &game;
}

// The version rows the page shows: an arcade or indie game's one, or a disc
// game's.
static int StoreVersionCount()
{
    return g_storeArcade != NULL ? 1 : g_storeGame.versionCount;
}

// A version's label without its disc count - "USA, Europe" of "USA, Europe
// · 2 discs" - to name it in a sentence.
static void VersionPlace(const char *label, char *out, size_t outSize)
{
    _snprintf(out, outSize, "%s", label != NULL ? label : "");
    out[outSize - 1] = '\0';
    char *dot = strstr(out, "  \xC2\xB7  ");
    if (dot != NULL && dot > out)
        *dot = '\0';
}

// The Versions button on a game page: its versions, in the same dialog as
// its DLC and title updates - the game's name, a tick on the one Install
// installs, and under each whether it's the one installed, its languages and
// notes with its size. A picks the one to install.
static void ChooseStoreVersion(Shell &shell)
{
    const int count = StoreVersionCount();
    if (count < 2 || count > STORE_MAX_VERSIONS)
        return;
    static char notes[STORE_MAX_VERSIONS][200];
    const char *labels[STORE_MAX_VERSIONS], *rowNotes[STORE_MAX_VERSIONS];
    int icons[STORE_MAX_VERSIONS];
    const int installed = RecordedStoreVersion();
    for (int v = 0; v < count; ++v)
    {
        const StoreVersionView &ver = g_storeVersions[v];
        const bool detail = ver.detail != NULL && ver.detail[0] != '\0';
        _snprintf(notes[v], sizeof(notes[v]), "%s%s%s%s%s", v == installed ? Tr(STR_INSTALLED) : "",
                  v == installed && (detail || ver.size[0] != '\0') ? "  \xC2\xB7  " : "", detail ? ver.detail : "",
                  detail && ver.size[0] != '\0' ? "  \xC2\xB7  " : "", ver.size);
        notes[v][sizeof(notes[v]) - 1] = '\0';
        labels[v] = ver.label;
        rowNotes[v] = notes[v][0] != '\0' ? notes[v] : NULL;
        icons[v] = v == shell.storeVersionChosen ? UI_ICON_CHECK : UI_ICON_NONE; // a mark on the others read as chosen
    }
    char heading[192];
    TrFormat(heading, sizeof(heading), STR_DIALOG_VERSIONS_FOR, g_storeGame.name);
    const int picked = ShowAlertListExUI(heading, Tr(STR_STORE_VERSIONS_TICKED), labels, rowNotes, count,
                                         shell.storeVersionChosen, icons, NULL, true);
    if (picked >= 0)
    {
        // Back on Install, which now speaks for it: the next A installs it.
        shell.storeVersionChosen = picked;
        shell.storeGameFocus = STORE_GAME_FOCUS_BUTTONS + STORE_GAME_BUTTON_INSTALL;
    }
}

// Whether a game from either list is on the drive: its biggest package, in
// its title's folder under the content folder. Checked at most once a second
// - the page asks every frame.
static bool ArcadePackageOnDrive(const XblaGame &game)
{
    static const XblaGame *checked = NULL;
    static DWORD checkedAt = 0;
    static bool onDrive = false;
    if (checked == &game && GetTickCount() - checkedAt < 1000)
        return onDrive;

    char file[64], path[512];
    const char *space = strchr(game.files, ' ');
    const size_t n = (space != NULL) ? (size_t)(space - game.files) : strlen(game.files);
    onDrive = false;
    if (n > 0 && n < sizeof(file))
    {
        memcpy(file, game.files, n);
        file[n] = '\0';
        _snprintf(path, sizeof(path), "%s\\%08lX\\%08lX\\%s", g_contentBase, game.titleId, game.contentType, file);
        path[sizeof(path) - 1] = '\0';
        onDrive = (GetFileAttributesA(path) != (DWORD)-1); // INVALID_FILE_ATTRIBUTES, which the XDK lacks
    }
    checked = &game;
    checkedAt = GetTickCount();
    return onDrive;
}

// The game's install: on its way in the download queue, where it's a pack
// like DLC, or installed - its package on the drive, or for an arcade game
// one the library has, installed some other way.
static StoreInstallState ArcadeInstallState(const Library &lib, float *outFraction)
{
    static QueueJobSnapshot jobs[MAX_QUEUE_JOBS];
    const int jobCount = SnapshotDownloadQueue(jobs, MAX_QUEUE_JOBS);
    for (int i = 0; i < jobCount; ++i)
    {
        const QueueJobSnapshot &job = jobs[i];
        if (job.kind != QUEUE_JOB_DLC_PACK || job.state == QUEUE_FINISHED || strcmp(job.title, g_storeArcade->rar) != 0)
            continue;
        // A paused job is in the queue but not moving - queued is the nearest
        // of the Store's words for it, and far nearer than "installing".
        if (job.state == QUEUE_WAITING || job.state == QUEUE_PAUSED)
            return STORE_INSTALL_QUEUED;
        *outFraction = job.fraction;
        return STORE_INSTALL_INSTALLING;
    }
    if (ArcadePackageOnDrive(*g_storeArcade))
        return STORE_INSTALL_INSTALLED;
    for (int i = 0; !StoreGameIsIndie() && i < lib.count; ++i)
    {
        if (lib.games[i].titleId == g_storeArcade->titleId)
            return STORE_INSTALL_INSTALLED;
    }
    return STORE_INSTALL_AVAILABLE;
}

// Where one disc of a version is: waiting or running in the game installer,
// installed, or neither.
enum StoreDiscProgress
{
    STORE_DISC_NOT_INSTALLED,
    STORE_DISC_QUEUED,
    STORE_DISC_INSTALLING,
    STORE_DISC_INSTALLED
};

// The version of the open game Omni360 installed - any of its discs noted in
// Installed.txt - or -1 if none is. Two versions share a title ID, so this is
// what tells them apart. Asked every frame, so looked up again at most
// twice a second, or for another game.
static int RecordedStoreVersion()
{
    static unsigned long title = 0xFFFFFFFF;
    static const char *name = NULL;
    static DWORD checkedAt = 0;
    static int recorded = -1;
    if (title == g_storeGame.titleId && name == g_storeGame.name && GetTickCount() - checkedAt < 500)
        return recorded;
    title = g_storeGame.titleId;
    name = g_storeGame.name;
    checkedAt = GetTickCount();
    recorded = -1;
    if (g_storeArcade != NULL)
        return recorded;
    for (int v = 0; v < g_storeGame.versionCount && recorded < 0; ++v)
    {
        const StoreRelease *release = StoreReleaseOf(&g_storeGame, v);
        for (int d = 0; release != NULL && d < release->discCount && recorded < 0; ++d)
        {
            const StoreDisc *disc = StoreReleaseDisc(release, d);
            if (disc != NULL && IsGameZipInstalled(disc->zip))
                recorded = v;
        }
    }
    return recorded;
}

// A disc counts as installed once the installer has installed it from this
// zip - or, for a single-disc version, once the library has its game, however
// it got there, unless Omni360 installed another version of it: then the
// library's copy is that one. A title ID can't say which disc of several is
// installed.
static StoreDiscProgress ProgressOfDisc(const Library &lib, const StoreRelease *release, const StoreDisc *disc,
                                        const QueueJobSnapshot *jobs, int jobCount, float *outFraction)
{
    for (int i = 0; i < jobCount; ++i)
    {
        if (jobs[i].state == QUEUE_FINISHED || strcmp(jobs[i].title, disc->zip) != 0)
            continue;
        if (jobs[i].state == QUEUE_WAITING || jobs[i].state == QUEUE_PAUSED)
            return STORE_DISC_QUEUED;
        if (outFraction != NULL)
            *outFraction = jobs[i].fraction;
        return STORE_DISC_INSTALLING;
    }

    if (IsGameZipInstalled(disc->zip))
        return STORE_DISC_INSTALLED;
    // An extracted game's folder holds every disc of it, so it speaks for a
    // multi-disc version too.
    if (disc->titleId != 0 && RecordedStoreVersion() < 0)
    {
        for (int i = 0; i < lib.count; ++i)
        {
            if (lib.games[i].titleId == disc->titleId && (release->discCount == 1 || lib.games[i].folder))
                return STORE_DISC_INSTALLED;
        }
    }
    return STORE_DISC_NOT_INSTALLED;
}

// The disc in the drive is this page's game, ready and not already on its
// way: the page offers to install from the drive, which beats downloading
// the same game over again.
static bool DiscInDriveFor(const Shell &shell, unsigned long titleId)
{
    return titleId != 0 && shell.disc.state == DISC_READY && !shell.disc.installing &&
           shell.disc.titleId == titleId;
}

// A disc install of this title, waiting or running. The disc worker's jobs
// are the download queue's in everything but where they come from, so a game
// page can show one exactly as it shows an archive.org install - the install
// may have been started from the disc's tile, or from the page itself.
static StoreInstallState DiscJobState(unsigned long titleId, float *outFraction)
{
    if (titleId == 0)
        return STORE_INSTALL_AVAILABLE;

    static QueueJobSnapshot jobs[MAX_DISC_JOBS];
    const int count = SnapshotDiscJobs(jobs, MAX_DISC_JOBS);
    for (int i = 0; i < count; ++i)
    {
        if (jobs[i].titleId != titleId || jobs[i].state == QUEUE_FINISHED)
            continue;
        if (jobs[i].state == QUEUE_WAITING || jobs[i].state == QUEUE_PAUSED)
            return STORE_INSTALL_QUEUED;
        *outFraction = jobs[i].fraction;
        return STORE_INSTALL_INSTALLING;
    }
    return STORE_INSTALL_AVAILABLE;
}

// The chosen version as a whole: installing while any disc is, queued while
// any waits, installed once every disc is. outPartial: some discs are
// installed and the rest aren't on their way.
static StoreInstallState StoreVersionState(const Library &lib, int version, float *outFraction, bool *outPartial)
{
    *outFraction = -1.0f;
    *outPartial = false;

    // A disc install first, whatever the Store has: it is this game being
    // installed, and it is the one the Queue page is showing.
    float discFraction = -1.0f;
    const StoreInstallState fromDisc = DiscJobState(g_storeGame.titleId, &discFraction);
    if (fromDisc != STORE_INSTALL_AVAILABLE)
    {
        *outFraction = discFraction;
        return fromDisc;
    }

    if (g_storeArcade != NULL)
        return ArcadeInstallState(lib, outFraction);
    const StoreRelease *release = StoreReleaseOf(&g_storeGame, version);
    if (release == NULL || release->discCount == 0)
    {
        // A game the Store hasn't got, opened from the library: installed,
        // as that's where it came from.
        for (int i = 0; g_storeGame.titleId != 0 && i < lib.count; ++i)
        {
            if (lib.games[i].titleId == g_storeGame.titleId)
                return STORE_INSTALL_INSTALLED;
        }
        return STORE_INSTALL_AVAILABLE;
    }

    static QueueJobSnapshot jobs[MAX_GAME_JOBS];
    const int jobCount = SnapshotGameJobs(jobs, MAX_GAME_JOBS);

    int installed = 0, queued = 0, installing = 0;
    float activeFraction = 0.0f;
    for (int d = 0; d < release->discCount; ++d)
    {
        const StoreDisc *disc = StoreReleaseDisc(release, d);
        if (disc == NULL)
            continue;
        float fraction = -1.0f;
        switch (ProgressOfDisc(lib, release, disc, jobs, jobCount, &fraction))
        {
        case STORE_DISC_INSTALLED:
            installed++;
            break;
        case STORE_DISC_QUEUED:
            queued++;
            break;
        case STORE_DISC_INSTALLING:
            installing++;
            activeFraction = fraction > 0.0f ? fraction : 0.0f;
            break;
        default:
            break;
        }
    }

    if (installing > 0)
    {
        // The whole version's progress: the discs done, and the one going.
        *outFraction = ((float)installed + activeFraction) / (float)release->discCount;
        return STORE_INSTALL_INSTALLING;
    }
    if (queued > 0)
        return STORE_INSTALL_QUEUED;
    if (installed == release->discCount)
        return STORE_INSTALL_INSTALLED;
    *outPartial = (installed > 0);
    return STORE_INSTALL_AVAILABLE;
}

static const InstalledGame *LibraryGameByTitleId(const Library &lib, unsigned long titleId); // with the game pages
static const InstalledGame *PageLibraryGame(const Library &lib);                              // with the game pages

// Whether the game page offers Manage: something of the game - the game,
// DLC, an update - is on a drive. Looked for on the drive, so DLC for a game
// played from its disc counts; asked again only when the game, the library
// or what Storage removed changes, not every frame.
static bool GamePageManages(const Library &lib)
{
    static unsigned long title = 0;
    static int libraryGeneration = -1, removals = -1;
    static bool manages = false;
    if (title != g_storeGame.titleId || libraryGeneration != g_libraryGeneration || removals != g_storageRemovals)
    {
        title = g_storeGame.titleId;
        libraryGeneration = g_libraryGeneration;
        removals = g_storageRemovals;
        manages = (title != 0 && (LibraryGameByTitleId(lib, title) != NULL || StorageTitleHasContent(title)));
    }
    if (StoreGameIsIndie())
    {
        // No title ID of its own: Manage is for its packages, while the
        // library has it.
        return PageLibraryGame(lib) != NULL;
    }
    return manages;
}

// A game's page over the library, by its title ID: as the Store has it - on
// the version that's installed, where it can tell - or, for a game the Store
// hasn't got (an arcade game, homebrew, a disc it lacks), a page of its own
// under the name given, with no versions to install. Find DLC and Title
// updates work either way. For a library game, and the disc in the drive.
static void OpenGameByTitleId(Shell &shell, const Library &lib, unsigned long titleId, const char *name)
{
    static char ownName[256];
    StoreGame game;
    if (!StoreGameByTitleId(titleId, &game))
    {
        // An arcade or indie game the Store has: its page from there. An
        // indie game is known by its name (see NameIndieGames).
        const XblaGame *xbla = IsIndieGameKey(titleId) ? IndieGameByName(name) : XblaGameByTitleId(titleId);
        if (xbla != NULL)
        {
            OpenArcadeGame(shell, *xbla);
            return;
        }
        _snprintf(ownName, sizeof(ownName), "%s", name != NULL ? name : "");
        ownName[sizeof(ownName) - 1] = '\0';
        memset(&game, 0, sizeof(game));
        game.name = ownName;
        game.titleId = titleId;
    }
    OpenStoreGame(shell, game);

    for (int v = 0; v < g_storeGame.versionCount; ++v)
    {
        float fraction = 0.0f;
        bool partial = false;
        if (StoreVersionState(lib, v, &fraction, &partial) == STORE_INSTALL_INSTALLED)
        {
            shell.storeVersionChosen = v;
            break;
        }
    }
}

// X on a library game.
static void OpenLibraryGame(Shell &shell, const Library &lib, const InstalledGame &chosen)
{
    OpenGameByTitleId(shell, lib, chosen.titleId, chosen.displayName);
}

// The library's game by its title ID - the one the scan kept, as it keeps
// one a title. NULL if it isn't installed.
static const InstalledGame *LibraryGameByTitleId(const Library &lib, unsigned long titleId)
{
    for (int i = 0; i < lib.count; ++i)
        if (lib.games[i].titleId == titleId)
            return &lib.games[i];
    return NULL;
}

// The library's copy of the game whose page is open, or NULL. An indie
// game's page has no title ID - they all share one - so its copy is found
// by the key the library gives it (NameIndieGames).
static const InstalledGame *PageLibraryGame(const Library &lib)
{
    if (StoreGameIsIndie())
        return LibraryGameByTitleId(lib, IndieGameKey(g_storeArcade->name));
    return LibraryGameByTitleId(lib, g_storeGame.titleId);
}

// Leaving stops the queue, so it asks first when there's anything in it
// still to do. True to go ahead.
static bool ConfirmLeaving()
{
    int pending = PendingDownloadCount() + PendingDiscJobCount() + PendingGameJobCount() + PendingFileJobCount();
    if (pending == 0)
        return true;

    char message[96];
    TrCount(message, sizeof(message), STR_JOBS_PENDING_ONE, STR_JOBS_PENDING, pending);
    message[sizeof(message) - 1] = '\0';

    return ShowConfirmUI(Tr(STR_LEAVE_OMNI360), message,
                         Tr(STR_LEAVING_STOPS_THEM_FILES_THAT),
                         Tr(STR_LEAVE));
}

static void ReportEnqueue(EnqueueResult result, const char *filename);

// A game off Microsoft's list, once the hacked emulators are there: which
// of them it runs on. ConsoleMods' list says which plays it best; asked
// first, in plain words - "emulator", never xefu - as the change holds for
// every Original Xbox game until Omni360 next starts. True to go ahead.
static bool PickXboxEmulator(unsigned long titleId)
{
    int best = 0;
    bool config = false;
    char ratings[XEFU_COUNT + 1];
    if (!IsUnlistedXboxTitleId(titleId) || !XefuChoiceFor(titleId, &best, &config, ratings))
    {
        // Listed, or nothing known to be better: the usual files.
        RestoreXboxEmulator();
        return true;
    }

    const char *buttons[3] = { Tr(STR_BUTTON_YES), Tr(STR_LET_ME_CHOOSE), Tr(STR_BUTTON_NO) };
    const int answer = ShowAlertButtonsUI(Tr(STR_NOT_OFFICIALLY_SUPPORTED_ON_360), Tr(STR_FOR_THE_BEST_EXPERIENCE),
                                          Tr(STR_THE_USUAL_EMULATOR_COMES_BACK), buttons, 3);
    int emulator = best;
    if (answer < 0)
        return false;
    if (answer == 2)
    {
        RestoreXboxEmulator();
        return true;
    }
    if (answer == 1)
    {
        // Each one as "Emulator 7", with how well it ran this game.
        static char names[XEFU_COUNT][32];
        static char notes[XEFU_COUNT][96];
        const char *labels[XEFU_COUNT], *sublabels[XEFU_COUNT];
        static const int kRatingText[] = { STR_EMULATOR_NOT_TESTED, STR_EMULATOR_DOESNT_WORK,
                                           STR_EMULATOR_STOPS_AT_INTRO, STR_EMULATOR_STOPS_AT_MENUS,
                                           STR_EMULATOR_PLAYS_WITH_PROBLEMS, STR_EMULATOR_PLAYS_WELL };
        for (int i = 0; i < XEFU_COUNT; ++i)
        {
            TrFormat(names[i], sizeof(names[i]), STR_EMULATOR_NUMBER, TrNum((long)(i + 1)));
            const int r = (ratings[i] >= '0' && ratings[i] <= '5') ? ratings[i] - '0' : 0;
            if (i == best)
                TrFormat(notes[i], sizeof(notes[i]), STR_EMULATOR_RECOMMENDED, Tr((StringId)kRatingText[r]));
            else
                _snprintf(notes[i], sizeof(notes[i]), "%s", Tr((StringId)kRatingText[r]));
            notes[i][sizeof(notes[i]) - 1] = '\0';
            labels[i] = names[i];
            sublabels[i] = notes[i];
        }
        emulator = ShowAlertListUI(Tr(STR_CHOOSE_AN_EMULATOR), Tr(STR_HOW_WELL_EACH_RAN), labels, sublabels,
                                   XEFU_COUNT, best);
        if (emulator < 0)
            return false;
    }

    // ConsoleMods' config for the game only goes with its own pick.
    if (!SetXboxEmulator(emulator, config && emulator == best))
    {
        RestoreXboxEmulator();
        ShowMessageUI(Tr(STR_COULDNT_FIX_IT), Tr(STR_THE_EMULATOR_COULDNT_BE_CHANGED),
                      Tr(STR_NOTHING_WAS_CHANGED_THE_LOG));
        return false;
    }
    return true;
}

// The emulator, then what players have reported going wrong with the game
// - from the same list, in English - so a glitch isn't taken for a bad
// download. A to play, B not to.
static bool ChooseXboxEmulator(unsigned long titleId)
{
    if (!PickXboxEmulator(titleId))
        return false;
    const char *issues = IsUnlistedXboxTitleId(titleId) ? XefuKnownIssues(titleId) : NULL;
    if (issues == NULL)
        return true;
    const char *buttons[2] = { Tr(STR_PLAY), Tr(STR_BUTTON_BACK) };
    if (ShowAlertButtonsUI(Tr(STR_KNOWN_ISSUES), issues, Tr(STR_SOME_MAY_DEPEND_ON_THE_EMULATOR), buttons, 2,
                           10) == 0)
        return true;
    RestoreXboxEmulator(); // not playing after all
    return false;
}

// Before an Original Xbox game: whether the 360's emulator is set up, and
// if it isn't, saying so and offering to set it up rather than letting the
// game fail to start with no reason given. True to go ahead. A game off
// Microsoft's list needs the hacked emulators too: the retail ones refuse it.
static bool XboxEmulatorReady(unsigned long titleId)
{
    char missing[32];
    const XboxCompatState state = CheckXboxCompat(missing, sizeof(missing));
    if (state == XBOX_COMPAT_READY)
    {
        if (!IsUnlistedXboxTitleId(titleId) || XboxEmulatorIsHacked())
            return ChooseXboxEmulator(titleId);
        // The retail emulator is there; the pack goes over it.
        if (ShowConfirmUI(Tr(STR_EMULATOR_MISSING), Tr(STR_THIS_GAME_NEEDS_THE_UNLOCKED),
                          Tr(STR_OMNI360_CAN_DOWNLOAD_AND_INSTALL), Tr(STR_FIX_IT)))
            ReportEnqueue((EnqueueResult)QueueXefuPack(), Tr(STR_ORIGINAL_XBOX_EMULATOR));
        return false;
    }

    // Plain words throughout: no partitions, file names or sites. What was
    // missing is in the log.
    if (state == XBOX_COMPAT_NO_FILES)
    {
        if (ShowConfirmUI(Tr(STR_EMULATOR_MISSING), Tr(STR_THE_EMULATOR_THAT_PLAYS_ORIGINAL),
                          Tr(STR_OMNI360_CAN_DOWNLOAD_AND_INSTALL), Tr(STR_FIX_IT)))
            ReportEnqueue((EnqueueResult)QueueXefuPack(), Tr(STR_ORIGINAL_XBOX_EMULATOR));
        return false;
    }

    if (!ShowConfirmUI(Tr(STR_EMULATOR_MISSING), Tr(STR_THE_EMULATOR_THAT_PLAYS_ORIGINAL),
                       Tr(STR_OMNI360_CAN_FIX_THIS_FOR), Tr(STR_FIX_IT)))
        return false;

    switch (FormatCompatPartition())
    {
    case XBOX_FORMAT_OK:
        // On to the emulator files, which the new partition doesn't have -
        // queued without asking again.
        ReportEnqueue((EnqueueResult)QueueXefuPack(), Tr(STR_ORIGINAL_XBOX_EMULATOR));
        return false;
    case XBOX_FORMAT_RESTART:
    {
        // The kernel keeps the partition as it found it until the console
        // restarts - restarting Omni360 isn't enough. Said first, then the
        // console is turned off the way night mode does it.
        // The files can't be queued until the partition mounts, after the
        // restart; the next startup queues them by itself.
        MarkXefuPackPending();
        ShowAlertUI(Tr(STR_SUCCESSFUL), Tr(STR_THE_CONSOLE_WILL_SHUT_DOWN), NULL, Tr(STR_BUTTON_OK), NULL);
        RenderStatusFrame(Tr(STR_SHUTTING_DOWN), Tr(STR_SUCCESSFUL), "");
        StopDownloadQueue(15000);
        StopDiscWorker(15000);
        StopGameInstaller(20000);
        StopSearchWorker(3000);
        StopCoverArt(3000);
        StopStoreArt(3000);
        StopWallpapers(3000);
        PowerOffConsole();
        return false; // only if the SMC didn't take it
    }
    case XBOX_FORMAT_ALREADY_THERE:
    default:
        ShowMessageUI(Tr(STR_COULDNT_FIX_IT), Tr(STR_THE_EMULATOR_COULDNT_BE_SET),
                      Tr(STR_NOTHING_WAS_CHANGED_THE_LOG));
        return false;
    }
}

// Before a game whose trainer is set to start: every time, what's on and
// that a fan-made trainer can take a game down - so a crash after it is
// never a mystery. Play, Play without it (this once), or Back. False for
// Back; "without it" goes ahead with the trainer skipped.
static bool ConfirmTrainerLaunch(const InstalledGame &game)
{
    if (!TrainerSetToStart(game.titleId, game.displayName))
        return true;

    // What's on, by name, from what the trainer said about itself.
    char on[300] = "";
    char path[300];
    static TrainerInfo info;
    unsigned long bits = 0;
    if (FindTrainer(game.titleId, path, sizeof(path)) && ReadTrainerInfo(path, &info))
    {
        if (!LoadTrainerCheats(game.titleId, &bits))
            for (int i = 0; i < info.cheatCount; ++i)
                if (info.defaults[i])
                    bits |= 1UL << i;
        size_t used = 0;
        for (int i = 0; i < info.cheatCount && used + 1 < sizeof(on); ++i)
        {
            if (!(bits & (1UL << i)))
                continue;
            used += _snprintf(on + used, sizeof(on) - used, "%s%s", used > 0 ? ", " : "", info.cheats[i]);
            on[sizeof(on) - 1] = '\0';
        }
    }

    char message[700];
    TrFormat(message, sizeof(message), STR_TRAINER_LAUNCH_MESSAGE, ShownName(game), on);
    message[sizeof(message) - 1] = '\0';
    const char *buttons[3] = { Tr(STR_PLAY), Tr(STR_TRAINER_PLAY_WITHOUT), Tr(STR_BUTTON_BACK) };
    switch (ShowAlertButtonsUI(Tr(STR_TRAINER_IS_ON), message, Tr(STR_TRAINER_LAUNCH_DETAIL), buttons, 3, 10, 0))
    {
    case 0:
        return true;
    case 1:
        SkipTrainerNextLaunch();
        return true;
    default:
        return false;
    }
}

// A on a library game, or Play on its page. Returns only if it didn't start,
// having said so.
static void PlayLibraryGame(const InstalledGame &game)
{
    if (game.contentType == GOD_CONTENT_XBOX_ORIGINAL && !XboxEmulatorReady(game.titleId))
        return;
    if (!ConfirmTrainerLaunch(game))
        return;
    if (!ConfirmLeaving())
        return;
    dprintf("Playing: %s (Title ID %08lX)\n", game.displayName, game.titleId);
    // Before the loader takes over: starting a game ends Omni360, so this is
    // the only chance to record it for Home's recents.
    NoteGamePlayed(game.titleId, game.contentType);
    RenderLaunchFrame(Tr(STR_STARTING), game.displayName, game.titleId);
    LaunchInstalledGame(game);
    ShowMessageUI(Tr(STR_COULDNT_START_THIS_GAME), game.displayName, Tr(STR_THE_CONSOLES_LOADER_REFUSED_IT));
}

// B on Home: the one way out of the app. Ending Omni360 takes the console
// wherever DashLaunch says, which is the only exit now that Home is the
// root - the Xbox Dashboard and settings.txt's "app:" places were a menu
// here until then. Launch.h still has what either of those would need.
//
// Restart and Turn off sit beside it, as on any dashboard. All three leave
// the same way - the main loop ends and the workers stop as they always do,
// so a game install's staging is flushed - and only then does the power go.
enum ExitAction
{
    EXIT_NONE,
    EXIT_TO_DASHBOARD,
    EXIT_TO_XBOX_DASHBOARD,
    EXIT_RESTART,
    EXIT_TURN_OFF
};
static ExitAction g_exitAction = EXIT_NONE;

static bool ExitMenu()
{
    const int pending = PendingDownloadCount() + PendingDiscJobCount() + PendingGameJobCount() + PendingFileJobCount();

    // The rows say where each goes; a message only when leaving stops something.
    char message[96] = "";
    if (pending > 0)
        TrCount(message, sizeof(message), STR_JOBS_PENDING_ONE, STR_JOBS_PENDING, pending);
    message[sizeof(message) - 1] = '\0';

    // A list rather than a row of buttons - B cancels. Exit goes wherever
    // DashLaunch's Default= says (Omni360 again, when it's the default), so
    // the stock dashboard has a row of its own - and Exit none, when that
    // default is Omni360 and leaving would only open it again.
    const char *rows[4];
    ExitAction actions[4];
    int count = 0;
    if (!DefaultDashboardIsOmni360())
    {
        rows[count] = Tr(STR_EXIT);
        actions[count++] = EXIT_TO_DASHBOARD;
    }
    rows[count] = Tr(STR_EXIT_XBOX_DASHBOARD);
    actions[count++] = EXIT_TO_XBOX_DASHBOARD;
    rows[count] = Tr(STR_EXIT_RESTART);
    actions[count++] = EXIT_RESTART;
    rows[count] = Tr(STR_EXIT_TURN_OFF);
    actions[count++] = EXIT_TURN_OFF;

    const int answer = ShowAlertListExUI(Tr(STR_EXIT_OMNI360), message, rows, NULL, count, 0, NULL, NULL, false,
                                         pending > 0 ? Tr(STR_LEAVING_STOPS_THEM_FILES_THAT) : NULL);
    g_exitAction = (answer >= 0 && answer < count) ? actions[answer] : EXIT_NONE;
    return g_exitAction != EXIT_NONE;
}

// Which of the game page's buttons were greyed out when it was last built.
static bool g_gameButtonOff[STORE_GAME_BUTTONS];

// The page's sections, as last drawn: what up and down can stop on, and what
// A opens - the screenshots full screen, the synopsis whole.
static int g_gameShotCount = 0;
static int g_gameShots[STORE_GAME_SHOTS];
static unsigned long g_gameShotsKey = 0;
static bool g_gameHasAbout = false;
static char g_gameAbout[2048];

// Up whenever a game's trainer or what it starts with changes, so the "Trainer
// on" marks are worked out again rather than read from disk every frame.
static int g_trainerChoices = 0;

// Whether this library game starts a trainer with something on - for its
// page and its Options to say so.
static bool TrainerOnFor(const Library &lib, unsigned long titleId)
{
    static unsigned long title = 0;
    static int choices = -1, generation = -1;
    static bool on = false;
    if (title != titleId || choices != g_trainerChoices || generation != g_libraryGeneration)
    {
        title = titleId;
        choices = g_trainerChoices;
        generation = g_libraryGeneration;
        const InstalledGame *game = LibraryGameByTitleId(lib, titleId);
        on = game != NULL && TrainerSetToStart(titleId, game->displayName);
    }
    return on;
}

// An Original Xbox or indie game's screenshots on its page: LaunchBox's,
// up to four, space-separated file names in list (XboxInfo.h, IndieInfo.h)
// - numbered 1 up, as the catalog numbers the 360's, and asked for once.
static void LaunchBoxShots(Shell &shell, unsigned long key, const char *list, StoreGameView &view)
{
    static const int numbers[STORE_MAX_SCREENSHOTS] = { 1, 2, 3, 4 };
    int count = 0;
    for (const char *p = list; p != NULL && *p != '\0' && count < STORE_MAX_SCREENSHOTS; ++count)
    {
        const char *space = strchr(p, ' ');
        p = space != NULL ? space + 1 : p + strlen(p);
    }
    view.screenshots = numbers;
    view.screenshotCount = count;
    if (!shell.storeShotsAsked && count > 0)
    {
        for (int i = 0; i < count; ++i)
            RequestStoreArt(key, STORE_ART_SCREEN + numbers[i]);
        shell.storeShotsAsked = true;
    }
}

// The profile signed in, as UpdateGamerPicture last saw it: its user index,
// or -1 for nobody.
static int g_profileUser = -1;

// The game page's achievements, as last drawn: how many (0 for no section),
// and the row's earned and secret marks in its order.
static int g_gameAchCount = 0;
static bool g_gameAchPreview = false; // only Xbox Live's pictures: not played on this profile
static unsigned long g_gameAchTitle = 0;
static bool g_gameAchEarned[STORE_GAME_ACH_ICONS];
static bool g_gameAchSecret[STORE_GAME_ACH_ICONS];
static unsigned long g_gameAchCred[STORE_GAME_ACH_ICONS];
static char g_gameAchSummary[96];

// The title the page's achievements are read for: the library's copy where
// it has one - the profile played that release, which may not be the
// Store's - or the Store's. None for indie and Original Xbox games, which
// had none, or with nobody signed in.
static unsigned long PageAchievementTitle(const Library &lib)
{
    if (StoreGameIsIndie() || StoreGameIsXbox())
        return 0;
    const InstalledGame *copy = PageLibraryGame(lib);
    if (copy != NULL && copy->titleId != 0 && !IsIndieGameKey(copy->titleId))
        return copy->titleId;
    return g_storeGame.titleId;
}

// "12 of 49  ·  230 / 1000 G"
static void AchievementSummary(const AchievementInfo *list, int count, char *out, size_t outSize)
{
    int earned = 0;
    unsigned long cred = 0, credTotal = 0;
    for (int i = 0; i < count; ++i)
    {
        credTotal += list[i].cred;
        if (AchievementIsEarned(list[i]))
        {
            earned++;
            cred += list[i].cred;
        }
    }
    char a[16], b[16], c[16], d[16];
    _snprintf(a, sizeof(a), "%d", earned);
    _snprintf(b, sizeof(b), "%d", count);
    _snprintf(c, sizeof(c), "%lu", cred);
    _snprintf(d, sizeof(d), "%lu", credTotal);
    TrFormat(out, outSize, STR_ACH_SUMMARY, a, b, c, d);
    out[outSize - 1] = '\0';
}

// The page's title ID, which its achievement pictures are drawn by - the
// read title may be the library copy's, another release.
static unsigned long g_gameAchViewTitle = 0;
static void PumpGameAchievementIcons();

// The page's section: asked for, its pictures made into textures as they
// come, and its count, summary and row put in the view.
static void FillGameAchievements(StoreGameView &view, const Library &lib)
{
    const unsigned long title = PageAchievementTitle(lib);
    g_gameAchCount = 0;
    g_gameAchPreview = false;
    g_gameAchTitle = title;
    if (title == 0)
        return;
    RequestAchievements(title, g_profileUser >= 0 ? (DWORD)g_profileUser : 0);
    g_gameAchViewTitle = view.titleId; // the pictures are drawn by the page's title ID
    PumpGameAchievementIcons();

    const AchievementInfo *list = NULL;
    int count = 0;
    const AchievementsState state = AchievementsFor(title, &list, &count);
    view.achLoading = (state == ACHIEVEMENTS_LOADING);
    if ((state != ACHIEVEMENTS_READY && state != ACHIEVEMENTS_PREVIEW) || count == 0)
        return;
    g_gameAchCount = count;
    g_gameAchPreview = (state == ACHIEVEMENTS_PREVIEW);
    const int row = count < STORE_GAME_ACH_ICONS ? count : STORE_GAME_ACH_ICONS;
    for (int i = 0; i < row; ++i)
    {
        g_gameAchEarned[i] = AchievementIsEarned(list[i]);
        g_gameAchSecret[i] = AchievementIsSecret(list[i]);
        g_gameAchCred[i] = list[i].cred;
    }
    // Not played: nothing beside the heading - the row of pictures says
    // enough, and A says the rest.
    g_gameAchSummary[0] = '\0';
    if (!g_gameAchPreview)
        AchievementSummary(list, count, g_gameAchSummary, sizeof(g_gameAchSummary));
    g_gameAchSummary[sizeof(g_gameAchSummary) - 1] = '\0';
    view.achCount = count;
    view.achRow = row;
    view.achEarned = g_gameAchEarned;
    view.achSecret = g_gameAchSecret;
    view.achCred = g_gameAchCred;
    view.achSummary = g_gameAchSummary[0] != '\0' ? g_gameAchSummary : NULL;
}

// Pictures read since the last frame, made into the page's textures - for
// the dialog, which runs its own loop, as the page does in FillGameAchievements.
static void PumpGameAchievementIcons()
{
    int index = 0;
    unsigned long *pixels = NULL, w = 0, h = 0;
    while (g_gameAchTitle != 0 && TakeAchievementIcon(g_gameAchTitle, &index, &pixels, &w, &h))
    {
        SetAchievementIcon(g_gameAchViewTitle, index, pixels, w, h);
        PngFree(pixels);
    }
}

// A on the Achievements section: all of them, as the Guide shows them - the
// focused one's name and how it's earned over a grid of their pictures.
static void ShowGameAchievements()
{
    // Not played here: there's nothing to say about them yet but that.
    if (g_gameAchPreview)
    {
        char message[256];
        TrFormat(message, sizeof(message), STR_ACH_PLAY_FIRST_MESSAGE, g_storeGame.name);
        message[sizeof(message) - 1] = '\0';
        const char *close[] = { Tr(STR_SYSTEM_CLOSE) };
        ShowAlertButtonsUI(Tr(STR_STORE_ACHIEVEMENTS), message, NULL, close, 1, 5);
        return;
    }
    const AchievementInfo *list = NULL;
    int count = 0;
    if (g_gameAchTitle == 0 || AchievementsFor(g_gameAchTitle, &list, &count) != ACHIEVEMENTS_READY || count == 0)
        return;
    if (count > STORE_GAME_ACH_ALL)
        count = STORE_GAME_ACH_ALL;
    static const char *labels[STORE_GAME_ACH_ALL], *texts[STORE_GAME_ACH_ALL], *status[STORE_GAME_ACH_ALL];
    static char statusText[STORE_GAME_ACH_ALL][64];
    static unsigned long cred[STORE_GAME_ACH_ALL];
    static bool earned[STORE_GAME_ACH_ALL], secret[STORE_GAME_ACH_ALL];
    for (int i = 0; i < count; ++i)
    {
        const AchievementInfo &a = list[i];
        labels[i] = a.label;
        texts[i] = a.text;
        cred[i] = a.cred;
        earned[i] = AchievementIsEarned(a);
        secret[i] = AchievementIsSecret(a);
        statusText[i][0] = '\0';
        FILETIME local;
        SYSTEMTIME t;
        if (earned[i] && FileTimeToLocalFileTime(&a.when, &local) && FileTimeToSystemTime(&local, &t))
        {
            char day[24];
            _snprintf(day, sizeof(day), "%04d-%02d-%02d", t.wYear, t.wMonth, t.wDay);
            day[sizeof(day) - 1] = '\0';
            TrFormat(statusText[i], sizeof(statusText[i]), STR_ACH_UNLOCKED_ON, day);
        }
        else
            _snprintf(statusText[i], sizeof(statusText[i]), "%s", Tr(earned[i] ? STR_ACH_UNLOCKED : STR_ACH_LOCKED));
        statusText[i][sizeof(statusText[i]) - 1] = '\0';
        status[i] = statusText[i];
    }
    AchievementsDialogView v;
    memset(&v, 0, sizeof(v));
    v.titleId = g_gameAchViewTitle;
    v.game = g_storeGame.name;
    v.summary = g_gameAchSummary;
    v.count = count;
    v.labels = labels;
    v.texts = texts;
    v.status = status;
    v.cred = cred;
    v.earned = earned;
    v.secret = secret;
    v.pump = PumpGameAchievementIcons;
    HoldDialogBackdrop();
    ShowAchievementsUI(v);
    ReleaseDialogBackdrop();
}

static StoreGameView MakeStoreGameView(Shell &shell, const Library &lib)
{
    StoreGameView view;
    memset(&view, 0, sizeof(view));
    view.titleId = g_storeGame.titleId;
    view.indie = StoreGameIsIndie();
    view.coverKey = view.indie ? IndieCoverKey(g_storeGame.name) : StoreCoverKey(g_storeGame.titleId, g_storeGame.name);
    view.name = g_storeGame.name;
    view.trainer = TrainerOnFor(lib, g_storeGame.titleId) ? Tr(STR_TRAINER_IS_ON) : NULL;

    const StoreDetailsState state = GetStoreDetails(g_storeGame.titleId, &g_storeDetails);
    view.loading = (state == STORE_DETAILS_LOADING);
    if (state == STORE_DETAILS_READY)
    {
        const StoreDetails &d = g_storeDetails;
        g_storeMeta[0] = '\0';
        AppendText(g_storeMeta, sizeof(g_storeMeta), "", d.developer);
        if (_stricmp(d.publisher, d.developer) != 0 && d.publisher[0] != '\0') // "SEGA" and "Sega" once
            AppendText(g_storeMeta, sizeof(g_storeMeta), STORE_MIDDOT, d.publisher);
        if (d.genre[0] != '\0')
            AppendText(g_storeMeta, sizeof(g_storeMeta), STORE_MIDDOT, TidyGenre(d.genre));

        view.meta = g_storeMeta[0] != '\0' ? g_storeMeta : NULL;
        view.players = d.players;
        view.rating = d.rating;
        view.ratings = d.ratings;
        view.description = d.description;
        view.screenshots = d.screenshots;
        view.screenshotCount = d.screenshotCount;

        if (!shell.storeShotsAsked)
        {
            for (int i = 0; i < d.screenshotCount; ++i)
                RequestStoreArt(g_storeGame.titleId, STORE_ART_SCREEN + d.screenshots[i]);
            shell.storeShotsAsked = true;
        }
    }

    // Install speaks for the chosen version, all of its discs.
    static char installLabel[32];
    bool partial = false;
    view.install = StoreVersionState(lib, shell.storeVersionChosen, &view.installFraction, &partial);
    switch (view.install)
    {
    case STORE_INSTALL_QUEUED:
        view.buttons[0] = Tr(STR_QUEUED);
        break;
    case STORE_INSTALL_INSTALLING:
        if (view.installFraction >= 0.0f)
        {
            TrFormat(installLabel, sizeof(installLabel), STR_STORE_INSTALLING_PCT, TrNum((int)(view.installFraction * 100.0f)));
            installLabel[sizeof(installLabel) - 1] = '\0';
            view.buttons[0] = installLabel;
        }
        else
        {
            view.buttons[0] = Tr(STR_INSTALLING);
        }
        break;
    case STORE_INSTALL_INSTALLED:
        // Played from here too, where the library has it to play.
        view.buttons[0] = PageLibraryGame(lib) != NULL ? Tr(STR_PLAY) : Tr(STR_INSTALLED);
        break;
    default:
        if (DiscInDriveFor(shell, g_storeGame.titleId))
        {
            // Even for a game archive.org hasn't got, which has no version
            // to install and so would leave the button disabled.
            view.buttons[0] = Tr(STR_INSTALL_FROM_DISC);
        }
        else if (StoreVersionCount() == 0)
        {
            // Nothing to install: a game nobody has uploaded, or one opened
            // from the library that the Store's lists don't have.
            view.buttons[0] = Tr(STR_NOT_AVAILABLE);
            view.buttonDisabled[0] = true;
        }
        else
        {
            view.buttons[0] = partial ? Tr(STR_INSTALL_REMAINING) : Tr(STR_INSTALL);
        }
        break;
    }
    // The version Install installs, beside it - a picker where there's a
    // choice, the version as it is where there isn't. An arcade or indie
    // game's one version is only ever the game.
    if (g_storeArcade == NULL && StoreVersionCount() >= 1 && shell.storeVersionChosen < STORE_MAX_VERSIONS)
    {
        view.buttons[STORE_GAME_BUTTON_VERSIONS] = g_storeVersions[shell.storeVersionChosen].label;
        view.versionPicker = StoreVersionCount() > 1;
        view.buttonDisabled[STORE_GAME_BUTTON_VERSIONS] = !view.versionPicker;
    }
    view.buttons[STORE_GAME_BUTTON_DLC] = Tr(STR_DLC);
    view.buttons[STORE_GAME_BUTTON_UPDATES] = Tr(STR_TITLE_UPDATES);
    if (view.indie)
    {
        // Indie games had neither, and Xbox Live's catalog doesn't list them.
        view.buttonDisabled[STORE_GAME_BUTTON_DLC] = view.buttonDisabled[STORE_GAME_BUTTON_UPDATES] = true;
        view.loading = false;
        view.description = Tr(STR_INDIE_DESCRIPTION);

        // What LaunchBox has on it (IndieInfo.h), by its name's key, as
        // they all share one title ID: who made it, its genre, how many
        // play, and a description in place of the stock one.
        const unsigned long key = g_storeArcade != NULL ? IndieGameKey(g_storeArcade->name) : 0;
        const IndieInfo *info = IndieInfoOf(key);
        if (info != NULL)
        {
            StoreGameInfo genre;
            g_storeMeta[0] = '\0';
            AppendText(g_storeMeta, sizeof(g_storeMeta), "", info->developer);
            if (StoreGameInfoOf(key, &genre) && genre.genre != 0)
                AppendText(g_storeMeta, sizeof(g_storeMeta), STORE_MIDDOT, StoreGenreName(genre.genre));
            view.meta = g_storeMeta[0] != '\0' ? g_storeMeta : NULL;
            static char players[32];
            players[0] = '\0';
            if (info->players > 1)
                _snprintf(players, sizeof(players), "1-%d players", info->players);
            else if (info->players == 1)
                _snprintf(players, sizeof(players), "1 player");
            players[sizeof(players) - 1] = '\0';
            view.players = players[0] != '\0' ? players : NULL;
            if (info->overview[0] != '\0')
                view.description = info->overview;
            // Its screenshots, from LaunchBox by the same key - the page's
            // art is looked up by it, as there's no title ID to go by.
            view.titleId = key;
            LaunchBoxShots(shell, key, info->screenshots, view);
        }
    }
    else if (StoreGameIsXbox())
    {
        // The archive's DLC and title updates are the 360's.
        view.buttonDisabled[STORE_GAME_BUTTON_DLC] = view.buttonDisabled[STORE_GAME_BUTTON_UPDATES] = true;
        view.loading = false;
        const bool unlisted = IsUnlistedXboxTitleId(g_storeGame.titleId);
        view.description = Tr(unlisted ? STR_XBOX_UNLISTED_DESCRIPTION : STR_XBOX_DESCRIPTION);
        view.xboxSupport = STORE_XBOX_OFFICIAL;

        // What LaunchBox has on it (XboxInfo.h, StoreRows.h): who made it,
        // its genre, how its players rated it, how many play, and a
        // description in place of the stock paragraph.
        const XboxInfo *info = XboxInfoOf(g_storeGame.titleId);
        StoreGameInfo rated;
        const bool hasRating = StoreGameInfoOf(g_storeGame.titleId, &rated);
        if (info != NULL)
        {
            g_storeMeta[0] = '\0';
            AppendText(g_storeMeta, sizeof(g_storeMeta), "", info->developer);
            if (info->publisher[0] != '\0' && _stricmp(info->publisher, info->developer) != 0)
                AppendText(g_storeMeta, sizeof(g_storeMeta), STORE_MIDDOT, info->publisher);
            if (hasRating && rated.genre != 0)
                AppendText(g_storeMeta, sizeof(g_storeMeta), STORE_MIDDOT, StoreGenreName(rated.genre));
            view.meta = g_storeMeta[0] != '\0' ? g_storeMeta : NULL;
            static char players[32];
            players[0] = '\0';
            if (info->players > 1)
                _snprintf(players, sizeof(players), "1-%d players", info->players);
            else if (info->players == 1)
                _snprintf(players, sizeof(players), "1 player");
            players[sizeof(players) - 1] = '\0';
            view.players = players[0] != '\0' ? players : NULL;
            if (info->overview[0] != '\0')
                view.description = info->overview;
            LaunchBoxShots(shell, g_storeGame.titleId, info->screenshots, view);
        }
        if (hasRating && rated.ratings > 0)
        {
            view.rating = rated.stars / 10.0f;
            view.ratings = rated.ratings;
        }
        if (unlisted)
        {
            // By how far players got on the best emulator: in-game or
            // better is playable; tested and no further than the menus isn't.
            const int best = XefuBestRating(g_storeGame.titleId);
            view.xboxSupport = best >= 4 ? STORE_XBOX_COMMUNITY
                             : best >= 1 ? STORE_XBOX_NOT_PLAYABLE
                                         : STORE_XBOX_UNTESTED;
            // What players reported is worth more than a stock paragraph -
            // and goes first, ahead of a description, as it's what decides
            // whether to install it.
            const char *issues = XefuKnownIssues(g_storeGame.titleId);
            if (issues != NULL)
            {
                static char notes[1024];
                static char both[2048];
                TrFormat(notes, sizeof(notes), STR_PLAYERS_HAVE_REPORTED, issues);
                notes[sizeof(notes) - 1] = '\0';
                if (info != NULL && info->overview[0] != '\0')
                {
                    _snprintf(both, sizeof(both), "%s\n%s", notes, info->overview);
                    both[sizeof(both) - 1] = '\0';
                    view.description = both;
                }
                else
                    view.description = notes;
            }
        }
    }
    else if (g_storeArcade == NULL && StoreGameMissing(g_storeGame))
    {
        // The catalog knows it - that's where it came from, so the synopsis
        // and screenshots are the real ones - but there's nothing to
        // download, and DLC or a title update without the game is no use.
        view.unavailable = true;
        view.buttonDisabled[STORE_GAME_BUTTON_DLC] = view.buttonDisabled[STORE_GAME_BUTTON_UPDATES] = true;
    }
    if (GamePageManages(lib))
        view.buttons[STORE_GAME_BUTTON_MANAGE] = Tr(STR_STORAGE_MANAGE_SHORT); // else not shown

    for (int b = 0; b < STORE_GAME_BUTTONS; ++b)
        g_gameButtonOff[b] = view.buttonDisabled[b] || view.buttons[b] == NULL; // passed over either way

    // As RenderStoreGameFrame draws them: nothing below the details while
    // they load.
    g_gameShotCount = 0;
    if (!view.loading && view.screenshots != NULL)
    {
        for (int i = 0; i < view.screenshotCount && i < STORE_GAME_SHOTS; ++i)
            g_gameShots[g_gameShotCount++] = view.screenshots[i];
    }
    g_gameShotsKey = view.titleId;
    g_gameHasAbout = !view.loading;
    {
        const char *text = (view.description != NULL && view.description[0] != '\0') ? view.description
                           : StoreCatalogBlocked()
                               ? Tr(view.unavailable ? STR_STORE_LIVE_BLOCKED_NO_FILE : STR_STORE_LIVE_BLOCKED)
                               : Tr(view.unavailable ? STR_STORE_NO_ENTRY_NO_FILE : STR_STORE_NO_ENTRY);
        strncpy(g_gameAbout, text, sizeof(g_gameAbout) - 1);
        g_gameAbout[sizeof(g_gameAbout) - 1] = '\0';
    }

    view.similar = g_similarTiles;
    view.similarCount = g_similarCount;
    FillGameAchievements(view, lib);
    view.similarScroll = shell.storeSimilarScroll;
    view.scroll = shell.storeGameScroll;
    view.focus = shell.storeGameFocus;
    view.focused = !shell.sidebarFocused;
    return view;
}

// Whether a game page's first button is Play: the chosen version is
// installed, and the library has the game to start.
static bool GamePagePlays(const Shell &shell, const Library &lib)
{
    float fraction = 0.0f;
    bool partial = false;
    return StoreVersionState(lib, shell.storeVersionChosen, &fraction, &partial) == STORE_INSTALL_INSTALLED &&
           PageLibraryGame(lib) != NULL;
}

// The D-pad on a game page: along the buttons, and down to More like this,
// along it. Left from Install or the row's first game, as from any first
// column, is the sidebar. The Versions panel has its own.
static void StepStoreGame(WORD nav, Shell &shell, const Library &lib)
{
    int &f = shell.storeGameFocus;
    const int buttons = STORE_GAME_BUTTONS; // the ones not shown are off

    // The sections top to bottom, each one stop for up and down: the
    // buttons, the screenshots, About, More like this - those there are.
    enum { SEC_BUTTONS, SEC_SHOTS, SEC_ABOUT, SEC_ACH, SEC_SIMILAR, SEC_COUNT };
    const bool there[SEC_COUNT] = { true, g_gameShotCount > 0, g_gameHasAbout, g_gameHasAbout && g_gameAchCount > 0,
                                    g_similarCount > 0 };
    const int section = f >= STORE_GAME_FOCUS_SIMILAR      ? SEC_SIMILAR
                      : f == STORE_GAME_FOCUS_ACHIEVEMENTS ? SEC_ACH
                      : f == STORE_GAME_FOCUS_ABOUT        ? SEC_ABOUT
                      : f >= STORE_GAME_FOCUS_SHOTS        ? SEC_SHOTS
                                                           : SEC_BUTTONS;

    if (nav == XINPUT_GAMEPAD_DPAD_UP || nav == XINPUT_GAMEPAD_DPAD_DOWN)
    {
        const int step = (nav == XINPUT_GAMEPAD_DPAD_UP) ? -1 : 1;
        int to = section + step;
        while (to >= 0 && to < SEC_COUNT && !there[to])
            to += step;
        if (to < 0 || to >= SEC_COUNT)
            return;
        switch (to)
        {
        case SEC_BUTTONS: f = STORE_GAME_FOCUS_BUTTONS; break;
        case SEC_SHOTS:   f = STORE_GAME_FOCUS_SHOTS; break;
        case SEC_ABOUT:   f = STORE_GAME_FOCUS_ABOUT; break;
        case SEC_ACH:     f = STORE_GAME_FOCUS_ACHIEVEMENTS; break;
        case SEC_SIMILAR: f = STORE_GAME_FOCUS_SIMILAR + shell.storeSimilarScroll; break;
        }
        return;
    }

    // Left from the first of a section, as from any first column, is the
    // sidebar.
    if (section == SEC_BUTTONS)
    {
        // Left and right pass over the greyed-out buttons - an Original Xbox
        // game's DLC and Title updates - which A can't do anything with, and
        // the ones not shown: Versions with only one, Manage with nothing in.
        const int b = f - STORE_GAME_FOCUS_BUTTONS;
        if (nav == XINPUT_GAMEPAD_DPAD_LEFT)
        {
            int to = b - 1;
            while (to > 0 && g_gameButtonOff[to])
                to--;
            if (to < 0 || g_gameButtonOff[to])
                FocusSidebar(shell);
            else
                f = STORE_GAME_FOCUS_BUTTONS + to;
        }
        else if (nav == XINPUT_GAMEPAD_DPAD_RIGHT)
        {
            int to = b + 1;
            while (to < buttons && g_gameButtonOff[to])
                to++;
            if (to < buttons)
                f = STORE_GAME_FOCUS_BUTTONS + to;
        }
    }
    else if (section == SEC_SHOTS)
    {
        const int i = f - STORE_GAME_FOCUS_SHOTS;
        if (nav == XINPUT_GAMEPAD_DPAD_LEFT)
        {
            if (i == 0)
                FocusSidebar(shell);
            else
                f--;
        }
        else if (nav == XINPUT_GAMEPAD_DPAD_RIGHT && i + 1 < g_gameShotCount)
            f++;
    }
    else if (section == SEC_ABOUT || section == SEC_ACH)
    {
        if (nav == XINPUT_GAMEPAD_DPAD_LEFT)
            FocusSidebar(shell);
    }
    else
    {
        const int g = f - STORE_GAME_FOCUS_SIMILAR;
        if (nav == XINPUT_GAMEPAD_DPAD_LEFT)
        {
            if (g == 0)
                FocusSidebar(shell);
            else
                f--;
        }
        else if (nav == XINPUT_GAMEPAD_DPAD_RIGHT && g + 1 < g_similarCount)
            f++;
    }
}

static void ReportEnqueue(EnqueueResult result, const char *filename);

// Install on an arcade or indie game's page: its RAR, queued as a pack - the
// download queue lists the RAR and fetches each package in it, as it does
// DLC's.
// The indie games' runtime: the Indie Games title's own update, without
// which a console offline from Xbox Live won't start one ("you need to
// download and apply the available update"). The only copy in archive.org's
// indie items is loose in Castle Miner Z's RAR - so that's where it's fetched
// from, that one file alone.
#define INDIE_RUNTIME_RAR  "Castle Miner Z.rar"
#define INDIE_RUNTIME_FILE "tu32000100_00000000"
#define INDIE_RUNTIME_NAME "Indie Games update"

// Queues the runtime if it isn't on the drive. True if it was queued.
static bool QueueIndieRuntime(const char *authHeader)
{
    char path[512];
    _snprintf(path, sizeof(path), "%s\\584E07D2\\000B0000\\" INDIE_RUNTIME_FILE, g_contentBase);
    path[sizeof(path) - 1] = '\0';
    if (GetFileAttributesA(path) != (DWORD)-1)
        return false;

    const XblaGame *carrier = ArcadeGameByRar(INDIE_RUNTIME_RAR);
    if (carrier == NULL)
        return false;

    DlcRarMatch pack;
    memset(&pack, 0, sizeof(pack));
    _snprintf(pack.item, sizeof(pack.item), "%s", ArcadeItemOf(carrier));
    pack.item[sizeof(pack.item) - 1] = '\0';
    _snprintf(pack.filename, sizeof(pack.filename), "%s", carrier->rar);
    pack.filename[sizeof(pack.filename) - 1] = '\0';
    _snprintf(pack.only, sizeof(pack.only), "%s", INDIE_RUNTIME_FILE);
    pack.size = carrier->size;
    pack.score = 100;
    return EnqueueDlcPack(pack, INDIE_RUNTIME_NAME, carrier->titleId, authHeader) == ENQUEUE_ADDED;
}

// After a game is added from its page: the Queue is where it's watched, so
// offer to go there - Install then A, without backing out to Home first. It
// opens on View in the Queue; Stay here, or B, leaves the page as it is.
// True to go.
static bool AskViewQueue(const char *message, unsigned long titleId)
{
    const char *labels[2] = { Tr(STR_VIEW_IN_QUEUE), Tr(STR_STAY_HERE) };
    return ShowAlertCoverButtonsUI(Tr(STR_ADDED_TO_THE_QUEUE), message, NULL, labels, 2, 0, titleId) == 0;
}

// True if the user chose to go to the Queue.
static bool InstallArcadeGame(const char *authHeader)
{
    // An indie game's runtime goes first, if it's needed.
    const bool runtime = StoreGameIsIndie() && QueueIndieRuntime(authHeader);

    DlcRarMatch pack;
    memset(&pack, 0, sizeof(pack));
    _snprintf(pack.item, sizeof(pack.item), "%s", ArcadeItemOf(g_storeArcade));
    pack.item[sizeof(pack.item) - 1] = '\0';
    _snprintf(pack.filename, sizeof(pack.filename), "%s", g_storeArcade->rar);
    pack.filename[sizeof(pack.filename) - 1] = '\0';
    pack.size = g_storeArcade->size;
    pack.score = 100;
    const EnqueueResult result = EnqueueDlcPack(pack, g_storeArcade->name, g_storeArcade->titleId, authHeader);
    if (result != ENQUEUE_ADDED)
    {
        ReportEnqueue(result, g_storeArcade->name);
        return false;
    }
    char message[192];
    if (runtime)
        TrFormat(message, sizeof(message), STR_INDIE_RUNTIME_ADDED, g_storeArcade->name);
    else
        _snprintf(message, sizeof(message), "%s", g_storeArcade->name);
    message[sizeof(message) - 1] = '\0';
    return AskViewQueue(message, g_storeArcade->titleId);
}

// Before an Arcade compilation disc installs, from the Store or the drive:
// it goes in as the games on it, not the disc's menu - see
// InstallCompilationPackages. False if the user backed out.
static bool ConfirmCompilationInstall()
{
    return ShowConfirmUI(Tr(STR_INSTALLS_AS_SEPARATE_GAMES),
                         Tr(STR_EACH_ARCADE_GAME_ON_THIS),
                         Tr(STR_THE_DISCS_OWN_MENU_ISNT),
                         Tr(STR_INSTALL));
}

// Install on a game page: every disc of the chosen version that isn't
// installed or on its way, in disc order, queued for GameInstaller. One that's
// unpacked on the console asks first, as it takes a lot longer. True if that
// question took over the screen.
static bool InstallStoreVersion(const Shell &shell, const Library &lib, const char *authHeader, bool *viewQueue)
{
    *viewQueue = false;
    if (g_storeArcade != NULL)
    {
        *viewQueue = InstallArcadeGame(authHeader);
        return true; // the question took over the screen, or a toast did nothing to it
    }

    const StoreRelease *release = StoreReleaseOf(&g_storeGame, shell.storeVersionChosen);
    if (release == NULL)
        return false;

    // An Arcade compilation disc installs as the games on it, not the disc's
    // menu - see InstallCompilationPackages - so it says so first.
    bool compilation = false;
    for (int d = 0; d < release->discCount && !compilation; ++d)
    {
        const StoreDisc *disc = StoreReleaseDisc(release, d);
        compilation = disc != NULL && IsCompilationDisc(disc->titleId);
    }
    if (compilation && !ConfirmCompilationInstall())
        return true;

    // One players have tried on every emulator and got no further than its
    // menus: the page's badge says Not playable, and so does Install, before
    // a download of several GB.
    const int bestRating = StoreGameIsXbox() && IsUnlistedXboxTitleId(g_storeGame.titleId)
                               ? XefuBestRating(g_storeGame.titleId) : 0;
    if (bestRating >= 1 && bestRating <= 3)
    {
        char message[192];
        TrFormat(message, sizeof(message), STR_PLAYERS_HAVENT_GOT_IT_RUNNING, g_storeGame.name);
        message[sizeof(message) - 1] = '\0';
        if (!ShowConfirmUI(Tr(STR_NOT_PLAYABLE), message, Tr(STR_YOU_CAN_STILL_INSTALL_IT), Tr(STR_INSTALL)))
            return true;
    }

    // An Original Xbox game off Microsoft's list, on a console without the
    // hacked emulators: it installs, but won't start until they're there -
    // said now, not after a 6GB download. Play offers to set them up.
    if (StoreGameIsXbox() && IsUnlistedXboxTitleId(g_storeGame.titleId) && !XboxEmulatorIsHacked())
    {
        char message[192];
        TrFormat(message, sizeof(message), STR_NOT_ON_MICROSOFTS_LIST, g_storeGame.name);
        message[sizeof(message) - 1] = '\0';
        if (!ShowConfirmUI(Tr(STR_NEEDS_THE_UNLOCKED_EMULATOR), message,
                           Tr(STR_INSTALL_IT_NOW_AND_OMNI360), Tr(STR_INSTALL)))
            return true;
    }

    const bool unpacks = ReleaseUnpacks(release);
    if (unpacks)
    {
        char message[192];
        TrFormat(message, sizeof(message), STR_RAR_ONLY, g_storeGame.name);
        message[sizeof(message) - 1] = '\0';
        if (!ShowConfirmUI(Tr(STR_SLOW_INSTALL), message,
                           Tr(STR_IT_CAN_STILL_BE_INSTALLED),
                           Tr(STR_INSTALL)))
            return true;
    }

    static QueueJobSnapshot jobs[MAX_GAME_JOBS];
    const int jobCount = SnapshotGameJobs(jobs, MAX_GAME_JOBS);

    // Another version installed: one version of a game at a time, as the
    // library shows one a title - this one replaces it, once it's in. Said
    // first, as it removes a game.
    static char replaces[sizeof(((GameRequest *)0)->replaces)];
    replaces[0] = '\0';
    const int had = RecordedStoreVersion();
    if (had >= 0 && had != shell.storeVersionChosen)
    {
        char oldName[96], newName[96], message[320];
        VersionPlace(g_storeVersions[had].label, oldName, sizeof(oldName));
        VersionPlace(g_storeVersions[shell.storeVersionChosen].label, newName, sizeof(newName));
        TrFormat(message, sizeof(message), STR_REPLACE_VERSION_MESSAGE, oldName, g_storeGame.name, newName);
        message[sizeof(message) - 1] = '\0';
        if (!ShowConfirmUI(Tr(STR_REPLACE_VERSION_HEADING), message, Tr(STR_REPLACE_VERSION_NOTE), Tr(STR_REPLACE)))
            return true;

        const StoreRelease *old = StoreReleaseOf(&g_storeGame, had);
        for (int d = 0; old != NULL && d < old->discCount; ++d)
        {
            const StoreDisc *disc = StoreReleaseDisc(old, d);
            char path[300];
            const size_t at = strlen(replaces);
            if (disc != NULL && GameZipInstalledPath(disc->zip, path, sizeof(path)) &&
                at + strlen(path) + 2 < sizeof(replaces))
                _snprintf(replaces + at, sizeof(replaces) - at, "%s%s", at > 0 ? "\n" : "", path);
        }
        dprintf("[store] %s: version %d replaces version %d\n", g_storeGame.name, shell.storeVersionChosen, had);
    }

    // The old version goes with the last disc still to install, when the new
    // one is whole.
    int lastDisc = -1;
    for (int d = 0; d < release->discCount; ++d)
    {
        const StoreDisc *disc = StoreReleaseDisc(release, d);
        if (disc != NULL && ProgressOfDisc(lib, release, disc, jobs, jobCount, NULL) == STORE_DISC_NOT_INSTALLED)
            lastDisc = d;
    }

    int added = 0;
    GameEnqueueResult failure = GAME_QUEUED;
    for (int d = 0; d < release->discCount && failure == GAME_QUEUED; ++d)
    {
        const StoreDisc *disc = StoreReleaseDisc(release, d);
        if (disc == NULL || ProgressOfDisc(lib, release, disc, jobs, jobCount, NULL) != STORE_DISC_NOT_INSTALLED)
            continue;

        GameRequest request;
        memset(&request, 0, sizeof(request));
        _snprintf(request.item, sizeof(request.item), "%s", StoreItemOf(disc));
        _snprintf(request.zipName, sizeof(request.zipName), "%s", disc->zip);
        // The disc's number in its name, so the Queue page and the dashboard
        // tell the discs apart.
        if (release->discCount > 1 && disc->disc > 0)
            TrFormat(request.name, sizeof(request.name), STR_GAME_DISC_NAME, g_storeGame.name, TrNum((long)disc->disc));
        else
            _snprintf(request.name, sizeof(request.name), "%s", g_storeGame.name);
        request.item[sizeof(request.item) - 1] = '\0';
        request.zipName[sizeof(request.zipName) - 1] = '\0';
        request.name[sizeof(request.name) - 1] = '\0';
        request.zipSize = disc->zipSize;
        request.titleId = disc->titleId;
        if (d == lastDisc)
            _snprintf(request.replaces, sizeof(request.replaces), "%s", replaces);

        const GameEnqueueResult result = EnqueueGameInstall(request, authHeader);
        if (result == GAME_QUEUED)
            added++;
        else if (result != GAME_ALREADY_QUEUED)
            failure = result;
    }

    if (failure == GAME_QUEUE_FULL)
        ShowShellToast(Tr(STR_THE_QUEUE_IS_FULL), added > 0 ? Tr(STR_NOT_EVERY_DISC_FIT_TRY)
                                                      : Tr(STR_WAIT_FOR_AN_INSTALL_TO), UI_TOAST_ERROR);
    else if (failure != GAME_QUEUED)
        ShowShellToast(Tr(STR_COULDNT_ADD_IT), Tr(STR_THE_GAME_INSTALLER_ISNT_RUNNING), UI_TOAST_ERROR);
    else if (added > 0)
    {
        char message[192];
        if (added > 1)
            TrFormat(message, sizeof(message), STR_DISCS_OF, TrNum(added), g_storeGame.name);
        else
            _snprintf(message, sizeof(message), "%s", g_storeGame.name);
        message[sizeof(message) - 1] = '\0';
        *viewQueue = AskViewQueue(message, g_storeGame.titleId);
        return true; // the question took over the screen
    }
    else
        ShowShellToast(Tr(STR_ALREADY_IN_THE_QUEUE), g_storeGame.name, UI_TOAST_INFO);
    return unpacks || compilation;
}

// ---------------------------------------------------------------------------
// The Store's Homebrew page
// ---------------------------------------------------------------------------
//
// The ConsoleMods repo's apps, homebrew games and emulators - the list
// Aurora's Xbox 360 Homebrew Store script shows, bundled from its .ini files
// (HomebrewCatalog.h) until the repo can be read live. A row of tiles for
// each kind, its covers xboxunity's, found by the folder it installs as - the
// name the Apps, Homebrew and Emulators pages look its cover up by once it's
// in, so the two share it. A shows an item's details, and Install queues it
// into the first folder of its kind in Settings - or Hdd1:\Apps, \Homebrew or
// \Emulators, which then becomes that folder.

static const FolderKind kHomebrewFolderKinds[HOMEBREW_KIND_COUNT] = { FOLDER_APPS, FOLDER_HOMEBREW, FOLDER_EMULATORS };
static const StringId kHomebrewHeadings[HOMEBREW_KIND_COUNT] = { STR_NAV_APPS, STR_NAV_HOMEBREW, STR_NAV_EMULATORS };
static const char *const kHomebrewDefaultFolders[HOMEBREW_KIND_COUNT] = { "Hdd1:\\Apps", "Hdd1:\\Homebrew",
                                                                          "Hdd1:\\Emulators" };

// The tiles, in kHomebrewItems' order - by kind, then title - so each row is
// a run of them, starting at its kind's first.
static StoreTileView g_homebrewTiles[HOMEBREW_ITEM_COUNT];
static bool g_homebrewInstalled[HOMEBREW_ITEM_COUNT];
static int g_homebrewRowStart[HOMEBREW_KIND_COUNT + 1];

// Where an item of kind installs. *isSet: it's a folder from Settings, not
// the usual one.
static const char *HomebrewKindFolder(int kind, bool *isSet)
{
    static char folders[HOMEBREW_KIND_COUNT][MAX_TEXT_LENGTH];
    int depth;
    KindInstallFolder(kHomebrewFolderKinds[kind], folders[kind], MAX_TEXT_LENGTH, &depth, isSet);
    return folders[kind];
}

// The test mirror from settings.txt, without a trailing '/'; empty for none.
static void HomebrewMirror(char *out, size_t outSize)
{
    GetSettingsPath(HOMEBREW_MIRROR_KEY, "", out, outSize);
    size_t len = strlen(out);
    while (len > 0 && (out[len - 1] == '/' || out[len - 1] == ' '))
        out[--len] = '\0';
}

// The catalog's tiles and rows. Once: they're its own.
static void MakeHomebrewTiles()
{
    static bool made = false;
    if (made)
        return;
    made = true;
    for (int k = 0; k <= HOMEBREW_KIND_COUNT; ++k)
        g_homebrewRowStart[k] = HOMEBREW_ITEM_COUNT;
    for (int i = HOMEBREW_ITEM_COUNT - 1; i >= 0; --i)
        g_homebrewRowStart[kHomebrewItems[i].kind] = i;
    for (int k = HOMEBREW_KIND_COUNT - 1; k >= 0; --k)
    {
        if (g_homebrewRowStart[k] > g_homebrewRowStart[k + 1])
            g_homebrewRowStart[k] = g_homebrewRowStart[k + 1]; // a kind with none
    }
    for (int i = 0; i < HOMEBREW_ITEM_COUNT; ++i)
    {
        StoreTileView &tile = g_homebrewTiles[i];
        tile.titleId = HomebrewCoverKey(kHomebrewItems[i].folder);
        tile.name = kHomebrewItems[i].title;
        tile.letter = 0;
        tile.indie = false;
    }
}

// The item a row's tile is.
static int HomebrewItemAt(int row, int place)
{
    return g_homebrewRowStart[row] + place;
}

static int HomebrewRowCount(int row)
{
    return g_homebrewRowStart[row + 1] - g_homebrewRowStart[row];
}

// The names behind every homebrew cover key: the Apps, Homebrew and Emulators
// pages' items, by their names, and the catalog's, by their folders - for
// the cover worker to search xboxunity for.
static void NameHomebrewCovers()
{
    static const char *names[SHELF_COUNT * MAX_SHELF_ITEMS + HOMEBREW_ITEM_COUNT];
    int named = 0;
    if (g_shelvesRead)
    {
        for (int s = 0; s < SHELF_COUNT; ++s)
            for (int i = 0; i < g_shelves[s].count; ++i)
                names[named++] = g_shelves[s].items[i].displayName;
    }
    for (int i = 0; i < HOMEBREW_ITEM_COUNT; ++i)
        names[named++] = kHomebrewItems[i].folder;
    SetHomebrewCoverNames(names, named);
}

// Which items are installed - their folder is in their kind's. One listing
// of each kind's folder, not a look-up an item.
static void RefreshHomebrewPage()
{
    std::string present[HOMEBREW_KIND_COUNT];
    for (int k = 0; k < HOMEBREW_KIND_COUNT; ++k)
    {
        bool set;
        char pattern[MAX_TEXT_LENGTH + 4];
        _snprintf(pattern, sizeof(pattern), "%s\\*", HomebrewKindFolder(k, &set));
        pattern[sizeof(pattern) - 1] = '\0';
        WIN32_FIND_DATAA found;
        HANDLE h = FindFirstFileA(pattern, &found);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        do
        {
            if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                present[k] += std::string("|") + found.cFileName + "|";
        } while (FindNextFileA(h, &found));
        FindClose(h);
        for (size_t c = 0; c < present[k].size(); ++c)
            present[k][c] = (char)tolower((unsigned char)present[k][c]);
    }

    for (int i = 0; i < HOMEBREW_ITEM_COUNT; ++i)
    {
        const HomebrewItem &item = kHomebrewItems[i];
        std::string key = std::string("|") + item.folder + "|";
        for (size_t c = 0; c < key.size(); ++c)
            key[c] = (char)tolower((unsigned char)key[c]);
        g_homebrewInstalled[i] = present[item.kind].find(key) != std::string::npos;
    }
}

static void OpenHomebrew(Shell &shell)
{
    MakeHomebrewTiles();
    NameHomebrewCovers();
    RefreshHomebrewPage();
    shell.storeInHomebrew = true;
}

static StoreRowsView MakeHomebrewView(const Shell &shell)
{
    StoreRowsView view;
    memset(&view, 0, sizeof(view));
    view.title = Tr(STR_NAV_HOMEBREW);

    char mirror[MAX_TEXT_LENGTH];
    HomebrewMirror(mirror, sizeof(mirror));
    static char subtitle[MAX_TEXT_LENGTH + 64];
    if (mirror[0] != '\0')
        TrFormat(subtitle, sizeof(subtitle), STR_HOMEBREW_SUBTITLE_MIRROR, mirror);
    else
        subtitle[0] = '\0';
    subtitle[sizeof(subtitle) - 1] = '\0';
    view.subtitle = subtitle;

    for (int k = 0; k < HOMEBREW_KIND_COUNT; ++k)
    {
        StoreRowView &row = view.rows[k];
        row.name = Tr(kHomebrewHeadings[k]);
        row.tiles = &g_homebrewTiles[g_homebrewRowStart[k]];
        row.count = HomebrewRowCount(k);
        row.scroll = shell.homebrewRowScroll[k];
        view.installed[k] = &g_homebrewInstalled[g_homebrewRowStart[k]];
    }
    view.rowCount = HOMEBREW_KIND_COUNT;
    view.focusRow = shell.homebrewRow;
    view.focusPlace = shell.homebrewPlace;
    view.scroll = shell.homebrewScroll;
    view.focused = !shell.sidebarFocused;
    return view;
}

// A on an item: its details, and Install. Takes over the screen.
static void ShowHomebrewItem(Shell &shell, int index)
{
    const HomebrewItem &item = kHomebrewItems[index];
    bool set;
    const char *kindFolder = HomebrewKindFolder(item.kind, &set);
    char mirror[MAX_TEXT_LENGTH];
    HomebrewMirror(mirror, sizeof(mirror));

    std::string body = item.description;
    char facts[160] = "";
    if (item.version[0] != '\0')
        TrFormat(facts, sizeof(facts), STR_HOMEBREW_VERSION, item.version);
    facts[sizeof(facts) - 1] = '\0';
    if (item.author[0] != '\0')
    {
        char by[96];
        TrFormat(by, sizeof(by), STR_HOMEBREW_BY, item.author);
        AppendText(facts, sizeof(facts), STORE_MIDDOT, by);
    }
    if (item.size[0] != '\0')
        AppendText(facts, sizeof(facts), STORE_MIDDOT, item.size);
    if (facts[0] != '\0')
        body = std::string(facts) + "\n\n" + body;

    // Where it goes in the words the rest of the app uses - its page and
    // its drive - rather than the folder's path.
    char drive[16] = "";
    const char *colon = strchr(kindFolder, ':');
    if (colon != NULL && colon - kindFolder < (int)sizeof(drive) - 1)
    {
        memcpy(drive, kindFolder, colon - kindFolder + 1);
        drive[colon - kindFolder + 1] = '\0';
    }
    char foot[MAX_TEXT_LENGTH + 160];
    TrFormat(foot, sizeof(foot), g_homebrewInstalled[index] ? STR_HOMEBREW_INSTALLED_IN : STR_HOMEBREW_INSTALLS_TO,
             Tr(kHomebrewHeadings[item.kind]), drive[0] != '\0' ? drive : kindFolder);
    if (mirror[0] != '\0')
        AppendText(foot, sizeof(foot), "  -  ", "from your test mirror");

    if (!ShowNotesUI(Tr(kHomebrewHeadings[item.kind]), item.title, body.c_str(), foot,
                     g_homebrewInstalled[index] ? TrW(STR_INSTALL_AGAIN) : TrW(STR_INSTALL)))
        return;
    if (g_homebrewInstalled[index] &&
        !ShowConfirmUI(Tr(STR_INSTALL_AGAIN_2), item.title,
                       Tr(STR_FILES_IT_BRINGS_ARE_REPLACED), Tr(STR_INSTALL)))
        return;

    // The first of its kind: its install folder is looked in once it's
    // there, so the pages are read again and its page turns up in the
    // sidebar. Nothing is written - the folder is its kind's either way.
    if (!set)
        shell.rescanShelves = true;

    HomebrewJobSpec spec;
    memset(&spec, 0, sizeof(spec));
    _snprintf(spec.title, sizeof(spec.title), "%s", item.title);
    for (int u = 0; u < item.urlCount && u < HOMEBREW_MAX_URLS; ++u)
        _snprintf(spec.urls[u], sizeof(spec.urls[u]), "%s", kHomebrewUrls[item.firstUrl + u]);
    spec.urlCount = item.urlCount < HOMEBREW_MAX_URLS ? item.urlCount : HOMEBREW_MAX_URLS;
    _snprintf(spec.kindFolder, sizeof(spec.kindFolder), "%s", kindFolder);
    _snprintf(spec.folder, sizeof(spec.folder), "%s", item.folder);
    _snprintf(spec.mirror, sizeof(spec.mirror), "%s", mirror);
    spec.title[sizeof(spec.title) - 1] = spec.kindFolder[sizeof(spec.kindFolder) - 1] = '\0';
    spec.folder[sizeof(spec.folder) - 1] = spec.mirror[sizeof(spec.mirror) - 1] = '\0';
    ReportEnqueue(EnqueueHomebrew(spec), item.title);
}

// A on the front page. True if something took over the screen.
static bool ActOnStoreFocus(Shell &shell)
{
    const int i = shell.storeFocus;
    if (i < STORE_FOCUS_BUTTONS)
    {
        const StoreFeaturedView &featured = g_featuredTiles[i - STORE_FOCUS_FEATURED];
        if (StoreGameByTitleId(featured.titleId, &g_storeGame))
            OpenStoreGame(shell, g_storeGame);
        else
            ShowShellToast(Tr(STR_NOT_IN_THE_COLLECTION), featured.name, UI_TOAST_ERROR);
    }
    else if (i < STORE_FOCUS_LETTERS)
    {
        if (kStoreButtons[i - STORE_FOCUS_BUTTONS].disabled)
            ShowShellToast(Tr(STR_COMING_SOON), Tr(kStoreButtonsSoon[i - STORE_FOCUS_BUTTONS]), UI_TOAST_INFO);
        else if (i - STORE_FOCUS_BUTTONS == STORE_BUTTON_XBLA)
            OpenSection(shell, SECTION_XBLA);
        else if (i - STORE_FOCUS_BUTTONS == STORE_BUTTON_XBLIG)
            OpenSection(shell, SECTION_XBLIG);
        else if (i - STORE_FOCUS_BUTTONS == STORE_BUTTON_XBOX)
            OpenSection(shell, SECTION_XBOX);
        else if (i - STORE_FOCUS_BUTTONS == STORE_BUTTON_HOMEBREW)
            OpenHomebrew(shell);
        else
            ShowShellToast(Tr(STR_COMING_SOON), Tr(kStoreButtonsSoon[i - STORE_FOCUS_BUTTONS]), UI_TOAST_INFO);
    }
    else if (i < STORE_FOCUS_SPOTLIGHT)
    {
        OpenStoreLetter(shell, kStoreLetters[i - STORE_FOCUS_LETTERS], -1);
    }
    else if (i == STORE_FOCUS_SPOTLIGHT)
    {
        if (g_spotlight.count > 0)
            OpenStoreCollection(shell, g_spotlightId);
    }
    else if (i < STORE_FOCUS_ROWS)
    {
        const int cr = (i - STORE_FOCUS_COLLECTIONS) / STORE_COLLECTIONS_MAX;
        const int place = (i - STORE_FOCUS_COLLECTIONS) % STORE_COLLECTIONS_MAX;
        if (cr < g_cardRowCount && place < g_cardRows[cr].count)
            OpenStoreCollection(shell, g_cardRows[cr].ids[place]);
    }
    else
    {
        const int r = (i - STORE_FOCUS_ROWS) / STORE_ROW_TILES_MAX;
        const int place = (i - STORE_FOCUS_ROWS) % STORE_ROW_TILES_MAX;
        if (r < g_rowCount && place < g_rowCounts[r])
            OpenStoreGame(shell, g_rowGames[r][place]);
    }
    return false;
}

// Where focus is, as one number: a press that changes it moved something,
// and makes a sound; one at the end of a list doesn't.
static unsigned long FocusSignature(const Shell &shell)
{
    const int parts[] = {
        shell.page, shell.sidebarFocused, shell.librarySelected, shell.libraryInGame,
        shell.homeFocus, shell.homeNavFocus, shell.homeSelected, shell.homeTile,
        shell.settings.section, shell.settings.focusRow, shell.settings.focusCol, DiscSpeedSetting(),
        InstallAsFolderSetting() ? 1 : 0,
        shell.queueSelected,
        shell.storeFocus, shell.storeInSection, shell.storeSection, shell.sectionFocus[shell.storeSection],
        shell.sectionRow, shell.sectionPlace,
        shell.storeInLetter, shell.storeSelected, shell.storeInGame, shell.storeGameFocus, shell.storeVersionChosen,
        shell.storeFilterOpen, shell.storeFilterFocus, FilterSignature(),
        shell.storeInHomebrew, shell.homebrewRow, shell.homebrewPlace,
        shell.storageColumn, shell.storageRow, shell.sidebarOnStorage, shell.storageList, shell.storageListSelected,
        shell.storageParts, shell.storagePartsSelected,
        g_shelves[SHELF_APPS].selected, g_shelves[SHELF_HOMEBREW].selected, g_shelves[SHELF_EMULATORS].selected,
    };
    unsigned long hash = 2166136261UL; // FNV-1a
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); ++i)
    {
        hash ^= (unsigned long)parts[i];
        hash *= 16777619UL;
    }
    return hash;
}

static void RefreshShell(Shell &shell, Library &lib, const char *contentBasePath, const char *gamesPath)
{
    // Kept for the next start.
    const double start = ImageTimerMs();
    if (lib.cacheDirty)
        SaveLibrary(lib, gamesPath);
    const double savedDone = ImageTimerMs();

    // The banner goes as soon as keys are added in Settings, and comes back
    // if they're removed.
    std::string savedAccess, savedSecret;
    shell.keysSaved = LoadSavedKeys(savedAccess, savedSecret);

    // Where DLC and title updates install, not where the games are - that's
    // the drive that fills up.
    const double keysDone = ImageTimerMs();
    ReadStorageStatus(contentBasePath, &shell.storage);
    const double storageDone = ImageTimerMs();

    // An install, or a new games folder, can change whether the disc is in it
    // - either of which reads the library again. So the drive is asked once
    // for each disc and library, not on every refresh (~20 ms when it's busy).
    if (shell.hasDisc && shell.disc.state == DISC_READY)
    {
        static unsigned long checkedTitle = 0, checkedMedia = 0;
        static int checkedGeneration = -1, checkedRemovals = -1;
        static char checkedPath[MAX_TEXT_LENGTH] = "";
        static bool checkedInstalled = false;
        if (checkedTitle != shell.disc.titleId || checkedMedia != shell.disc.mediaId ||
            checkedGeneration != g_libraryGeneration || checkedRemovals != g_storageRemovals ||
            _stricmp(checkedPath, gamesPath) != 0)
        {
            checkedInstalled = IsDiscInstalled(gamesPath, shell.disc.titleId, shell.disc.mediaId);
            checkedTitle = shell.disc.titleId;
            checkedMedia = shell.disc.mediaId;
            checkedGeneration = g_libraryGeneration;
            checkedRemovals = g_storageRemovals;
            _snprintf(checkedPath, sizeof(checkedPath), "%s", gamesPath);
            checkedPath[sizeof(checkedPath) - 1] = '\0';
        }
        shell.discInstalled = checkedInstalled;
    }

    const double discDone = ImageTimerMs();
    BuildSettingsPage(shell.settings, lib, gamesPath);
    dprintf("[timing] refresh: library cache %.1f, keys %.1f, storage %.1f, disc check %.1f, settings page %.1f ms\n",
            savedDone - start, keysDone - savedDone, storageDone - keysDone, discDone - storageDone, ImageTimerMs() - discDone);

    shell.stale = false;
    shell.settingsStale = false;
}

// Every frame, so the blocking screens - a search, a key check - show the
// sidebar as it was when they started.
// The job Home's downloads widget shows, from the sidebar's last look: X on
// it pauses or resumes that one.
static int g_homeDownloadJob = -1;
static bool g_homeDownloadPaused = false;

static void PublishSidebar(const Shell &shell, const Library &lib)
{
    ShellSidebar sidebar;
    sidebar.shown = SidebarShown(shell);
    sidebar.page = SidebarPage(shell);
    sidebar.favouritesCount = g_favouriteShown;
    // Home draws no sidebar; never let a focused one be published for it,
    // whatever shell.sidebarFocused was left holding.
    sidebar.focused = SidebarShown(shell) && shell.sidebarFocused;
    sidebar.libraryCount = lib.count;
    sidebar.appsCount = g_shelvesRead ? g_shelves[SHELF_APPS].count : 0;
    sidebar.homebrewCount = g_shelvesRead ? g_shelves[SHELF_HOMEBREW].count : 0;
    sidebar.emulatorsCount = g_shelvesRead ? g_shelves[SHELF_EMULATORS].count : 0;
    for (int p = 0; p < SHELL_PAGE_COUNT; ++p)
        sidebar.hidden[p] = PageHidden((ShellPage)p);
    sidebar.queueCount = PendingDownloadCount() + PendingDiscJobCount() + PendingGameJobCount() + PendingFileJobCount();
    SetStoreSignInBanner(!shell.keysSaved);

    // The first job under way, previewed above the storage ring - not on the
    // Queue page, which is the same thing at full size. The rows are this
    // frame's (SnapshotQueue runs first).
    sidebar.queueName[0] = sidebar.queueStatus[0] = sidebar.queueNumbers[0] = sidebar.queueLeft[0] = '\0';
    sidebar.queueFraction = -1.0f;
    sidebar.queueViaPc = false;
    sidebar.queueJobId = -1;
    sidebar.queueTitleId = 0;
    sidebar.queuePaused = false;
    sidebar.queueMore = 0;
    // The first one under way - or, with none, the first paused, so Home's
    // widget can resume it.
    int shownJob = -1;
    for (int i = 0; i < shell.queueCount && shownJob < 0; ++i)
        if (shell.queueJobs[i].state == QUEUE_ACTIVE)
            shownJob = i;
    for (int i = 0; i < shell.queueCount && shownJob < 0; ++i)
        if (shell.queueJobs[i].state == QUEUE_PAUSED)
            shownJob = i;
    for (int i = shownJob; i >= 0 && i < shell.queueCount && shell.page != SHELL_PAGE_QUEUE; ++i)
    {
        const QueueJobSnapshot &job = shell.queueJobs[i];
        sidebar.queueJobId = job.id;
        sidebar.queueTitleId = job.titleId;
        sidebar.queuePaused = job.state == QUEUE_PAUSED;
        sidebar.queueMore = sidebar.queueCount > 1 ? sidebar.queueCount - 1 : 0;
        if (job.secondsLeft > 0 && job.bytesPerSec > 0)
        {
            const int h = (int)(job.secondsLeft / 3600), m = (int)((job.secondsLeft / 60) % 60),
                      sec = (int)(job.secondsLeft % 60);
            if (h > 0)
                _snprintf(sidebar.queueLeft, sizeof(sidebar.queueLeft), "%d:%02d:%02d", h, m, sec);
            else
                _snprintf(sidebar.queueLeft, sizeof(sidebar.queueLeft), "%d:%02d", m, sec);
            sidebar.queueLeft[sizeof(sidebar.queueLeft) - 1] = '\0';
        }
        const QueueRowView &row = shell.queueRows[i];
        // A game's install is titled by its zip on the card, with the game's
        // name under it; the name is what fits here.
        const char *name = row.title;
        if ((job.kind == QUEUE_JOB_GAME_INSTALL || job.kind == QUEUE_JOB_DISC_INSTALL) && job.gameName[0] != '\0')
            name = job.gameName;
        _snprintf(sidebar.queueName, sizeof(sidebar.queueName), "%s", name != NULL ? name : "");
        sidebar.queueName[sizeof(sidebar.queueName) - 1] = '\0';
        if (sidebar.queuePaused)
        {
            _snprintf(sidebar.queueStatus, sizeof(sidebar.queueStatus), "%s", Tr(STR_PAUSED));
            sidebar.queueStatus[sizeof(sidebar.queueStatus) - 1] = '\0';
        }
        else if (job.bytesPerSec > 0 && job.fraction >= 0.0f)
        {
            // Downloading: the numbers say it, and the green says through the
            // PC - the card's longer line wouldn't fit the sidebar.
            char speed[32];
            FormatBytes(job.bytesPerSec, speed, sizeof(speed));
            TrFormat(sidebar.queueNumbers, sizeof(sidebar.queueNumbers), STR_SIDEBAR_QUEUE_NUMBERS,
                     TrNum((int)(job.fraction * 100.0f)), speed);
            sidebar.queueNumbers[sizeof(sidebar.queueNumbers) - 1] = '\0';
        }
        else
        {
            // Not moving bytes - unpacking, installing, starting: what it's doing.
            _snprintf(sidebar.queueStatus, sizeof(sidebar.queueStatus), "%s", row.status != NULL ? row.status : "");
            sidebar.queueStatus[sizeof(sidebar.queueStatus) - 1] = '\0';
        }
        sidebar.queueFraction = job.fraction > 1.0f ? 1.0f : job.fraction;
        sidebar.queueViaPc = job.viaPc;
        break;
    }
    sidebar.storageUsed = shell.page == SHELL_PAGE_SETTINGS ? -1.0f : shell.storage.used; // it has a Storage section
    strncpy(sidebar.storageLabel, shell.storage.label, sizeof(sidebar.storageLabel) - 1);
    sidebar.storageLabel[sizeof(sidebar.storageLabel) - 1] = '\0';
    strncpy(sidebar.storageDetail, shell.storage.detail, sizeof(sidebar.storageDetail) - 1);
    sidebar.storageDetail[sizeof(sidebar.storageDetail) - 1] = '\0';
    strncpy(sidebar.storageTotal, shell.storage.total, sizeof(sidebar.storageTotal) - 1);
    sidebar.storageTotal[sizeof(sidebar.storageTotal) - 1] = '\0';
    sidebar.storageFocused = sidebar.focused && shell.sidebarOnStorage && shell.storage.used >= 0.0f;

    // Settings lists its sections in the pages' place.
    for (int s = 0; s < SETTINGS_SECTION_COUNT; ++s)
        kSettingsSectionNames[s] = Tr(kSettingsSectionIds[s]);
    sidebar.sections = kSettingsSectionNames;
    sidebar.sectionCount = shell.page == SHELL_PAGE_SETTINGS ? SETTINGS_SECTION_COUNT : 0;
    sidebar.section = shell.settings.section;

    SetShellSidebar(sidebar);
    g_homeDownloadJob = sidebar.queueJobId;
    g_homeDownloadPaused = sidebar.queuePaused;
}

// ---------------------------------------------------------------------------
// Home
// ---------------------------------------------------------------------------

// Recents.txt as last read. Reading it is one small file read, so it's done
// at startup and again whenever the library is rescanned - never per frame.
static RecentGame g_recents[MAX_RECENTS];
static int g_recentCount = 0;

static void ReadRecents()
{
    g_recentCount = LoadRecents(g_recents, MAX_RECENTS);
}

// ---------------------------------------------------------------------------
// Storage
// ---------------------------------------------------------------------------
//
// Every drive's space and what it went on, from StorageScan's latest
// snapshot, and the things to do about it. Measured again each time the page
// is opened; the last measurement shows meanwhile.

enum StorageAction
{
    STORAGE_ACTION_FREE_UP,
    STORAGE_ACTION_PARTIALS,
    STORAGE_ACTION_LEFTOVERS,
    STORAGE_ACTION_RESCAN,
    STORAGE_ACTION_FILES,   // the file manager
    STORAGE_ACTION_COUNT
};

// The view's text, kept for the frame that draws it.
struct StorageViewText
{
    char subtitle[96];
    char actionDetail[STORAGE_ACTION_COUNT][96];
    char freeLine[STORAGE_VIEW_DRIVES][96];
    char name[STORAGE_VIEW_DRIVES][48];
    char device[STORAGE_VIEW_DRIVES][8];
    char shareLine[STORAGE_VIEW_DRIVES][STORAGE_SHARE_COUNT][64];
    StorageActionView actions[STORAGE_ACTION_COUNT];
    StorageDriveView drives[STORAGE_VIEW_DRIVES];
    int driveIndex[STORAGE_VIEW_DRIVES]; // into the snapshot's drives
    unsigned long long partialBytes;
    int partialItems;
};

static StorageViewText g_storageText;

static void StorageBytes(unsigned long long bytes, char *out, size_t outSize)
{
    if (!FormatBytes(bytes, out, outSize))
        _snprintf(out, outSize, "?");
    out[outSize - 1] = '\0';
}

// DLC or updates whose game isn't on any drive - less any for the disc in the
// drive or a game played from one lately, since a disc game's DLC lives here
// with no installed game beside it.
static bool StorageLeftover(const StorageTitle &t, const Shell &shell)
{
    if (!StorageTitleIsLeftover(t))
        return false;
    if (shell.disc.titleId != 0 && shell.disc.titleId == t.titleId)
        return false;
    for (int i = 0; i < g_recentCount; ++i)
    {
        if (g_recents[i].titleId == t.titleId)
            return false;
    }
    return true;
}

static StoragePageView MakeStorageView(const Shell &shell)
{
    StorageViewText &v = g_storageText;
    memset(&v, 0, sizeof(v));

    // The drive new games go to - where Settings' Library says they go.
    char gamesPath[MAX_TEXT_LENGTH];
    GetGamesPath(gamesPath, sizeof(gamesPath));
    char contentDrive[16];
    DriveOfPath(gamesPath, contentDrive, sizeof(contentDrive));
    const size_t contentDriveLen = strcspn(contentDrive, ":");

    int driveCount = 0;
    int leftoverTitles = 0;
    unsigned long long leftoverBytes = 0, freeInAll = 0;
    const bool measuring = StorageScanRunning();

    const StorageSnapshot *snap = StorageSnapshotAcquire();
    if (snap != NULL)
    {
        for (int d = 0; d < snap->driveCount && driveCount < STORAGE_VIEW_DRIVES; ++d)
        {
            const StorageDrive &drive = snap->drives[d];
            v.partialBytes += drive.partialBytes;
            v.partialItems += drive.partialItems;
            if (!drive.present || drive.capacity == 0)
                continue;
            freeInAll += drive.freeBytes;

            const int i = driveCount++;
            v.driveIndex[i] = d;
            StorageDriveView &view = v.drives[i];

            if (_strnicmp(drive.name, "Usb", 3) == 0)
                TrFormat(v.name[i], sizeof(v.name[i]), STR_STORAGE_USB_DRIVE, TrNum(atoi(drive.name + 3) + 1));
            else
                TrFormat(v.name[i], sizeof(v.name[i]), STR_STORAGE_HARD_DRIVE);
            _snprintf(v.device[i], sizeof(v.device[i]), "%s", drive.name);
            v.device[i][sizeof(v.device[i]) - 1] = '\0';

            char freeText[32], totalText[32];
            StorageBytes(drive.freeBytes, freeText, sizeof(freeText));
            StorageBytes(drive.capacity, totalText, sizeof(totalText));
            TrFormat(v.freeLine[i], sizeof(v.freeLine[i]), STR_STORAGE_FREE_OF, freeText, totalText);

            // What the space went on. Other is what's in use that the scan
            // doesn't account for - the system, saves, Aurora - so the three
            // and the free space fill the bar.
            const double cap = (double)drive.capacity;
            const unsigned long long used = drive.capacity - drive.freeBytes;
            const unsigned long long games = drive.bytes[STORAGE_GAME] + drive.bytes[STORAGE_DISC_INSTALL];
            const unsigned long long extras = drive.bytes[STORAGE_DLC] + drive.bytes[STORAGE_UPDATE];
            const unsigned long long other = used > games + extras ? used - games - extras : 0;
            const unsigned long long shares[STORAGE_SHARE_COUNT] = { games, extras, other };
            static const StringId kShareIds[STORAGE_SHARE_COUNT] = { STR_STORAGE_SHARE_GAMES, STR_STORAGE_SHARE_EXTRAS,
                                                                     STR_STORAGE_SHARE_OTHER };
            for (int s = 0; s < STORAGE_SHARE_COUNT; ++s)
            {
                view.shares[s] = (float)(shares[s] / cap);
                char size[32];
                StorageBytes(shares[s], size, sizeof(size));
                TrFormat(v.shareLine[i][s], sizeof(v.shareLine[i][s]), kShareIds[s], size);
                view.shareLines[s] = v.shareLine[i][s];
            }

            view.name = v.name[i];
            view.device = v.device[i];
            view.freeLine = v.freeLine[i];
            view.used = (float)(used / cap);
            view.note = (strlen(drive.name) == contentDriveLen && _strnicmp(drive.name, contentDrive, contentDriveLen) == 0)
                            ? Tr(STR_STORAGE_DOWNLOADS_HERE) : NULL; // "New games go here"
        }

        // Leftovers by title, counted once however many drives they're on.
        for (int i = 0; i < snap->titleCount; ++i)
        {
            const StorageTitle &t = snap->titles[i];
            if (!StorageLeftover(t, shell))
                continue;
            leftoverBytes += t.bytes[STORAGE_DLC] + t.bytes[STORAGE_UPDATE];
            bool seen = false;
            for (int j = 0; j < i && !seen; ++j)
                seen = snap->titles[j].titleId == t.titleId && StorageLeftover(snap->titles[j], shell);
            if (!seen)
                leftoverTitles++;
        }
        StorageSnapshotRelease();
    }

    if (snap == NULL || measuring)
        TrFormat(v.subtitle, sizeof(v.subtitle), STR_STORAGE_MEASURING);
    else
    {
        char freeText[32];
        StorageBytes(freeInAll, freeText, sizeof(freeText));
        TrFormat(v.subtitle, sizeof(v.subtitle), STR_STORAGE_FREE_IN_ALL, freeText);
    }

    char size[32];
    StorageAction a;

    a = STORAGE_ACTION_FREE_UP;
    v.actions[a].label = Tr(STR_STORAGE_FREE_UP);
    v.actionDetail[a][0] = '\0'; // the name says it all

    a = STORAGE_ACTION_PARTIALS;
    v.actions[a].label = Tr(STR_STORAGE_PARTIALS);
    v.actions[a].quiet = v.partialItems == 0;
    StorageBytes(v.partialBytes, size, sizeof(size));
    if (v.partialItems == 0)
        TrFormat(v.actionDetail[a], sizeof(v.actionDetail[a]), STR_STORAGE_NONE);
    else if (v.partialBytes == 0) // "1 item, 0 B" reads like a mistake
        TrCount(v.actionDetail[a], sizeof(v.actionDetail[a]), STR_FILES_ITEMS_ONE, STR_FILES_ITEMS, v.partialItems);
    else
        TrCount(v.actionDetail[a], sizeof(v.actionDetail[a]), STR_STORAGE_ITEMS_ONE, STR_STORAGE_ITEMS,
                v.partialItems, size);

    a = STORAGE_ACTION_LEFTOVERS;
    v.actions[a].label = Tr(STR_STORAGE_LEFTOVERS);
    v.actions[a].quiet = leftoverTitles == 0;
    StorageBytes(leftoverBytes, size, sizeof(size));
    if (leftoverTitles == 0)
        TrFormat(v.actionDetail[a], sizeof(v.actionDetail[a]), STR_STORAGE_NONE);
    else
        TrCount(v.actionDetail[a], sizeof(v.actionDetail[a]), STR_STORAGE_GAMES_ONE, STR_STORAGE_GAMES,
                leftoverTitles, size);

    a = STORAGE_ACTION_RESCAN;
    v.actions[a].label = Tr(STR_STORAGE_RESCAN);
    v.actions[a].quiet = measuring;
    v.actionDetail[a][0] = '\0'; // while measuring, the page's subtitle says so

    a = STORAGE_ACTION_FILES;
    v.actions[a].label = Tr(STR_FILES_BROWSE);
    v.actionDetail[a][0] = '\0';

    for (int i = 0; i < STORAGE_ACTION_COUNT; ++i)
        v.actions[i].detail = v.actionDetail[i];

    StoragePageView view;
    memset(&view, 0, sizeof(view));
    view.subtitle = v.subtitle;
    view.actions = v.actions;
    view.actionCount = STORAGE_ACTION_COUNT;
    view.drives = v.drives;
    view.driveCount = driveCount;
    view.emptyLine = snap == NULL ? Tr(STR_STORAGE_MEASURING) : Tr(STR_STORAGE_NO_DRIVES);
    view.focused = true;
    view.column = shell.storageColumn;
    view.row = shell.storageRow;
    return view;
}

// To the Storage page from the sidebar's ring or Settings, measuring again
// on the way in. B goes back to where it came from.
static void EnterStoragePage(Shell &shell, const Library &lib, const char *gamesPath, ShellPage from, bool fromRing)
{
    shell.storageReturn = from;
    shell.storageFromRing = fromRing;
    shell.page = SHELL_PAGE_STORAGE;
    shell.sidebarFocused = false;
    shell.storageColumn = 0;
    shell.storageRow = 0;
    shell.storageList = false;
    shell.storageParts = false;
    BeginStorageScan(lib, gamesPath);
}

static void LeaveStoragePage(Shell &shell)
{
    shell.filesOpen = false;
    if (!shell.storageFromRing && shell.storageReturn == SHELL_PAGE_HOME)
    {
        // Opened from a tile or a page button on Home: back to it.
        EnterPage(shell, SHELL_PAGE_HOME, false);
        return;
    }
    if (!shell.storageFromRing)
    {
        shell.page = SHELL_PAGE_SETTINGS;
        shell.sidebarFocused = false; // on the Manage storage row, where it was
        return;
    }
    // Back to the ring it was opened from.
    ShowSidebarPage(shell, shell.storageReturn);
    shell.sidebarFocused = true;
    shell.sidebarOnStorage = true;
}

// Partial downloads, deleted once confirmed - only with nothing in the
// queue, since a waiting or paused job resumes from them. True if the page
// should measure again.
static bool ClearPartialsFromStorage()
{
    if (g_storageText.partialItems == 0)
    {
        ShowShellToast(Tr(STR_STORAGE_PARTIALS), Tr(STR_STORAGE_NO_PARTIALS), UI_TOAST_INFO);
        return false;
    }
    if (PendingDownloadCount() + PendingDiscJobCount() + PendingGameJobCount() + PendingFileJobCount() > 0)
    {
        ShowShellToast(Tr(STR_STORAGE_QUEUE_BUSY), Tr(STR_STORAGE_QUEUE_BUSY_DETAIL), UI_TOAST_ERROR);
        return false;
    }

    char size[32], message[200];
    StorageBytes(g_storageText.partialBytes, size, sizeof(size));
    if (g_storageText.partialBytes == 0) // "frees 0 B" reads like a mistake
        TrFormat(message, sizeof(message), STR_STORAGE_DELETE_PARTIALS_EMPTY);
    else
        TrFormat(message, sizeof(message), STR_STORAGE_DELETE_PARTIALS_MESSAGE, size);
    if (!ShowConfirmUI(Tr(STR_STORAGE_DELETE_PARTIALS), message, Tr(STR_STORAGE_DELETE_PARTIALS_DETAIL),
                       Tr(STR_STORAGE_DELETE)))
        return false;

    RenderStatusFrame(Tr(STR_STORAGE_PARTIALS), Tr(STR_STORAGE_DELETE), NULL);
    unsigned long long freed = 0;
    const bool ok = ClearPartialDownloads(&freed);
    StorageBytes(freed, size, sizeof(size));
    TrFormat(message, sizeof(message), STR_STORAGE_FREED, size);
    if (ok)
        ShowShellToast(Tr(STR_STORAGE_PARTIALS_DELETED), message, UI_TOAST_SUCCESS);
    else
        ShowShellToast(Tr(STR_STORAGE_NOT_ALL_DELETED), message, UI_TOAST_ERROR);
    return true;
}

static void OpenStorageList(Shell &shell, int mode, int drive); // with the list, below

// The page's input. True if something took over the screen.
static bool StoragePageInput(Shell &shell, const UiInput &input, const Library &lib, const char *gamesPath)
{
    const WORD pressed = input.pressed;
    int driveCount = 0;
    for (int i = 0; i < STORAGE_VIEW_DRIVES; ++i)
        driveCount += g_storageText.drives[i].name != NULL ? 1 : 0;

    if (pressed & XINPUT_GAMEPAD_B)
    {
        LeaveStoragePage(shell);
        return false;
    }

    const int rows = shell.storageColumn == 0 ? STORAGE_ACTION_COUNT : driveCount;
    if (input.nav == XINPUT_GAMEPAD_DPAD_UP && shell.storageRow > 0)
        shell.storageRow--;
    else if (input.nav == XINPUT_GAMEPAD_DPAD_DOWN && shell.storageRow < rows - 1)
        shell.storageRow++;
    else if (input.nav == XINPUT_GAMEPAD_DPAD_RIGHT && shell.storageColumn == 0 && driveCount > 0)
    {
        shell.storageColumn = 1;
        if (shell.storageRow > driveCount - 1)
            shell.storageRow = driveCount - 1;
    }
    else if (input.nav == XINPUT_GAMEPAD_DPAD_LEFT && shell.storageColumn == 1)
    {
        shell.storageColumn = 0;
        shell.storageRow = 0;
    }
    else if (pressed & XINPUT_GAMEPAD_A)
    {
        if (shell.storageColumn == 1)
        {
            OpenStorageList(shell, 0 /* STORAGE_LIST_DRIVE */, g_storageText.driveIndex[shell.storageRow]);
            return false;
        }
        switch (shell.storageRow)
        {
        case STORAGE_ACTION_FREE_UP:
            OpenStorageList(shell, 1 /* STORAGE_LIST_ALL */, -1);
            return false;
        case STORAGE_ACTION_LEFTOVERS:
            OpenStorageList(shell, 2 /* STORAGE_LIST_LEFTOVERS */, -1);
            return false;
        case STORAGE_ACTION_PARTIALS:
            if (ClearPartialsFromStorage())
                BeginStorageScan(lib, gamesPath);
            return true;
        case STORAGE_ACTION_RESCAN:
            BeginStorageScan(lib, gamesPath);
            return false;
        case STORAGE_ACTION_FILES:
            shell.filesOpen = true;
            shell.filesStale = true;
            return false;
        default:
            return false;
        }
    }
    return false;
}

// What the disc's tile shows, wherever it is drawn: the library's grid and
// Home's recents row both start with it, and its buttons depend on this.
static LibraryDiscTile DiscTileState(const Shell &shell)
{
    if (shell.disc.state == DISC_READING)
        return DISC_TILE_READING;
    if (shell.disc.state == DISC_UNREADABLE)
        return DISC_TILE_UNREADABLE;
    if (shell.disc.installing)
        return DISC_TILE_INSTALLING;
    if (shell.discInstalled)
        return DISC_TILE_INSTALLED;
    return DISC_TILE_READY;
}

// The games played most recently that are still installed, with the disc in
// the drive in front of them. Names and covers come from the library, so a
// game uninstalled since isn't found and drops out on its own.
//
// The strings the view points at are held in statics: it's built, drawn and
// thrown away inside one frame, like the other Make*View calls.
// ---------------------------------------------------------------------------
// The System popup: Back on Home
// ---------------------------------------------------------------------------
//
// The console's address and its four temperatures, the way other dashboards
// show them - a card over Home rather than a page, since there is nothing to
// do on it but look. ShowShellPopup draws it; the state and input are here.

extern "C" VOID HalSendSMCMessage(LPVOID input, LPVOID output);

#define SMC_QUERY_TEMPS 0x07
#define SYSTEM_TEMP_COUNT 4
#define SYSTEM_TEMP_MAX_C 90.0f // a full bar
#define SYSTEM_TEMP_REFRESH_MS 1000

// The kernel's version - the one the dashboard shows as its own, 2.0.17559.0
// on a current console. Not in an XDK header, but xboxkrnl.lib exports it;
// the symbol is the import slot, which holds the structure's address.
struct KernelVersionInfo
{
    WORD major;
    WORD minor;
    WORD build;
    BYTE approvalType;
    BYTE qfe;
};
extern "C" KernelVersionInfo *XboxKrnlVersion;

static void FormatKernelVersion(char *out, size_t outSize)
{
    const KernelVersionInfo *v = XboxKrnlVersion;
    if (v != NULL)
        _snprintf(out, outSize, "%u.%u.%u.%u", v->major, v->minor, v->build, v->qfe);
    else
        _snprintf(out, outSize, "?");
    out[outSize - 1] = '\0';
}

// Home's picture beside the gamertag, read again only when a different
// profile is signed in - it's a read from the profile, not something to do
// every second. The large picture: 64x64, in the linear ARGB layout the
// XDK writes it in, which is the pixel order SetGamerPicture takes.
#define GAMER_PICTURE_SIZE 64

// The gamerscore under the gamertag, read with the picture: it only changes
// inside a game, and Omni360 starts again after every one.
//
// Through XAM rather than the documented XUserReadProfileSettings, which
// lives in xonline.lib - the whole Xbox Live library, for one number. That
// is a wrapper over this, which xapilib.lib (linked already) exports: the
// same arguments plus who to read for, none meaning the requesting user.
// Signature from xkelib.
extern "C" DWORD XamUserReadProfileSettings(DWORD titleId, DWORD userIndex, DWORD numFor, const XUID *xuidsFor,
                                           DWORD numSettingIds, const DWORD *settingIds, DWORD *resultsSize,
                                           PXUSER_READ_PROFILE_SETTING_RESULT results, PXOVERLAPPED overlapped);

static char g_gamerscore[16];
// Achievements earned and games played, from the same read: the profile
// widget's Achievements line. Both -1 until read.
static long g_profileAchievements = -1, g_profileTitles = -1;

static void ReadGamerscore(DWORD user)
{
    g_gamerscore[0] = '\0';
    g_profileAchievements = g_profileTitles = -1;
    const DWORD ids[3] = { XPROFILE_GAMERCARD_CRED, XPROFILE_GAMERCARD_ACHIEVEMENTS_EARNED,
                           XPROFILE_GAMERCARD_TITLES_PLAYED };
    BYTE buffer[512];
    DWORD size = sizeof(buffer);
    PXUSER_READ_PROFILE_SETTING_RESULT result = (PXUSER_READ_PROFILE_SETTING_RESULT)buffer;
    const DWORD status = XamUserReadProfileSettings(0, user, 0, NULL, 3, ids, &size, result, NULL);
    if (status != ERROR_SUCCESS || result->dwSettingsLen < 1 || result->pSettings == NULL)
    {
        dprintf("[profile] couldn't read the gamerscore: %08lX\n", (unsigned long)status);
        return;
    }
    for (DWORD i = 0; i < result->dwSettingsLen; ++i)
    {
        const XUSER_PROFILE_SETTING &setting = result->pSettings[i];
        const long value = (long)setting.data.nData;
        if (setting.dwSettingId == XPROFILE_GAMERCARD_CRED)
        {
            _snprintf(g_gamerscore, sizeof(g_gamerscore), "%ld", value);
            g_gamerscore[sizeof(g_gamerscore) - 1] = '\0';
        }
        else if (setting.dwSettingId == XPROFILE_GAMERCARD_ACHIEVEMENTS_EARNED)
            g_profileAchievements = value;
        else if (setting.dwSettingId == XPROFILE_GAMERCARD_TITLES_PLAYED)
            g_profileTitles = value;
    }
}

static void UpdateGamerPicture(bool signedIn, DWORD user)
{
    g_profileUser = signedIn ? (int)user : -1;
    static XUID shown = INVALID_XUID;
    XUID xuid = INVALID_XUID;
    if (signedIn && XUserGetXUID(user, &xuid) != ERROR_SUCCESS)
        xuid = INVALID_XUID;
    if (xuid == shown)
        return;
    shown = xuid;

    if (xuid == INVALID_XUID)
    {
        g_gamerscore[0] = '\0';
        g_profileAchievements = g_profileTitles = -1;
        SetGamerPicture(NULL, 0, 0);
        return;
    }
    ReadGamerscore(user);
    static unsigned long pixels[GAMER_PICTURE_SIZE * GAMER_PICTURE_SIZE];
    const DWORD result = XUserReadGamerPicture(user, FALSE, (PBYTE)pixels, GAMER_PICTURE_SIZE * sizeof(unsigned long),
                                               GAMER_PICTURE_SIZE, NULL);
    if (result == ERROR_SUCCESS)
        SetGamerPicture(pixels, GAMER_PICTURE_SIZE, GAMER_PICTURE_SIZE);
    else
    {
        dprintf("[profile] couldn't read the gamer picture: %08lX\n", (unsigned long)result);
        SetGamerPicture(NULL, 0, 0);
    }
}

// The first profile signed in, by gamertag - false when there's none.
// Checked at most once a second: it changes only when someone signs in or
// out through the Guide.
static bool SignedInGamertag(char *out, size_t outSize)
{
    static char cached[XUSER_NAME_SIZE];
    static bool have = false;
    static DWORD checkedAt = 0;
    static bool checked = false;

    if (!checked || GetTickCount() - checkedAt >= 1000)
    {
        have = false;
        DWORD signedIn = 0;
        for (DWORD user = 0; user < XUSER_MAX_COUNT && !have; ++user)
        {
            if (XUserGetSigninState(user) == eXUserSigninState_NotSignedIn)
                continue;
            if (XUserGetName(user, cached, sizeof(cached)) == ERROR_SUCCESS && cached[0] != '\0')
            {
                have = true;
                signedIn = user;
            }
        }
        checked = true;
        checkedAt = GetTickCount();
        UpdateGamerPicture(have, signedIn);
    }
    if (have)
    {
        _snprintf(out, outSize, "%s", cached);
        out[outSize - 1] = '\0';
    }
    return have;
}

static bool g_systemFahrenheit = false;
static float g_systemTemps[SYSTEM_TEMP_COUNT]; // CPU, GPU, memory, case - degrees C
static bool g_systemTempsRead = false;
static DWORD g_systemTempsAt = 0;

// The SMC answers 0x07 with four little-endian 8.8 fixed-point values, in
// that order.
static void ReadSystemTemps()
{
    if (g_systemTempsRead && GetTickCount() - g_systemTempsAt < SYSTEM_TEMP_REFRESH_MS)
        return;

    unsigned char request[16];
    unsigned char reply[16];
    memset(request, 0, sizeof(request));
    memset(reply, 0, sizeof(reply));
    request[0] = SMC_QUERY_TEMPS;
    HalSendSMCMessage(request, reply);

    for (int i = 0; i < SYSTEM_TEMP_COUNT; ++i)
        g_systemTemps[i] = (float)(reply[1 + i * 2] | (reply[2 + i * 2] << 8)) / 256.0f;
    g_systemTempsRead = true;
    g_systemTempsAt = GetTickCount();
}

static void OpenSystemPopup(Shell &shell)
{
    shell.systemPopup = true;
    g_systemTempsRead = false; // fresh numbers on opening
    PlayUiSound(UI_SOUND_SELECT);
}

// All of the popup's input while it's up: nothing reaches the page under it.
static void SystemPopupInput(Shell &shell, const UiInput &input)
{
    if (input.pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_BACK))
    {
        shell.systemPopup = false;
        PlayUiSound(UI_SOUND_BACK);
    }
    else if (input.pressed & XINPUT_GAMEPAD_X)
    {
        g_systemFahrenheit = !g_systemFahrenheit;
        PlayUiSound(UI_SOUND_MOVE);
    }
}

// Called each frame it's up, before Home's frame is drawn.
static void ShowSystemPopup()
{
    ReadSystemTemps();

    static char ip[32];
    XNADDR xna;
    memset(&xna, 0, sizeof(xna));
    const DWORD flags = XNetGetTitleXnAddr(&xna);
    if (flags != XNET_GET_XNADDR_PENDING && !(flags & XNET_GET_XNADDR_NONE) && xna.ina.s_addr != 0)
        XNetInAddrToString(xna.ina, ip, sizeof(ip));
    else
        strcpy(ip, Tr(STR_SYSTEM_NOT_CONNECTED));

    static const StringId kNames[SYSTEM_TEMP_COUNT] = {
        STR_SYSTEM_TEMP_CPU, STR_SYSTEM_TEMP_GPU, STR_SYSTEM_TEMP_MEMORY, STR_SYSTEM_TEMP_CASE};
    // The dashboard's green for the chips, a cooler blue for the case.
    static const D3DCOLOR kColors[SYSTEM_TEMP_COUNT] = {0xFF1FA01F, 0xFF1FA01F, 0xFF1FA01F, 0xFF2D8FD9};
    static char values[SYSTEM_TEMP_COUNT][16];

    UiPopupView view;
    memset(&view, 0, sizeof(view));
    view.heading = Tr(STR_SYSTEM);
    view.rows[0].label = Tr(STR_SYSTEM_IP_ADDRESS);
    view.rows[0].value = ip;

    static char gamertag[XUSER_NAME_SIZE];
    if (!SignedInGamertag(gamertag, sizeof(gamertag)))
        _snprintf(gamertag, sizeof(gamertag), "%s", Tr(STR_SYSTEM_NOBODY));
    gamertag[sizeof(gamertag) - 1] = '\0';
    view.rows[1].label = Tr(STR_SYSTEM_SIGNED_IN);
    view.rows[1].value = gamertag;

    static char kernel[32];
    FormatKernelVersion(kernel, sizeof(kernel));
    view.rows[2].label = Tr(STR_SYSTEM_KERNEL);
    view.rows[2].value = kernel;

    view.rows[3].label = Tr(STR_APP_NAME);
    view.rows[3].value = CURRENT_VERSION;

    // Where to point an FTP client, while the server runs.
    static char ftp[48];
    if (FtpServerRunning() && strcmp(ip, Tr(STR_SYSTEM_NOT_CONNECTED)) != 0)
        _snprintf(ftp, sizeof(ftp), "ftp://%s", ip);
    else
        _snprintf(ftp, sizeof(ftp), "%s", Tr(STR_FTP_OFF));
    ftp[sizeof(ftp) - 1] = '\0';
    view.rows[4].label = Tr(STR_FTP_SERVER);
    view.rows[4].value = ftp;
    view.rowCount = 5;

    view.barsHeading = Tr(STR_SYSTEM_TEMPERATURES);
    for (int i = 0; i < SYSTEM_TEMP_COUNT; ++i)
    {
        const float c = g_systemTemps[i];
        // "\xC2\xB0" is the degree sign.
        if (g_systemFahrenheit)
            _snprintf(values[i], sizeof(values[i]), "%d\xC2\xB0" "F", (int)(c * 9.0f / 5.0f + 32.0f + 0.5f));
        else
            _snprintf(values[i], sizeof(values[i]), "%d\xC2\xB0" "C", (int)(c + 0.5f));
        values[i][sizeof(values[i]) - 1] = '\0';

        UiPopupBar &bar = view.bars[i];
        bar.label = Tr(kNames[i]);
        bar.valueText = values[i];
        bar.fraction = c / SYSTEM_TEMP_MAX_C;
        // Amber past 70, red past 80 - the chips' own warnings sit higher.
        bar.color = c >= 80.0f ? 0xFFFF6B61 : c >= 70.0f ? 0xFFF0BE12 : kColors[i];
    }
    view.barCount = SYSTEM_TEMP_COUNT;

    view.hints[0].button = UI_BUTTON_B;
    view.hints[0].label = TrW(STR_SYSTEM_CLOSE);
    view.hints[1].button = UI_BUTTON_X;
    view.hints[1].label = TrW(g_systemFahrenheit ? STR_SYSTEM_CELSIUS : STR_SYSTEM_FAHRENHEIT);
    view.hintCount = 2;

    ShowShellPopup(view);
}

// Home's tiles: the recent games' eight, or as a carousel every game, then
// every app, homebrew and emulator - and the disc.
#define HOME_TILES_MAX (MAX_INSTALLED_GAMES + SHELF_COUNT * MAX_SHELF_ITEMS + 1)
static HomeRecentView g_homeTiles[HOME_TILES_MAX];

static HomeRecentView &AddHomeTile(HomePageView &view)
{
    HomeRecentView &tile = view.recents[view.recentCount++];
    memset(&tile, 0, sizeof(tile));
    return tile;
}

// The focused game's details for the game name widget, as its options ask:
// its genre (or an Original Xbox game's studio), year, rating, achievements,
// size and when it was last played - those known, in one line.
static void AppendDetail(char *out, size_t size, const char *piece)
{
    if (piece == NULL || piece[0] == '\0')
        return;
    if (out[0] != '\0')
        AppendText(out, size, STORE_MIDDOT, piece);
    else
    {
        strncpy(out, piece, size - 1);
        out[size - 1] = '\0';
    }
}

// When a game was last played, from Recents.txt - read again every few
// seconds, not every frame.
static bool LastPlayedOf(unsigned long titleId, FILETIME *when)
{
    static RecentGame recents[MAX_RECENTS];
    static int count = 0;
    static DWORD readAt = 0;
    if (readAt == 0 || GetTickCount() - readAt > 5000)
    {
        count = LoadRecents(recents, MAX_RECENTS);
        readAt = GetTickCount();
    }
    for (int i = 0; i < count; ++i)
        if (recents[i].titleId == titleId && (recents[i].playedLow != 0 || recents[i].playedHigh != 0))
        {
            when->dwLowDateTime = recents[i].playedLow;
            when->dwHighDateTime = recents[i].playedHigh;
            return true;
        }
    return false;
}

static const char *HomeNameDetail(const HomePageView &view, const UiHomeLayout &lay)
{
    static char detail[256];
    detail[0] = '\0';
    if (lay.hidden[UI_HOME_PART_NAME] || view.recentFocus < 0 || view.recentFocus >= view.recentCount)
        return detail;
    const HomeRecentView &tile = view.recents[view.recentFocus];
    const unsigned long titleId = tile.titleId;
    if (tile.favourites || tile.app || titleId == 0)
        return detail;

    StoreGameInfo info;
    const bool haveInfo = StoreGameInfoOf(titleId, &info);
    const XboxInfo *xbox = XboxInfoOf(titleId);
    char piece[64];

    if (lay.opt[UI_OPT_NAME_GENRE])
    {
        if (haveInfo && info.genre > 0)
            AppendDetail(detail, sizeof(detail), StoreGenreName(info.genre));
        else if (xbox != NULL)
            AppendDetail(detail, sizeof(detail), xbox->developer);
    }
    if (lay.opt[UI_OPT_NAME_YEAR] && xbox != NULL && xbox->year > 0)
    {
        _snprintf(piece, sizeof(piece), "%d", xbox->year);
        piece[sizeof(piece) - 1] = '\0';
        AppendDetail(detail, sizeof(detail), piece);
    }
    if (lay.opt[UI_OPT_NAME_RATING] && haveInfo && info.ratings > 0 && info.stars > 0)
    {
        char stars[16];
        _snprintf(stars, sizeof(stars), "%d.%d", info.stars / 10, info.stars % 10);
        stars[sizeof(stars) - 1] = '\0';
        TrFormat(piece, sizeof(piece), STR_WIDGET_RATED, stars);
        AppendDetail(detail, sizeof(detail), piece);
    }
    if (lay.opt[UI_OPT_NAME_ACHIEVEMENTS])
    {
        // Read for a game once focus has rested on it a moment, not for every
        // game the row passes.
        static unsigned long settled = 0, asked = 0;
        static DWORD since = 0;
        if (titleId != settled)
        {
            settled = titleId;
            since = GetTickCount();
        }
        else if (asked != titleId && GetTickCount() - since > 500)
        {
            RequestAchievements(titleId, g_profileUser >= 0 ? (DWORD)g_profileUser : 0);
            asked = titleId;
        }
        const AchievementInfo *list = NULL;
        int count = 0;
        if (AchievementsFor(titleId, &list, &count) == ACHIEVEMENTS_READY && count > 0)
        {
            int earned = 0;
            for (int i = 0; i < count; ++i)
                earned += AchievementIsEarned(list[i]) ? 1 : 0;
            TrFormat(piece, sizeof(piece), STR_WIDGET_ACHIEVEMENTS, TrNum(earned), TrNum(count));
            AppendDetail(detail, sizeof(detail), piece);
        }
    }
    if (lay.opt[UI_OPT_NAME_SIZE_ON_DRIVE])
    {
        // From the Storage page's last look round the drives, if there's been one.
        unsigned long long bytes = 0;
        const StorageSnapshot *snap = StorageSnapshotAcquire();
        if (snap != NULL)
        {
            for (int i = 0; i < snap->titleCount; ++i)
                if (snap->titles[i].titleId == titleId)
                    for (int k = 0; k < STORAGE_KIND_COUNT; ++k)
                        bytes += snap->titles[i].bytes[k];
            StorageSnapshotRelease(); // only when there was one to hold
        }
        if (bytes > 0 && FormatBytes(bytes, piece, sizeof(piece)))
            AppendDetail(detail, sizeof(detail), piece);
    }
    if (lay.opt[UI_OPT_NAME_PLAYED])
    {
        FILETIME when;
        if (LastPlayedOf(titleId, &when))
        {
            FILETIME now;
            GetSystemTimeAsFileTime(&now);
            const unsigned long long a = ((unsigned long long)when.dwHighDateTime << 32) | when.dwLowDateTime;
            const unsigned long long b = ((unsigned long long)now.dwHighDateTime << 32) | now.dwLowDateTime;
            if (b >= a)
            {
                const unsigned long long days = (b - a) / (10000000ULL * 60 * 60 * 24);
                if (days == 0)
                    _snprintf(piece, sizeof(piece), "%s", Tr(STR_WIDGET_PLAYED_TODAY));
                else if (days == 1)
                    _snprintf(piece, sizeof(piece), "%s", Tr(STR_WIDGET_PLAYED_YESTERDAY));
                else
                    TrFormat(piece, sizeof(piece), STR_WIDGET_PLAYED_DAYS_AGO, TrNum((int)days));
                piece[sizeof(piece) - 1] = '\0';
                AppendDetail(detail, sizeof(detail), piece);
            }
        }
    }
    if (lay.opt[UI_OPT_NAME_PLATFORM])
    {
        static const StringId kPlatforms[] = { STR_FILTER_XBOX_360, STR_FILTER_ARCADE, STR_FILTER_ORIGINAL_XBOX,
                                               STR_NAV_HOMEBREW, STR_CONTENT_INDIE_GAME };
        const int kind = tile.disc ? COVER_CASE_360 : CoverCaseKind(titleId);
        if (kind >= 0 && kind < (int)(sizeof(kPlatforms) / sizeof(kPlatforms[0])))
            AppendDetail(detail, sizeof(detail), Tr(kPlatforms[kind]));
    }
    return detail;
}

// The focused game's description, for the game name widget: an Original
// Xbox game's from LaunchBox, built in; a 360 or Arcade game's from Xbox
// Live's catalog, asked for once the focus has rested a moment, so
// scrolling past doesn't fetch every game. Lines run together - the widget
// wraps it to two or four.
static const char *HomeNameDescription(const HomePageView &view, const UiHomeLayout &lay)
{
    static char text[1200];
    text[0] = '\0';
    if (lay.hidden[UI_HOME_PART_NAME] || !lay.opt[UI_OPT_NAME_DESCRIPTION] || view.recentFocus < 0 ||
        view.recentFocus >= view.recentCount)
        return NULL;
    const HomeRecentView &tile = view.recents[view.recentFocus];
    if (tile.favourites || tile.app || tile.titleId == 0)
        return NULL;
    const char *from = NULL;
    const XboxInfo *xbox = XboxInfoOf(tile.titleId);
    static StoreDetails details;
    if (xbox != NULL && xbox->overview != NULL && xbox->overview[0] != '\0')
        from = xbox->overview;
    else
    {
        static unsigned long settled = 0, asked = 0;
        static DWORD since = 0;
        if (tile.titleId != settled)
        {
            settled = tile.titleId;
            since = GetTickCount();
        }
        else if (asked != settled && GetTickCount() - since > 600)
        {
            asked = settled;
            RequestStoreDetails(settled);
        }
        if (GetStoreDetails(tile.titleId, &details) == STORE_DETAILS_READY && details.description[0] != '\0')
            from = details.description;
    }
    if (from == NULL)
        return NULL;
    size_t n = 0;
    for (const char *p = from; *p != '\0' && n + 1 < sizeof(text); ++p)
        text[n++] = (*p == '\n' || *p == '\r') ? ' ' : *p;
    text[n] = '\0';
    return text;
}

// What each tile shows: its game, the Nth played lately, the favourites -
// or, for an icon tile, its icon and name.
static void FillHomeTileViews(HomePageView &view, const Shell &shell, const Library &lib, const UiHomeLayout &lay)
{
    g_tileLibrary = &lib;
    static char labels[UI_HOME_TILES_MAX][64];
    view.tileFocus = shell.homeFocus == HOME_FOCUS_TILE ? shell.homeTile : -1;
    for (int t = 0; t < UI_HOME_TILES_MAX; ++t)
    {
        const UiHomeTile &tile = lay.tiles[t];
        HomeRecentView &v = view.tiles[t];
        memset(&v, 0, sizeof(v));
        view.tileLabels[t] = labels[t];
        view.tileIcons[t] = -1;
        labels[t][0] = '\0';
        if (!tile.used)
            continue;
        unsigned long want = 0;
        if (tile.kind == UI_TILE_KIND_GAME)
            want = tile.titleId;
        else if (tile.kind == UI_TILE_KIND_RECENT && tile.recent < g_recentCount)
            want = g_recents[tile.recent].titleId;
        if (tile.kind == UI_TILE_KIND_GAME || tile.kind == UI_TILE_KIND_RECENT)
        {
            for (int g = 0; g < lib.count && v.titleId == 0; ++g)
                if (want != 0 && lib.games[g].titleId == want)
                {
                    v.titleId = want;
                    v.name = ShownName(lib.games[g]);
                }
            if (v.titleId != 0)
                _snprintf(labels[t], sizeof(labels[t]), "%s", v.name);
            else
            {
                _snprintf(labels[t], sizeof(labels[t]), "%s",
                          tile.kind == UI_TILE_KIND_RECENT ? "Nothing played" : (want != 0 ? "Not installed" : "Pick a game"));
                view.tileIcons[t] = UI_NAVICON_LIBRARY;
            }
        }
        else if (tile.kind == UI_TILE_KIND_FAVOURITES)
        {
            v.favourites = true;
            for (int i = 0; i < g_favouriteShown && v.coverCount < HOME_FAVOURITE_COVERS; ++i)
                v.covers[v.coverCount++] = lib.games[g_favouriteOrder[i]].titleId;
            v.titleId = v.coverCount > 0 ? v.covers[0] : 0;
            _snprintf(labels[t], sizeof(labels[t]), "%s", Tr(STR_NAV_FAVOURITES));
            if (v.coverCount == 0)
            {
                v.favourites = false;
                view.tileIcons[t] = UI_NAVICON_STAR;
            }
        }
        else if (tile.kind == UI_TILE_KIND_PICTURE)
            _snprintf(labels[t], sizeof(labels[t]), "%s", tile.label); // none unless given one
        else
        {
            const TileActionDef &a = kTileActions[tile.action < 0 || tile.action >= TILE_GO_COUNT ? 0 : tile.action];
            _snprintf(labels[t], sizeof(labels[t]), "%s", tile.label[0] != '\0' ? tile.label : a.name);
            view.tileIcons[t] = tile.icon >= 0 ? tile.icon : a.icon;
        }
        labels[t][sizeof(labels[t]) - 1] = '\0';
    }
}

// The storage widget's drives: the one content installs to, as the sidebar
// has it, or every drive - the hard drive and the USB ones - each asked how
// full it is at most every ten seconds, and only while the widget shows.
static void FillHomeDrives(HomePageView &view, const Shell &shell, const UiHomeLayout &lay)
{
    view.driveCount = 0;
    if (lay.hidden[UI_HOME_PART_STORAGE])
        return;
    if (!lay.opt[UI_OPT_STORAGE_DRIVES])
    {
        if (shell.storage.used < 0.0f)
            return;
        HomeDriveView &d = view.drives[view.driveCount++];
        _snprintf(d.name, sizeof(d.name), "%s", shell.storage.label);
        _snprintf(d.detail, sizeof(d.detail), "%s", shell.storage.detail);
        _snprintf(d.total, sizeof(d.total), "%s", shell.storage.total);
        d.name[sizeof(d.name) - 1] = d.detail[sizeof(d.detail) - 1] = d.total[sizeof(d.total) - 1] = '\0';
        d.used = shell.storage.used;
        return;
    }
    static const char *const kRoots[HOME_DRIVES_MAX] = { "Hdd1:\\", "Usb0:\\", "Usb1:\\", "Usb2:\\" };
    static StorageStatus statuses[HOME_DRIVES_MAX];
    static DWORD readAt = 0;
    static bool read = false;
    if (!read || GetTickCount() - readAt >= 10000)
    {
        read = true;
        readAt = GetTickCount();
        for (int i = 0; i < HOME_DRIVES_MAX; ++i)
            ReadStorageStatus(kRoots[i], &statuses[i]);
    }
    for (int i = 0; i < HOME_DRIVES_MAX; ++i)
    {
        if (statuses[i].used < 0.0f)
            continue; // not there
        HomeDriveView &d = view.drives[view.driveCount++];
        if (i == 0)
            _snprintf(d.name, sizeof(d.name), "%s", Tr(STR_STORAGE_HARD_DRIVE));
        else
        {
            char n[8];
            _snprintf(n, sizeof(n), "%d", i);
            n[sizeof(n) - 1] = '\0';
            TrFormat(d.name, sizeof(d.name), STR_STORAGE_USB_DRIVE, n);
        }
        _snprintf(d.detail, sizeof(d.detail), "%s", statuses[i].detail);
        _snprintf(d.total, sizeof(d.total), "%s", statuses[i].total);
        d.name[sizeof(d.name) - 1] = d.detail[sizeof(d.detail) - 1] = d.total[sizeof(d.total) - 1] = '\0';
        d.used = statuses[i].used;
    }
}

// The carousel's games, as indexes into the library: only the kind Show
// asks for, in the Order asked for. Worked out again only when the library,
// the choices or what was played last change - not every frame.
static int CarouselOrder(const Library &lib, int *out, int most)
{
    static int cached[HOME_TILES_MAX];
    static int cachedCount = -1;
    static int keyGeneration = -1, keyShow = -1, keyOrder = -1, keyCount = -1, keyRecents = -1, keyMarks = -1;
    static unsigned long keyFirst = 0;
    const unsigned long first = g_recentCount > 0 ? g_recents[0].titleId : 0;
    if (cachedCount < 0 || keyGeneration != g_libraryGeneration || keyShow != g_carouselShow ||
        keyOrder != g_carouselOrder || keyCount != lib.count || keyRecents != g_recentCount || keyFirst != first ||
        keyMarks != g_marksVersion)
    {
        keyMarks = g_marksVersion;
        keyGeneration = g_libraryGeneration;
        keyShow = g_carouselShow;
        keyOrder = g_carouselOrder;
        keyCount = lib.count;
        keyRecents = g_recentCount;
        keyFirst = first;
        // Show: by the case each game comes in.
        static const int kKinds[CAROUSEL_SHOW_COUNT] = { -1, COVER_CASE_360, COVER_CASE_XBOX, COVER_CASE_ARCADE,
                                                         COVER_CASE_INDIE, COVER_CASE_HOMEBREW, -1 };
        static unsigned long long when[HOME_TILES_MAX];
        cachedCount = 0;
        for (int g = 0; g < lib.count && cachedCount < HOME_TILES_MAX; ++g)
        {
            if (g_carouselShow == CAROUSEL_SHOW_FAVOURITES)
            {
                if (!IsFavourite(lib.games[g].titleId, lib.games[g].displayName))
                    continue;
            }
            else if (g_carouselShow != CAROUSEL_SHOW_ALL &&
                     CoverCaseKind(lib.games[g].titleId) != kKinds[g_carouselShow])
                continue;
            unsigned long long t = 0;
            if (g_carouselOrder == 1)
            {
                FILETIME played;
                if (LastPlayedOf(lib.games[g].titleId, &played))
                    t = ((unsigned long long)played.dwHighDateTime << 32) | played.dwLowDateTime;
            }
            else if (g_carouselOrder == 2)
            {
                // When it went on the drive: its package's, or its folder's.
                WIN32_FILE_ATTRIBUTE_DATA info;
                if (GetFileAttributesExA(lib.games[g].packagePath, GetFileExInfoStandard, &info))
                {
                    const FILETIME &ft = info.ftCreationTime.dwHighDateTime != 0 ? info.ftCreationTime
                                                                                 : info.ftLastWriteTime;
                    t = ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
                }
            }
            when[cachedCount] = t;
            cached[cachedCount++] = g;
        }
        // Newest first, the library's A to Z among equals (never played: last).
        if (g_carouselOrder != 0)
            for (int a = 1; a < cachedCount; ++a)
            {
                const int g = cached[a];
                const unsigned long long t = when[a];
                int b = a - 1;
                while (b >= 0 && when[b] < t)
                {
                    cached[b + 1] = cached[b];
                    when[b + 1] = when[b];
                    --b;
                }
                cached[b + 1] = g;
                when[b + 1] = t;
            }
    }
    const int n = cachedCount < most ? cachedCount : most;
    memcpy(out, cached, n * sizeof(int));
    return n;
}

// The first letter a game's name starts with, for LT and RT: digits and the
// rest all count as '#'.
static char CarouselLetter(const char *name)
{
    if (name == NULL)
        return '#';
    while (*name == ' ' || *name == '[' || *name == '(' || *name == '\'' || *name == '"')
        ++name;
    const char c = (char)toupper((unsigned char)*name);
    return (c >= 'A' && c <= 'Z') ? c : '#';
}

static HomePageView MakeHomeView(const Shell &shell, const Library &lib)
{
    static char clock[16];

    HomePageView view;
    memset(&view, 0, sizeof(view));
    view.recents = g_homeTiles;
    view.carouselStops = g_carouselEnds == 1;

    static char gamertag[XUSER_NAME_SIZE];
    view.gamertag = SignedInGamertag(gamertag, sizeof(gamertag)) ? gamertag : NULL;
    view.gamerscore = (view.gamertag != NULL && g_gamerscore[0] != '\0') ? g_gamerscore : NULL;
    // "1,240 achievements" and "87 games": the profile widget shows either or both.
    static char earned[48], played[48];
    earned[0] = played[0] = '\0';
    if (view.gamertag != NULL && g_profileAchievements >= 0)
    {
        if (g_profileAchievements == 1)
            _snprintf(earned, sizeof(earned), "%s", Tr(STR_WIDGET_PROFILE_ACHIEVEMENT));
        else
            TrFormat(earned, sizeof(earned), STR_WIDGET_PROFILE_ACHIEVEMENTS, TrNum(g_profileAchievements));
        earned[sizeof(earned) - 1] = '\0';
    }
    if (view.gamertag != NULL && g_profileTitles >= 0)
    {
        if (g_profileTitles == 1)
            _snprintf(played, sizeof(played), "%s", Tr(STR_WIDGET_PROFILE_GAME));
        else
            TrFormat(played, sizeof(played), STR_WIDGET_PROFILE_GAMES, TrNum(g_profileTitles));
        played[sizeof(played) - 1] = '\0';
    }
    view.achievements = earned[0] != '\0' ? earned : NULL;
    view.gamesPlayed = played[0] != '\0' ? played : NULL;
    view.signIn = Tr(STR_SIGN_IN);
    view.focus = shell.homeFocus;
    view.navFocus = shell.homeNavFocus;
    view.recentFocus = shell.homeSelected;

    SYSTEMTIME now;
    GetLocalTime(&now);
    FormatClock(clock, sizeof(clock), now);
    view.clock = clock;
    static char date[64], dateShort[32];
    FormatDate(date, sizeof(date), now, false);
    FormatDate(dateShort, sizeof(dateShort), now, true);
    view.date = date;
    view.dateShort = dateShort;

    // For the temperature and disc widgets. The SMC is asked at most once a
    // second, and only while the temperatures are shown.
    UiHomeLayout lay;
    UiGetHomeLayout(&lay);
    if (!lay.hidden[UI_HOME_PART_TEMP])
        ReadSystemTemps();
    static const StringId kTempNames[SYSTEM_TEMP_COUNT] = { STR_SYSTEM_TEMP_CPU, STR_SYSTEM_TEMP_GPU,
                                                            STR_SYSTEM_TEMP_MEMORY, STR_SYSTEM_TEMP_CASE };
    for (int i = 0; i < SYSTEM_TEMP_COUNT && i < 4; ++i)
    {
        view.temps[i] = g_systemTemps[i];
        view.tempNames[i] = Tr(kTempNames[i]);
    }
    view.disc = shell.disc.state;
    view.discName = shell.discName;
    view.discTitleId = (shell.hasDisc && shell.disc.state == DISC_READY) ? shell.disc.titleId : 0;
    view.trayOpen = DiscTrayOpen();
    FillHomeDrives(view, shell, lay);
    // The disc's install, if one is under way: the disc job that's running.
    view.discProgress = -1.0f;
    if (!lay.hidden[UI_HOME_PART_DISC] && PendingDiscJobCount() > 0)
    {
        static QueueJobSnapshot jobs[MAX_DISC_JOBS];
        const int n = SnapshotDiscJobs(jobs, MAX_DISC_JOBS);
        for (int i = 0; i < n; ++i)
            if (jobs[i].state == QUEUE_ACTIVE)
            {
                view.discProgress = jobs[i].fraction >= 0.0f ? jobs[i].fraction : 0.0f;
                break;
            }
    }

    // The page buttons, those the widget shows: Home, Games + Apps, Store,
    // Queue and Settings at first; Favourites, Apps, Homebrew, Emulators,
    // Storage, Themes and Wallpapers to add - each what the icon tile of
    // that name opens.
    struct NavButtonDef
    {
        int opt;
        int action;      // TILE_GO_*, or -1 for Home itself
        ShellPage page;  // what it's the page of, for its icon and "you're here"; Home for none
        StringId name;
    };
    static const NavButtonDef kNavButtons[] = {
        { UI_OPT_PAGES_SHOW_GAMES, TILE_GO_GAMES, SHELL_PAGE_LIBRARY, STR_GAMES_AND_APPS },
        { UI_OPT_PAGES_SHOW_FAVOURITES, TILE_GO_FAVOURITES, SHELL_PAGE_FAVOURITES, STR_NAV_FAVOURITES },
        { UI_OPT_PAGES_SHOW_APPS, TILE_GO_APPS, SHELL_PAGE_APPS, STR_NAV_APPS },
        { UI_OPT_PAGES_SHOW_HOMEBREW, TILE_GO_HOMEBREW, SHELL_PAGE_HOMEBREW, STR_NAV_HOMEBREW },
        { UI_OPT_PAGES_SHOW_EMULATORS, TILE_GO_EMULATORS, SHELL_PAGE_EMULATORS, STR_NAV_EMULATORS },
        { UI_OPT_PAGES_SHOW_STORE, TILE_GO_STORE, SHELL_PAGE_STORE, STR_NAV_STORE },
        { UI_OPT_PAGES_SHOW_QUEUE, TILE_GO_QUEUE, SHELL_PAGE_QUEUE, STR_NAV_QUEUE },
        { UI_OPT_PAGES_SHOW_STORAGE, TILE_GO_STORAGE, SHELL_PAGE_STORAGE, STR_STORAGE_TITLE },
        { UI_OPT_PAGES_SHOW_THEMES, TILE_GO_THEMES, SHELL_PAGE_HOME, STR_THEMES },
        { UI_OPT_PAGES_SHOW_WALLPAPERS, TILE_GO_WALLPAPERS, SHELL_PAGE_HOME, STR_WALLPAPERS },
        { UI_OPT_PAGES_SHOW_SETTINGS, TILE_GO_SETTINGS, SHELL_PAGE_SETTINGS, STR_NAV_SETTINGS },
    };
    const int queued = PendingDownloadCount() + PendingDiscJobCount() + PendingGameJobCount() + PendingFileJobCount();
    for (int i = 0; i < (int)(sizeof(kNavButtons) / sizeof(kNavButtons[0])) && view.navCount < HOME_NAV_MAX; ++i)
    {
        const NavButtonDef &d = kNavButtons[i];
        if (!lay.opt[d.opt])
            continue;
        HomeNavView &item = view.nav[view.navCount++];
        item.label = Tr(d.name);
        item.action = d.action;
        // Themes and Wallpapers open pickers, not pages: their own icons, and
        // never "here".
        item.page = d.action >= 0 && d.page == SHELL_PAGE_HOME ? -1 : d.page;
        item.icon = d.action >= 0 ? kTileActions[d.action].icon : -1;
        if (d.action == TILE_GO_FAVOURITES || d.action == TILE_GO_THEMES)
            item.icon = UI_NAVICON_STAR;
        item.count = (d.page == SHELL_PAGE_QUEUE) ? queued : 0;
    }

    // The disc first: it's the thing you've just put in, so it's what you
    // most likely came here to start.
    if (shell.hasDisc)
    {
        HomeRecentView &tile = AddHomeTile(view);
        // Only a disc that read has a title ID worth asking for art by, as
        // the library's tile does.
        tile.titleId = (shell.disc.state == DISC_READY) ? shell.disc.titleId : 0;
        tile.name = shell.discName;
        tile.disc = true;
    }

    // The carousel: the games Show picks in Order's order, then - for All
    // games + apps - each shelf's in its own; Limit's first few of them, the
    // disc not counted.
    int room = HOME_TILES_MAX;
    if (g_carouselLimit > 0 && view.recentCount + g_carouselLimit < room)
        room = view.recentCount + g_carouselLimit;
    int order[HOME_TILES_MAX];
    const int ordered = CarouselOrder(lib, order, HOME_TILES_MAX);
    for (int k = 0; k < ordered && view.recentCount < room; ++k)
    {
        const int g = order[k];
        HomeRecentView &tile = AddHomeTile(view);
        tile.titleId = lib.games[g].titleId;
        tile.name = ShownName(lib.games[g]);
    }
    for (int s = 0; g_homeView == HOME_VIEW_ALL && g_carouselShow == CAROUSEL_SHOW_ALL && g_shelvesRead &&
                    s < SHELF_COUNT; ++s)
    {
        const Shelf &shelf = g_shelves[s];
        for (int i = 0; i < shelf.count && view.recentCount < room; ++i)
        {
            HomeRecentView &tile = AddHomeTile(view);
            tile.titleId = shelf.coverKeys[i];
            const char *renamed = RenamedTo(shelf.items[i].titleId, shelf.items[i].displayName);
            tile.name = renamed != NULL ? renamed : shelf.items[i].displayName;
            tile.app = true;
        }
    }
    // Nothing: one stand-in tile, in the carousel's own look, so it's never
    // empty. With no games at all, A is the Store and X the library folders;
    // with games the carousel's Show leaves out, A is its options.
    if (view.recentCount == 0)
    {
        HomeRecentView &tile = AddHomeTile(view);
        tile.name = Tr(STR_HOME_NO_TITLES);
        if (lib.count == 0)
        {
            tile.empty = HOME_EMPTY_LIBRARY;
            tile.icon = UI_NAVICON_STORE;
        }
        else
        {
            tile.empty = HOME_EMPTY_FILTER;
            tile.icon = g_carouselShow == CAROUSEL_SHOW_FAVOURITES ? UI_NAVICON_STAR : UI_NAVICON_LIBRARY;
        }
    }

    view.nameDetail = HomeNameDetail(view, lay); // once the row is built
    view.nameDescription = HomeNameDescription(view, lay);
    FillHomeTileViews(view, shell, lib, lay);
    return view;
}

// The disc's buttons, as its state allows - the same on its tile, the disc
// widget and the grid.
static int AddDiscHints(const Shell &shell, UiHint *hints, int hintCount)
{
    switch (DiscTileState(shell))
    {
    case DISC_TILE_READY:
        hintCount = AddHint(hints, hintCount, UI_BUTTON_START, TrW(STR_INSTALL_TO_HARD_DRIVE), TrW(STR_INSTALL));
        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_PLAY), NULL);
        hintCount = AddHint(hints, hintCount, UI_BUTTON_X, TrW(STR_VIEW_GAME), TrW(STR_VIEW));
        break;
    case DISC_TILE_INSTALLED:
        hintCount = AddHint(hints, hintCount, UI_BUTTON_START, TrW(STR_INSTALL_AGAIN), TrW(STR_REINSTALL));
        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_PLAY), NULL);
        hintCount = AddHint(hints, hintCount, UI_BUTTON_X, TrW(STR_VIEW_GAME), TrW(STR_VIEW));
        break;
    case DISC_TILE_INSTALLING:
        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_VIEW_IN_THE_QUEUE), TrW(STR_NAV_QUEUE));
        break;
    case DISC_TILE_UNREADABLE:
        hintCount = AddHint(hints, hintCount, UI_BUTTON_A_SHOWN, TrW(STR_WHY), NULL);
        break;
    default:
        break;
    }
    return hintCount;
}

// Whether Home's focus is on the disc's tile, where Start installs it.
static bool HomeOnDiscTile(const Shell &shell, const Library &lib)
{
    if (shell.homeFocus == HOME_FOCUS_DISC)
        return shell.hasDisc; // the disc widget: Start installs there too
    if (shell.homeFocus != HOME_FOCUS_RECENTS)
        return false;
    const HomePageView home = MakeHomeView(shell, lib);
    return shell.homeSelected >= 0 && shell.homeSelected < home.recentCount && home.recents[shell.homeSelected].disc;
}

static const int *LibraryOrder(const Shell &shell, int *count); // with the library's page, below
static int LibraryDiscItems(const Shell &shell);

// Home's focus on the game played last, wherever the row now has it - when
// the Home view changes, so the carousel starts somewhere you know.
static void FocusLastPlayedOnHome(Shell &shell, const Library &lib)
{
    shell.homeSelected = 0;
    if (g_recentCount <= 0)
        return;
    const HomePageView view = MakeHomeView(shell, lib);
    for (int i = 0; i < view.recentCount; ++i)
    {
        const HomeRecentView &tile = view.recents[i];
        if (!tile.disc && !tile.app && !tile.favourites && tile.titleId == g_recents[0].titleId)
        {
            shell.homeSelected = i;
            return;
        }
    }
}

// The library's tile for a library game, on the page as it's showing - so
// the focus can follow a game the library has just moved.
static int LibraryItemFor(const Shell &shell, int index)
{
    int count = 0;
    const int *order = LibraryOrder(shell, &count);
    if (order == NULL)
        return index + LibraryDiscItems(shell);
    for (int i = 0; i < count; ++i)
    {
        if (order[i] == index)
            return i;
    }
    return 0;
}

// Sorts the library again by the names shown - after a rename - keeping the
// focus on the game that was renamed. The covers are built per position, so
// they go too and are made again from the images the scan kept, which is
// quick: nothing is read from disk.
static void ResortLibrary(Shell &shell, Library &lib, unsigned long titleId, const char *name)
{
    if (lib.count > 1)
        qsort(lib.games, lib.count, sizeof(InstalledGame), CompareGamesByName);
    ReleaseGameListIcons();
    lib.cacheDirty = true;
    g_marksVersion++;
    RefreshGameMarks(lib);
    for (int i = 0; i < lib.count; ++i)
    {
        if (lib.games[i].titleId == titleId && strcmp(lib.games[i].displayName, name) == 0)
        {
            shell.librarySelected = LibraryItemFor(shell, i);
            break;
        }
    }
}

// Which title updates a trainer works with, as words: "no title update",
// "title update 8", or several - "no title update or title update 8".
static void TrainerUpdatesText(const TrainerInfo &info, char *out, size_t outSize)
{
    out[0] = '\0';
    if (info.tuCount == 0)
    {
        _snprintf(out, outSize, "%s", Tr(STR_TRAINER_ANY_UPDATE));
        out[outSize - 1] = '\0';
        return;
    }
    for (int i = 0; i < info.tuCount; ++i)
    {
        char one[64];
        if (info.tus[i] <= 0)
            _snprintf(one, sizeof(one), "%s", Tr(STR_TRAINER_NO_UPDATE));
        else
        {
            char number[16];
            _snprintf(number, sizeof(number), "%ld", info.tus[i]);
            number[sizeof(number) - 1] = '\0';
            TrFormat(one, sizeof(one), STR_TRAINER_UPDATE, number);
        }
        one[sizeof(one) - 1] = '\0';
        if (i == 0)
            _snprintf(out, outSize, "%s", one);
        else
        {
            char sofar[200];
            _snprintf(sofar, sizeof(sofar), "%s", out);
            sofar[sizeof(sofar) - 1] = '\0';
            TrFormat(out, outSize, STR_TRAINER_UPDATES_OR, sofar, one);
        }
        out[outSize - 1] = '\0';
    }
}

// An installed update's number: "Title Update 3"'s 3, as XboxUnity gave it,
// else read off its name ("... Title Update #3"). -1 when neither says.
static long TitleUpdateNumber(const InstalledTitleUpdate &update)
{
    if (update.number != 0)
        return (long)update.number;
    for (const char *at = update.name; *at != '\0'; ++at)
    {
        if (*at == '#' && at[1] >= '0' && at[1] <= '9')
            return atol(at + 1);
    }
    return -1;
}

static bool TrainerTakesUpdate(const TrainerInfo &info, long number)
{
    for (int i = 0; i < info.tuCount; ++i)
        if (info.tus[i] == number || (number == 0 && info.tus[i] < 0))
            return true;
    return false;
}

enum TrainerFixKind
{
    TRAINER_FIX_NONE,    // a problem with nothing here to fix it - Versions can get another
    TRAINER_FIX_OFF,     // turn the update that's on off: the trainer is for the game without
    TRAINER_FIX_ON       // turn on an installed one the trainer works with
};

struct TrainerUpdateFix
{
    bool problem;
    TrainerFixKind kind;
    InstalledTitleUpdate update; // the one to turn off or on
    char label[96];              // the row: "Title update 1 is on"
    WCHAR action[48];            // A: "Turn it off", "Turn on #8"
};

// Whether the title update the game would start with is one this trainer
// works with - and if not, what would make it so. A number that can't be
// told (an update XboxUnity hasn't named) isn't called a problem.
static void CheckTrainerUpdate(unsigned long titleId, const TrainerInfo &info, TrainerUpdateFix *fix)
{
    memset(fix, 0, sizeof(*fix));
    if (info.tuCount == 0)
        return; // any will do

    static InstalledTitleUpdate updates[MAX_TITLE_UPDATES];
    const int count = ListTitleUpdates(titleId, updates, MAX_TITLE_UPDATES);
    int on = -1;
    for (int i = 0; i < count && on < 0; ++i)
        if (updates[i].on)
            on = i;
    const long current = on >= 0 ? TitleUpdateNumber(updates[on]) : 0;
    if (current < 0 || TrainerTakesUpdate(info, current))
        return;

    fix->problem = true;
    if (current > 0)
    {
        char number[16];
        _snprintf(number, sizeof(number), "%ld", current);
        number[sizeof(number) - 1] = '\0';
        TrFormat(fix->label, sizeof(fix->label), STR_TRAINER_UPDATE_IS_ON, number);
    }
    else
        _snprintf(fix->label, sizeof(fix->label), "%s", Tr(STR_TRAINER_NO_UPDATE_IS_ON));
    fix->label[sizeof(fix->label) - 1] = '\0';

    // An installed one it works with, to turn on - else, if it works with
    // the game as it came, turning this one off.
    for (int i = 0; i < count; ++i)
    {
        const long number = TitleUpdateNumber(updates[i]);
        if (i == on || number <= 0 || !TrainerTakesUpdate(info, number))
            continue;
        fix->kind = TRAINER_FIX_ON;
        fix->update = updates[i];
        char text[16], action[48];
        _snprintf(text, sizeof(text), "%ld", number);
        text[sizeof(text) - 1] = '\0';
        TrFormat(action, sizeof(action), STR_TRAINER_TURN_ON_N, text);
        action[sizeof(action) - 1] = '\0';
        Utf8ToWideText(action, fix->action, 48);
        return;
    }
    if (on >= 0 && TrainerTakesUpdate(info, 0))
    {
        fix->kind = TRAINER_FIX_OFF;
        fix->update = updates[on];
        Utf8ToWideText(Tr(STR_TRAINER_TURN_IT_OFF), fix->action, 48);
    }
}

static bool ApplyTrainerUpdateFix(unsigned long titleId, const TrainerUpdateFix &fix)
{
    if (fix.kind == TRAINER_FIX_OFF)
        return TurnOffTitleUpdate(titleId, fix.update);
    if (fix.kind == TRAINER_FIX_ON)
        return TurnOnTitleUpdate(titleId, fix.update);
    return true;
}

// The trainer's cheats, each On or Off: A turns the focused one over, B saves
// and closes. Nothing is on but what's chosen here - or, before anything is,
// what the trainer has on by default (Trainers.h).
static void ChooseTrainerCheats(unsigned long titleId, const char *shownName)
{
    char path[300];
    if (!FindTrainer(titleId, path, sizeof(path)))
        return;
    static TrainerInfo info;
    if (!ReadTrainerInfo(path, &info) || info.cheatCount == 0)
    {
        ShowMessageUI(Tr(STR_TRAINER_UNREADABLE), Tr(STR_TRAINER_UNREADABLE_DETAIL), NULL);
        return;
    }

    unsigned long bits = 0;
    if (!LoadTrainerCheats(titleId, &bits))
    {
        for (int i = 0; i < info.cheatCount; ++i)
            if (info.defaults[i])
                bits |= 1UL << i;
    }
    const unsigned long before = bits;

    char by[160], updates[160], works[200];
    TrFormat(by, sizeof(by), STR_TRAINER_BY, info.name[0] != '\0' ? info.name : shownName,
             info.author[0] != '\0' ? info.author : "?");
    by[sizeof(by) - 1] = '\0';
    TrainerUpdatesText(info, updates, sizeof(updates));
    TrFormat(works, sizeof(works), STR_TRAINER_WORKS_WITH, updates);
    works[sizeof(works) - 1] = '\0';

    const char *labels[MAX_TRAINER_CHEATS + 1];
    const char *notes[MAX_TRAINER_CHEATS + 1];
    const WCHAR *actions[MAX_TRAINER_CHEATS + 1]; // A's word for each row
    int focus = 0;
    HoldDialogBackdrop(); // the card is shown again after each change, in place
    for (;;)
    {
        // The title update the game would start with, against the ones the
        // trainer works with - it stops itself on any other. A row first
        // says so when it's wrong, with the fix on A where there is one.
        TrainerUpdateFix fix;
        CheckTrainerUpdate(titleId, info, &fix);
        char message[600];
        if (fix.problem && fix.kind == TRAINER_FIX_NONE)
            _snprintf(message, sizeof(message), "%s\n%s\n%s", by, works, Tr(STR_TRAINER_NEEDS_OTHER_UPDATE));
        else
            _snprintf(message, sizeof(message), "%s\n%s", by, works);
        message[sizeof(message) - 1] = '\0';

        const int first = (fix.problem && fix.kind != TRAINER_FIX_NONE) ? 1 : 0; // the row before the cheats
        if (first == 1)
        {
            labels[0] = fix.label;
            notes[0] = Tr(STR_TRAINER_WONT_START);
            actions[0] = fix.action;
        }
        for (int i = 0; i < info.cheatCount; ++i)
        {
            const bool on = (bits & (1UL << i)) != 0;
            labels[first + i] = info.cheats[i];
            notes[first + i] = Tr(on ? STR_TRAINER_CHEAT_ON : STR_TRAINER_CHEAT_OFF);
            actions[first + i] = TrW(on ? STR_TURN_OFF : STR_TURN_ON);
        }
        const int picked = ShowAlertToggleListUI(Tr(STR_TRAINER), message, labels, notes, first + info.cheatCount,
                                                 focus, actions, TrW(STR_DONE), Tr(STR_TRAINER_NOTE));
        if (picked < 0)
            break;
        if (picked < first)
        {
            if (!ApplyTrainerUpdateFix(titleId, fix))
                ShowMessageUI(Tr(STR_NOT_SAVED), Tr(STR_TRAINER_UPDATE_NOT_CHANGED), NULL);
            focus = 0; // the row goes; the first cheat takes its place
            continue;
        }
        bits ^= 1UL << (picked - first);
        focus = picked;
    }
    ReleaseDialogBackdrop();

    if (bits == before)
        return;
    g_trainerChoices++;
    if (!SaveTrainerCheats(titleId, bits))
    {
        ShowShellToast(Tr(STR_NOT_SAVED), path, UI_TOAST_ERROR);
        return;
    }
    int on = 0;
    for (int i = 0; i < info.cheatCount; ++i)
        if (bits & (1UL << i))
            on++;
    char count[16], summary[64];
    _snprintf(count, sizeof(count), "%d", on);
    count[sizeof(count) - 1] = '\0';
    if (on > 0)
        TrFormat(summary, sizeof(summary), STR_TRAINER_CHEATS_ON, count);
    else
        _snprintf(summary, sizeof(summary), "%s", Tr(STR_TRAINER_CHEATS_OFF));
    summary[sizeof(summary) - 1] = '\0';
    ShowShellToast(Tr(STR_TRAINER_SAVED), summary, UI_TOAST_SUCCESS);
}

// A trainer from the community pack (Trainers.h), for this game: one to
// confirm, or several to pick from; downloaded, then its cheats to choose.
static void GetPackTrainer(unsigned long titleId, const char *shownName)
{
    static PackTrainer trainers[MAX_PACK_TRAINERS];
    const int count = PackTrainersFor(titleId, trainers, MAX_PACK_TRAINERS);
    if (count == 0)
        return;

    int picked = 0;
    if (count == 1)
    {
        char message[400];
        TrFormat(message, sizeof(message), STR_TRAINER_FROM_PACK, shownName);
        message[sizeof(message) - 1] = '\0';
        // Opening on Download: it's a small file, and nothing is lost by it.
        const char *buttons[2] = { Tr(STR_TRAINER_DOWNLOAD), Tr(STR_BUTTON_CANCEL) };
        if (ShowAlertButtonsUI(Tr(STR_TRAINER_GET), message, Tr(STR_TRAINER_PACK_CREDIT), buttons, 2, 5, 0) != 0)
            return;
    }
    else
    {
        char number[16], message[400];
        _snprintf(number, sizeof(number), "%d", count);
        number[sizeof(number) - 1] = '\0';
        TrFormat(message, sizeof(message), STR_TRAINER_FROM_PACK_SOME, number, shownName);
        message[sizeof(message) - 1] = '\0';
        const char *labels[MAX_PACK_TRAINERS];
        for (int i = 0; i < count; ++i)
            labels[i] = trainers[i].label;
        picked = ShowAlertListExUI(Tr(STR_TRAINER_GET), message, labels, NULL, count, 0, NULL, NULL, false,
                                   Tr(STR_TRAINER_PACK_CREDIT));
        if (picked < 0)
            return;
    }

    ShowWorkingDialog(Tr(STR_TRAINER_DOWNLOADING), trainers[picked].label);
    char path[300];
    const bool downloaded = DownloadPackTrainer(titleId, trainers[picked], path, sizeof(path));
    g_trainerChoices++; // the folder was cleared for it, whatever came of it
    if (!downloaded)
    {
        ShowMessageUI(Tr(STR_TRAINER_DOWNLOAD_FAILED), Tr(STR_TRAINER_DOWNLOAD_FAILED_DETAIL), NULL);
        return;
    }
    ChooseTrainerCheats(titleId, shownName);
}

static void ManageGameStorage(Shell &shell, const Library &lib, const char *gamesPath, unsigned long titleId,
                              const char *name); // with Storage, below

// Y on a library game, on Home or the grid: favourite it, rename it, and
// what its page's buttons do - DLC, title updates, its trainer, Manage - so
// they're a press away wherever the game is.
static void LibraryGameOptions(Shell &shell, Library &lib, int index, const char *gamesPath, TitleUpdateAuth &auth)
{
    if (index < 0 || index >= lib.count)
        return;
    // Copied out: a rename re-sorts the library under the reference.
    const unsigned long titleId = lib.games[index].titleId;
    char name[256];
    _snprintf(name, sizeof(name), "%s", lib.games[index].displayName);
    name[sizeof(name) - 1] = '\0';
    char shown[256];
    _snprintf(shown, sizeof(shown), "%s", ShownName(lib.games[index]));
    shown[sizeof(shown) - 1] = '\0';

    const bool favourite = IsFavourite(titleId, name);
    const bool renamed = RenamedTo(titleId, name) != NULL;

    enum
    {
        OPTION_FAVOURITE,
        OPTION_RENAME,
        OPTION_ORIGINAL_NAME,
        OPTION_DLC,
        OPTION_TITLE_UPDATES,
        OPTION_TRAINER,
        OPTION_GET_TRAINER,
        OPTION_MANAGE
    };
    const char *labels[8];
    int options[8];
    int count = 0;
    labels[count] = Tr(favourite ? STR_REMOVE_FROM_FAVOURITES : STR_ADD_TO_FAVOURITES);
    options[count++] = OPTION_FAVOURITE;
    labels[count] = Tr(STR_RENAME);
    options[count++] = OPTION_RENAME;
    if (renamed)
    {
        labels[count] = Tr(STR_USE_THE_ORIGINAL_NAME);
        options[count++] = OPTION_ORIGINAL_NAME;
    }
    // DLC and title updates as the game's page has them: a 360 or Arcade
    // game's - Original Xbox and indie games had neither.
    const LibraryFilter kind = FilterOfGame(lib.games[index]);
    const bool addOns = (kind == LIBRARY_FILTER_360 || kind == LIBRARY_FILTER_ARCADE);
    if (addOns)
    {
        labels[count] = Tr(STR_DLC);
        options[count++] = OPTION_DLC;
        labels[count] = Tr(STR_TITLE_UPDATES);
        options[count++] = OPTION_TITLE_UPDATES;
    }
    // Its trainer: the one it has, and the community pack's - to get one, or
    // a different one when the pack has a few.
    char trainerPath[300];
    PackTrainer packTrainers[MAX_PACK_TRAINERS];
    const bool fits = TrainersFitGame(titleId, name);
    const bool hasTrainer = fits && FindTrainer(titleId, trainerPath, sizeof(trainerPath));
    const int packCount = fits ? PackTrainersFor(titleId, packTrainers, MAX_PACK_TRAINERS) : 0;
    if (hasTrainer)
    {
        labels[count] = Tr(STR_TRAINER);
        options[count++] = OPTION_TRAINER;
    }
    if (packCount > (hasTrainer ? 1 : 0))
    {
        labels[count] = Tr(hasTrainer ? STR_TRAINER_OTHER : STR_TRAINER_GET);
        options[count++] = OPTION_GET_TRAINER;
    }
    // Last, as on the page: its parts on every drive.
    labels[count] = Tr(STR_STORAGE_MANAGE_SHORT);
    options[count++] = OPTION_MANAGE;

    char message[320] = "";
    if (renamed)
        TrFormat(message, sizeof(message), STR_ORIGINALLY, name);
    message[sizeof(message) - 1] = '\0';

    // Opening on Rename while it's a favourite: A, A shouldn't take it off
    // the list by accident. The page behind is held for the trainer's card
    // too: snapshotted after this one closed, it had this one's dimming in
    // it, and came out darker.
    HoldDialogBackdrop();
    // The trainer's row says when it's set to start, as the game's page does.
    const char *notes[8] = { NULL };
    for (int i = 0; i < count; ++i)
        if (options[i] == OPTION_TRAINER && TrainerOnFor(lib, titleId))
            notes[i] = Tr(STR_TRAINER_CHEAT_ON);
    const int picked = ShowAlertListUI(shown, message, labels, notes, count, favourite ? 1 : 0);
    // The ones that are dialogs of their own open over the same held page.
    if (picked >= 0 && options[picked] == OPTION_TRAINER)
        ChooseTrainerCheats(titleId, shown);
    else if (picked >= 0 && options[picked] == OPTION_GET_TRAINER)
        GetPackTrainer(titleId, shown);
    else if (picked >= 0 && options[picked] == OPTION_DLC)
        ManageDlc(titleId, name, "", auth);
    else if (picked >= 0 && options[picked] == OPTION_TITLE_UPDATES)
        ManageTitleUpdates(titleId, name, "", InstalledMediaId(lib, titleId), auth);
    ReleaseDialogBackdrop();
    if (picked < 0)
        return;

    switch (options[picked])
    {
    case OPTION_FAVOURITE:
    {
        const bool saved = SetFavourite(titleId, name, !favourite);
        g_marksVersion++;
        RefreshGameMarks(lib);
        if (!saved)
            ShowShellToast(Tr(STR_NOT_SAVED), Tr(STR_GAMEMARKS_TXT_COULD_NOT_BE), UI_TOAST_ERROR);
        else
            ShowShellToast(Tr(favourite ? STR_REMOVED_FROM_FAVOURITES : STR_ADDED_TO_FAVOURITES), shown,
                           UI_TOAST_SUCCESS);
        break;
    }
    case OPTION_RENAME:
    {
        WCHAR current[128];
        Utf8ToWideText(shown, current, 128);
        std::string typed;
        if (OpenKeyboardToString(XUSER_INDEX_ANY, &typed, TrW(STR_RENAME), TrW(STR_ONLY_OMNI360_SHOWS_THIS_NAME),
                                 current) != ERROR_SUCCESS)
            return; // cancelled
        if (!SetRename(titleId, name, typed.c_str()))
            ShowShellToast(Tr(STR_NOT_SAVED), Tr(STR_GAMEMARKS_TXT_COULD_NOT_BE), UI_TOAST_ERROR);
        ResortLibrary(shell, lib, titleId, name);
        break;
    }
    case OPTION_ORIGINAL_NAME:
        if (!SetRename(titleId, name, NULL))
            ShowShellToast(Tr(STR_NOT_SAVED), Tr(STR_GAMEMARKS_TXT_COULD_NOT_BE), UI_TOAST_ERROR);
        ResortLibrary(shell, lib, titleId, name);
        break;
    case OPTION_MANAGE:
        // A page over this one; B comes back to it.
        ManageGameStorage(shell, lib, gamesPath, titleId, shown);
        break;
    case OPTION_TRAINER:
    case OPTION_GET_TRAINER:
    case OPTION_DLC:
    case OPTION_TITLE_UPDATES:
        break; // done above, over the held page
    }
}

// The library's page, all of it or the favourites: how many tiles lead the
// games (the disc's, which Favourites doesn't show), how many games follow,
// and which library game a tile is - -1 for the disc's.
static bool LibraryFiltered(const Shell &shell)
{
    return !shell.libraryFavourites && g_filterOfferedCount > 0 && shell.libraryFilter != LIBRARY_FILTER_ALL;
}

// The games the page shows, as library indexes: the favourites, or one
// filter's kind; NULL for every game in the library's own order.
static const int *LibraryOrder(const Shell &shell, int *count)
{
    if (shell.libraryFavourites)
    {
        *count = g_favouriteShown;
        return g_favouriteOrder;
    }
    if (LibraryFiltered(shell))
    {
        *count = g_filterShown;
        return g_filterOrder;
    }
    *count = 0;
    return NULL;
}

// The disc's tile leads All, and nothing else - Favourites, or a kind.
static int LibraryDiscItems(const Shell &shell)
{
    return (shell.hasDisc && !shell.libraryFavourites && !LibraryFiltered(shell)) ? 1 : 0;
}

static int LibraryShownGames(const Shell &shell, const Library &lib)
{
    int count = 0;
    return LibraryOrder(shell, &count) != NULL ? count : lib.count;
}

static int LibraryGameAt(const Shell &shell, const Library &lib, int item)
{
    const int i = item - LibraryDiscItems(shell);
    if (i < 0 || i >= LibraryShownGames(shell, lib))
        return -1;
    int count = 0;
    const int *order = LibraryOrder(shell, &count);
    return order != NULL ? order[i] : i;
}

// Sorts the library into the filters, every frame: which kinds it has - the
// row offers only those - and the chosen kind's games. A chosen kind whose
// last game went goes back to All.
static void UpdateLibraryFilters(Shell &shell, const Library &lib)
{
    int perKind[LIBRARY_FILTER_COUNT] = { 0 };
    g_filterShown = 0;
    for (int i = 0; i < lib.count; ++i)
    {
        const int kind = FilterOfGame(lib.games[i]);
        perKind[kind]++;
        if (kind == shell.libraryFilter)
            g_filterOrder[g_filterShown++] = i;
    }

    int kinds = 0;
    for (int k = LIBRARY_FILTER_ALL + 1; k < LIBRARY_FILTER_COUNT; ++k)
        kinds += perKind[k] > 0 ? 1 : 0;
    g_filterOfferedCount = 0;
    if (kinds >= 2)
    {
        for (int k = 0; k < LIBRARY_FILTER_COUNT; ++k)
        {
            if (k == LIBRARY_FILTER_ALL || perKind[k] > 0)
                g_filterOffered[g_filterOfferedCount++] = k;
        }
    }

    const StringId ids[LIBRARY_FILTER_COUNT] = { STR_FILTER_ALL_GAMES, STR_FILTER_XBOX_360, STR_FILTER_ORIGINAL_XBOX,
                                                 STR_FILTER_ARCADE, STR_FILTER_INDIE_GAMES };
    for (int i = 0; i < g_filterOfferedCount; ++i)
        g_filterLabels[i] = Tr(ids[g_filterOffered[i]]);

    if (shell.libraryFilter != LIBRARY_FILTER_ALL &&
        (g_filterOfferedCount == 0 || perKind[shell.libraryFilter] == 0))
    {
        shell.libraryFilter = LIBRARY_FILTER_ALL;
        shell.libraryOnFilters = false;
        shell.librarySelected = 0;
        shell.libraryScroll = 0;
    }
    if (g_filterOfferedCount == 0 || shell.libraryFavourites)
        shell.libraryOnFilters = false;
}

// Left or right along the row: the next filter offered, the grid starting
// over at the top as its tiles are different ones. False at either end.
static bool StepLibraryFilter(Shell &shell, int step)
{
    int at = 0;
    for (int i = 0; i < g_filterOfferedCount; ++i)
    {
        if (g_filterOffered[i] == shell.libraryFilter)
            at = i;
    }
    const int next = at + step;
    if (next < 0 || next >= g_filterOfferedCount)
        return false;
    shell.libraryFilter = g_filterOffered[next];
    shell.librarySelected = 0;
    shell.libraryScroll = 0;
    return true;
}

static LibraryPageView MakeLibraryView(const Shell &shell, const Library &lib, const char *gamesPath)
{
    LibraryPageView view;
    view.games = lib.games;
    view.count = lib.count;
    view.names = g_shownNames;
    view.order = LibraryOrder(shell, &view.orderCount);
    view.filters = NULL;
    view.filterCount = 0;
    view.filter = 0;
    view.filterFocused = false;
    if (!shell.libraryFavourites && g_filterOfferedCount > 0)
    {
        view.filters = g_filterLabels;
        view.filterCount = g_filterOfferedCount;
        for (int i = 0; i < g_filterOfferedCount; ++i)
        {
            if (g_filterOffered[i] == shell.libraryFilter)
                view.filter = i;
        }
        view.filterFocused = shell.libraryOnFilters && !shell.sidebarFocused;
    }
    view.selected = shell.librarySelected;
    view.scroll = shell.libraryScroll;
    view.gamesPath = gamesPath;
    view.bannerText = NULL; // signing in is asked on the Store, where downloading starts
    view.focused = !shell.sidebarFocused && !view.filterFocused; // the filter row may have it instead
    view.heading = NULL;
    view.emptyTitle = NULL;
    view.emptyHint = NULL;
    view.isApps = false;
    view.coverKeys = NULL;

    view.hasDisc = LibraryDiscItems(shell) > 0;
    view.discTitleId = (shell.disc.state == DISC_READY) ? shell.disc.titleId : 0;
    view.discName = shell.discName;
    view.discProgress = -1.0f;
    view.discTile = DiscTileState(shell);

    // The bar across an installing disc's tile, from its job on the Queue.
    for (int i = 0; i < shell.queueCount; ++i)
    {
        const QueueJobSnapshot &job = shell.queueJobs[i];
        if (job.kind == QUEUE_JOB_DISC_INSTALL && job.state == QUEUE_ACTIVE)
            view.discProgress = job.fraction;
    }

    // Favourites: the starred games alone, without the disc, and its own
    // words when there are none yet.
    if (shell.libraryFavourites)
    {
        view.hasDisc = false;
        view.bannerText = NULL;
        view.heading = Tr(STR_NAV_FAVOURITES);
        view.emptyTitle = Tr(STR_NO_FAVOURITES_YET);
        view.emptyHint = Tr(STR_PRESS_Y_ON_A_GAME_TO);
    }
    return view;
}

// The Apps or Homebrew page, drawn as the library's grid is.
static LibraryPageView MakeShelfView(const Shell &shell, ShelfKind kind)
{
    const char *const headings[SHELF_COUNT] = { Tr(STR_NAV_APPS), Tr(STR_NAV_HOMEBREW), Tr(STR_NAV_EMULATORS) };
    const char *const looking[SHELF_COUNT] = { Tr(STR_LOOKING_FOR_APPS), Tr(STR_LOOKING_FOR_HOMEBREW),
                                               Tr(STR_LOOKING_FOR_EMULATORS) };
    const char *const none[SHELF_COUNT] = { Tr(STR_NO_APPS_FOUND), Tr(STR_NO_HOMEBREW_FOUND), Tr(STR_NO_EMULATORS_FOUND) };
    const Shelf &shelf = g_shelves[kind];

    LibraryPageView view;
    memset(&view, 0, sizeof(view));
    view.games = shelf.items;
    view.count = g_shelvesRead ? shelf.count : 0;
    view.selected = shelf.selected;
    view.scroll = shelf.scroll;
    view.focused = !shell.sidebarFocused;
    view.heading = headings[kind];
    view.isApps = true;
    view.coverKeys = shelf.coverKeys;
    view.gamesPath = shelf.pathCount > 0 ? shelf.pathList : NULL;

    // Renames, as the library shows them: an app is renamed the same way.
    static const char *shown[SHELF_COUNT][MAX_SHELF_ITEMS];
    for (int i = 0; i < shelf.count && i < MAX_SHELF_ITEMS; ++i)
        shown[kind][i] = RenamedTo(shelf.items[i].titleId, shelf.items[i].displayName);
    view.names = shown[kind];

    // Without folders the page isn't in the sidebar, so it's never empty for
    // want of them.
    if (!g_shelvesRead)
    {
        view.emptyTitle = looking[kind];
        view.emptyHint = "";
    }
    else
    {
        view.emptyTitle = none[kind];
        view.emptyHint = Tr(STR_SHELF_EMPTY_HINT);
    }
    return view;
}

// Y on an app, homebrew or emulator: rename it, as a game can be. There's
// no favourite here - Favorites is a page of games.
static void ShelfItemOptions(Shelf &shelf)
{
    if (shelf.selected < 0 || shelf.selected >= shelf.count)
        return;
    const InstalledGame &item = shelf.items[shelf.selected];
    const unsigned long titleId = item.titleId;
    char name[256];
    _snprintf(name, sizeof(name), "%s", item.displayName);
    name[sizeof(name) - 1] = '\0';
    char shown[256];
    _snprintf(shown, sizeof(shown), "%s", ShownName(item));
    shown[sizeof(shown) - 1] = '\0';
    const bool renamed = RenamedTo(titleId, name) != NULL;

    const char *labels[2] = { Tr(STR_RENAME), Tr(STR_USE_THE_ORIGINAL_NAME) };
    char message[320] = "";
    if (renamed)
        TrFormat(message, sizeof(message), STR_ORIGINALLY, name);
    message[sizeof(message) - 1] = '\0';
    const int picked = ShowAlertListUI(shown, message, labels, NULL, renamed ? 2 : 1, 0);
    if (picked < 0)
        return;

    bool saved = true;
    if (picked == 0)
    {
        WCHAR current[128];
        Utf8ToWideText(shown, current, 128);
        std::string typed;
        if (OpenKeyboardToString(XUSER_INDEX_ANY, &typed, TrW(STR_RENAME), TrW(STR_ONLY_OMNI360_SHOWS_THIS_NAME_APP),
                                 current) != ERROR_SUCCESS)
            return; // cancelled
        saved = SetRename(titleId, name, typed.c_str());
    }
    else
        saved = SetRename(titleId, name, NULL);
    if (!saved)
        ShowShellToast(Tr(STR_NOT_SAVED), Tr(STR_GAMEMARKS_TXT_COULD_NOT_BE), UI_TOAST_ERROR);

    // Back in name order, the covers' keys with them, and the focus on it.
    g_marksVersion++;
    if (shelf.count > 1)
        qsort(shelf.items, shelf.count, sizeof(InstalledGame), CompareGamesByName);
    for (int i = 0; i < shelf.count; ++i)
    {
        shelf.coverKeys[i] = HomebrewCoverKey(shelf.items[i].displayName);
        if (shelf.items[i].titleId == titleId && strcmp(shelf.items[i].displayName, name) == 0)
            shelf.selected = i;
    }
}

// A on an app. Returns only if it didn't start, having said so.
static void PlayApp(const InstalledGame &app)
{
    if (!ConfirmLeaving())
        return;
    dprintf("Starting app: %s (%s)\n", app.displayName, app.packagePath);
    RenderLaunchFrame(Tr(STR_STARTING), app.displayName, app.titleId);
    LaunchApp(app.packagePath);
    ShowMessageUI(Tr(STR_COULDNT_START_IT), app.displayName, Tr(STR_THE_CONSOLES_LOADER_REFUSED_IT));
}

// The D-pad and shoulder buttons on a grid of tiles - the library's, or an
// app page's. True when left from the first column means the sidebar.
static bool StepGrid(const UiInput &input, int itemCount, int pageRows, int &sel)
{
    if (itemCount == 0)
        return input.nav == XINPUT_GAMEPAD_DPAD_LEFT;

    const int cols = LibraryGridColumns();

    if (input.nav == XINPUT_GAMEPAD_DPAD_LEFT)
    {
        if (sel % cols == 0)
            return true;
        sel--;
    }
    else if (input.nav == XINPUT_GAMEPAD_DPAD_RIGHT)
    {
        if (sel % cols < cols - 1 && sel + 1 < itemCount)
            sel++;
    }
    else if (input.nav == XINPUT_GAMEPAD_DPAD_UP)
    {
        if (sel >= cols)
            sel -= cols;
    }
    else if (input.nav == XINPUT_GAMEPAD_DPAD_DOWN)
    {
        // Down from a row with nothing under it lands on the last
        // game, rather than doing nothing.
        if (sel + cols < itemCount)
            sel += cols;
        else if (sel / cols < (itemCount - 1) / cols)
            sel = itemCount - 1;
    }

    // Shoulder buttons jump a screenful of rows - the fast way
    // through a large library even with auto-repeat.
    if (input.pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER))
    {
        int jump = pageRows * cols;
        if (input.pressed & XINPUT_GAMEPAD_LEFT_SHOULDER)
            sel -= jump;
        if (input.pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER)
            sel += jump;
        if (sel > itemCount - 1) sel = itemCount - 1;
        if (sel < 0) sel = 0;
    }
    return false;
}

// The disc in the drive, as of this frame. When it changes - in, out, or a
// different one - its name is looked up, whether it's installed is checked,
// and its box art is asked for; the selection moves with the games, so the
// one you were on stays selected as the disc's tile comes and goes.
// A disc's name: the bundled title list's, then the Store's - its 360 and
// Original Xbox lists - then an Original Xbox disc's own, from default.xbe.
// NULL if none has one.
static const char *KnownDiscName(const DiscInfo &disc)
{
    const char *listed = LookupTitleName(disc.titleId);
    if (listed != NULL)
        return listed;
    static StoreGame game;
    if (StoreGameByTitleId(disc.titleId, &game) && game.name != NULL && game.name[0] != '\0')
        return game.name;
    // A compilation disc whose default.xex has 0x8000 set where the Store's
    // ID, from Redump's serial, doesn't - see IsCompilationDisc.
    if (IsCompilationDisc(disc.titleId) && StoreGameByTitleId(disc.titleId ^ 0x8000UL, &game) &&
        game.name != NULL && game.name[0] != '\0')
        return game.name;
    return disc.name[0] != '\0' ? disc.name : NULL;
}

static void UpdateDisc(Shell &shell, const Library &lib, const char *gamesPath)
{
    DiscInfo now;
    GetDiscInfo(&now);

    const bool changed = (now.changeCount != shell.disc.changeCount);
    const bool hadDisc = shell.hasDisc;

    shell.disc = now;
    shell.hasDisc = (now.state == DISC_READY || now.state == DISC_READING || now.state == DISC_UNREADABLE);

    if (changed)
    {
        if (now.state == DISC_READY)
        {
            const char *listed = KnownDiscName(now);
            if (listed != NULL)
                _snprintf(shell.discName, sizeof(shell.discName), "%s", listed);
            else
            {
                char id[12];
                _snprintf(id, sizeof(id), "%08lX", now.titleId);
                id[sizeof(id) - 1] = '\0';
                TrFormat(shell.discName, sizeof(shell.discName), STR_DISC_TITLE_ID, id);
            }
            shell.discInstalled = IsDiscInstalled(gamesPath, now.titleId, now.mediaId);
        }
        else if (now.state == DISC_READING)
        {
            TrFormat(shell.discName, sizeof(shell.discName), STR_READING_THE_DISC);
            shell.discInstalled = false;
        }
        else if (now.state == DISC_UNREADABLE)
        {
            _snprintf(shell.discName, sizeof(shell.discName), "%s", now.reason);
            shell.discInstalled = false;
        }
        shell.discName[sizeof(shell.discName) - 1] = '\0';

        unsigned long coverTitle = (now.state == DISC_READY) ? now.titleId : 0;
        if (coverTitle != g_coverDiscTitleId)
        {
            g_coverDiscTitleId = coverTitle;
            RequestLibraryCovers(lib);
        }
    }

    if (hadDisc != shell.hasDisc)
    {
        if (shell.hasDisc)
            shell.librarySelected++;
        else if (shell.librarySelected > 0)
            shell.librarySelected--;
    }
}

// Installs the disc that's in the drive now, asking first for what it needs:
// whether to replace a copy that's already on the drive, whether there's
// room for it, and the name the dashboard will show. Returns true if one of
// those took over the screen, so input is resynced after.
//
// How many discs the Store's catalog has for a title, in its biggest version:
// 0 if it isn't listed. A disc's own header can undercount - Halo 4's first
// disc says it's the only one, as its second is installed rather than
// swapped in - so the larger of the two is shown.
static unsigned int CatalogDiscCount(unsigned long titleId)
{
    StoreGame game;
    if (!StoreGameByTitleId(titleId, &game))
        return 0;
    unsigned int most = 0;
    for (int v = 0; v < game.versionCount; ++v)
    {
        const StoreRelease *release = StoreReleaseOf(&game, v);
        if (release != NULL && release->discCount > most)
            most = release->discCount;
    }
    return most;
}

// The install, laid out before it starts: which disc of how many, its size
// and format, where it goes and what's left after. A installs, B backs out.
static bool ConfirmDiscPreview(const DiscInfo &disc, const char *name, const char *sizeText, const char *gamesPath,
                               unsigned long long freeSpace)
{
    unsigned int count = disc.discCount;
    const unsigned int listed = disc.original ? 0 : CatalogDiscCount(disc.titleId);
    if (listed > count)
        count = listed;
    const char *format = disc.original || !InstallAsFolderSetting() ? Tr(STR_GAMES_ON_DEMAND)
                                                                     : Tr(STR_FOLDER_DEFAULT_XEX);

    // In three short groups rather than one run of facts: which disc and
    // where it plays, then its size and how it installs, then - smaller,
    // under them - where it goes.
    char which[96] = "";
    if (count > 1 && disc.discNumber >= 1)
    {
        char n1[8], n2[8];
        _snprintf(n1, sizeof(n1), "%u", disc.discNumber);
        _snprintf(n2, sizeof(n2), "%u", count);
        TrFormat(which, sizeof(which), STR_DISC_N_OF, n1, n2);
    }
    // The regions: what the user most wants to know of a disc from
    // somewhere else. Not shown when the header didn't say.
    const unsigned long all = GOD_REGION_NTSC_U | GOD_REGION_NTSC_J | GOD_REGION_PAL;
    if (disc.regions != 0)
    {
        char regions[48] = "";
        if ((disc.regions & all) == all)
            _snprintf(regions, sizeof(regions), "%s", Tr(STR_REGION_FREE));
        else
        {
            if (disc.regions & GOD_REGION_NTSC_U) AppendText(regions, sizeof(regions), "/", "NTSC-U");
            if (disc.regions & GOD_REGION_NTSC_J) AppendText(regions, sizeof(regions), "/", "NTSC-J");
            if (disc.regions & GOD_REGION_PAL)    AppendText(regions, sizeof(regions), "/", "PAL");
        }
        AppendText(which, sizeof(which), STORE_MIDDOT, regions);
    }

    char what[96];
    TrFormat(what, sizeof(what), STR_DISC_PREVIEW_FACTS_ONE, sizeText, format);

    char drive[16];
    DriveLabel(gamesPath, drive, sizeof(drive), gamesPath);
    char left[32] = "";
    FormatBytes(freeSpace > disc.outputSize ? freeSpace - disc.outputSize : 0, left, sizeof(left));
    char where[200];
    TrFormat(where, sizeof(where), STR_DISC_PREVIEW_WHERE, drive, left);

    char message[200];
    if (which[0] != '\0')
        _snprintf(message, sizeof(message), "%s\n%s", which, what);
    else
        _snprintf(message, sizeof(message), "%s", what);
    message[sizeof(message) - 1] = '\0';
    return ShowAlertCoverUI(name, message, where, Tr(STR_INSTALL), Tr(STR_BUTTON_CANCEL), disc.titleId);
}

// START on the disc's tile starts this, and so does Install from disc on the
// game's own page - the two are the same install.
static bool StartDiscInstall(Shell &shell, const char *gamesPath)
{
    const DiscInfo &disc = shell.disc;
    if (disc.state != DISC_READY || disc.installing)
        return false;

    if (shell.discInstalled &&
        !ShowConfirmUI(Tr(STR_INSTALL_AGAIN_2), shell.discName,
                       Tr(STR_INSTALLING_IT_AGAIN_REPLACES_THE), Tr(STR_REINSTALL)))
        return true;

    // A compilation disc says what it installs as, as the Store does.
    const bool compilation = IsCompilationDisc(disc.titleId);
    if (compilation && !ConfirmCompilationInstall())
        return true;

    unsigned long long freeSpace = 0;
    if (DriveFreeSpace(gamesPath, &freeSpace) && freeSpace < disc.outputSize + 4ULL * 1024 * 1024)
    {
        ShowNotEnoughSpace(gamesPath, disc.outputSize, freeSpace);
        return true;
    }

    // A name from a list or the disc is used as it is; without one, the
    // keyboard asks rather than installing it as "Title XXXXXXXX".
    std::string name = shell.discName;
    bool tookScreen = shell.discInstalled || compilation; // the confirms above
    if (KnownDiscName(disc) == NULL)
    {
        tookScreen = true;
        if (!AskDiscName(shell.discName, disc.discNumber, disc.discCount, name))
            return true;
    }

    char sizeText[64] = "";
    FormatBytes(disc.outputSize, sizeText, sizeof(sizeText));

    // What's about to happen, before it starts - unless a reinstall or a
    // compilation's own question has just asked already.
    if (!shell.discInstalled && !compilation)
    {
        tookScreen = true;
        if (!ConfirmDiscPreview(disc, name.c_str(), sizeText, gamesPath, freeSpace))
            return true;
    }

    char detail[160];
    switch (QueueDiscInstall(disc.titleId, disc.mediaId, name.c_str()))
    {
    case DISC_INSTALL_QUEUED:
        _snprintf(detail, sizeof(detail), "%s" "  \xC2\xB7  " "%s, on the Queue page", name.c_str(), sizeText);
        detail[sizeof(detail) - 1] = '\0';
        ShowShellToast(Tr(STR_INSTALLING), detail, UI_TOAST_INFO);
        break;
    case DISC_INSTALL_BUSY:
        ShowShellToast(Tr(STR_ALREADY_INSTALLING), Tr(STR_ONE_DISC_INSTALLS_AT_A), UI_TOAST_INFO);
        break;
    case DISC_INSTALL_NO_DISC:
        ShowShellToast(Tr(STR_COULDNT_INSTALL), Tr(STR_THE_DISC_IN_THE_DRIVE), UI_TOAST_ERROR);
        break;
    default:
        ShowShellToast(Tr(STR_COULDNT_INSTALL), Tr(STR_THE_DISC_WORKER_DIDNT_START), UI_TOAST_ERROR);
        break;
    }
    return tookScreen;
}

// What A, X and START do on the disc's tile. Returns true if it took over
// the screen (the keyboard, a message), so input is resynced after.
static bool DiscTileAction(Shell &shell, const Library &lib, const char *gamesPath, WORD pressed)
{
    const DiscInfo &disc = shell.disc;

    if (disc.state == DISC_UNREADABLE)
    {
        if (pressed & XINPUT_GAMEPAD_A)
        {
            ShowMessageUI(Tr(STR_CANT_INSTALL_THIS_DISC), disc.reason, Tr(STR_ONLY_XBOX_360_GAME_DISCS));
            return true;
        }
        return false;
    }

    if (disc.state != DISC_READY)
        return false;

    if (disc.installing)
    {
        // It's on the Queue page; A goes there.
        if (pressed & XINPUT_GAMEPAD_A)
        {
            shell.page = SHELL_PAGE_QUEUE;
            shell.sidebarFocused = false;
        }
        return false;
    }

    // A plays it, as A does any library game. X is the game's page,
    // installed or not - its details, versions, DLC and updates - and START
    // installs it, or installs it again.
    if (pressed & XINPUT_GAMEPAD_A)
    {
        if ((!disc.original || XboxEmulatorReady(disc.titleId)) && ConfirmLeaving())
        {
            dprintf("Playing the disc: %s (Title ID %08lX)\n", shell.discName, disc.titleId);
            // Recorded like any other game: it shows on Home if the same
            // title is also installed, and drops out if it isn't.
            NoteGamePlayed(disc.titleId, 0);
            RenderLaunchFrame(Tr(STR_STARTING), shell.discName, disc.titleId);
            // Nothing may be reading the drive as the game starts from it.
            StopDiscWorker(3000);
            LaunchDisc(disc.original, IsCompilationDisc(disc.titleId));
            ShowMessageUI(Tr(STR_COULDNT_START_THIS_DISC), shell.discName, Tr(STR_THE_CONSOLES_LOADER_REFUSED_IT));
        }
        return true;
    }

    if (pressed & XINPUT_GAMEPAD_X)
    {
        OpenGameByTitleId(shell, lib, disc.titleId, shell.discName);
        return false;
    }

    if (!(pressed & XINPUT_GAMEPAD_START))
        return false;

    return StartDiscInstall(shell, gamesPath);
}

// One row up or down for an up/down nav, clamped to the list.
static void StepSelection(WORD nav, int count, int &selected)
{
    if (nav == XINPUT_GAMEPAD_DPAD_UP && selected > 0)
        selected--;
    else if (nav == XINPUT_GAMEPAD_DPAD_DOWN && selected < count - 1)
        selected++;
}

// ---------------------------------------------------------------------------
// The queue, from the UI's side
// ---------------------------------------------------------------------------

// Whose cover a job shows. By title ID rather than a row number, so it still
// finds the game after the library is rescanned.
static int LibraryIndexForTitle(const Library &lib, unsigned long titleId)
{
    for (int i = 0; i < lib.count; ++i)
    {
        if (lib.games[i].titleId == titleId)
            return i;
    }
    return -1;
}

// A or X on a Home tile. The disc's tile is the library's, so it goes
// through the same place; a game plays, or opens its page in Your Library.
// True if something took over the screen.
// The shelf and item an app's tile on Home is - by its cover's key, which
// is made from its name. False if it's gone since.
static bool FindHomeApp(const HomeRecentView &tile, int *shelfOut, int *itemOut)
{
    for (int s = 0; tile.app && s < SHELF_COUNT; ++s)
    {
        for (int i = 0; i < g_shelves[s].count; ++i)
        {
            if (g_shelves[s].coverKeys[i] == tile.titleId)
            {
                *shelfOut = s;
                *itemOut = i;
                return true;
            }
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Home's focus, by place
// ---------------------------------------------------------------------------
//
// With tiles anywhere, the D-pad goes to whatever is nearest that way - a
// page button, the games, a tile - as on the Series dashboard.

static bool HomeFocusRect(const Shell &shell, float *x, float *y, float *w, float *h)
{
    if (shell.homeFocus == HOME_FOCUS_NAV)
        return UiHomeNavRect(shell.homeNavFocus, x, y, w, h);
    if (shell.homeFocus == HOME_FOCUS_TILE)
        return UiHomeTileRect(shell.homeTile, x, y, w, h);
    if (shell.homeFocus == HOME_FOCUS_PROFILE)
        return UiHomeProfileRect(x, y, w, h);
    if (shell.homeFocus == HOME_FOCUS_DISC)
        return UiHomeDiscRect(x, y, w, h);
    if (shell.homeFocus == HOME_FOCUS_DOWNLOAD)
        return UiHomeDownloadRect(x, y, w, h);
    if (shell.homeFocus == HOME_FOCUS_STORAGE)
        return UiHomeStorageRect(x, y, w, h);
    return UiHomeGamesRect(x, y, w, h);
}

// Whether Home's games run down the screen in a column - up and down move
// through them, left and right leave them.
static bool HomeGamesDown(const HomePageView &home)
{
    UiCarouselLook look;
    UiGetCarouselLook(&look);
    return look.direction == 1;
}

// Moves focus the D-pad's way to the nearest thing there; false if there's
// nothing that way.
static bool MoveHomeFocus(Shell &shell, const HomePageView &home, WORD nav)
{
    const int dx = nav == XINPUT_GAMEPAD_DPAD_LEFT ? -1 : (nav == XINPUT_GAMEPAD_DPAD_RIGHT ? 1 : 0);
    const int dy = nav == XINPUT_GAMEPAD_DPAD_UP ? -1 : (nav == XINPUT_GAMEPAD_DPAD_DOWN ? 1 : 0);
    if (dx == 0 && dy == 0)
        return false;
    float ax, ay, aw, ah;
    if (!HomeFocusRect(shell, &ax, &ay, &aw, &ah))
        return false;
    const float acx = ax + aw * 0.5f, acy = ay + ah * 0.5f;

    int bestFocus = -1, bestIndex = 0;
    float bestScore = 1e9f;
    // Page buttons, the games, the tiles, the profile, the disc, the downloads, then the storage.
    const int total = HOME_NAV_MAX + 1 + UI_HOME_TILES_MAX + 4;
    for (int k = 0; k < total; ++k)
    {
        int focus, index;
        float x, y, w, h;
        if (k < HOME_NAV_MAX)
        {
            focus = HOME_FOCUS_NAV;
            index = k;
            if (k >= home.navCount || !UiHomePagesShown() || !UiHomeNavRect(k, &x, &y, &w, &h))
                continue;
        }
        else if (k == HOME_NAV_MAX)
        {
            // The games span the screen: only up or down to them, never
            // sideways - left from a tile once landed there, and A played
            // whatever game was focused. A column the other way about: only
            // from the side.
            focus = HOME_FOCUS_RECENTS;
            index = 0;
            if ((HomeGamesDown(home) ? dy != 0 : dx != 0) || home.recentCount == 0 ||
                !UiHomeGamesRect(&x, &y, &w, &h))
                continue;
        }
        else if (k < total - 4)
        {
            focus = HOME_FOCUS_TILE;
            index = k - HOME_NAV_MAX - 1;
            if (!UiHomeTileRect(index, &x, &y, &w, &h))
                continue;
        }
        else if (k == total - 4)
        {
            focus = HOME_FOCUS_PROFILE;
            index = 0;
            if (!UiHomeProfileRect(&x, &y, &w, &h))
                continue;
        }
        else if (k == total - 3)
        {
            focus = HOME_FOCUS_DISC;
            index = 0;
            if (!UiHomeDiscRect(&x, &y, &w, &h))
                continue;
        }
        else if (k == total - 2)
        {
            focus = HOME_FOCUS_DOWNLOAD;
            index = 0;
            if (!UiHomeDownloadRect(&x, &y, &w, &h))
                continue;
        }
        else
        {
            focus = HOME_FOCUS_STORAGE;
            index = 0;
            if (!UiHomeStorageRect(&x, &y, &w, &h))
                continue;
        }
        if (focus == shell.homeFocus &&
            (focus == HOME_FOCUS_RECENTS || focus == HOME_FOCUS_PROFILE || focus == HOME_FOCUS_DISC ||
             focus == HOME_FOCUS_DOWNLOAD || focus == HOME_FOCUS_STORAGE ||
             (focus == HOME_FOCUS_NAV ? index == shell.homeNavFocus : index == shell.homeTile)))
            continue;
        const float cx = x + w * 0.5f, cy = y + h * 0.5f;
        // Its near edge past ours that way, and how far off to the side.
        float along, gap, off;
        if (dx != 0)
        {
            if ((cx - acx) * dx <= 0.0f)
                continue;
            along = dx > 0 ? x - (ax + aw) : ax - (x + w);
            gap = y > ay + ah ? y - (ay + ah) : (ay > y + h ? ay - (y + h) : 0.0f);
            off = fabsf(cy - acy);
            if (gap > 0.0f)
                continue; // sideways only to what's level with it - not up to the page buttons
        }
        else
        {
            if ((cy - acy) * dy <= 0.0f)
                continue;
            along = dy > 0 ? y - (ay + ah) : ay - (y + h);
            gap = x > ax + aw ? x - (ax + aw) : (ax > x + w ? ax - (x + w) : 0.0f);
            off = fabsf(cx - acx);
        }
        const float score = (along > 0.0f ? along : 0.0f) + gap * 2.0f + off * 0.05f;
        if (score < bestScore)
        {
            bestScore = score;
            bestFocus = focus;
            bestIndex = index;
        }
    }
    if (bestFocus < 0)
        return false;
    shell.homeFocus = bestFocus;
    if (bestFocus == HOME_FOCUS_NAV)
        shell.homeNavFocus = bestIndex;
    else if (bestFocus == HOME_FOCUS_TILE)
        shell.homeTile = bestIndex;
    return true;
}

static void PickTheme();
static void RunWallpaperPicker();
static bool HomeTileAction(Shell &shell, const Library &lib, const char *gamesPath, WORD pressed,
                           const HomeRecentView &tile);

// An icon tile's action: a page, Edit Home, the themes or the wallpapers.
// A tile's Turn off or Restart, once confirmed: the main loop leaves as the
// Exit menu's would.
static bool g_tileExitAsked = false;

static void RunTileAction(Shell &shell, const Library &lib, const char *gamesPath, int action, int tile)
{
    static const ShellPage kPages[TILE_GO_COUNT] = { SHELL_PAGE_HOME,      SHELL_PAGE_LIBRARY, SHELL_PAGE_FAVOURITES,
                                                     SHELL_PAGE_APPS,      SHELL_PAGE_HOMEBREW, SHELL_PAGE_EMULATORS,
                                                     SHELL_PAGE_STORE,     SHELL_PAGE_QUEUE,    SHELL_PAGE_SETTINGS,
                                                     SHELL_PAGE_STORAGE,   SHELL_PAGE_HOME,     SHELL_PAGE_HOME };
    switch (action)
    {
    case TILE_GO_EDIT_HOME:
        OpenHomeEdit();
        return;
    case TILE_GO_THEMES:
        PickTheme();
        ResyncUiInput();
        return;
    case TILE_GO_WALLPAPERS:
        RunWallpaperPicker();
        ResyncUiInput();
        return;
    case TILE_GO_TRAY:
        ToggleDiscTray();
        return;
    case TILE_GO_SYSTEM:
        OpenSystemPopup(shell);
        return;
    case TILE_GO_SIGN_IN:
    {
        const DWORD r = XShowSigninUI(1, XSSUI_FLAGS_ALLOW_SIGNOUT);
        if (r != ERROR_SUCCESS)
            dprintf("[profile] sign-in UI: %08lX\n", (unsigned long)r);
        return;
    }
    case TILE_GO_RESTART:
    case TILE_GO_TURN_OFF:
    {
        // Asked first, as the Exit menu's rows are - a slip shouldn't
        // power the console off.
        const bool off = action == TILE_GO_TURN_OFF;
        const int pending = PendingDownloadCount() + PendingDiscJobCount() + PendingGameJobCount() + PendingFileJobCount();
        char message[96] = "";
        if (pending > 0)
            TrCount(message, sizeof(message), STR_JOBS_PENDING_ONE, STR_JOBS_PENDING, pending);
        message[sizeof(message) - 1] = '\0';
        const char *rows[1] = { Tr(off ? STR_EXIT_TURN_OFF : STR_EXIT_RESTART) };
        const int answer = ShowAlertListExUI(rows[0], message, rows, NULL, 1, 0, NULL, NULL, false,
                                             pending > 0 ? Tr(STR_LEAVING_STOPS_THEM_FILES_THAT) : NULL);
        ResyncUiInput();
        if (answer == 0)
        {
            g_exitAction = off ? EXIT_TURN_OFF : EXIT_RESTART;
            g_tileExitAsked = true;
        }
        return;
    }
    case TILE_GO_STORAGE:
        // Measured on the way in, as from Settings; B comes back to Home.
        shell.homeReturnTile = tile;
        EnterStoragePage(shell, lib, gamesPath, SHELL_PAGE_HOME, false);
        return;
    default:
        if (action > 0 && action < TILE_GO_COUNT && kPages[action] != SHELL_PAGE_HOME)
        {
            shell.homeReturnTile = tile;
            EnterPage(shell, kPages[action], false);
        }
        return;
    }
}

// A, X or START on the focused tile.
static bool HomeTileWidgetAction(Shell &shell, const Library &lib, const char *gamesPath, WORD pressed,
                                 const HomePageView &home)
{
    UiHomeLayout lay;
    UiGetHomeLayout(&lay);
    const int t = shell.homeTile;
    if (t < 0 || t >= UI_HOME_TILES_MAX || !lay.tiles[t].used)
        return false;
    const UiHomeTile &tile = lay.tiles[t];
    if (tile.kind == UI_TILE_KIND_PICTURE)
        return false; // something to look at
    if (tile.kind == UI_TILE_KIND_ACTION)
    {
        if (!(pressed & XINPUT_GAMEPAD_A))
            return false;
        RunTileAction(shell, lib, gamesPath, tile.action, t);
        return true;
    }
    if (tile.kind == UI_TILE_KIND_FAVOURITES)
    {
        if (!(pressed & XINPUT_GAMEPAD_A))
            return false;
        shell.homeReturnTile = t;
        EnterPage(shell, SHELL_PAGE_FAVOURITES, false);
        return true;
    }
    if (home.tiles[t].titleId == 0)
        return false;
    shell.homeReturnTile = t;
    return HomeTileAction(shell, lib, gamesPath, pressed, home.tiles[t]);
}

static bool HomeTileAction(Shell &shell, const Library &lib, const char *gamesPath, WORD pressed,
                           const HomeRecentView &tile)
{
    if (tile.app)
    {
        int s = 0, i = 0;
        if ((pressed & XINPUT_GAMEPAD_A) && FindHomeApp(tile, &s, &i))
        {
            PlayApp(g_shelves[s].items[i]);
            return true; // it said why if it's still here
        }
        return false;
    }

    if (tile.disc)
    {
        // The game's page is drawn by Games and by the Store, not by Home -
        // OpenGameByTitleId goes by whichever page is showing, so opened
        // from here it set a flag nothing on Home reads, and X appeared to
        // do nothing at all. Move to Games first, as X on a library game
        // does, but only in the two states DiscTileAction opens a page from:
        // in the others X does nothing, and moving for it would be a jump
        // to nowhere.
        const LibraryDiscTile state = DiscTileState(shell);
        if ((pressed & XINPUT_GAMEPAD_X) && (state == DISC_TILE_READY || state == DISC_TILE_INSTALLED))
        {
            shell.page = SHELL_PAGE_LIBRARY;
            shell.libraryFavourites = false; // librarySelected below is the whole library's
            shell.sidebarFocused = false;
            shell.librarySelected = 0; // the disc is the library's first tile
            shell.gameFromHome = true;
        }
        return DiscTileAction(shell, lib, gamesPath, pressed);
    }

    const int index = LibraryIndexForTitle(lib, tile.titleId);
    if (index < 0)
        return false; // uninstalled since the page was built

    if (pressed & XINPUT_GAMEPAD_A)
    {
        PlayLibraryGame(lib.games[index]);
        return true; // it said why if it's still here
    }

    if (pressed & XINPUT_GAMEPAD_X)
    {
        // On the library's page, so B comes back to the grid rather than to
        // the Store - OpenGameByTitleId goes by whichever page is showing.
        shell.page = SHELL_PAGE_LIBRARY;
        shell.libraryFavourites = false;
        shell.sidebarFocused = false;
        shell.librarySelected = index + (shell.hasDisc ? 1 : 0);
        shell.gameFromHome = true;
        OpenGameByTitleId(shell, lib, tile.titleId, lib.games[index].displayName);
    }

    return false;
}

static QueueRowTone ToneForOutcome(QueueOutcome outcome)
{
    switch (outcome)
    {
    case QUEUE_OUTCOME_INSTALLED:
    case QUEUE_OUTCOME_ALREADY_INSTALLED:
        return QUEUE_ROW_DONE;
    case QUEUE_OUTCOME_CANCELLED:
        return QUEUE_ROW_WAITING; // dim - it simply isn't happening
    default:
        return QUEUE_ROW_FAILED;
    }
}

// "12.4 MB of 48.0 MB   1.2 MB/s   3:21 left", or as much of it as is known.
// Fixed format specifiers and explicit termination throughout: this
// toolchain's _snprintf doesn't terminate on truncation, and its
// dynamic-precision specifier has crashed this project before.
static void FormatTransferNumbers(const QueueJobSnapshot &job, char *out, size_t outSize)
{
    out[0] = '\0';
    if (job.bytesDone == 0 && job.bytesTotal == 0)
        return;

    char done[64] = "", speed[64] = "";
    FormatBytes(job.bytesDone, done, sizeof(done));
    FormatBytes(job.bytesPerSec, speed, sizeof(speed));

    if (job.bytesTotal > 0)
    {
        char total[64] = "";
        FormatBytes(job.bytesTotal, total, sizeof(total));

        // Hours once there are any: a slow line can leave four of them, and
        // "222:15 left" is a number nobody can place at a glance, where
        // "3:42:15 left" reads as a time. Cast down to int before
        // formatting - small by definition, and it avoids relying on %llu
        // width handling here.
        const int hoursLeft = (int)(job.secondsLeft / 3600);
        const int minutesLeft = (int)((job.secondsLeft / 60) % 60);
        const int secsLeft = (int)(job.secondsLeft % 60);

        char left[32];
        if (hoursLeft > 0)
            _snprintf(left, sizeof(left), "%d:%02d:%02d", hoursLeft, minutesLeft, secsLeft);
        else
            _snprintf(left, sizeof(left), "%d:%02d", minutesLeft, secsLeft);
        left[sizeof(left) - 1] = '\0';

        TrFormat(out, outSize, STR_TRANSFER_NUMBERS, done, total, speed, left);
    }
    else
    {
        // No size to go on - say what's known rather than implying a
        // percentage there isn't.
        _snprintf(out, outSize, "%s   %s/s", done, speed);
    }
    out[outSize - 1] = '\0';
}

// A job that finished by putting the game on the console. These go to the
// row across the top of the page; everything else that finished - a
// failure, a stopped install - keeps its card, because what it has to say
// is the reason it's still listed at all.
static bool JobInstalled(const QueueJobSnapshot &job)
{
    return job.state == QUEUE_FINISHED &&
           (job.outcome == QUEUE_OUTCOME_INSTALLED || job.outcome == QUEUE_OUTCOME_ALREADY_INSTALLED);
}

// An indie game's download: the key of its own cover (they're found by
// name - see IndieCoverKey); 0 for anything else.
static unsigned long IndieJobCoverKey(const QueueJobSnapshot &job)
{
    if (job.kind != QUEUE_JOB_DLC_PACK)
        return 0;
    const XblaGame *game = ArcadeGameByRar(job.title);
    return (game != NULL && ArcadeSetOf(game) == ARCADE_XBLIG) ? IndieCoverKey(game->name) : 0;
}

// Puts a job at the front of the row, if it isn't already in it. Already
// there means it was noted on an earlier frame, and where it sits then is
// where it belongs - the row is in the order jobs finished.
static void NoteQueueRecent(Shell &shell, const QueueJobSnapshot &job)
{
    for (int i = 0; i < shell.queueRecentCount; ++i)
    {
        if (shell.queueRecents[i].id == job.id)
            return;
    }

    if (shell.queueRecentCount >= MAX_QUEUE_ROWS)
        shell.queueRecentCount = MAX_QUEUE_ROWS - 1; // the oldest falls off the end
    for (int i = shell.queueRecentCount; i > 0; --i)
        shell.queueRecents[i] = shell.queueRecents[i - 1];

    QueueRecent &r = shell.queueRecents[0];
    r.id = job.id;
    r.titleId = job.titleId;
    r.coverKey = IndieJobCoverKey(job);
    // DLC and updates say so first, so a game's box art over one doesn't
    // read as the game itself having installed (and survives the tile
    // shortening the name).
    const char *who = job.gameName[0] != '\0' ? job.gameName : job.title;
    if (job.kind == QUEUE_JOB_DLC_PACK && ArcadeGameByRar(job.title) == NULL) // an arcade or indie game is a game
        TrFormat(r.name, sizeof(r.name), STR_QUEUE_RECENT_DLC, who);
    else if (job.kind == QUEUE_JOB_TITLE_UPDATE)
        TrFormat(r.name, sizeof(r.name), STR_QUEUE_RECENT_UPDATE, who);
    else
        _snprintf(r.name, sizeof(r.name), "%s", who);
    r.name[sizeof(r.name) - 1] = '\0';
    shell.queueRecentCount++;

    // The row grew under the focus; keep it on the same tile.
    if (shell.queueRecentCount > 1)
        shell.queueRecentFocus++;
}

// Brings the row in line with the queue: anything newly installed joins it,
// and anything no longer in the queue - removed by X, here or on a card -
// leaves it.
static void UpdateQueueRecents(Shell &shell, const QueueJobSnapshot *disc, int discCount,
                               const QueueJobSnapshot *game, int gameCount, const QueueJobSnapshot *dl,
                               int dlCount)
{
    const QueueJobSnapshot *lists[3] = { disc, game, dl };
    const int counts[3] = { discCount, gameCount, dlCount };

    int live[MAX_QUEUE_ROWS];
    int liveCount = 0;
    for (int l = 0; l < 3; ++l)
    {
        for (int i = 0; i < counts[l] && liveCount < MAX_QUEUE_ROWS; ++i)
        {
            if (JobInstalled(lists[l][i]))
                live[liveCount++] = lists[l][i].id;
        }
    }

    int kept = 0;
    for (int i = 0; i < shell.queueRecentCount; ++i)
    {
        bool stillThere = false;
        for (int j = 0; j < liveCount && !stillThere; ++j)
            stillThere = (live[j] == shell.queueRecents[i].id);
        if (stillThere)
            shell.queueRecents[kept++] = shell.queueRecents[i];
        else if (i < shell.queueRecentFocus)
            shell.queueRecentFocus--; // a tile before the focus went; it didn't move
    }
    shell.queueRecentCount = kept;

    for (int l = 0; l < 3; ++l)
    {
        for (int i = 0; i < counts[l]; ++i)
        {
            if (JobInstalled(lists[l][i]))
                NoteQueueRecent(shell, lists[l][i]);
        }
    }

    if (shell.queueRecentFocus > shell.queueRecentCount - 1)
        shell.queueRecentFocus = shell.queueRecentCount - 1;
    if (shell.queueRecentFocus < 0)
        shell.queueRecentFocus = 0;
}

// Copies the queue out and turns it into rows for the Queue page: a disc
// install and game installs still to do first, then the downloads as the
// download queue orders them, then whatever finished without installing.
// What installed goes to the row above them instead - see queueRecents.
static void SnapshotQueue(Shell &shell, const Library &lib)
{
    static QueueJobSnapshot discJobs[MAX_DISC_JOBS];
    static QueueJobSnapshot gameJobs[MAX_GAME_JOBS];
    static QueueJobSnapshot dlJobs[MAX_QUEUE_JOBS];
    static QueueJobSnapshot fileJobs[MAX_QUEUE_ROWS];
    const int discCount = SnapshotDiscJobs(discJobs, MAX_DISC_JOBS);
    const int gameCount = SnapshotGameJobs(gameJobs, MAX_GAME_JOBS);
    const int dlCount = SnapshotDownloadQueue(dlJobs, MAX_QUEUE_JOBS);
    const int fileCount = SnapshotFileJobs(fileJobs, MAX_QUEUE_ROWS);

    int n = 0;
    for (int i = 0; i < discCount; ++i)
    {
        if (discJobs[i].state != QUEUE_FINISHED)
            shell.queueJobs[n++] = discJobs[i];
    }
    for (int i = 0; i < gameCount; ++i)
    {
        if (gameJobs[i].state != QUEUE_FINISHED)
            shell.queueJobs[n++] = gameJobs[i];
    }
    for (int i = 0; i < dlCount && n < MAX_QUEUE_ROWS; ++i)
    {
        if (!JobInstalled(dlJobs[i]))
            shell.queueJobs[n++] = dlJobs[i];
    }
    // The file manager's copies and moves, still to do. Finished ones stay
    // in the list rather than the row of installs: they aren't games.
    for (int i = 0; i < fileCount && n < MAX_QUEUE_ROWS; ++i)
    {
        if (fileJobs[i].state != QUEUE_FINISHED)
            shell.queueJobs[n++] = fileJobs[i];
    }
    for (int i = 0; i < gameCount && n < MAX_QUEUE_ROWS; ++i)
    {
        if (gameJobs[i].state == QUEUE_FINISHED && !JobInstalled(gameJobs[i]))
            shell.queueJobs[n++] = gameJobs[i];
    }
    for (int i = 0; i < discCount && n < MAX_QUEUE_ROWS; ++i)
    {
        if (discJobs[i].state == QUEUE_FINISHED && !JobInstalled(discJobs[i]))
            shell.queueJobs[n++] = discJobs[i];
    }
    for (int i = 0; i < fileCount && n < MAX_QUEUE_ROWS; ++i)
    {
        if (fileJobs[i].state == QUEUE_FINISHED)
            shell.queueJobs[n++] = fileJobs[i];
    }
    shell.queueCount = n;

    UpdateQueueRecents(shell, discJobs, discCount, gameJobs, gameCount, dlJobs, dlCount);
    for (int i = 0; i < shell.queueRecentCount; ++i)
    {
        shell.queueRecentRows[i].name = shell.queueRecents[i].name;
        shell.queueRecentRows[i].titleId = shell.queueRecents[i].titleId;
        shell.queueRecentRows[i].coverKey = shell.queueRecents[i].coverKey;
        shell.queueRecentRows[i].libraryIndex = LibraryIndexForTitle(lib, shell.queueRecents[i].titleId);
    }

    // Focus can't stay where there's nothing: on an empty row it goes back
    // to the cards, and with no cards left it has nowhere else to be.
    if (shell.queueRecentCount == 0)
        shell.queueOnRecents = false;
    else if (shell.queueCount == 0)
        shell.queueOnRecents = true;

    // Follow the selected job to wherever it now sits.
    for (int i = 0; i < shell.queueCount; ++i)
    {
        if (shell.queueJobs[i].id == shell.queueSelectedId)
        {
            shell.queueSelected = i;
            break;
        }
    }
    if (shell.queueSelected > shell.queueCount - 1) shell.queueSelected = shell.queueCount - 1;
    if (shell.queueSelected < 0) shell.queueSelected = 0;
    shell.queueSelectedId = (shell.queueCount > 0) ? shell.queueJobs[shell.queueSelected].id : 0;

    for (int i = 0; i < shell.queueCount; ++i)
    {
        const QueueJobSnapshot &job = shell.queueJobs[i];
        QueueRowView &row = shell.queueRows[i];
        char *status = shell.queueStatus[i];
        char *numbers = shell.queueNumbers[i];
        const size_t statusSize = sizeof(shell.queueStatus[i]);

        // An arcade or indie game is a pack too - its RAR - but reads as the
        // game; a DLC pack's file name is tidied as Find more online does.
        static char tidy[MAX_QUEUE_ROWS][MAX_PATH];
        row.coverKey = IndieJobCoverKey(job);
        if (job.kind == QUEUE_JOB_DLC_PACK && ArcadeGameByRar(job.title) != NULL)
        {
            row.title = job.gameName;
            row.gameName = NULL;
        }
        else
        {
            row.title = job.title;
            if (job.kind == QUEUE_JOB_DLC_PACK)
            {
                DlcPackDisplayName(job.title, tidy[i], sizeof(tidy[i]));
                row.title = tidy[i];
            }
            row.gameName = job.gameName;
        }
        row.status = status;
        row.numbers = NULL;
        row.libraryIndex = LibraryIndexForTitle(lib, job.titleId);
        row.titleId = job.titleId;
        row.step = 0;
        row.stepCount = 0;
        row.stepFraction = -1.0f;
        numbers[0] = '\0';

        row.viaPc = false;
        if (job.state == QUEUE_WAITING)
        {
            // Fetched ahead on the PC: how far, so it's plain it'll be quick.
            if (job.pcKnown && job.pcPercent >= 100)
                TrFormat(status, statusSize, STR_WAITING_READY_ON_PC);
            else if (job.pcKnown)
                TrFormat(status, statusSize, STR_WAITING_ON_PC, TrNum(job.pcPercent));
            else
                TrFormat(status, statusSize, STR_WAITING);
            row.tone = QUEUE_ROW_WAITING;
            row.showBar = true;
            row.fraction = -1.0f;
        }
        else if (job.state == QUEUE_PAUSED)
        {
            // Dimmed like a waiting job, since that is what it is - one that
            // won't be picked up until it's told to.
            TrFormat(status, statusSize, STR_PAUSED);
            row.tone = QUEUE_ROW_WAITING;
            row.showBar = true;
            row.fraction = job.fraction; // how far it got, so pausing doesn't look like losing it
        }
        else if (job.state == QUEUE_ACTIVE)
        {
            const char *phase = job.phase[0] != '\0' ? job.phase : Tr(STR_STARTING);
            // What it's doing and how far into that - the bar's segments
            // already show which step it's on, so no "Step 2 of 2".
            if (job.stepCount > 1 && job.stepFraction >= 0.0f)
                TrFormat(status, statusSize, STR_PHASE_PCT, phase,
                         TrNum((int)((job.stepFraction > 1.0f ? 1.0f : job.stepFraction) * 100.0f)));
            else
                _snprintf(status, statusSize, "%s", phase);
            FormatTransferNumbers(job, numbers, sizeof(shell.queueNumbers[i]));
            row.numbers = numbers;
            row.viaPc = job.viaPc;
            row.tone = QUEUE_ROW_ACTIVE;
            row.showBar = true;
            row.fraction = job.fraction;
            row.step = job.step;
            row.stepCount = job.stepCount > 4 ? 4 : job.stepCount;
            row.stepFraction = job.stepFraction;

            // The segments' widths, by how long each step usually takes - a
            // game's install can take as long as its download. The same as each step's share of
            // the percentage (kGameStepShares, kPackStepShares), so the two
            // agree.
            static const float kGameWidths[3] = { 0.05f, 0.55f, 0.40f };
            static const float kPackWidths[2] = { 0.10f, 0.90f };
            const float *widths = (job.kind == QUEUE_JOB_GAME_INSTALL && row.stepCount == 3) ? kGameWidths
                                  : (row.stepCount == 2)                                  ? kPackWidths
                                                                                          : NULL;
            for (int s = 0; s < row.stepCount; ++s)
                row.stepWidths[s] = widths != NULL ? widths[s] : 1.0f / row.stepCount;
        }
        else
        {
            if (job.resultDetail[0] != '\0')
                _snprintf(status, statusSize, "%s   -   %s", job.resultText, job.resultDetail);
            else
                _snprintf(status, statusSize, "%s", job.resultText);
            row.tone = ToneForOutcome(job.outcome);
            row.showBar = false;
            row.fraction = -1.0f;
        }
        status[statusSize - 1] = '\0';
    }
}

// Notices the update check finishing: the Settings row says so, and a newer
// version gets one popup a session.
static void PollUpdateCheck(Shell &shell)
{
    static unsigned long seen = 0;
    static bool announced = false;
    static bool firstAnswer = true;
    unsigned long changes = 0;
    static UpdateInfo info; // too big for the stack beside what calls this
    const UpdateState state = GetUpdateState(&info, &changes);
    if (changes == seen)
        return;
    seen = changes;
    // Just the Settings row - a whole refresh walks every game's folders
    // again, which froze the library for most of a second.
    shell.settingsStale = true;

    // "Install automatically": only the check at start's answer, so a
    // "Check now" later never restarts the app from under someone. And not
    // while the Queue has something to finish, as for the Update button.
    const bool answered = (state == UPDATE_CURRENT || state == UPDATE_AVAILABLE || state == UPDATE_FAILED);
    const bool atStart = answered && firstAnswer;
    if (answered)
        firstAnswer = false;
    if (state == UPDATE_AVAILABLE && atStart && UpdateChecksOn() && AutoUpdateOn() && UpdateInstallable(info))
    {
        if (!AnythingQueued())
        {
            announced = true;
            dprintf("[update] %s found at start: installing it by itself\n", info.version);
            InstallUpdateAndRestart(info, true);
            ResyncUiInput();
            shell.stale = true;
            return; // still here: it didn't work, and a popup said so
        }
        dprintf("[update] %s found at start, but the Queue is busy: not installing it by itself\n", info.version);
    }

    if (state == UPDATE_AVAILABLE && !announced)
    {
        announced = true;
        char title[64];
        TrFormat(title, sizeof(title), STR_OMNI360_AVAILABLE, info.version);
        title[sizeof(title) - 1] = '\0';
        ShowShellToast(title, Tr(STR_SEE_SETTINGS_FOR_WHATS_NEW), UI_TOAST_INFO);
    }
}

// Night mode's screen - see NightMode.h.
//
// Drawn when the minute changes or the countdown ticks, not sixty times a
// second. Six hours of frames for a clock is the console's time spent on
// nothing, and the downloads are what it should be spending it on. force is
// the moment it is armed, when there is nothing on screen yet.
static void DrawNightFrame(int secondsLeft, bool force)
{
    static int lastMinute = -1;
    static int lastSeconds = -1;

    SYSTEMTIME now;
    GetLocalTime(&now);

    if (!force && (int)now.wMinute == lastMinute && secondsLeft == lastSeconds)
        return;

    lastMinute = (int)now.wMinute;
    lastSeconds = secondsLeft;

    char clock[24];
    FormatClock(clock, sizeof(clock), now);

    char countdown[96];
    const char *line;
    if (secondsLeft > 0)
    {
        TrCount(countdown, sizeof(countdown), STR_NIGHT_COUNTDOWN_ONE, STR_NIGHT_COUNTDOWN, secondsLeft);
        countdown[sizeof(countdown) - 1] = '\0';
        line = countdown;
    }
    else
    {
        // No count of what is left, on purpose. Three queues feed this
        // screen and it only redraws when the minute changes, so a number
        // here would be vague about what it was counting and usually out
        // of date by the time anyone read it. The one thing worth saying
        // at one in the morning is that the console sees itself out.
        line = Tr(STR_NIGHT_WAITING);
    }

    RenderNightFrame(clock, line);
}

// Drains the jobs that finished since the last frame. Each one may have
// changed what's on disk - the installed markers, the free space - so they're
// refreshed; the ones worth hearing about get a popup.
// A folder game from the Store lands in <drive>:\Games (FolderGamesRoot),
// which the library only looks in if settings.txt lists it - so once there's
// one there, it's added as a games folder, unless it's listed as anything
// already.
static void EnsureFolderGamesScanned()
{
    char gamesPath[MAX_TEXT_LENGTH];
    GetGamesPath(gamesPath, sizeof(gamesPath));
    char root[64];
    FolderGamesRoot(gamesPath, root, sizeof(root));
    if (!FolderExists(root) || FolderScannedFor(root, FOLDER_GAMES) ||
        g_moreGamesPathCount >= MAX_MORE_GAMES_PATHS)
        return;
    const FolderEdit edit = { NULL, root, FOLDER_GAME_DEPTH, NULL, 0 };
    if (WriteFolderKind(FOLDER_GAMES, gamesPath, edit))
    {
        ReadMoreGamesPaths();
        dprintf("[store] %s added to the library's folders\n", root);
    }
}

static void HandleFinishedDownloads(Shell &shell, bool &haveAuth)
{
    QueueJobSnapshot job;

    // A copy, move or delete: the file manager's folders are listed again,
    // and the Storage page measures again when it's next shown.
    while (TakeFinishedFileJob(&job))
    {
        shell.stale = true;
        shell.filesStale = true;
        if (!job.notify)
            continue;
        char message[192];
        if (job.resultDetail[0] != '\0')
            _snprintf(message, sizeof(message), "%s   -   %s", job.gameName, job.resultDetail);
        else
            _snprintf(message, sizeof(message), "%s", job.gameName);
        message[sizeof(message) - 1] = '\0';
        ShowShellToast(job.resultText, message,
                       job.outcome == QUEUE_OUTCOME_INSTALLED ? UI_TOAST_SUCCESS : UI_TOAST_ERROR);
    }

    // A disc or game install: the game is new in the library, or it isn't.
    while (TakeFinishedDiscJob(&job) || TakeFinishedGameJob(&job))
    {
        shell.stale = true;
        if (job.outcome == QUEUE_OUTCOME_INSTALLED)
        {
            shell.rescanLibrary = true;
            if (IsGameJobId(job.id))
                EnsureFolderGamesScanned();
        }

        if (!job.notify)
            continue;

        char message[192];
        if (job.outcome == QUEUE_OUTCOME_INSTALLED)
            _snprintf(message, sizeof(message), "%s", job.gameName);
        else
            _snprintf(message, sizeof(message), "%s   -   %s", job.gameName, job.resultDetail);
        message[sizeof(message) - 1] = '\0';

        ShowShellToast(job.resultText, message,
                       job.outcome == QUEUE_OUTCOME_INSTALLED ? UI_TOAST_SUCCESS : UI_TOAST_ERROR);
    }

    while (TakeFinishedQueueJob(&job))
    {
        shell.stale = true;

        // Refused keys: rebuild the header from the file next time, so keys
        // fixed outside Settings - by replacing ArchiveOrgKeys.txt over FTP -
        // are picked up without restarting the app.
        if (job.outcome == QUEUE_OUTCOME_KEYS_REJECTED)
        {
            haveAuth = false;
            ForgetSavedKeys();
        }

        // An arcade or indie game, by its RAR. An arcade game is new in the
        // library; an indie game isn't one the library lists.
        const XblaGame *arcade = (job.kind == QUEUE_JOB_DLC_PACK) ? ArcadeGameByRar(job.title) : NULL;
        const bool arcadeGame = (arcade != NULL);
        if (arcadeGame && ArcadeSetOf(arcade) == ARCADE_XBLA && job.outcome == QUEUE_OUTCOME_INSTALLED)
            shell.rescanLibrary = true;

        // Homebrew: new on its Apps, Homebrew or Emulators page.
        if (job.kind == QUEUE_JOB_HOMEBREW && job.outcome == QUEUE_OUTCOME_INSTALLED)
            shell.rescanShelves = true;

        if (!job.notify)
            continue;

        char heading[64];
        _snprintf(heading, sizeof(heading), "%s", job.resultText);
        heading[sizeof(heading) - 1] = '\0';

        // The pack's filename says which download this was - an arcade
        // game's name, for one of those; the detail is in the Queue page for
        // anyone who wants it.
        const char *what = arcadeGame ? job.gameName : job.title;
        char message[192];
        if (job.outcome == QUEUE_OUTCOME_INSTALLED || job.outcome == QUEUE_OUTCOME_ALREADY_INSTALLED)
            _snprintf(message, sizeof(message), "%s", what);
        else
            _snprintf(message, sizeof(message), "%s   -   %s", what, job.resultDetail);
        message[sizeof(message) - 1] = '\0';

        ShowShellToast(heading, message,
                       ToneForOutcome(job.outcome) == QUEUE_ROW_DONE ? UI_TOAST_SUCCESS : UI_TOAST_ERROR);
    }
}

// What adding a row from a picker says. Never a blocking message - the point
// of the queue is that choosing a download doesn't stop you.
static void ReportEnqueue(EnqueueResult result, const char *filename)
{
    switch (result)
    {
    case ENQUEUE_ADDED:
        ShowShellToast(Tr(STR_ADDED_TO_THE_QUEUE), filename, UI_TOAST_INFO);
        break;
    case ENQUEUE_ALREADY_QUEUED:
        ShowShellToast(Tr(STR_ALREADY_IN_THE_QUEUE), filename, UI_TOAST_INFO);
        break;
    case ENQUEUE_FULL:
        ShowShellToast(Tr(STR_THE_QUEUE_IS_FULL), Tr(STR_WAIT_FOR_A_DOWNLOAD_TO),
                       UI_TOAST_ERROR);
        break;
    default:
        ShowShellToast(Tr(STR_DOWNLOADS_ARENT_AVAILABLE), Tr(STR_THE_DOWNLOAD_WORKER_DIDNT_START),
                       UI_TOAST_ERROR);
        break;
    }
}

// LB RB's icon for a list where they jump `jump` items from `selected` of
// `count`, stopping at the ends: a side that could only run into the first
// or last item is drawn faint.
static UiButton PageHintButton(int selected, int jump, int count)
{
    const bool back = selected >= jump;
    const bool on = selected + jump < count;
    if (back == on)
        return UI_BUTTON_LBRB;
    return on ? UI_BUTTON_LBRB_NEXT : UI_BUTTON_LBRB_PREV;
}

static int AddHint(UiHint *hints, int count, UiButton button, const WCHAR *label, const WCHAR *shortLabel = NULL)
{
    hints[count].button = button;
    hints[count].label = label;
    hints[count].shortLabel = shortLabel;
    return count + 1;
}

// ---------------------------------------------------------------------------
// Storage's list: what's on a drive, a game a row
// ---------------------------------------------------------------------------
//
// Built from the snapshot when it changes - or the library, or which list it
// is - not every frame, since every row looks up its name. What's ticked is
// kept across rebuilds by title and drive.

enum StorageListMode
{
    STORAGE_LIST_DRIVE,     // one drive, storageListDrive
    STORAGE_LIST_ALL,       // Free up space: every drive
    STORAGE_LIST_LEFTOVERS  // only DLC and updates with no game
};

struct StorageListRow
{
    unsigned long titleId;
    int drive;
    unsigned long long bytes; // what removing it frees
    bool checked;
    bool leftover;
    int libraryIndex;
    char name[128];
    char size[32];
    char detail[192];
};

static StorageListRow g_storageRows[STORAGE_MAX_TITLES];
static StorageListRowView g_storageRowViews[STORAGE_MAX_TITLES];
static int g_storageRowCount = 0;
static int g_storageRowsBuiltFrom = -1; // the snapshot's generation; -1 builds again
static int g_storageRowsLibrary = -1;   // g_libraryGeneration
static int g_storageRowsMode = -1;      // mode * 16 + drive

static int CompareStorageRows(const void *a, const void *b)
{
    const StorageListRow &x = *(const StorageListRow *)a;
    const StorageListRow &y = *(const StorageListRow *)b;
    if (x.bytes != y.bytes)
        return x.bytes < y.bytes ? 1 : -1;
    return _stricmp(x.name, y.name);
}

// A title's name: the library's (or its rename), the Store's, the bundled
// list's - or its ID.
static void StorageTitleNameFor(const Library &lib, unsigned long titleId, int *libraryIndex, char *out, size_t outSize)
{
    *libraryIndex = -1;
    const char *name = NULL;
    for (int i = 0; i < lib.count && name == NULL; ++i)
    {
        if (lib.games[i].titleId != titleId)
            continue;
        *libraryIndex = i;
        name = (i < MAX_INSTALLED_GAMES && g_shownNames[i] != NULL) ? g_shownNames[i] : lib.games[i].displayName;
    }
    StoreGame store;
    if (name == NULL && StoreGameByTitleId(titleId, &store) && store.name != NULL && store.name[0] != '\0')
        name = store.name;
    if (name == NULL)
        name = LookupTitleName(titleId);
    if (name != NULL)
        _snprintf(out, outSize, "%s", name);
    else
    {
        char hex[16];
        _snprintf(hex, sizeof(hex), "%08lX", titleId);
        TrFormat(out, outSize, STR_STORAGE_UNKNOWN_TITLE, hex);
    }
    out[outSize - 1] = '\0';
}

static void AppendPart(char *out, size_t outSize, const char *part)
{
    const size_t len = strlen(out);
    _snprintf(out + len, outSize - len, "%s%s", len > 0 ? STORE_MIDDOT : "", part);
    out[outSize - 1] = '\0';
}

static void BuildStorageRows(const Shell &shell, const Library &lib)
{
    const StorageSnapshot *snap = StorageSnapshotAcquire();
    const int generation = snap != NULL ? snap->generation : 0;
    const int mode = shell.storageListMode * 16 + shell.storageListDrive;
    if (generation == g_storageRowsBuiltFrom && g_libraryGeneration == g_storageRowsLibrary && mode == g_storageRowsMode)
    {
        if (snap != NULL)
            StorageSnapshotRelease();
        return;
    }

    // What was ticked, to tick again.
    static unsigned long checkedKeys[STORAGE_MAX_TITLES];
    int checkedCount = 0;
    if (mode == g_storageRowsMode)
    {
        for (int i = 0; i < g_storageRowCount; ++i)
        {
            if (g_storageRows[i].checked)
                checkedKeys[checkedCount++] = (g_storageRows[i].titleId ^ (unsigned long)g_storageRows[i].drive * 0x9E3779B1UL);
        }
    }

    g_storageRowsBuiltFrom = generation;
    g_storageRowsLibrary = g_libraryGeneration;
    g_storageRowsMode = mode;
    g_storageRowCount = 0;
    if (snap == NULL)
        return;

    for (int i = 0; i < snap->titleCount; ++i)
    {
        const StorageTitle &t = snap->titles[i];
        if (t.system || StorageRemovableBytes(t) == 0)
            continue;
        if (shell.storageListMode == STORAGE_LIST_DRIVE && t.drive != shell.storageListDrive)
            continue;
        const bool leftover = StorageLeftover(t, shell);
        if (shell.storageListMode == STORAGE_LIST_LEFTOVERS && !leftover)
            continue;

        StorageListRow &row = g_storageRows[g_storageRowCount++];
        memset(&row, 0, sizeof(row));
        row.titleId = t.titleId;
        row.drive = t.drive;
        row.bytes = StorageRemovableBytes(t);
        row.leftover = leftover;
        StorageTitleNameFor(lib, t.titleId, &row.libraryIndex, row.name, sizeof(row.name));
        StorageBytes(row.bytes, row.size, sizeof(row.size));

        const unsigned long key = t.titleId ^ (unsigned long)t.drive * 0x9E3779B1UL;
        for (int k = 0; k < checkedCount && !row.checked; ++k)
            row.checked = checkedKeys[k] == key;

        // Where it is and what it's made of.
        char part[64], size[32];
        AppendPart(row.detail, sizeof(row.detail), snap->drives[t.drive].name);
        if (leftover)
            AppendPart(row.detail, sizeof(row.detail), Tr(STR_STORAGE_NO_GAME));
        if (t.bytes[STORAGE_GAME] > 0)
        {
            StorageBytes(t.bytes[STORAGE_GAME], size, sizeof(size));
            TrFormat(part, sizeof(part), STR_STORAGE_PART_GAME, size);
            AppendPart(row.detail, sizeof(row.detail), part);
        }
        if (t.bytes[STORAGE_DISC_INSTALL] > 0)
        {
            StorageBytes(t.bytes[STORAGE_DISC_INSTALL], size, sizeof(size));
            TrFormat(part, sizeof(part), STR_STORAGE_PART_DISC, size);
            AppendPart(row.detail, sizeof(row.detail), part);
        }
        if (t.items[STORAGE_DLC] > 0)
        {
            TrCount(part, sizeof(part), STR_STORAGE_PART_DLC_ONE, STR_STORAGE_PART_DLC, t.items[STORAGE_DLC]);
            AppendPart(row.detail, sizeof(row.detail), part);
        }
        if (t.items[STORAGE_UPDATE] > 0)
        {
            TrCount(part, sizeof(part), STR_STORAGE_PART_UPDATE_ONE, STR_STORAGE_PART_UPDATES, t.items[STORAGE_UPDATE]);
            AppendPart(row.detail, sizeof(row.detail), part);
        }
    }
    StorageSnapshotRelease();

    if (g_storageRowCount > 1)
        qsort(g_storageRows, g_storageRowCount, sizeof(StorageListRow), CompareStorageRows);
}

static StorageListView MakeStorageListView(Shell &shell, const Library &lib)
{
    BuildStorageRows(shell, lib);

    static char title[64], subtitle[128], pickedCount[48], pickedSize[32];
    int picked = 0;
    unsigned long long pickedBytes = 0;
    for (int i = 0; i < g_storageRowCount; ++i)
    {
        const StorageListRow &r = g_storageRows[i];
        StorageListRowView &v = g_storageRowViews[i];
        v.name = r.name;
        v.size = r.size;
        v.detail = r.detail;
        v.checked = r.checked;
        v.leftover = r.leftover;
        v.libraryIndex = r.libraryIndex;
        v.titleId = r.titleId;
        v.artIndex = -1;
        if (r.checked)
        {
            picked++;
            pickedBytes += r.bytes;
        }
    }

    const bool measuring = StorageScanRunning();
    if (shell.storageListMode == STORAGE_LIST_DRIVE)
    {
        // The overview's card names the drive; its free space, as of the scan.
        int card = -1;
        for (int i = 0; i < STORAGE_VIEW_DRIVES; ++i)
        {
            if (g_storageText.drives[i].name != NULL && g_storageText.driveIndex[i] == shell.storageListDrive)
                card = i;
        }
        _snprintf(title, sizeof(title), "%s", card >= 0 ? g_storageText.name[card] : Tr(STR_STORAGE_TITLE));
        if (measuring)
            TrFormat(subtitle, sizeof(subtitle), STR_STORAGE_MEASURING);
        else
            _snprintf(subtitle, sizeof(subtitle), "%s", card >= 0 ? g_storageText.freeLine[card] : "");
    }
    else
    {
        TrFormat(title, sizeof(title), shell.storageListMode == STORAGE_LIST_ALL ? STR_STORAGE_FREE_UP : STR_STORAGE_LEFTOVERS);
        TrFormat(subtitle, sizeof(subtitle), measuring ? STR_STORAGE_MEASURING
                                             : shell.storageListMode == STORAGE_LIST_ALL ? STR_STORAGE_ALL_DRIVES
                                                                                           : STR_STORAGE_LEFTOVERS_SUBTITLE);
    }
    title[sizeof(title) - 1] = '\0';
    subtitle[sizeof(subtitle) - 1] = '\0';

    TrCount(pickedCount, sizeof(pickedCount), STR_STORAGE_SELECTED_ONE, STR_STORAGE_SELECTED, picked);
    StorageBytes(pickedBytes, pickedSize, sizeof(pickedSize));

    StorageListView view;
    memset(&view, 0, sizeof(view));
    view.games = lib.games;
    view.gameCount = lib.count;
    view.title = title;
    view.subtitle = subtitle;
    view.rows = g_storageRowViews;
    view.count = g_storageRowCount;
    view.selected = shell.storageListSelected;
    view.scroll = shell.storageListScroll;
    view.emptyLine = g_storageRowsBuiltFrom == 0 ? Tr(STR_STORAGE_MEASURING)
                     : shell.storageListMode == STORAGE_LIST_LEFTOVERS ? Tr(STR_STORAGE_LEFTOVERS_EMPTY)
                                                                       : Tr(STR_STORAGE_LIST_EMPTY);
    view.pickedCount = pickedCount;
    view.pickedSize = pickedSize;
    view.note = Tr(shell.storageListMode == STORAGE_LIST_LEFTOVERS ? STR_STORAGE_LEFTOVERS_NOTE : STR_STORAGE_LIST_NOTE);
    return view;
}

static void OpenStorageList(Shell &shell, int mode, int drive)
{
    shell.storageList = true;
    shell.storageParts = false;
    shell.storageListMode = mode;
    shell.storageListDrive = drive;
    shell.storageListSelected = 0;
    shell.storageListScroll = 0;
    // A different list: nothing carried over.
    for (int i = 0; i < g_storageRowCount; ++i)
        g_storageRows[i].checked = false;
}

// A ticked game still in the queue, or NULL. Its download writes where the
// removal would delete.
static const char *StorageRowInQueue()
{
    static QueueJobSnapshot jobs[MAX_QUEUE_ROWS];
    int n = SnapshotDownloadQueue(jobs, MAX_QUEUE_ROWS);
    n += SnapshotDiscJobs(jobs + n, MAX_QUEUE_ROWS - n);
    n += SnapshotGameJobs(jobs + n, MAX_QUEUE_ROWS - n);
    for (int r = 0; r < g_storageRowCount; ++r)
    {
        if (!g_storageRows[r].checked)
            continue;
        for (int j = 0; j < n; ++j)
        {
            if (jobs[j].state != QUEUE_FINISHED && jobs[j].titleId == g_storageRows[r].titleId)
                return g_storageRows[r].name;
        }
    }
    return NULL;
}

// X: everything ticked removed, once confirmed. True if the screen was taken over.
static bool RemoveTickedStorage(Shell &shell, const Library &lib, const char *gamesPath)
{
    int picked = 0, first = -1;
    unsigned long long bytes = 0;
    for (int i = 0; i < g_storageRowCount; ++i)
    {
        if (!g_storageRows[i].checked)
            continue;
        if (first < 0)
            first = i;
        picked++;
        bytes += g_storageRows[i].bytes;
    }
    if (picked == 0)
        return false;

    const char *busy = StorageRowInQueue();
    if (busy != NULL)
    {
        char heading[192];
        TrFormat(heading, sizeof(heading), STR_STORAGE_IN_QUEUE, busy);
        ShowShellToast(heading, Tr(STR_STORAGE_IN_QUEUE_DETAIL), UI_TOAST_ERROR);
        return false;
    }

    char size[32], message[256];
    StorageBytes(bytes, size, sizeof(size));
    // Leftovers have no game: say it's their DLC and updates going.
    const bool leftovers = shell.storageListMode == STORAGE_LIST_LEFTOVERS;
    if (leftovers)
        TrCount(message, sizeof(message), STR_STORAGE_REMOVE_LEFTOVER_ONE, STR_STORAGE_REMOVE_LEFTOVER_MANY, picked,
                g_storageRows[first].name, size);
    else
        TrCount(message, sizeof(message), STR_STORAGE_REMOVE_ONE, STR_STORAGE_REMOVE_MANY, picked,
                g_storageRows[first].name, size);
    if (!ShowConfirmUI(Tr(STR_STORAGE_REMOVE_HEADING), message, leftovers ? NULL : Tr(STR_STORAGE_LIST_NOTE),
                       Tr(STR_REMOVE)))
        return true;

    unsigned long long freed = 0;
    bool ok = true;
    for (int i = 0; i < g_storageRowCount; ++i)
    {
        StorageListRow &r = g_storageRows[i];
        if (!r.checked)
            continue;
        RenderStatusFrame(Tr(STR_UNINSTALLING), r.name, NULL);
        dprintf("[storage] removing %08lX from drive %d\n", r.titleId, r.drive);
        ok = RemoveTitleContent(r.titleId, r.drive, STORAGE_REMOVABLE_KINDS, &freed) && ok;
        r.checked = false;
    }
    g_storageRemovals++;
    RecheckInstalledZips(); // so the Store stops calling it installed

    char heading[192];
    TrCount(heading, sizeof(heading), STR_STORAGE_REMOVED_ONE, STR_STORAGE_REMOVED_MANY, picked, g_storageRows[first].name);
    StorageBytes(freed, size, sizeof(size));
    TrFormat(message, sizeof(message), STR_STORAGE_FREED, size);
    ShowShellToast(ok ? heading : Tr(STR_STORAGE_NOT_ALL_DELETED), message, ok ? UI_TOAST_SUCCESS : UI_TOAST_ERROR);

    shell.rescanLibrary = true;
    BeginStorageScan(lib, gamesPath);
    return true;
}

// ---------------------------------------------------------------------------
// The file manager
// ---------------------------------------------------------------------------
//
// Two panes, each a folder or the list of drives, listed by FolderBrowse.h.
// A opens, B goes up (and out, from the drives), left and right pick a side.
// X copies what's selected into the other side's folder; Y has the rest -
// move, rename, delete, a new folder. Copies, moves and deletes are jobs on
// the Queue (FileJobs.h), so the page stays free while they run; renames and
// new folders are instant and done here.

#define FILES_MAX_ROWS 512

struct FilesListing
{
    FolderEntry entries[FILES_MAX_ROWS];
    int count;
    bool failed;                      // the folder couldn't be read
    char listedPath[MAX_TEXT_LENGTH]; // what entries are of
    bool listed;
    const char *names[FILES_MAX_ROWS];
    const char *sizes[FILES_MAX_ROWS];
    char sizeText[FILES_MAX_ROWS][24];
    char labels[FILES_MAX_ROWS][112]; // a Content folder's name with what it is: "415407D7 (Batman: Arkham City)"
    int icons[FILES_MAX_ROWS];
    bool marked[FILES_MAX_ROWS];      // ticked with X, for Actions to work on
    int markedCount;
};
static FilesListing g_files[2];

// A file A starts: a 360 program (.xex) or an Original Xbox one (.xbe).
static bool FilesEntryStarts(const FolderEntry &e)
{
    const size_t len = strlen(e.name);
    return !e.folder && len > 4 && (_stricmp(e.name + len - 4, ".xex") == 0 || _stricmp(e.name + len - 4, ".xbe") == 0);
}

// The library, for naming title folders - set where the page is drawn and
// driven, which is where main's library is to hand.
static const Library *g_filesLibrary = NULL;

// ---------------------------------------------------------------------------
// What Content's numbered folders are
// ---------------------------------------------------------------------------
//
// As Aurora shows them: under Content, a profile's folder (16 hex digits)
// gets its gamertag; in one of those, a game's folder (8) gets the game's
// name; and in that, each content-type folder (8 again) says what it holds.
// Only shown - every path, copy and rename still uses the real name.

static const struct
{
    unsigned long type;
    StringId name;
} kContentTypeNames[] = {
    { 0x00000001, STR_CONTENT_SAVED_GAMES },  { 0x00000002, STR_CONTENT_DLC },
    { 0x00004000, STR_CONTENT_INSTALLED_GAME }, { 0x00005000, STR_CONTENT_ORIGINAL_XBOX },
    { 0x00007000, STR_CONTENT_GAMES_ON_DEMAND }, { 0x00009000, STR_CONTENT_AVATAR_ITEMS },
    { 0x00010000, STR_CONTENT_PROFILE },      { 0x00020000, STR_CONTENT_GAMER_PICTURES },
    { 0x00030000, STR_CONTENT_THEMES },       { 0x00040000, STR_CONTENT_CACHE },
    { 0x00080000, STR_CONTENT_DEMO },         { 0x00090000, STR_CONTENT_VIDEOS },
    { 0x000B0000, STR_CONTENT_TITLE_UPDATES }, { 0x000C0000, STR_CONTENT_TRAILERS },
    { 0x000D0000, STR_CONTENT_ARCADE_GAME },  { 0x02000000, STR_CONTENT_INDIE_GAME },
};

// A name made of exactly digits hex digits, and its value.
static bool HexFolderName(const char *name, size_t digits, unsigned long long *value)
{
    if (strlen(name) != digits || strspn(name, "0123456789abcdefABCDEF") != digits)
        return false;
    *value = _strtoui64(name, NULL, 16);
    return true;
}

// The last part of a path, and the one before it.
static void LastTwoParts(const char *path, char *last, char *before, size_t size)
{
    last[0] = before[0] = '\0';
    const char *slash = strrchr(path, '\\');
    if (slash == NULL)
        return;
    _snprintf(last, size, "%s", slash + 1);
    last[size - 1] = '\0';
    const char *prev = slash;
    while (prev > path && prev[-1] != '\\')
        prev--;
    if (prev > path)
        _snprintf(before, size, "%.*s", (int)(slash - prev), prev);
    before[size - 1] = '\0';
}

// A game's name for its title ID - the library's (with its rename), the
// Store's, the bundled list's - or NULL.
static const char *FilesTitleName(unsigned long titleId)
{
    if (g_filesLibrary != NULL)
    {
        for (int i = 0; i < g_filesLibrary->count; ++i)
        {
            if (g_filesLibrary->games[i].titleId == titleId)
                return ShownName(g_filesLibrary->games[i]);
        }
    }
    static StoreGame store;
    if (StoreGameByTitleId(titleId, &store) && store.name != NULL && store.name[0] != '\0')
        return store.name;
    return LookupTitleName(titleId);
}

// Labels for what's in path, where path is one of Content's levels; entries
// elsewhere keep their own names.
static void LabelContentFolders(FilesListing &L, const char *path)
{
    char last[64], before[64];
    LastTwoParts(path, last, before, sizeof(last));
    unsigned long long value = 0;
    const bool inContent = _stricmp(last, "Content") == 0;
    const bool inProfile = HexFolderName(last, 16, &value);
    const bool inTitle = HexFolderName(last, 8, &value) && HexFolderName(before, 16, &value);
    if (!inContent && !inProfile && !inTitle)
        return;

    ProfileEntry profiles[32];
    const int profileCount = inContent ? ListProfiles(profiles, 32) : 0;

    for (int i = 0; i < L.count; ++i)
    {
        const FolderEntry &e = L.entries[i];
        if (!e.folder)
            continue;
        const char *what = NULL;
        if (inContent && HexFolderName(e.name, 16, &value))
        {
            if (value == 0)
                what = Tr(STR_CONTENT_EVERYONE);
            for (int p = 0; p < profileCount && what == NULL; ++p)
            {
                if (profiles[p].xuid == value)
                    what = profiles[p].gamertag;
            }
        }
        else if (inProfile && HexFolderName(e.name, 8, &value))
            what = FilesTitleName((unsigned long)value);
        else if (inTitle && HexFolderName(e.name, 8, &value))
        {
            for (int t = 0; t < (int)(sizeof(kContentTypeNames) / sizeof(kContentTypeNames[0])) && what == NULL; ++t)
            {
                if (kContentTypeNames[t].type == value)
                    what = Tr(kContentTypeNames[t].name);
            }
        }
        if (what == NULL)
            continue;
        _snprintf(L.labels[i], sizeof(L.labels[i]), "%s (%s)", e.name, what);
        L.labels[i][sizeof(L.labels[i]) - 1] = '\0';
        L.names[i] = L.labels[i];
    }
}

static void ListFilesPane(Shell &shell, int pane)
{
    FilesListing &L = g_files[pane];
    const char *path = shell.filesPath[pane];

    // Ticks survive the same folder being listed again - after a job
    // finishes beside it - by name; another folder starts with none.
    static char kept[FILES_MAX_ROWS][FOLDER_ENTRY_NAME_SIZE];
    int keptCount = 0;
    if (L.listed && strcmp(L.listedPath, path) == 0)
    {
        for (int i = 0; i < L.count && keptCount < FILES_MAX_ROWS; ++i)
        {
            if (L.marked[i])
                strcpy(kept[keptCount++], L.entries[i].name);
        }
    }

    L.failed = false;
    if (path[0] == '\0')
    {
        L.count = ListDrives(L.entries, FILES_MAX_ROWS, true);
        for (int i = 0; i < L.count; ++i)
        {
            const bool disc = IsDiscPath(L.entries[i].name);
            L.icons[i] = disc ? UI_ICON_DISC : _strnicmp(L.entries[i].name, "Usb", 3) == 0 ? UI_ICON_USB : UI_ICON_DRIVE;
            L.sizeText[i][0] = '\0';
            if (disc)
            {
                _snprintf(L.sizeText[i], sizeof(L.sizeText[i]), "%s", Tr(STR_FILES_READ_ONLY));
                continue; // a disc has no free space to speak of
            }
            // A drive's free space where a file's size would be.
            char root[16], amount[16];
            _snprintf(root, sizeof(root), "%s\\", L.entries[i].name);
            root[sizeof(root) - 1] = '\0';
            ULARGE_INTEGER freeToCaller;
            if (GetDiskFreeSpaceExA(root, &freeToCaller, NULL, NULL) && FormatBytes(freeToCaller.QuadPart, amount, sizeof(amount)))
                TrFormat(L.sizeText[i], sizeof(L.sizeText[i]), STR_FILES_FREE, amount);
            L.sizeText[i][sizeof(L.sizeText[i]) - 1] = '\0';
        }
    }
    else
    {
        L.count = ListFolder(path, true, L.entries, FILES_MAX_ROWS);
        if (L.count < 0)
        {
            L.count = 0;
            L.failed = true;
        }
        for (int i = 0; i < L.count; ++i)
        {
            L.icons[i] = L.entries[i].folder ? UI_ICON_FOLDER : UI_ICON_FILE;
            L.sizeText[i][0] = '\0';
            if (!L.entries[i].folder)
                FormatBytes(L.entries[i].size, L.sizeText[i], sizeof(L.sizeText[i]));
        }
    }
    L.markedCount = 0;
    for (int i = 0; i < L.count; ++i)
    {
        L.names[i] = L.entries[i].name;
        L.sizes[i] = L.sizeText[i];
        L.marked[i] = false;
        for (int k = 0; k < keptCount && !L.marked[i]; ++k)
            L.marked[i] = (_stricmp(kept[k], L.entries[i].name) == 0);
        if (L.marked[i])
            L.markedCount++;
    }
    if (path[0] != '\0')
        LabelContentFolders(L, path);
    _snprintf(L.listedPath, sizeof(L.listedPath), "%s", path);
    L.listedPath[sizeof(L.listedPath) - 1] = '\0';
    L.listed = true;
    if (shell.filesSelected[pane] > L.count - 1)
        shell.filesSelected[pane] = L.count - 1;
    if (shell.filesSelected[pane] < 0)
        shell.filesSelected[pane] = 0;
}

// Each pane listed again if its folder changed or something finished.
static void RefreshFiles(Shell &shell)
{
    for (int pane = 0; pane < 2; ++pane)
    {
        if (shell.filesStale || !g_files[pane].listed || strcmp(g_files[pane].listedPath, shell.filesPath[pane]) != 0)
            ListFilesPane(shell, pane);
    }
    shell.filesStale = false;
}

// The highlight onto a name in a pane, once it's listed - after going up,
// renaming or making a folder.
static void SelectFilesName(Shell &shell, int pane, const char *name)
{
    ListFilesPane(shell, pane);
    for (int i = 0; i < g_files[pane].count; ++i)
    {
        if (_stricmp(g_files[pane].entries[i].name, name) == 0)
        {
            shell.filesSelected[pane] = i;
            return;
        }
    }
}

static void ClearFilesMarks(int pane)
{
    FilesListing &L = g_files[pane];
    for (int i = 0; i < L.count; ++i)
        L.marked[i] = false;
    L.markedCount = 0;
}

// What an action works on: everything ticked, or - with nothing ticked -
// the highlighted entry. Indexes into the pane's entries; none at the drives.
static int FilesTargets(const Shell &shell, int pane, int *out)
{
    const FilesListing &L = g_files[pane];
    if (shell.filesPath[pane][0] == '\0' || L.count == 0)
        return 0;
    int n = 0;
    if (L.markedCount > 0)
    {
        for (int i = 0; i < L.count; ++i)
        {
            if (L.marked[i])
                out[n++] = i;
        }
        return n;
    }
    if (shell.filesSelected[pane] >= 0 && shell.filesSelected[pane] < L.count)
        out[n++] = shell.filesSelected[pane];
    return n;
}

// What the confirm says the action is on: the one name, or how many.
static void FilesTargetsName(int pane, const int *targets, int count, char *out, size_t outSize)
{
    if (count == 1)
        _snprintf(out, outSize, "%s", g_files[pane].entries[targets[0]].name);
    else
        TrCount(out, outSize, STR_FILES_ITEMS_ONE, STR_FILES_ITEMS, count);
    out[outSize - 1] = '\0';
}

// A name the drive will take: FATX allows 42 characters, and none of these.
static bool GoodFileName(const char *name)
{
    const size_t length = strlen(name);
    if (length == 0 || length > 42 || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return false;
    return strpbrk(name, "\\/:*?\"<>|") == NULL;
}

// The on-screen keyboard for a name; false if cancelled or not one the
// drive takes (having said so).
static bool TypeFileName(StringId title, const char *current, char *out, size_t outSize)
{
    WCHAR start[64];
    Utf8ToWideText(current, start, 64);
    std::string typed;
    if (OpenKeyboardToString(XUSER_INDEX_ANY, &typed, TrW(title), TrW(STR_FILES_NAME_RULES), start) != ERROR_SUCCESS)
        return false;
    TrimInPlace(typed);
    if (!GoodFileName(typed.c_str()))
    {
        ShowMessageUI(Tr(STR_FILES_NOT_A_NAME), Tr(STR_FILES_NAME_RULES), typed.c_str());
        return false;
    }
    _snprintf(out, outSize, "%s", typed.c_str());
    out[outSize - 1] = '\0';
    return true;
}

// Each target queued as a job of its own; says how it went. The ticks go
// once they're queued.
static void QueueFilesJobs(Shell &shell, FileJobKind kind, const int *targets, int count, const char *destFolder)
{
    const int pane = shell.filesPane;
    int added = 0;
    for (int t = 0; t < count; ++t)
    {
        char source[MAX_TEXT_LENGTH];
        if (FolderChild(shell.filesPath[pane], g_files[pane].entries[targets[t]].name, source, sizeof(source)) &&
            EnqueueFileJob(kind, source, destFolder))
            added++;
    }
    ClearFilesMarks(pane);
    char what[96];
    FilesTargetsName(pane, targets, added > 0 ? added : count, what, sizeof(what));
    if (added == count)
        ShowShellToast(Tr(STR_ADDED_TO_THE_QUEUE), what, UI_TOAST_SUCCESS);
    else if (added > 0)
    {
        char message[96];
        TrFormat(message, sizeof(message), STR_FILES_SOME_QUEUED, TrNum(added), TrNum(count));
        message[sizeof(message) - 1] = '\0';
        ShowShellToast(Tr(STR_FILES_QUEUE_FULL), message, UI_TOAST_ERROR);
    }
    else
        ShowShellToast(Tr(STR_FILES_QUEUE_FULL), Tr(STR_FILES_TRY_AGAIN_WHEN), UI_TOAST_ERROR);
}

// Copy or Move: the targets into the other side's folder, once confirmed.
static void QueueFilesCopy(Shell &shell, FileJobKind kind)
{
    const int pane = shell.filesPane;
    const int other = 1 - pane;
    int targets[FILES_MAX_ROWS];
    const int count = FilesTargets(shell, pane, targets);
    if (count == 0)
        return;
    if (shell.filesPath[other][0] == '\0')
    {
        ShowShellToast(Tr(STR_FILES_PICK_A_FOLDER), Tr(STR_FILES_OPEN_A_FOLDER_ON_THE_OTHER_SIDE), UI_TOAST_INFO);
        return;
    }
    if (IsDiscPath(shell.filesPath[other]) || (kind == FILE_JOB_MOVE && IsDiscPath(shell.filesPath[pane])))
    {
        ShowShellToast(Tr(STR_FILES_DISC_IS_READ_ONLY), Tr(STR_FILES_DISC_COPY_FROM_IT), UI_TOAST_INFO);
        return;
    }
    if (_stricmp(shell.filesPath[pane], shell.filesPath[other]) == 0)
    {
        ShowShellToast(Tr(STR_FILES_PICK_A_FOLDER), Tr(STR_FILES_BOTH_SIDES_ARE_THE_SAME), UI_TOAST_INFO);
        return;
    }
    const bool move = (kind == FILE_JOB_MOVE);
    char what[96], detail[MAX_TEXT_LENGTH + 32];
    FilesTargetsName(pane, targets, count, what, sizeof(what));
    TrFormat(detail, sizeof(detail), STR_FILES_INTO, shell.filesPath[other]);
    detail[sizeof(detail) - 1] = '\0';
    if (!ShowConfirmUI(Tr(move ? STR_FILES_MOVE_QUESTION : STR_FILES_COPY_QUESTION), what, detail,
                       Tr(move ? STR_FILES_MOVE : STR_FILES_COPY)))
        return;
    QueueFilesJobs(shell, kind, targets, count, shell.filesPath[other]);
}

static void DeleteSelectedFiles(Shell &shell)
{
    const int pane = shell.filesPane;
    int targets[FILES_MAX_ROWS];
    const int count = FilesTargets(shell, pane, targets);
    if (count == 0)
        return;
    bool anyFolder = false;
    for (int t = 0; t < count; ++t)
        anyFolder = anyFolder || g_files[pane].entries[targets[t]].folder;
    char what[96];
    FilesTargetsName(pane, targets, count, what, sizeof(what));
    if (!ShowConfirmUI(Tr(STR_FILES_DELETE_QUESTION), what,
                       Tr(anyFolder ? STR_FILES_DELETE_FOLDER_DETAIL : STR_FILES_DELETE_DETAIL), Tr(STR_FILES_DELETE)))
        return;
    QueueFilesJobs(shell, FILE_JOB_DELETE, targets, count, NULL);
}

static void RenameSelectedFile(Shell &shell)
{
    const int pane = shell.filesPane;
    int targets[FILES_MAX_ROWS];
    if (FilesTargets(shell, pane, targets) != 1)
        return;
    const char *oldName = g_files[pane].entries[targets[0]].name;
    char source[MAX_TEXT_LENGTH], name[64], dest[MAX_TEXT_LENGTH];
    if (!FolderChild(shell.filesPath[pane], oldName, source, sizeof(source)))
        return;
    if (!TypeFileName(STR_RENAME, oldName, name, sizeof(name)))
        return;
    if (!FolderChild(shell.filesPath[pane], name, dest, sizeof(dest)) || !MoveFileA(source, dest))
    {
        ShowMessageUI(Tr(STR_FILES_COULDNT_RENAME), Tr(STR_FILES_NAME_TAKEN_OR_IN_USE), name);
        return;
    }
    ClearFilesMarks(pane);
    shell.filesStale = true;
    SelectFilesName(shell, pane, name);
    if (_stricmp(shell.filesPath[0], shell.filesPath[1]) == 0)
        ListFilesPane(shell, 1 - pane);
}

static void NewFilesFolder(Shell &shell)
{
    const int pane = shell.filesPane;
    if (shell.filesPath[pane][0] == '\0')
        return;
    char name[64], dest[MAX_TEXT_LENGTH];
    if (!TypeFileName(STR_FILES_NEW_FOLDER, Tr(STR_FILES_NEW_FOLDER_NAME), name, sizeof(name)))
        return;
    if (!FolderChild(shell.filesPath[pane], name, dest, sizeof(dest)) || !CreateDirectoryA(dest, NULL))
    {
        ShowMessageUI(Tr(STR_FILES_COULDNT_MAKE_FOLDER), Tr(STR_FILES_NAME_TAKEN_OR_IN_USE), name);
        return;
    }
    shell.filesStale = true;
    SelectFilesName(shell, pane, name);
}

// Y: what can be done to what's ticked - or the highlighted entry - as a list.
static void FilesActions(Shell &shell)
{
    const int pane = shell.filesPane;
    if (shell.filesPath[pane][0] == '\0')
        return; // the drives: nothing to do to one
    FilesListing &L = g_files[pane];
    int targets[FILES_MAX_ROWS];
    const int count = FilesTargets(shell, pane, targets);

    enum { ACT_COPY, ACT_MOVE, ACT_RENAME, ACT_DELETE, ACT_NEW_FOLDER, ACT_SELECT_ALL, ACT_CLEAR };
    const char *labels[8];
    int icons[8], actions[8], n = 0;
    // The disc can only be copied from.
    const bool disc = IsDiscPath(shell.filesPath[pane]);
    if (count > 0)
    {
        labels[n] = Tr(STR_FILES_COPY_TO_OTHER_SIDE); icons[n] = UI_ICON_COPY; actions[n++] = ACT_COPY;
        if (!disc)
        {
            labels[n] = Tr(STR_FILES_MOVE_TO_OTHER_SIDE); icons[n] = UI_ICON_MOVE; actions[n++] = ACT_MOVE;
            if (count == 1)
            {
                labels[n] = Tr(STR_RENAME); icons[n] = UI_ICON_KEYBOARD; actions[n++] = ACT_RENAME;
            }
            labels[n] = Tr(STR_FILES_DELETE); icons[n] = UI_ICON_DELETE; actions[n++] = ACT_DELETE;
        }
    }
    if (!disc)
    {
        labels[n] = Tr(STR_FILES_NEW_FOLDER); icons[n] = UI_ICON_FOLDER; actions[n++] = ACT_NEW_FOLDER;
    }
    if (L.count > 0 && L.markedCount < L.count)
    {
        labels[n] = Tr(STR_FILES_SELECT_ALL); icons[n] = UI_ICON_CHECK; actions[n++] = ACT_SELECT_ALL;
    }
    if (L.markedCount > 0)
    {
        labels[n] = Tr(STR_FILES_CLEAR_SELECTION); icons[n] = UI_ICON_NONE; actions[n++] = ACT_CLEAR;
    }
    if (n == 0)
        return;

    char heading[96];
    if (count > 0)
        FilesTargetsName(pane, targets, count, heading, sizeof(heading));
    else
        _snprintf(heading, sizeof(heading), "%s", shell.filesPath[pane]);
    heading[sizeof(heading) - 1] = '\0';

    const int picked = ShowAlertListUI(heading, NULL, labels, NULL, n, 0, icons);
    if (picked < 0)
        return;
    switch (actions[picked])
    {
    case ACT_COPY:       QueueFilesCopy(shell, FILE_JOB_COPY); break;
    case ACT_MOVE:       QueueFilesCopy(shell, FILE_JOB_MOVE); break;
    case ACT_RENAME:     RenameSelectedFile(shell); break;
    case ACT_DELETE:     DeleteSelectedFiles(shell); break;
    case ACT_NEW_FOLDER: NewFilesFolder(shell); break;
    case ACT_SELECT_ALL:
        for (int i = 0; i < L.count; ++i)
            L.marked[i] = true;
        L.markedCount = L.count;
        break;
    case ACT_CLEAR:      ClearFilesMarks(pane); break;
    }
}

// The page's input. True if something took over the screen.
static bool FilesInput(Shell &shell, const UiInput &input)
{
    RefreshFiles(shell);
    const WORD pressed = input.pressed;
    const int pane = shell.filesPane;
    FilesListing &L = g_files[pane];
    char *path = shell.filesPath[pane];

    if (pressed & XINPUT_GAMEPAD_B)
    {
        if (path[0] == '\0')
        {
            shell.filesOpen = false; // out of the drives, back to Storage
            return false;
        }
        // Up, with the highlight on the folder just left.
        char left[MAX_TEXT_LENGTH];
        const char *slash = strrchr(path, '\\');
        _snprintf(left, sizeof(left), "%s", slash != NULL ? slash + 1 : path);
        left[sizeof(left) - 1] = '\0';
        FolderParent(path, path, MAX_TEXT_LENGTH);
        shell.filesScroll[pane] = 0;
        SelectFilesName(shell, pane, left);
        return false;
    }
    if (input.nav == XINPUT_GAMEPAD_DPAD_LEFT || input.nav == XINPUT_GAMEPAD_DPAD_RIGHT)
    {
        shell.filesPane = (input.nav == XINPUT_GAMEPAD_DPAD_LEFT) ? 0 : 1;
        return false;
    }
    StepSelection(input.nav, L.count, shell.filesSelected[pane]);
    if (pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER))
    {
        const int page = FilesVisibleRows();
        int &selected = shell.filesSelected[pane];
        selected += (pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) ? page : -page;
        if (selected > L.count - 1) selected = L.count - 1;
        if (selected < 0) selected = 0;
    }

    if ((pressed & XINPUT_GAMEPAD_A) && L.count > 0 && L.entries[shell.filesSelected[pane]].folder)
    {
        char child[MAX_TEXT_LENGTH];
        if (FolderChild(path, L.entries[shell.filesSelected[pane]].name, child, sizeof(child)))
        {
            _snprintf(path, MAX_TEXT_LENGTH, "%s", child);
            shell.filesSelected[pane] = 0;
            shell.filesScroll[pane] = 0;
        }
        return false;
    }
    if ((pressed & XINPUT_GAMEPAD_A) && L.count > 0 && FilesEntryStarts(L.entries[shell.filesSelected[pane]]))
    {
        // A program: start it, as Aurora's file manager can - handy for
        // trying a build without adding its folder anywhere.
        const char *name = L.entries[shell.filesSelected[pane]].name;
        char file[MAX_TEXT_LENGTH];
        if (FolderChild(path, name, file, sizeof(file)) && ConfirmLeaving())
        {
            dprintf("Starting from Files: %s\n", file);
            RenderLaunchFrame(Tr(STR_STARTING), name, 0);
            LaunchApp(file);
            ShowMessageUI(Tr(STR_COULDNT_START_IT), name, Tr(STR_THE_CONSOLES_LOADER_REFUSED_IT));
        }
        return true;
    }
    if ((pressed & XINPUT_GAMEPAD_X) && L.count > 0 && path[0] != '\0')
    {
        // Tick or untick, and on to the next row, so a run of them is a
        // run of presses.
        const int i = shell.filesSelected[pane];
        L.marked[i] = !L.marked[i];
        L.markedCount += L.marked[i] ? 1 : -1;
        if (i + 1 < L.count)
            shell.filesSelected[pane] = i + 1;
        PlayUiSound(UI_SOUND_SELECT);
        return false;
    }
    if ((pressed & XINPUT_GAMEPAD_Y) && path[0] != '\0')
    {
        FilesActions(shell);
        return true;
    }
    return false;
}

static FilesPageView MakeFilesView(Shell &shell)
{
    RefreshFiles(shell);
    FilesPageView view;
    memset(&view, 0, sizeof(view));
    view.title = Tr(STR_FILES_TITLE);
    // How many are ticked, while any are, in place of the how-to.
    static char subtitle[64];
    const int marked = g_files[shell.filesPane].markedCount;
    if (marked > 0)
        TrCount(subtitle, sizeof(subtitle), STR_FILES_SELECTED_ONE, STR_FILES_SELECTED, marked);
    else
        _snprintf(subtitle, sizeof(subtitle), "%s", Tr(STR_FILES_SUBTITLE));
    subtitle[sizeof(subtitle) - 1] = '\0';
    view.subtitle = subtitle;
    view.focusedPane = shell.filesPane;
    for (int p = 0; p < 2; ++p)
    {
        FilesPaneView &pane = view.panes[p];
        const FilesListing &L = g_files[p];
        pane.path = shell.filesPath[p][0] != '\0' ? shell.filesPath[p] : Tr(STR_FILES_DRIVES);
        pane.names = L.names;
        pane.sizes = L.sizes;
        pane.icons = L.icons;
        pane.marked = L.marked;
        pane.count = L.count;
        pane.selected = shell.filesSelected[p];
        pane.scroll = shell.filesScroll[p];
        pane.emptyLine = Tr(L.failed ? STR_COULDNT_OPEN_THIS_FOLDER : STR_FILES_EMPTY_FOLDER);
    }
    return view;
}

static int FilesHints(const Shell &shell, UiHint *hints, int hintCount)
{
    const int pane = shell.filesPane;
    const FilesListing &L = g_files[pane];
    const bool atDrives = shell.filesPath[pane][0] == '\0';
    const int i = shell.filesSelected[pane];
    const bool any = L.count > 0 && i >= 0 && i < L.count;
    if (any && L.entries[i].folder)
        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_OPEN));
    else if (any && FilesEntryStarts(L.entries[i]))
        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_START));
    if (any && !atDrives)
        hintCount = AddHint(hints, hintCount, UI_BUTTON_X, TrW(L.marked[i] ? STR_FILES_UNSELECT : STR_SELECT));
    if (!atDrives)
        hintCount = AddHint(hints, hintCount, UI_BUTTON_Y, TrW(STR_FILES_ACTIONS));
    hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_BUTTON_BACK));
    return hintCount;
}

// ---------------------------------------------------------------------------
// Storage: one game's parts
// ---------------------------------------------------------------------------
//
// START on a row of the list, as the dashboard's Menu button manages a game:
// each package of it on that drive - the game, each DLC, each update - to
// remove one at a time. Read from the drive when it opens and after each
// removal; not from the snapshot, which only has totals.

static StoragePart g_storageParts[STORAGE_MAX_PARTS];
static bool g_storagePartChecked[STORAGE_MAX_PARTS];
static StorageListRowView g_storagePartViews[STORAGE_MAX_PARTS];
static char g_storagePartDetail[STORAGE_MAX_PARTS][64];
static char g_storagePartSize[STORAGE_MAX_PARTS][32];
static int g_storagePartCount = 0;
static char g_storagePartsName[128];   // the game's
static int g_storagePartsLibrary = -1; // its library index, for the cover
// An indie game's packages, by file name: they sit with every other indie
// game's in the Indie Games title's folder, so its parts are these, not the
// title's. None for any other game.
#define STORAGE_INDIE_FILES 8
static char g_storagePartsIndie[STORAGE_INDIE_FILES][64];
static int g_storagePartsIndieCount = 0;

// The packages of the library's indie game: the Store's list of them where it
// lists the game - Castle Miner Z has two - else the one the library found.
static void SetStoragePartsIndie(const InstalledGame *game)
{
    g_storagePartsIndieCount = 0;
    if (game == NULL || !IsIndieGameKey(game->titleId) || game->folder)
        return;
    const char *slash = strrchr(game->packagePath, '\\');
    const char *file = slash != NULL ? slash + 1 : game->packagePath;
    const XblaGame *store = IndieGameByPackage(file);
    const char *at = store != NULL ? store->files : file;
    while (*at != '\0' && g_storagePartsIndieCount < STORAGE_INDIE_FILES)
    {
        const char *space = strchr(at, ' ');
        const size_t n = space != NULL ? (size_t)(space - at) : strlen(at);
        if (n > 0 && n < sizeof(g_storagePartsIndie[0]))
        {
            memcpy(g_storagePartsIndie[g_storagePartsIndieCount], at, n);
            g_storagePartsIndie[g_storagePartsIndieCount++][n] = '\0';
        }
        if (space == NULL)
            break;
        at = space + 1;
    }
}

static void ReadStorageParts(const Shell &shell)
{
    // A small dialog over the page it was opened from, not a screen with the
    // sidebar that then jumps to the list's own layout. It stays up until
    // the list draws; nothing can be pressed while the drive is read.
    BeginProgressDialog();
    RenderProgressDialog(g_storagePartsName, Tr(STR_LOADING), NULL, -1.0f, UI_BUTTON_A, NULL);
    EndProgressDialog();
    FreeTitleParts(g_storageParts, g_storagePartCount);
    // One drive's, or - from a game page - every drive's, a drive at a time.
    g_storagePartCount = 0;
    for (int d = 0; d < STORAGE_MAX_DRIVES; ++d)
    {
        if (shell.storagePartsDrive >= 0 && shell.storagePartsDrive != d)
            continue;
        if (g_storagePartsIndieCount > 0)
        {
            const char *files[STORAGE_INDIE_FILES];
            for (int i = 0; i < g_storagePartsIndieCount; ++i)
                files[i] = g_storagePartsIndie[i];
            g_storagePartCount += ListIndieGameParts(files, g_storagePartsIndieCount, d,
                                                     g_storageParts + g_storagePartCount,
                                                     STORAGE_MAX_PARTS - g_storagePartCount);
        }
        else
            g_storagePartCount += ListTitleParts(shell.storagePartsTitle, d, g_storageParts + g_storagePartCount,
                                                 STORAGE_MAX_PARTS - g_storagePartCount);
    }

    static const unsigned char *pngs[STORAGE_MAX_PARTS];
    static unsigned long sizes[STORAGE_MAX_PARTS];
    for (int i = 0; i < g_storagePartCount; ++i)
    {
        g_storagePartChecked[i] = false;
        StorageBytes(g_storageParts[i].bytes, g_storagePartSize[i], sizeof(g_storagePartSize[i]));
        pngs[i] = g_storageParts[i].art;
        sizes[i] = g_storageParts[i].artSize;
    }
    SetStoragePartArt(pngs, sizes, g_storagePartCount);
}

static void OpenStorageParts(Shell &shell, const StorageListRow &row)
{
    shell.storageParts = true;
    shell.storageFromGame = false;
    shell.storagePartsTitle = row.titleId;
    shell.storagePartsDrive = row.drive;
    shell.storagePartsSelected = 0;
    shell.storagePartsScroll = 0;
    _snprintf(g_storagePartsName, sizeof(g_storagePartsName), "%s", row.name);
    g_storagePartsName[sizeof(g_storagePartsName) - 1] = '\0';
    g_storagePartsLibrary = row.libraryIndex;
    g_storagePartsIndieCount = 0; // Storage's rows are titles, never one indie game
    ReadStorageParts(shell);
}

static StorageListView MakeStoragePartsView(const Shell &shell, const Library &lib)
{
    static const StringId kKindIds[STORAGE_KIND_COUNT] = { STR_STORAGE_KIND_GAME, STR_STORAGE_KIND_DISC,
                                                           STR_STORAGE_KIND_DLC, STR_STORAGE_KIND_UPDATE,
                                                           STR_STORAGE_KIND_GAME, STR_STORAGE_KIND_GAME };
    static char subtitle[128], pickedCount[48], pickedSize[32];
    int picked = 0;
    unsigned long long pickedBytes = 0, total = 0;
    for (int i = 0; i < g_storagePartCount; ++i)
    {
        const StoragePart &part = g_storageParts[i];
        StorageListRowView &v = g_storagePartViews[i];
        v.name = part.name;
        v.size = g_storagePartSize[i];
        // Which drive too, when they're all listed.
        if (shell.storagePartsDrive < 0)
            _snprintf(g_storagePartDetail[i], sizeof(g_storagePartDetail[i]), "%s" STORE_MIDDOT "%s",
                      Tr(kKindIds[part.kind]), StorageDriveName(part.drive));
        else
            _snprintf(g_storagePartDetail[i], sizeof(g_storagePartDetail[i]), "%s", Tr(kKindIds[part.kind]));
        g_storagePartDetail[i][sizeof(g_storagePartDetail[i]) - 1] = '\0';
        v.detail = g_storagePartDetail[i];
        v.checked = g_storagePartChecked[i];
        v.leftover = false;
        v.libraryIndex = (g_storagePartsLibrary < lib.count) ? g_storagePartsLibrary : -1;
        v.titleId = part.titleId;
        v.artIndex = part.art != NULL ? i : -1;
        total += part.bytes;
        if (v.checked)
        {
            picked++;
            pickedBytes += part.bytes;
        }
    }

    // "Hdd1 · 9.4 GB"
    char totalText[32];
    StorageBytes(total, totalText, sizeof(totalText));
    // The drives it's on: one, or each that has a part.
    char device[48] = "";
    for (int d = 0; d < STORAGE_MAX_DRIVES; ++d)
    {
        bool on = (d == shell.storagePartsDrive);
        for (int i = 0; i < g_storagePartCount && shell.storagePartsDrive < 0 && !on; ++i)
            on = g_storageParts[i].drive == d;
        if (!on)
            continue;
        const size_t len = strlen(device);
        _snprintf(device + len, sizeof(device) - len, "%s%s", len > 0 ? ", " : "", StorageDriveName(d));
    }
    device[sizeof(device) - 1] = '\0';
    _snprintf(subtitle, sizeof(subtitle), "%s" STORE_MIDDOT "%s", device, totalText);
    subtitle[sizeof(subtitle) - 1] = '\0';

    TrCount(pickedCount, sizeof(pickedCount), STR_STORAGE_SELECTED_ONE, STR_STORAGE_SELECTED, picked);
    StorageBytes(pickedBytes, pickedSize, sizeof(pickedSize));

    StorageListView view;
    memset(&view, 0, sizeof(view));
    view.games = lib.games;
    view.gameCount = lib.count;
    view.title = g_storagePartsName;
    view.subtitle = subtitle;
    view.rows = g_storagePartViews;
    view.count = g_storagePartCount;
    view.selected = shell.storagePartsSelected;
    view.scroll = shell.storagePartsScroll;
    view.emptyLine = Tr(STR_STORAGE_PARTS_EMPTY);
    view.pickedCount = pickedCount;
    view.pickedSize = pickedSize;
    // The note talks about the game - only true when the game is one of the
    // parts. Without it (from Leftover DLC and updates), say what's here.
    bool hasGame = false;
    for (int i = 0; i < g_storagePartCount; ++i)
        hasGame = hasGame || g_storageParts[i].kind == STORAGE_GAME || g_storageParts[i].kind == STORAGE_DISC_INSTALL;
    view.note = Tr(hasGame ? STR_STORAGE_PARTS_NOTE : STR_STORAGE_PARTS_NOTE_NO_GAME);
    return view;
}

// Whether this title has a job still in the queue: its download writes
// where a removal would delete.
static bool StorageTitleInQueue(unsigned long titleId)
{
    static QueueJobSnapshot jobs[MAX_QUEUE_ROWS];
    int n = SnapshotDownloadQueue(jobs, MAX_QUEUE_ROWS);
    n += SnapshotDiscJobs(jobs + n, MAX_QUEUE_ROWS - n);
    n += SnapshotGameJobs(jobs + n, MAX_QUEUE_ROWS - n);
    for (int j = 0; j < n; ++j)
    {
        if (jobs[j].state != QUEUE_FINISHED && jobs[j].titleId == titleId)
            return true;
    }
    return false;
}

// Manage on a game page, or in a game's Options: its parts on every drive,
// over the page - B comes back to it.
static void ManageGameStorage(Shell &shell, const Library &lib, const char *gamesPath, unsigned long titleId,
                              const char *name)
{
    BeginStorageScan(lib, gamesPath); // the overview's numbers, for when Storage is next opened
    shell.storageReturn = shell.page;
    shell.storageFromGame = true;
    shell.storageFromRing = false;
    shell.page = SHELL_PAGE_STORAGE;
    shell.sidebarFocused = false;
    shell.storageList = false;
    shell.storageParts = true;
    shell.storagePartsTitle = titleId;
    shell.storagePartsDrive = -1;
    shell.storagePartsSelected = 0;
    shell.storagePartsScroll = 0;
    const InstalledGame *game = LibraryGameByTitleId(lib, titleId);
    g_storagePartsLibrary = game != NULL ? (int)(game - lib.games) : -1;
    SetStoragePartsIndie(game);
    _snprintf(g_storagePartsName, sizeof(g_storagePartsName), "%s", name != NULL ? name : "");
    g_storagePartsName[sizeof(g_storagePartsName) - 1] = '\0';
    ReadStorageParts(shell);
}

static void LeaveStorageParts(Shell &shell)
{
    shell.storageParts = false;
    if (shell.storageFromGame)
    {
        // The game page it was opened from, still open under it.
        shell.storageFromGame = false;
        shell.page = shell.storageReturn;
        if (g_storagePartCount == 0)
        {
            // Nothing left: Manage is gone, and a game the Store hasn't
            // got has no page without it.
            shell.storeGameFocus = STORE_GAME_FOCUS_BUTTONS;
            if (shell.page == SHELL_PAGE_LIBRARY && StoreVersionCount() == 0)
                shell.libraryInGame = false;
        }
    }
}

// X: the ticked parts removed, once confirmed. True if the screen was taken over.
static bool RemoveTickedParts(Shell &shell, const Library &lib, const char *gamesPath)
{
    int picked = 0, first = -1;
    unsigned long long bytes = 0;
    bool game = false;
    for (int i = 0; i < g_storagePartCount; ++i)
    {
        if (!g_storagePartChecked[i])
            continue;
        if (first < 0)
            first = i;
        picked++;
        bytes += g_storageParts[i].bytes;
        game = game || g_storageParts[i].kind == STORAGE_GAME || g_storageParts[i].kind == STORAGE_DISC_INSTALL;
    }
    if (picked == 0)
        return false;

    if (StorageTitleInQueue(shell.storagePartsTitle))
    {
        char heading[192];
        TrFormat(heading, sizeof(heading), STR_STORAGE_IN_QUEUE, g_storagePartsName);
        ShowShellToast(heading, Tr(STR_STORAGE_IN_QUEUE_DETAIL), UI_TOAST_ERROR);
        return false;
    }

    char size[32], message[256];
    StorageBytes(bytes, size, sizeof(size));
    TrCount(message, sizeof(message), STR_STORAGE_REMOVE_ONE, STR_STORAGE_REMOVE_PARTS_MANY, picked,
            g_storageParts[first].name, size);
    // The page's note is right above it already; saying it again here was
    // only noise. Saves are what someone wants to hear about.
    if (!ShowConfirmUI(Tr(STR_STORAGE_REMOVE_HEADING), message, Tr(STR_STORAGE_SAVES_KEPT), Tr(STR_REMOVE)))
        return true;

    unsigned long long freed = 0;
    bool ok = true;
    for (int i = 0; i < g_storagePartCount; ++i)
    {
        if (!g_storagePartChecked[i])
            continue;
        RenderStatusFrame(Tr(STR_UNINSTALLING), g_storageParts[i].name, NULL);
        ok = RemoveStoragePart(g_storageParts[i], &freed) && ok;
    }
    g_storageRemovals++;
    RecheckInstalledZips(); // so the Store stops calling it installed

    char heading[192];
    TrCount(heading, sizeof(heading), STR_STORAGE_REMOVED_ONE, STR_STORAGE_REMOVED_PARTS_MANY, picked,
            g_storageParts[first].name);
    StorageBytes(freed, size, sizeof(size));
    TrFormat(message, sizeof(message), STR_STORAGE_FREED, size);
    ShowShellToast(ok ? heading : Tr(STR_STORAGE_NOT_ALL_DELETED), message, ok ? UI_TOAST_SUCCESS : UI_TOAST_ERROR);

    if (game)
        shell.rescanLibrary = true;
    BeginStorageScan(lib, gamesPath);

    // What's left of it; nothing left, back to where it came from.
    ReadStorageParts(shell);
    if (g_storagePartCount == 0)
        LeaveStorageParts(shell);
    return true;
}

static bool StoragePartsInput(Shell &shell, const UiInput &input, const Library &lib, const char *gamesPath)
{
    const WORD pressed = input.pressed;
    if (pressed & XINPUT_GAMEPAD_B)
    {
        LeaveStorageParts(shell);
        return false;
    }
    StepSelection(input.nav, g_storagePartCount, shell.storagePartsSelected);

    if ((pressed & XINPUT_GAMEPAD_A) && shell.storagePartsSelected < g_storagePartCount)
    {
        g_storagePartChecked[shell.storagePartsSelected] = !g_storagePartChecked[shell.storagePartsSelected];
        PlayUiSound(UI_SOUND_SELECT);
    }
    else if ((pressed & XINPUT_GAMEPAD_Y) && g_storagePartCount > 0)
    {
        bool all = true;
        for (int i = 0; i < g_storagePartCount && all; ++i)
            all = g_storagePartChecked[i];
        for (int i = 0; i < g_storagePartCount; ++i)
            g_storagePartChecked[i] = !all;
        PlayUiSound(UI_SOUND_SELECT);
    }
    else if (pressed & XINPUT_GAMEPAD_X)
        return RemoveTickedParts(shell, lib, gamesPath);
    return false;
}

static int StoragePartsHints(const Shell &shell, UiHint *hints, int hintCount)
{
    int picked = 0;
    bool all = g_storagePartCount > 0;
    for (int i = 0; i < g_storagePartCount; ++i)
    {
        picked += g_storagePartChecked[i] ? 1 : 0;
        all = all && g_storagePartChecked[i];
    }
    if (g_storagePartCount > 0 && shell.storagePartsSelected < g_storagePartCount)
        hintCount = AddHint(hints, hintCount, UI_BUTTON_A,
                            g_storagePartChecked[shell.storagePartsSelected] ? TrW(STR_STORAGE_DESELECT) : TrW(STR_SELECT));
    if (picked > 0)
        hintCount = AddHint(hints, hintCount, UI_BUTTON_X, TrW(STR_STORAGE_REMOVE_SELECTED), TrW(STR_REMOVE));
    if (g_storagePartCount > 0)
        hintCount = AddHint(hints, hintCount, UI_BUTTON_Y, all ? TrW(STR_STORAGE_CLEAR_SELECTION) : TrW(STR_STORAGE_SELECT_ALL));
    hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_BUTTON_BACK));
    return hintCount;
}

// The list's input. True if something took over the screen.
static bool StorageListInput(Shell &shell, const UiInput &input, const Library &lib, const char *gamesPath)
{
    const WORD pressed = input.pressed;
    if (pressed & XINPUT_GAMEPAD_B)
    {
        shell.storageList = false;
        return false;
    }
    StepSelection(input.nav, g_storageRowCount, shell.storageListSelected);

    // START, the dashboard's Menu button: the row's game, a part at a time.
    if ((pressed & XINPUT_GAMEPAD_START) && shell.storageListSelected < g_storageRowCount)
    {
        OpenStorageParts(shell, g_storageRows[shell.storageListSelected]);
        return true;
    }

    if ((pressed & XINPUT_GAMEPAD_A) && shell.storageListSelected < g_storageRowCount)
    {
        g_storageRows[shell.storageListSelected].checked = !g_storageRows[shell.storageListSelected].checked;
        PlayUiSound(UI_SOUND_SELECT);
    }
    else if ((pressed & XINPUT_GAMEPAD_Y) && g_storageRowCount > 0)
    {
        // All, or none once they all are.
        bool all = true;
        for (int i = 0; i < g_storageRowCount && all; ++i)
            all = g_storageRows[i].checked;
        for (int i = 0; i < g_storageRowCount; ++i)
            g_storageRows[i].checked = !all;
        PlayUiSound(UI_SOUND_SELECT);
    }
    else if (pressed & XINPUT_GAMEPAD_X)
        return RemoveTickedStorage(shell, lib, gamesPath);
    return false;
}

// The hints the list shows for where it is.
static int StorageListHints(const Shell &shell, UiHint *hints, int hintCount)
{
    int picked = 0;
    bool all = g_storageRowCount > 0;
    for (int i = 0; i < g_storageRowCount; ++i)
    {
        picked += g_storageRows[i].checked ? 1 : 0;
        all = all && g_storageRows[i].checked;
    }
    if (g_storageRowCount > 0 && shell.storageListSelected < g_storageRowCount)
        hintCount = AddHint(hints, hintCount, UI_BUTTON_A,
                            g_storageRows[shell.storageListSelected].checked ? TrW(STR_STORAGE_DESELECT) : TrW(STR_SELECT));
    if (picked > 0)
        hintCount = AddHint(hints, hintCount, UI_BUTTON_X, TrW(STR_STORAGE_REMOVE_SELECTED), TrW(STR_REMOVE));
    if (g_storageRowCount > 0)
        hintCount = AddHint(hints, hintCount, UI_BUTTON_Y, all ? TrW(STR_STORAGE_CLEAR_SELECTION) : TrW(STR_STORAGE_SELECT_ALL));
    if (g_storageRowCount > 0)
        hintCount = AddHint(hints, hintCount, UI_BUTTON_START, TrW(STR_STORAGE_MANAGE_GAME), TrW(STR_STORAGE_MANAGE_SHORT));
    hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_BUTTON_BACK));
    return hintCount;
}


// The DLC pack or title update picker, over whichever page opened it: a
// search in progress or what it found.
// A game's page, over the Store or the library, with the buttons that apply
// to what has focus.
static void RenderGamePageFrame(Shell &shell, const Library &lib, UiHint *hints, int hintCount)
{
    if (!shell.sidebarFocused)
    {
        const int f = shell.storeGameFocus;
        if (f >= STORE_GAME_FOCUS_SIMILAR)
            hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_VIEW_GAME), TrW(STR_VIEW));
        else if (f == STORE_GAME_FOCUS_BUTTONS && StoreVersionCount() > 0)
        {
            float fraction = 0.0f;
            bool partial = false;
            const StoreInstallState state = StoreVersionState(lib, shell.storeVersionChosen, &fraction, &partial);
            if (GamePagePlays(shell, lib))
                hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_PLAY));
            else if (state == STORE_INSTALL_QUEUED || state == STORE_INSTALL_INSTALLING)
                hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_VIEW_IN_QUEUE), TrW(STR_NAV_QUEUE));
            else if (state == STORE_INSTALL_AVAILABLE)
                hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_INSTALL));
        }
        else if (f == STORE_GAME_FOCUS_BUTTONS + STORE_GAME_BUTTON_VERSIONS)
            hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_STORE_VERSIONS));
        else if (f == STORE_GAME_FOCUS_BUTTONS + STORE_GAME_BUTTON_DLC && !StoreGameIsIndie() && !StoreGameIsXbox())
            hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_DLC));
        else if (f == STORE_GAME_FOCUS_BUTTONS + STORE_GAME_BUTTON_UPDATES && !StoreGameIsIndie() && !StoreGameIsXbox())
            hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_TITLE_UPDATES), TrW(STR_UPDATES));
        else if (f == STORE_GAME_FOCUS_BUTTONS + STORE_GAME_BUTTON_MANAGE)
            hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_STORAGE_MANAGE_GAME), TrW(STR_STORAGE_MANAGE_SHORT));
        hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_BUTTON_BACK));
    }

    StoreGameView view = MakeStoreGameView(shell, lib);
    RenderStoreGameFrame(view, hints, hintCount);
    shell.storeGameFocus = view.focus;
    shell.storeSimilarScroll = view.similarScroll;
    shell.storeGameScroll = view.scroll;
}

// The header from keys already saved, asking for nothing. Restoring the queue
// at launch must not stop to prompt: a console whose keys have gone simply
// has nothing to restore from archive.org, and says so when the jobs fail.
static bool QuietAuthHeader(char *out, unsigned long long outSize)
{
    out[0] = '\0';

    std::string accessKey, secretKey;
    if (!LoadSavedKeys(accessKey, secretKey))
    {
        dprintf("[queue] no saved keys - anything kept from archive.org will need them\n");
        return false;
    }

    return BuildIas3AuthHeader(accessKey, secretKey, out, outSize);
}

// The auth header is built once and kept, and only rebuilt after the keys
// change or archive.org refuses them.
static bool EnsureAuthHeader(bool &haveAuth, char *authHeader, unsigned long long authHeaderSize)
{
    if (haveAuth)
        return true;

    // Nothing is drawn for saved keys - reading them is instant, and a frame
    // here only flashed up between A and the toast. GetArchiveOrgAuthHeader
    // draws its own screens when there's something to ask.
    //
    // GetArchiveOrgAuthHeader explains its own failures on screen, so nothing
    // more is shown here - a second message would only repeat it.
    if (!GetArchiveOrgAuthHeader(authHeader, authHeaderSize))
        return false;

    haveAuth = true;
    return true;
}

// Startup timing: each step's time and the total since main() began, so a
// launch log shows where the wait before the library goes.
static double g_startupStart = 0.0;
static double g_startupLast = 0.0;

static void StartupStep(const char *step)
{
    const double now = ImageTimerMs();
    dprintf("[timing] startup: %s %.1f ms (%.1f ms since launch)\n", step, now - g_startupLast, now - g_startupStart);
    g_startupLast = now;
}

// What startup reads off the UI thread: the library, which games have DLC or
// an update installed, and the Store's rows. Seconds on a hard drive, nearly
// all of it waiting on the disk.
//
// With no Library.cache, all of it is behind the loading screen, read into
// lib. With one, lib is already the cached list, so the loading screen waits
// only for the Store's rows; the library is then read into fresh while the
// app runs, and the shell loop swaps it in if anything changed.
struct StartupLoad
{
    Library *lib;
    Library *fresh;   // NULL with no cache
    bool keepCache;   // AutoScan off and a cache: the drive isn't read at all
    const char *gamesPath;
    LibraryFolders folders;
    volatile LONG ready;     // the loading screen can end
    volatile LONG freshRead; // fresh is read, and lib can be compared with it
};

static DWORD WINAPI StartupLoadEntry(LPVOID param)
{
    StartupLoad &load = *(StartupLoad *)param;
    Library &lib = load.fresh != NULL ? *load.fresh : *load.lib;

    const bool cached = load.fresh != NULL || load.keepCache;
    const double start = ImageTimerMs();
    if (cached)
    {
        BuildStoreRows();
        InterlockedExchange(&load.ready, 1);
    }
    const double rows = ImageTimerMs();
    if (!load.keepCache)
        ReadLibrary(lib, load.folders);
    const double read = ImageTimerMs();
    if (!cached)
    {
        BuildStoreRows();
        InterlockedExchange(&load.ready, 1);
    }
    else if (load.fresh != NULL)
    {
        InterlockedExchange(&load.freshRead, 1);
    }
    dprintf("[timing] startup thread%s: library %.1f, Store rows %.1f ms\n",
            load.keepCache ? " (AutoScan off: the cached library as it is)"
            : load.fresh != NULL ? " (behind the cached library)" : "", read - rows,
            cached ? rows - start : ImageTimerMs() - read);

    // The Apps and Homebrew pages last, with the app already up.
    const double shelvesStart = ImageTimerMs();
    for (int s = 0; s < SHELF_COUNT; ++s)
        ScanShelf(g_shelves[s]);
    InterlockedExchange(&g_shelvesRead, 1);
    dprintf("[timing] startup thread: apps, homebrew and emulators %.1f ms (%d + %d + %d)\n",
            ImageTimerMs() - shelvesStart, g_shelves[SHELF_APPS].count, g_shelves[SHELF_HOMEBREW].count,
            g_shelves[SHELF_EMULATORS].count);
    return 0;
}

// Whether two reads of the library found the same: the same games, at the same
// paths.
static bool SameLibrary(const Library &a, const Library &b, int folderCount)
{
    if (a.count != b.count || memcmp(a.folderFound, b.folderFound, folderCount * sizeof(int)) != 0)
        return false;
    for (int i = 0; i < a.count; ++i)
    {
        const InstalledGame &x = a.games[i], &y = b.games[i];
        if (x.titleId != y.titleId || x.contentType != y.contentType || x.folder != y.folder ||
            strcmp(x.packagePath, y.packagePath) != 0 || strcmp(x.displayName, y.displayName) != 0)
            return false;
    }
    return true;
}

// The library read behind the cached one, once it's done: swapped in if it
// differs, keeping the selected game selected - unless the library was
// scanned again meanwhile, which is newer.
// A freshly read library becomes the live one: the selection stays on the
// same game, the covers are asked for again, and `fresh` is left empty with
// its buffer kept for the next read. Nothing happens if the drive turned out
// to agree with what's already on screen.
static void AdoptLibrary(Shell &shell, Library &lib, Library &fresh, const char *gamesPath)
{
    if (lib.folders.count == fresh.folders.count && SameLibrary(lib, fresh, fresh.folders.count))
    {
        dprintf("[library cache] the drive agrees with it\n");
        FreeInstalledGames(fresh.games, fresh.count);
        fresh.count = 0;
        return;
    }

    dprintf("[library cache] the drive has changed: %d games, were %d\n", fresh.count, lib.count);
    const int discItems = shell.hasDisc ? 1 : 0;
    const int was = shell.librarySelected - discItems;
    const unsigned long selectedTitle = (was >= 0 && was < lib.count) ? lib.games[was].titleId : 0;

    ReleaseGameListIcons();
    FreeInstalledGames(lib.games, lib.count);
    InstalledGame *spare = lib.games;
    lib.games = fresh.games;
    lib.count = fresh.count;
    memcpy(lib.folderFound, fresh.folderFound, sizeof(lib.folderFound));
    memcpy(&lib.folders, &fresh.folders, sizeof(lib.folders));
    fresh.games = spare;
    fresh.count = 0;

    if (selectedTitle != 0)
    {
        for (int i = 0; i < lib.count; ++i)
            if (lib.games[i].titleId == selectedTitle)
                shell.librarySelected = discItems + i;
    }
    if (shell.librarySelected > discItems + lib.count - 1)
        shell.librarySelected = discItems + lib.count - 1;
    if (shell.librarySelected < 0)
        shell.librarySelected = 0;

    RequestLibraryCovers(lib);
    SaveLibrary(lib, gamesPath);
    StartIconSync(lib.games, lib.count);
    shell.stale = true;
}

static void TakeFreshLibrary(Shell &shell, Library &lib, Library &fresh, const char *gamesPath)
{
    if (g_libraryGeneration != 0)
    {
        dprintf("[library cache] the library was read again meanwhile; the startup read is dropped\n");
        FreeInstalledGames(fresh.games, fresh.count);
        fresh.count = 0;
        return;
    }
    AdoptLibrary(shell, lib, fresh, gamesPath);
}

// ---------------------------------------------------------------------------
// Syncing missing icons in the background
// ---------------------------------------------------------------------------
//
// A game installed while offline (or when image.xboxlive.com was unreachable)
// ends up with no icon in its GOD header - the dashboard shows a placeholder.
// At startup, after the library is on screen, a worker thread walks every GOD
// package, and for any whose header still has no icon it fetches one from Xbox
// Live and patches it in. No UI, no progress bar - each patch is one HTTP
// request (~1 KB) followed by one header rewrite (~44 KB).

struct IconSyncState
{
    char  *paths;      // null-separated packagePath strings, one block
    unsigned long *titleIds;
    int    count;
    HANDLE thread;
    volatile LONG done;
};

static IconSyncState g_iconSync;

static DWORD WINAPI IconSyncEntry(void *param)
{
    IconSyncState *s = (IconSyncState *)param;
    static unsigned char icon[GOD_ICON_MAX];
    const char *p = s->paths;
    for (int i = 0; i < s->count; ++i, p += strlen(p) + 1)
    {
        unsigned long iconSize = 0;
        if (FetchTitleIcon(s->titleIds[i], icon, sizeof(icon), &iconSize) && iconSize > 0)
        {
            if (GodPatchIcon(p, icon, iconSize))
                dprintf("[icon sync] patched icon for title %08lx\n", s->titleIds[i]);
        }
    }
    free(s->paths);
    free(s->titleIds);
    s->paths   = NULL;
    s->titleIds = NULL;
    s->count   = 0;
    InterlockedExchange(&s->done, 1);
    return 0;
}

// Queues a background icon-sync pass over `games`. Skips games that already
// have an icon (either thumbnail slot populated), folders, and OG Xbox titles
// (content type 0x00005000, which the Xbox Live icon endpoint won't have).
// Safe to call more than once: if a sync is already running it is left alone.
static void StartIconSync(const InstalledGame *games, int count)
{
    if (g_iconSync.thread != NULL &&
        InterlockedCompareExchange(&g_iconSync.done, 0, 0) == 0)
        return; // still running

    if (g_iconSync.thread != NULL)
    {
        CloseHandle(g_iconSync.thread);
        g_iconSync.thread = NULL;
    }

    // Build lists of paths + title IDs that need icons.
    int need = 0;
    size_t pathBytes = 0;
    for (int i = 0; i < count; ++i)
    {
        const InstalledGame &g = games[i];
        if (g.folder) continue;
        if (g.contentType != GOD_CONTENT_GAMES_ON_DEMAND &&
            g.contentType != GOD_CONTENT_XBOX_ORIGINAL) continue;
        if (g.titleThumbnailSize > 0 || g.contentThumbnailSize > 0) continue;
        need++;
        pathBytes += strlen(g.packagePath) + 1;
    }
    dprintf("[icon sync] %d of %d installed game(s) missing an icon\n", need, count);
    if (need == 0)
        return;

    char *paths = (char *)malloc(pathBytes);
    unsigned long *ids = (unsigned long *)malloc(need * sizeof(unsigned long));
    if (paths == NULL || ids == NULL) { free(paths); free(ids); return; }

    char *dst = paths;
    int idx = 0;
    for (int i = 0; i < count; ++i)
    {
        const InstalledGame &g = games[i];
        if (g.folder) continue;
        if (g.contentType != GOD_CONTENT_GAMES_ON_DEMAND &&
            g.contentType != GOD_CONTENT_XBOX_ORIGINAL) continue;
        if (g.titleThumbnailSize > 0 || g.contentThumbnailSize > 0) continue;
        size_t len = strlen(g.packagePath) + 1;
        memcpy(dst, g.packagePath, len);
        dst += len;
        ids[idx++] = g.titleId;
    }

    g_iconSync.paths    = paths;
    g_iconSync.titleIds = ids;
    g_iconSync.count    = need;
    InterlockedExchange(&g_iconSync.done, 0);
    g_iconSync.thread = CreateThread(NULL, 64 * 1024, IconSyncEntry, &g_iconSync, 0, NULL);
    // With the startup loader: reading packages, clear of the UI's core 0.
    if (g_iconSync.thread != NULL)
        XSetThreadProcessor(g_iconSync.thread, 2);
    if (g_iconSync.thread == NULL)
    {
        free(paths); free(ids);
        g_iconSync.paths = NULL; g_iconSync.titleIds = NULL; g_iconSync.count = 0;
    }
}

// ---------------------------------------------------------------------------
// Reading the library again without stopping the app
// ---------------------------------------------------------------------------
//
// An install finishing leaves the drive out of step with what's on screen.
// Reading it again takes a couple of seconds on a large library, and used to
// take the whole screen while it did. It runs on a worker thread instead,
// into a library of its own - the shape the startup read already uses - so
// the page carries on, with "Refreshing library" in the footer until the new
// one can be swapped in. Nothing is shared with the worker: it writes only
// to its own library, and the swap happens here.

struct LibraryRescan
{
    Library fresh;
    LibraryFolders folders;
    volatile LONG done;
    HANDLE thread;
    bool running;
    bool again;     // asked for again while one was going
    int generation; // what g_libraryGeneration was when it started
    bool announce;  // a toast when it's done: asked for in Settings, or asked again by it while one was going
    bool library;   // what this read reads: the library's folders,
    bool shelves;   // the Apps, Homebrew and Emulators pages' folders, or both
    bool againLibrary, againShelves; // what the read asked for meanwhile reads
};



static LibraryRescan g_rescan = { 0 };

static DWORD WINAPI LibraryRescanEntry(LPVOID param)
{
    LibraryRescan &r = *(LibraryRescan *)param;
    if (r.library)
        ReadLibrary(r.fresh, r.folders);
    if (r.shelves)
    {
        int folders = 0;
        for (int s = 0; s < SHELF_COUNT; ++s)
            folders += g_shelfFresh[s].pathCount;
        ScanProgressBegin(folders, true);
        for (int s = 0; s < SHELF_COUNT; ++s)
            ScanShelf(g_shelfFresh[s]);
        ScanProgressEnd();
    }
    InterlockedExchange(&r.done, 1);
    return 0;
}

// False if it couldn't start one, and the caller should read the drive the
// slow way instead. library and shelves: which folders - the library's, the
// Apps, Homebrew and Emulators pages', or both. The pages' only once the
// startup thread has read them (g_shelvesRead).
static bool StartLibraryRescan(const char *gamesPath, bool library = true, bool shelves = false)
{
    if (g_rescan.running)
    {
        g_rescan.again = true;
        g_rescan.againLibrary = g_rescan.againLibrary || library;
        g_rescan.againShelves = g_rescan.againShelves || shelves;
        return true;
    }

    // settings.txt is read here, on the UI thread, and the paths handed over:
    // the worker must not touch anything this thread may be reading.
    BuildLibraryFolders(gamesPath);
    for (int s = 0; shelves && s < SHELF_COUNT; ++s)
        ReadShelfFolders(g_shelfFresh[s], s);
    if (shelves)
        g_shelfPathsNewer = true;
    g_rescan.library = library;
    g_rescan.shelves = shelves;

    if (g_rescan.fresh.games == NULL)
        g_rescan.fresh.games = (InstalledGame *)malloc(sizeof(InstalledGame) * MAX_INSTALLED_GAMES);
    if (g_rescan.fresh.games == NULL)
        return false;
    g_rescan.fresh.count = 0;

    memcpy(&g_rescan.folders, &g_libraryFolders, sizeof(g_rescan.folders));

    g_rescan.generation = g_libraryGeneration;
    InterlockedExchange(&g_rescan.done, 0);
    g_rescan.thread = CreateThread(NULL, 0, LibraryRescanEntry, &g_rescan, 0, NULL);
    // With the startup loader: reading packages, clear of the UI's core 0.
    if (g_rescan.thread != NULL)
        XSetThreadProcessor(g_rescan.thread, 2);
    if (g_rescan.thread == NULL)
    {
        dprintf("[library] no thread to read the drive on; reading it here instead\n");
        return false;
    }

    g_rescan.running = true;
    SetShellBusy(Tr(STR_REFRESHING_LIBRARY));
    return true;
}

// How a finished read differs from the library on screen, for its toast:
// games in it that weren't, and games that were that aren't.
static void CompareLibraries(const Library &before, const Library &after, int *added, int *removed)
{
    *added = 0;
    *removed = 0;
    for (int pass = 0; pass < 2; ++pass)
    {
        const Library &a = pass == 0 ? after : before;
        const Library &b = pass == 0 ? before : after;
        for (int i = 0; i < a.count; ++i)
        {
            bool found = false;
            for (int j = 0; j < b.count && !found; ++j)
                found = a.games[i].titleId == b.games[j].titleId &&
                        strcmp(a.games[i].packagePath, b.games[j].packagePath) == 0;
            if (!found)
                (pass == 0 ? *added : *removed)++;
        }
    }
}

// The toast after a read: how many games, what's new or gone, and what
// couldn't be read. always: even when nothing changed - it was asked for.
static void AnnounceScan(const Library &before, const Library &after, bool always)
{
    int added = 0, removed = 0;
    CompareLibraries(before, after, &added, &removed);
    ScanProgressSnapshot progress;
    ScanProgressGet(&progress);
    if (!always && added == 0 && removed == 0)
        return;

    char message[192], part[64];
    TrCount(message, sizeof(message), STR_COUNT_GAME, STR_COUNT_GAMES, after.count);
    message[sizeof(message) - 1] = '\0';
    if (added > 0)
    {
        TrFormat(part, sizeof(part), STR_SCAN_N_NEW, TrNum(added));
        part[sizeof(part) - 1] = '\0';
        const size_t used = strlen(message);
        _snprintf(message + used, sizeof(message) - used, SETTINGS_MIDDOT "%s", part);
    }
    if (removed > 0)
    {
        TrFormat(part, sizeof(part), STR_SCAN_N_GONE, TrNum(removed));
        part[sizeof(part) - 1] = '\0';
        const size_t used = strlen(message);
        _snprintf(message + used, sizeof(message) - used, SETTINGS_MIDDOT "%s", part);
    }
    if (progress.skipped > 0)
    {
        TrFormat(part, sizeof(part), STR_SCAN_N_UNREADABLE, TrNum(progress.skipped));
        part[sizeof(part) - 1] = '\0';
        const size_t used = strlen(message);
        _snprintf(message + used, sizeof(message) - used, SETTINGS_MIDDOT "%s", part);
    }
    message[sizeof(message) - 1] = '\0';
    dprintf("[library] scan done: %d games, %d new, %d gone, %d couldn't be read\n", after.count, added, removed,
            progress.skipped);
    ShowShellToast(Tr(always ? STR_LIBRARY_SCANNED : STR_LIBRARY_UPDATED), message,
                   progress.skipped > 0 ? UI_TOAST_INFO : UI_TOAST_SUCCESS);
}

// Swaps a finished read in. Call once a frame.
static void PollLibraryRescan(Shell &shell, Library &lib, const char *gamesPath)
{
    if (!g_rescan.running || InterlockedCompareExchange(&g_rescan.done, 0, 0) == 0)
        return;

    CloseHandle(g_rescan.thread);
    g_rescan.thread = NULL;
    g_rescan.running = false;

    if (g_rescan.shelves)
    {
        // Selection and scroll start again, as they did when the pages were
        // read in place.
        for (int s = 0; s < SHELF_COUNT; ++s)
            memcpy(&g_shelves[s], &g_shelfFresh[s], sizeof(Shelf));
        g_shelfPathsNewer = false;
        RequestLibraryCovers(lib); // theirs are asked for after the library's
        if (shell.storeInHomebrew)
            RefreshHomebrewPage(); // what's installed now
        shell.stale = true;
    }

    if (!g_rescan.library)
    {
        // Only the pages were read.
    }
    else if (g_libraryGeneration != g_rescan.generation)
    {
        // Settings changed the folders and read the drive itself while this
        // was going: what came back is for the folders as they were.
        dprintf("[library] the folders changed while the drive was being read; that read is dropped\n");
        FreeInstalledGames(g_rescan.fresh.games, g_rescan.fresh.count);
        g_rescan.fresh.count = 0;
    }
    else
    {
        // Said only for the last of a run of reads: the one after it is
        // newer, and would say it again.
        if (g_rescan.announce && !(g_rescan.again && g_rescan.againLibrary))
            AnnounceScan(lib, g_rescan.fresh, true);
        g_libraryGeneration++;
        AdoptLibrary(shell, lib, g_rescan.fresh, gamesPath);
        shell.stale = true;
    }
    shell.settingsStale = true; // the folders' counts

    // Another install finished while that one was going.
    if (g_rescan.again)
    {
        g_rescan.again = false;
        const bool library = g_rescan.againLibrary, shelves = g_rescan.againShelves;
        g_rescan.againLibrary = g_rescan.againShelves = false;
        if (StartLibraryRescan(gamesPath, library, shelves))
            return;
    }
    g_rescan.announce = false;
    SetShellBusy(NULL);
}

// A read asked for in Settings: behind the page, with a toast at the end.
static void RequestAnnouncedRescan(Shell &shell)
{
    shell.rescanLibrary = true;
    g_rescan.announce = true;
}

// The label under the clock while the library's folders are read: which of
// them, and how many games so far. Once a frame; settingsReading is the
// Settings page, whose folder rows follow it too.
static void ShowScanProgress(Shell &shell, bool reading)
{
    static bool shown = false;
    static DWORD lastSettings = 0;
    if (!reading)
    {
        if (shown && !g_rescan.running)
            SetShellBusy(NULL);
        shown = false;
        return;
    }

    ScanProgressSnapshot progress;
    ScanProgressGet(&progress);
    char label[96];
    if (!progress.running)
    {
        _snprintf(label, sizeof(label), "%s", Tr(STR_REFRESHING_LIBRARY));
    }
    else
    {
        char games[48];
        TrCount(games, sizeof(games), STR_COUNT_GAME, STR_COUNT_GAMES, progress.games);
        games[sizeof(games) - 1] = '\0';
        if (progress.apps)
            TrFormat(label, sizeof(label), STR_SCANNING_APPS_OF, TrNum(progress.folder + 1),
                     TrNum(progress.folderCount));
        else if (progress.folderCount > 1)
            TrFormat(label, sizeof(label), STR_SCANNING_LIBRARY_OF, TrNum(progress.folder + 1),
                     TrNum(progress.folderCount), games);
        else
            TrFormat(label, sizeof(label), STR_SCANNING_LIBRARY, games);
    }
    label[sizeof(label) - 1] = '\0';
    SetShellBusy(label);
    shown = true;

    // The folder rows say which one is being read; a few times a second is
    // plenty, and rebuilding the page is cheap.
    if (shell.page == SHELL_PAGE_SETTINGS && GetTickCount() - lastSettings > 300)
    {
        lastSettings = GetTickCount();
        shell.settingsStale = true;
    }
}

// A first start - no settings.txt yet - begins with the look new users get:
// medium text, Portrait tiles, and Home as a carousel of every game. The
// theme (Xbox Series), its green accent and the game's art behind Home are
// already what an unset setting means. Written rather than made the unset
// meaning, so anyone already using Omni360 keeps what they see.
static void WriteNewUserDefaults()
{
    SettingsIn in;
    if (OpenSettings(in))
        return;
    const bool ok = SetSettingsValue(TEXT_SIZE_KEY, kTextSizeNames[UI_TEXT_MEDIUM]) &&
                    SetSettingsValue(TILE_STYLE_KEY, kTileStyleNames[UI_TILE_PORTRAIT]) &&
                    SetSettingsValue(HOME_VIEW_KEY, kHomeViewNames[HOME_VIEW_GAMES]);
    dprintf("First start: new user defaults %s\n", ok ? "written" : "NOT written");
}

// Home's old row of recent games ("home-view: recent", or unset) is now the
// carousel's Recent preset: the same row, built from the carousel's own
// settings. Once, for anyone still on it: the preset's look in place of the
// carousel's (which the old row never showed - all but what its games are
// drawn as), its browsing, and the row back at Home's foot.
static void MigrateRecentHomeView()
{
    char view[16];
    GetSettingsShort(HOME_VIEW_KEY, view, sizeof(view));
    if (view[0] != '\0' && _stricmp(view, "recent") != 0)
        return;
    static const char *const kLookKeys[] = {
        "carousel-direction: ", "carousel-focus: ", "carousel-place: ", "carousel-align: ", "carousel-size: ",
        "carousel-focus-size: ", "carousel-focus-gap: ", "carousel-rotation: ", "carousel-depth: ",
        "carousel-spacing: ", "carousel-perspective: ", "carousel-fade: ", "carousel-reflection: ",
        "carousel-bounce: ", "carousel-corners: ", "carousel-focus-style: ", "carousel-focus-colour: ",
        "carousel-scroll: ", "carousel-moving: ", "carousel-peek: ", "carousel-name: ", "carousel-count: ",
        "carousel-show: ", "home-carousel-y: ", "home-carousel-x: ",
    };
    bool ok = true;
    for (int i = 0; i < (int)(sizeof(kLookKeys) / sizeof(kLookKeys[0])); ++i)
    {
        char was[8];
        GetSettingsShort(kLookKeys[i], was, sizeof(was));
        if (was[0] != '\0')
            ok = SetSettingsValue(kLookKeys[i], "") && ok;
    }
    ok = SetSettingsValue(CAROUSEL_STYLE_KEY, kCarouselStyleNames[UI_CAROUSEL_RECENT]) && ok;
    ok = SetSettingsValue("carousel-order: ", "played") && ok;
    ok = SetSettingsValue("carousel-limit: ", "8") && ok;
    ok = SetSettingsValue("carousel-ends: ", "stop") && ok;
    ok = SetSettingsValue(HOME_VIEW_KEY, kHomeViewNames[HOME_VIEW_GAMES]) && ok;
    dprintf("Home's recent row moved to the Recent carousel preset%s\n", ok ? "" : " - NOT all saved");
}

int main()
{
    g_startupStart = g_startupLast = ImageTimerMs();

    // The last run's log kept, one back: after a crash the app starts again,
    // and its log is what says what happened.
    remove("game:\\DebugInfo-previous.txt");
    rename(LOG_FILE_PATH, "game:\\DebugInfo-previous.txt");

    MakeConsole("embed:\\font", CONSOLE_COLOR_BLACK, CONSOLE_COLOR_WHITE);
    // The log goes to the file but not the screen: a flash of white log text
    // before the loading screen is just noise. The console is only shown if
    // the UI fails to start, below.
    SetConsoleQuiet(true);
    StartupStep("console");

    if (!CheckGameMounted())
        dprintf("Warning: Some paths may not be mounted\n");

    // X-Store, which this began as a fork of, is credited in the README's
    // Credits section - the modified-version notice AGPL-3.0 asks for.
    dprintf("Omni360 " CURRENT_VERSION "\n");

    // Whether opening the disc tray should leave the app running (see
    // xex.xml), and whether DashLaunch is loaded - the first thing to check
    // if the app is ever closed by an eject again.
    {
        HANDLE dashLaunch = NULL;
        bool haveDashLaunch = XexGetModuleHandle("launch.xex", &dashLaunch) >= 0 && dashLaunch != NULL;
        dprintf("Stays open when the disc tray opens (no-force-reboot privilege): %s; DashLaunch %s\n",
                XexCheckExecutablePrivilege(0) ? "yes" : "NO", haveDashLaunch ? "loaded" : "not loaded");
    }
    StartupStep("mount check + log header");

    WriteNewUserDefaults();

    // The network stack, kept up for the session, and the network as the app
    // sees it - the first thing to read when a download won't connect.
    StartNetwork();
    LogNetworkStatus();
    if (ClockSyncAtStart())
        StartClockSync();
    if (FtpSetting())
        StartFtpFromSettings();
    StartupStep("network");
    // Before the library is read: renamed games are sorted by the new name.
    LoadGameMarks();
    SetDiscReadSpeed(DiscSpeedSetting());
    SetEjectAfterInstall(EjectAfterInstallSetting());
    if (StartUiSounds())
        SetUiSoundsOn(UiSoundsSetting());
        UiSetCaseBanner(CaseBannerSetting());
    StartupStep("disc speed + sounds");

    // The language, before anything is drawn in it.
    {
        char language[16];
        LanguageSetting(language, sizeof(language));
        FindLanguages();
        SetLanguage(language);
        SetStoreLocale(XboxLocaleForLanguage());
        SetClockStyle(ClockSetting());
    }
    StartupStep("language");

    MigrateThemeBackground();
    EnsureBuiltInThemes(); // Omni360's own themes, as folders in Themes
    ReadCustomColors(); // over the theme, as it's resolved
    PublishThemeFolder();
    UiSetTheme(ThemeSetting(), AccentSetting());
    ApplyFontSetting();
    UiSetTextSize(TextSizeSetting());
    UiSetTileStyle(UI_TILE_SQUARE); // Games + Apps: covers, as the Store has them - Home has its own
    UiSetHomeBackground(HomeBackgroundSetting());
    MigrateRecentHomeView();
    g_homeView = HomeViewSetting();
    UiSetCarouselStyle(CarouselStyleSetting());
    ApplyCarouselLook();
    ApplyHomeLayout();
    if (!InitGameListUI())
    {
        SetConsoleQuiet(false);
        dprintf("ERROR: failed to initialize the icon-list UI (D3D device not ready?)\n");
        dprintf("The full log is in " LOG_FILE_PATH "\n");
        WaitForExit();
        return EXIT_FAILURE;
    }
    PlayUiSound(UI_SOUND_STARTUP); // a theme's startup.wav; quiet without one

    StartupStep("UI init");

    char gamesPath[MAX_TEXT_LENGTH];
    GetGamesPath(gamesPath, sizeof(gamesPath));
    dprintf("Games path (scanned for your library): %s\n", gamesPath);

    // After the games path, which it follows the drive of.
    GetContentBasePath(gamesPath, g_contentBase, sizeof(g_contentBase));
    dprintf("Content path (DLC, updates and arcade games install here): %s\n", g_contentBase);

    // First thing, so the space a half-installed game from last time took is
    // back before anything else checks for room. (It was never listed: the
    // header is written last, and without one the library doesn't see it.)
    CleanUpInterruptedInstall();
    StartupStep("paths + interrupted-install cleanup");

    if (GuideHomeOn())
        LoadGuidePlugin();


    // From here on the screen belongs to the UI rather than the debug console.
    // The dprintf calls stay - they're the log, and the log is still how
    // anything that goes wrong gets diagnosed - but every phase the user
    // actually waits on now draws a real frame instead of leaving whatever
    // was last on screen.
    static Library lib; // static: with its folder list it's too big for main's stack
    lib.count = 0;
    lib.folders.count = 0;
    memset(lib.folderFound, 0, sizeof(lib.folderFound));
    lib.cacheDirty = false;
    lib.games = (InstalledGame *)malloc(sizeof(InstalledGame) * MAX_INSTALLED_GAMES);

    if (lib.games == NULL)
    {
        dprintf("ERROR: out of memory for the game list\n");
        ShutdownGameListUI();
        return EXIT_FAILURE;
    }

    // An empty library is NOT a reason to quit any more. It used to end the
    // app with a message, which left someone whose games folder was simply
    // wrong no way to fix it from the console - the game list now says it is
    // empty, names the folder it searched, and offers Settings.
    // Before the first scan, which asks it for the library's box art.
    if (!StartCoverArt())
        dprintf("ERROR: the cover worker didn't start - tiles keep their icons\n");

    // Waits until the Store is first opened to fetch anything.
    if (!StartStoreArt())
        dprintf("ERROR: the Store's art worker didn't start - its tiles stay plain\n");

    // xbox.com's wallpapers: nothing fetched until the picker opens, but
    // Home's own, if it has one, is read now.
    if (!StartWallpapers())
        dprintf("ERROR: the wallpaper worker didn't start - Home shows the theme's instead\n");
    else if (HomeBackgroundSetting() == UI_HOME_BG_CUSTOM)
        RequestHomeWallpaper();

    // Listens for the PC helper on the LAN, which Store downloads use once paired.
    ApplyPcHelperSettings();
    StartPcHelperListener();

    // The file manager's copies, moves and deletes, one at a time.
    if (!StartFileJobs())
        dprintf("ERROR: the file jobs worker didn't start - the file manager can't copy\n");

    // Reads what's in the drive straight away, for the library's first tile.
    if (!StartDiscWorker(gamesPath))
        dprintf("ERROR: the disc worker didn't start - discs can't be installed\n");

    // An install interrupted last time keeps its pieces: choosing that game
    // again carries on from them.
    SetGameInstallAsFolder(InstallAsFolderSetting());
    if (!StartGameInstaller(gamesPath))
        dprintf("ERROR: the game installer didn't start - games can't be installed\n");
    StartupStep("art, disc and installer workers");

    // The startup screen: the library, its DLC/update flags and the Store's
    // rows are read on a thread of their own while this one keeps the dot
    // bouncing - and starts everything else, one step a frame, in between.
    // The bouncing lasts exactly as long as that takes; then the mark forms
    // and rests (about 2.5 s, see GameListUI.cpp) and fades into the app.
    //
    // With the library kept from last time, the bouncing waits only for the
    // Store's rows, and the drive is read behind the library instead.
    BuildLibraryFolders(gamesPath);
    for (int s = 0; s < SHELF_COUNT; ++s)
        ReadShelfFolders(g_shelves[s], s);
    static Library fresh;
    fresh.count = 0;
    fresh.folders.count = 0;
    fresh.games = NULL;
    bool keepCache = false;
    {
        char folders[4096];
        LibraryFoldersKey(g_libraryFolders, folders, sizeof(folders));
        const double start = ImageTimerMs();
        const int cached =
            LoadLibraryCache(folders, lib.games, MAX_INSTALLED_GAMES, lib.folderFound, g_libraryFolders.count);
        if (cached >= 0)
            memcpy(&lib.folders, &g_libraryFolders, sizeof(lib.folders));
        if (cached >= 0 && !AutoScanOn())
        {
            // Started from as it is; Settings' Scan now reads the drive.
            lib.count = cached;
            keepCache = true;
            dprintf("[library cache] %d games, read in %.1f ms - AutoScan is off, not reading the drive\n", cached,
                    ImageTimerMs() - start);
        }
        else if (cached >= 0)
        {
            fresh.games = (InstalledGame *)malloc(sizeof(InstalledGame) * MAX_INSTALLED_GAMES);
            if (fresh.games == NULL)
            {
                // Read the drive behind the loading screen, as with no cache.
                FreeInstalledGames(lib.games, cached);
            }
            else
            {
                lib.count = cached;
                dprintf("[library cache] %d games, read in %.1f ms\n", cached, ImageTimerMs() - start);
            }
        }
    }

    static StartupLoad load;
    load.lib = &lib;
    load.fresh = fresh.games != NULL ? &fresh : NULL;
    load.keepCache = keepCache;
    load.gamesPath = gamesPath;
    memcpy(&load.folders, &g_libraryFolders, sizeof(load.folders));
    load.ready = 0;
    load.freshRead = 0;
    HANDLE loader = CreateThread(NULL, 256 * 1024, StartupLoadEntry, &load, CREATE_SUSPENDED, NULL);
    if (loader == NULL)
    {
        dprintf("[startup] CreateThread failed (%lu) - reading the library on this thread\n", GetLastError());
        RenderStartupFrame(false);
        StartupLoadEntry(&load);
    }
    else
    {
#ifdef _XBOX
        // Hardware thread 2, core 1's first - the read-ahead's, which only
        // runs during an install. This is nearly all waiting on the disk.
        XSetThreadProcessor(loader, 2);
#endif
        ResumeThread(loader);
    }

    bool downloadsStarted = false, searchStarted = false;
    bool loaded = false;
    for (int step = 0;; ++step)
    {
        if (RenderStartupFrame(loaded))
            break;

        if (loaded)
        {
            // The mark is forming and resting; nothing left to do.
        }
        else if (step == 0)
        {
            // One request to GitHub, on its own thread; the Settings page
            // says how it went, and a newer version gets a popup.
            if (UpdateChecksOn())
                StartUpdateCheck();
            // The trainer pack's list, if the one kept is a day old.
            StartTrainerPackRefresh();
        }
        else if (step == 1)
        {
            // The Store's featured games: the kept featured.json now,
            // GitHub's shortly - see Featured.h. The service check shares
            // that file's notice line, so it comes up alongside it.
            StartServiceCheck();
            StartFeatured();
        }
        else if (step == 2)
            RefreshFeatured();
        else if (step == 3)
        {
            // Not fatal if it fails: everything but downloading still works,
            // and choosing a download then says why it can't.
            downloadsStarted = StartDownloadQueue(g_contentBase);

            // Whatever was still downloading when the app last closed goes
            // back in the queue and carries on by itself - that is the point
            // of keeping it. Both workers are up by now.
            //
            // Each of the three also puts back its rows for what finished,
            // so a night that ended with the console switched off still has
            // something on screen saying what happened. Those are records,
            // not jobs: nothing here is run a second time.
            char keptAuth[IAS3_AUTH_HEADER_MAX];
            QuietAuthHeader(keptAuth, sizeof(keptAuth));
            if (downloadsStarted)
            {
                RestoreDownloadQueue(keptAuth);
                // The emulator files, when the last run set the emulator up
                // and shut the console down to finish it - see XboxCompat.h.
                if (QueueXefuPackIfPending())
                    ShowShellToast(Tr(STR_INSTALLING_THE_EMULATOR), Tr(STR_ORIGINAL_XBOX_GAMES_WILL_PLAY),
                                   UI_TOAST_INFO);
            }
            RestoreGameInstalls(keptAuth);
            RestoreDiscRecords();
        }
        else if (step == 4)
        {
            // Likewise: without it, a search says archive.org can't be
            // reached.
            searchStarted = StartSearchWorker();
        }
        else if (load.ready)
        {
            // Then the icons, a few a frame, so the library's first frame
            // has nothing left to build.
            if (PrepareGameListIcons(lib.games, lib.count, 4))
            {
                loaded = true;
                StartupStep("loading (the dot bouncing)");

                // Box art, in the library's order so the first screenful
                // comes first - fetching while the mark forms.
                RequestLibraryCovers(lib);

                // Fill in missing icons for any game installed offline.
                StartIconSync(lib.games, lib.count);
            }
        }

        PaceFrame();
    }
    if (loader != NULL)
        CloseHandle(loader); // it may still be reading the drive; load and fresh outlive it

    // Read from the drive, so kept for next time at the first refresh.
    if (load.fresh == NULL && !keepCache)
        lib.cacheDirty = true;
    if (!downloadsStarted)
        dprintf("ERROR: the download worker didn't start - downloads are unavailable\n");
    if (!searchStarted)
        dprintf("ERROR: the search worker didn't start - searches are unavailable\n");
    StartupStep("the mark forming and resting");

    // The profile picked in Settings, signed in with nothing to press - but
    // only when nobody is signed in already, so coming back from a game
    // never signs a second profile in beside the one that played it.
    {
        const unsigned long long xuid = SignInProfileSetting();
        if (xuid != 0 && !AnyoneSignedIn())
            SignInProfile(xuid);
    }

    // What finished in an earlier run, in one line - after the startup
    // screen rather than during it, and one line rather than one a job,
    // which would stack over each other. The thing worth waking up to is
    // whether any of them failed, so that is what it leads with.
    {
        int restored = 0, restoredFailed = 0;
        TakeRestoredTally(&restored, &restoredFailed);

        if (restored > 0)
        {
            char heading[64], message[160];
            TrCount(heading, sizeof(heading), STR_RESTORED_ONE, STR_RESTORED, restored);
            heading[sizeof(heading) - 1] = '\0';

            if (restoredFailed > 0)
                TrFormat(message, sizeof(message), STR_RESTORED_FAILED, TrNum(restoredFailed));
            else
                TrFormat(message, sizeof(message), STR_RESTORED_ALL_OK);
            message[sizeof(message) - 1] = '\0';

            ShowShellToast(heading, message, restoredFailed > 0 ? UI_TOAST_ERROR : UI_TOAST_SUCCESS);
        }
    }

    // The shell loop: read the controller, act on it, draw a frame.
    //
    // It starts on the library, with focus in the list, since that's where
    // almost every visit is headed. B steps back a level everywhere - out of a
    // picker to the library, out of a page to the sidebar - and only B on the
    // sidebar leaves the app.
    //
    // Downloads run on the queue's worker thread, so the loop carries on
    // while they do - it only reads their progress each frame. What still
    // takes over the screen - a search, the keyboard, a message, a disc
    // install - blocks inside this loop and draws its own frames. When it
    // returns, the input is resynced so the button that ended it can't also
    // act here, and everything it may have changed is refreshed before the
    // next frame.
    //
    // The library is scanned once (and again only if Settings changes the
    // folder) and the auth header is built once; both are held across the
    // loop, so coming back from anything costs nothing.
    // One small file read. The list is filtered against the library every
    // frame, so an uninstall drops out without this being read again.
    ReadRecents();

    Shell &shell = g_shell;
    shell.page = SHELL_PAGE_HOME;
    shell.sidebarFocused = false;
    shell.homeFocus = HOME_FOCUS_RECENTS;
    shell.homeNavFocus = 0;
    shell.homeReturnToNav = false;
    shell.homeReturnTile = -1;
    shell.gameFromHome = false;
    shell.homeSelected = 0;
    shell.librarySelected = 0;
    shell.libraryScroll = -1;
    shell.settings.focusRow = 0;
    shell.settings.focusCol = 0;
    shell.settings.scroll = 0.0f;
    shell.queueCount = 0;
    shell.queueSelected = 0;
    shell.queueSelectedId = 0;
    shell.queueScroll = -1;
    shell.queueRecentCount = 0;
    shell.queueRecentFocus = 0;
    shell.queueRecentScroll = 0;
    shell.queueOnRecents = false;
    shell.homebrewScroll = 0.0f;
    shell.stale = true;

    char authHeader[IAS3_AUTH_HEADER_MAX];
    bool haveAuth = false;

    FadeOutStartupScreen();

    ResyncUiInput();

    // For spotting stutter: a frame taking more than this is logged. Screens
    // that wait on the user - a confirmation, the keyboard - show up here too,
    // as one long frame; those can be ignored.
    const DWORD slowFrameMs = 50;

    // Where the last frame's time went, logged with it at the start of the
    // next - so "between frames", the Sleep and whatever held this thread
    // past it, is counted too.
    enum FramePart
    {
        PART_DOWNLOADS, PART_DISC, PART_REFRESH, PART_QUEUE, PART_FILTERS, PART_COVERS, PART_STORE_ART,
        PART_HELPER_SCAN, PART_DRAW, PART_COUNT
    };
    double lastParts[PART_COUNT];
    double lastStart = 0.0, lastEnd = 0.0;
    int lastPage = 0;

    for (;;)
    {
        const double partStart = ImageTimerMs();

        // Night mode paces itself at Sleep(100) deliberately, so every pass
        // of it is a slow frame by this threshold. A night of downloads
        // would be thousands of lines saying so, with whatever actually
        // went wrong buried somewhere in the middle of them.
        if (lastStart > 0.0 && partStart - lastStart > slowFrameMs && !NightModeOn() && lastEnd < 0.0)
            dprintf("[timing] slow frame: %.0f ms (page %d) - ended early, so no parts\n", partStart - lastStart,
                    lastPage);
        else if (lastStart > 0.0 && partStart - lastStart > slowFrameMs && !NightModeOn())
            dprintf("[timing] slow frame: %.0f ms (page %d) - downloads/update/rescan %.1f, disc %.1f, refresh %.1f, "
                    "queue %.1f, filters %.1f, covers %.1f, store art %.1f, helper scan %.1f, input + draw %.1f, "
                    "between frames %.1f ms\n",
                    partStart - lastStart, lastPage, lastParts[PART_DOWNLOADS], lastParts[PART_DISC],
                    lastParts[PART_REFRESH], lastParts[PART_QUEUE], lastParts[PART_FILTERS], lastParts[PART_COVERS],
                    lastParts[PART_STORE_ART], lastParts[PART_HELPER_SCAN], lastParts[PART_DRAW],
                    partStart - lastEnd);
        lastStart = partStart;
        lastPage = (int)shell.page;
        lastEnd = -1.0; // until this frame gets to the end

        // Finished downloads first, since they can make the rest stale.
        HandleFinishedDownloads(shell, haveAuth);
        const double dlUpdate = ImageTimerMs();
        PollUpdateCheck(shell);
        const double dlRescan = ImageTimerMs();

        // The library's folders, the pages', or both, in one read behind the
        // page. The pages wait for the startup thread's first read of them.
        if (shell.rescanLibrary || (shell.rescanShelves && g_shelvesRead))
        {
            const bool library = shell.rescanLibrary;
            const bool shelves = shell.rescanShelves && g_shelvesRead;
            shell.rescanLibrary = false;
            if (shelves)
                shell.rescanShelves = false;
            if (!StartLibraryRescan(gamesPath, library, shelves))
            {
                // No thread for it: the old way.
                if (library)
                    ScanLibrary(lib, gamesPath);
                if (shelves)
                    RescanShelves(lib);
                shell.stale = true;
            }
        }
        PollLibraryRescan(shell, lib, gamesPath);
        {
            // Settings' Storage section is the Storage page: the drives are
            // measured again on the way in, as opening the page did.
            static bool inStorageSection = false;
            const bool now = shell.page == SHELL_PAGE_SETTINGS && shell.settings.section == SETTINGS_SECTION_STORAGE;
            if (now && !inStorageSection)
            {
                shell.storageColumn = 0;
                shell.storageRow = 0;
                shell.storageList = shell.storageParts = shell.filesOpen = false;
                BeginStorageScan(lib, gamesPath);
            }
            inStorageSection = now;

            // Back out of a drive's list, a game's parts or the files, to the
            // section rather than to the page at full width.
            if (shell.page == SHELL_PAGE_STORAGE && shell.storageReturn == SHELL_PAGE_SETTINGS &&
                !shell.storageFromRing && !shell.storageFromGame && !shell.storageList && !shell.storageParts &&
                !shell.filesOpen)
            {
                shell.page = SHELL_PAGE_SETTINGS;
                shell.settings.section = SETTINGS_SECTION_STORAGE;
                inStorageSection = true; // already measured
            }
        }
        if (g_pendingKind.active)
        {
            const SettingsPage &page = shell.settings;
            const bool onRow = shell.page == SHELL_PAGE_SETTINGS && !shell.sidebarFocused && page.count > 0 &&
                               page.rows[page.focusRow].kind == SETTINGS_VIEW_FOLDER &&
                               page.rows[page.focusRow].label != NULL &&
                               _stricmp(page.rows[page.focusRow].label, g_pendingKind.path) == 0;
            SettingsOutcome saved = { false, false };
            SavePendingFolderKind(!onRow, gamesPath, saved);
            if (saved.rescanLibrary)
                RequestAnnouncedRescan(shell);
            if (saved.rescanShelves)
                shell.rescanShelves = true;
            if (saved.rescanLibrary || saved.rescanShelves)
                shell.settingsStale = true;
        }
        ShowScanProgress(shell, g_rescan.running || (load.fresh != NULL && !load.freshRead));
        const double dlStorage = ImageTimerMs();
        PollStorageScan(lib);
        const double dlFolders = ImageTimerMs();
        NoteStorageFolders(lib, gamesPath);
        const double dlRest = ImageTimerMs();
        if (!shell.sidebarFocused)
            shell.sidebarOnStorage = false;


        // The drive, read behind the library kept from last time.
        if (load.fresh != NULL && load.freshRead)
        {
            // Only when it found something different: a toast every start
            // saying nothing changed would be noise.
            if (g_libraryGeneration == 0)
                AnnounceScan(lib, fresh, false);
            TakeFreshLibrary(shell, lib, fresh, gamesPath);
            load.fresh = NULL;
        }

        // The apps, read after it: their covers too.
        static bool shelfCoversAsked = false;
        if (g_shelvesRead && !shelfCoversAsked)
        {
            shelfCoversAsked = true;
            RequestLibraryCovers(lib);
            shell.settingsStale = true; // their folders' counts

        }

        // Night mode. The shell is skipped entirely: the screen is black but
        // for the clock, so there is nothing to keep up to date, and the
        // downloads get the time back. What finished still drains above
        // this, so the morning's Queue page is right.
        if (NightModeOn())
        {
            const UiInput night = PollUiInput();
            if (night.pressed != 0 || night.nav != 0)
            {
                // Any button at all, countdown or no countdown. One rule, so
                // there is no way to think you cancelled the countdown and
                // still have the console switch off later.
                LeaveNightMode();
                ResyncUiInput(); // the button that woke it mustn't also act
                shell.stale = true;
                continue;
            }

            int secondsLeft = 0;
            if (!UpdateNightMode(&secondsLeft))
            {
                DrawNightFrame(secondsLeft, false);

                // Not the shell's ~60fps: there is nothing moving, and a
                // button press being noticed a tenth of a second later is
                // not something anyone can feel.
                Sleep(100);
                continue;
            }

            // The countdown has run out. The workers stop first, exactly as
            // they do when the app is closed normally, so a game install's
            // staging is flushed and the disc drive is left alone - then the
            // power goes.
            RenderStatusFrame(Tr(STR_TURNING_OFF), Tr(STR_NOTHING_LEFT_IN_THE_QUEUE),
                              Tr(STR_STOPPING_DOWNLOADS_AND_INSTALLS_FIRST));
            StopDownloadQueue(15000);
            StopDiscWorker(15000);
            StopGameInstaller(20000);
            StopSearchWorker(3000);
            StopCoverArt(3000);
            StopStoreArt(3000);
            StopWallpapers(3000);

            PowerOffConsole();

            // It came back, so the console is still on - and everything is
            // stopped, so there is no shell to go back to. Leaving is as
            // close to off as this can get from here.
            LeaveNightMode();
            RenderStatusFrame(Tr(STR_COULDNT_TURN_OFF), Tr(STR_THE_CONSOLE_DIDNT_TAKE_THE),
                              Tr(STR_LEAVING_OMNI360_INSTEAD_WHAT_FINISHED));
            Sleep(5000);
            break;
        }

        const double partDisc = ImageTimerMs();
        if (partDisc - partStart > 10.0)
            dprintf("[timing] downloads/update/rescan: finished downloads %.1f, update check %.1f, rescan %.1f, "
                    "storage scan %.1f, storage folders %.1f, shelves + fresh library %.1f ms\n",
                    dlUpdate - partStart, dlRescan - dlUpdate, dlStorage - dlRescan, dlFolders - dlStorage,
                    dlRest - dlFolders, partDisc - dlRest);
        UpdateDisc(shell, lib, gamesPath);

        const double partRefresh = ImageTimerMs();
        if (shell.page == SHELL_PAGE_SETTINGS && SettingsHelperChanged(shell.settings))
            shell.settingsStale = true;
        if (shell.stale)
            RefreshShell(shell, lib, g_contentBase, gamesPath);
        else if (shell.settingsStale)
        {
            BuildSettingsPage(shell.settings, lib, gamesPath);
            shell.settingsStale = false;
        }
        const double partPumps = ImageTimerMs();

        SnapshotQueue(shell, lib);
        const double partFilters = ImageTimerMs();
        UpdateLibraryFilters(shell, lib);
        const double partCovers = ImageTimerMs();
        PumpCoverArt();
        PumpWantedCovers();
        const double partStoreArt = ImageTimerMs();
        PumpStoreArt();
        const double partHelperScan = ImageTimerMs();
        PumpHelperAutoScan();
        const double partRest = ImageTimerMs();

        // The featured games - new ones once featured.json has come - and
        // their wallpapers, the first time the Store is shown and again when
        // they change.
        const bool featuredChanged = RefreshFeatured();
        if (featuredChanged)
            KeepStoreFocusOnATile(shell);
        if (shell.page == SHELL_PAGE_STORE && (!shell.storeArtRequested || featuredChanged))
        {
            RequestFeaturedArt();
            shell.storeArtRequested = true;
        }

        // An empty Queue has nothing to focus, and no sidebar to hand focus
        // to any more: it says so, and B goes Home like every other page.

        // Nor is there anything on a page whose last folder Settings took
        // away - it's gone from the sidebar.
        // A shelf whose folders have just been cleared in Settings: back to
        // Games, which is the one page of the group that is always there.
        ShelfKind clearedShelf;
        if (ShelfForPage(shell.page, &clearedShelf) && g_shelves[clearedShelf].pathCount == 0)
            EnterPage(shell, SHELL_PAGE_LIBRARY, false);

        PublishSidebar(shell, lib);

        RefreshGameMarks(lib);
        UiInput input = PollUiInput();
        const WORD pressed = input.pressed;

        bool acted = false; // something ran that took over the screen
        bool exitRequested = false;
        const unsigned long focusBefore = (pressed != 0 || input.nav != 0) ? FocusSignature(shell) : 0;
        const int pageBefore = shell.page; // a move onto another page plays page.wav

        if (shell.page == SHELL_PAGE_HOME && shell.systemPopup)
        {
            SystemPopupInput(shell, input);
        }
        else if (shell.page == SHELL_PAGE_HOME && g_editOpen)
        {
            const HomePageView home = MakeHomeView(shell, lib);
            HomeEditInput(input, &shell.homeSelected, home.recentCount);
        }
        else if (shell.page == SHELL_PAGE_HOME && (pressed & XINPUT_GAMEPAD_START) && !g_tunerOpen &&
                 !HomeOnDiscTile(shell, lib))
        {
            // Start edits Home - but on the disc's tile, where it installs
            // the disc, as it does in the grid.
            OpenHomeEdit();
        }
        else if (shell.page == SHELL_PAGE_HOME && g_tunerOpen)
        {
            const HomePageView home = MakeHomeView(shell, lib);
            TunerInput(input, &shell.homeSelected, home.recentCount);
        }
        else if (shell.page == SHELL_PAGE_HOME && DEV_BUILD_STAMP[0] != '\0' && (pressed & XINPUT_GAMEPAD_Y) &&
                 UiTriggersHeld() == (UI_TRIGGER_LEFT | UI_TRIGGER_RIGHT))
        {
            OpenTuner();
        }
        else if (shell.page == SHELL_PAGE_HOME && (pressed & XINPUT_GAMEPAD_BACK))
        {
            OpenSystemPopup(shell);
        }
        else if (shell.page == SHELL_PAGE_HOME)
        {
            // Home's chrome is the nav row across the top rather than the
            // sidebar, so the same back-stack every other page has - content,
            // then chrome, then the Exit menu - runs up and down here instead
            // of left and right.
            const HomePageView home = MakeHomeView(shell, lib);
            if (shell.homeFocus == HOME_FOCUS_TILE)
            {
                // A tile taken away while it had focus: back to the games.
                float tx, ty, tw, th;
                if (!UiHomeTileRect(shell.homeTile, &tx, &ty, &tw, &th))
                    shell.homeFocus = home.recentCount > 0 ? HOME_FOCUS_RECENTS : HOME_FOCUS_NAV;
            }
            else if (shell.homeFocus == HOME_FOCUS_PROFILE || shell.homeFocus == HOME_FOCUS_DISC ||
                     shell.homeFocus == HOME_FOCUS_DOWNLOAD || shell.homeFocus == HOME_FOCUS_STORAGE)
            {
                // The widget hidden while it had focus: back to the games.
                float px, py, pw, ph;
                const bool gone = shell.homeFocus == HOME_FOCUS_PROFILE  ? !UiHomeProfileRect(&px, &py, &pw, &ph)
                                : shell.homeFocus == HOME_FOCUS_DISC     ? !UiHomeDiscRect(&px, &py, &pw, &ph)
                                : shell.homeFocus == HOME_FOCUS_DOWNLOAD ? !UiHomeDownloadRect(&px, &py, &pw, &ph)
                                                                         : !UiHomeStorageRect(&px, &py, &pw, &ph);
                if (gone)
                    shell.homeFocus = home.recentCount > 0 ? HOME_FOCUS_RECENTS : HOME_FOCUS_NAV;
            }
            UiHomeLayout homeLay;
            UiGetHomeLayout(&homeLay);
            if (homeLay.carouselHidden && shell.homeFocus == HOME_FOCUS_RECENTS)
            {
                // No games' row: the first tile, or the page buttons.
                shell.homeFocus = HOME_FOCUS_NAV;
                for (int t = 0; t < UI_HOME_TILES_MAX; ++t)
                {
                    float tx, ty, tw, th;
                    if (UiHomeTileRect(t, &tx, &ty, &tw, &th))
                    {
                        shell.homeFocus = HOME_FOCUS_TILE;
                        shell.homeTile = t;
                        break;
                    }
                }
            }
            if (shell.homeFocus == HOME_FOCUS_TILE || shell.homeFocus == HOME_FOCUS_PROFILE ||
                shell.homeFocus == HOME_FOCUS_DISC || shell.homeFocus == HOME_FOCUS_DOWNLOAD ||
                shell.homeFocus == HOME_FOCUS_STORAGE || homeLay.carouselHidden)
                ; // where it is
            else if (home.recentCount == 0)
                shell.homeFocus = HOME_FOCUS_NAV; // nothing below to go to
            else if (!UiHomePagesShown())
                shell.homeFocus = HOME_FOCUS_RECENTS; // no page buttons to be on
            // Focus on something not drawn - the page buttons or the games
            // switched off, a tile taken away - has nothing to ring or say
            // hints for: onto the first thing that is shown. Only once a frame
            // has drawn something, so the first frame doesn't lose it.
            {
                float fx, fy, fw, fh;
                if (!HomeFocusRect(shell, &fx, &fy, &fw, &fh))
                {
                    bool found = false;
                    for (int t = 0; t < UI_HOME_TILES_MAX && !found; ++t)
                        if (UiHomeTileRect(t, &fx, &fy, &fw, &fh))
                        {
                            shell.homeFocus = HOME_FOCUS_TILE;
                            shell.homeTile = t;
                            found = true;
                        }
                    if (!found && home.recentCount > 0 && UiHomeGamesRect(&fx, &fy, &fw, &fh))
                    {
                        shell.homeFocus = HOME_FOCUS_RECENTS;
                        found = true;
                    }
                    for (int b = 0; b < home.navCount && !found; ++b)
                        if (UiHomePagesShown() && UiHomeNavRect(b, &fx, &fy, &fw, &fh))
                        {
                            shell.homeFocus = HOME_FOCUS_NAV;
                            shell.homeNavFocus = b;
                            found = true;
                        }
                    if (!found && UiHomeProfileRect(&fx, &fy, &fw, &fh))
                    {
                        shell.homeFocus = HOME_FOCUS_PROFILE;
                        found = true;
                    }
                    if (!found && UiHomeDiscRect(&fx, &fy, &fw, &fh))
                    {
                        shell.homeFocus = HOME_FOCUS_DISC;
                        found = true;
                    }
                    if (!found && UiHomeDownloadRect(&fx, &fy, &fw, &fh))
                    {
                        shell.homeFocus = HOME_FOCUS_DOWNLOAD;
                        found = true;
                    }
                    if (!found && UiHomeStorageRect(&fx, &fy, &fw, &fh))
                        shell.homeFocus = HOME_FOCUS_STORAGE;
                }
            }
            // The page buttons are above the games, or below them.
            const WORD toPages = UiHomePagesAtBottom() ? XINPUT_GAMEPAD_DPAD_DOWN : XINPUT_GAMEPAD_DPAD_UP;
            const WORD toGames = UiHomePagesAtBottom() ? XINPUT_GAMEPAD_DPAD_UP : XINPUT_GAMEPAD_DPAD_DOWN;

            if (shell.homeFocus == HOME_FOCUS_NAV && home.navCount == 0 && home.recentCount > 0)
                shell.homeFocus = HOME_FOCUS_RECENTS; // every page button switched off
            if (shell.homeNavFocus > home.navCount - 1)
                shell.homeNavFocus = home.navCount - 1;
            if (shell.homeNavFocus < 0)
                shell.homeNavFocus = 0;
            if (shell.homeSelected > home.recentCount - 1)
                shell.homeSelected = home.recentCount - 1;
            if (shell.homeSelected < 0)
                shell.homeSelected = 0;

            if (shell.homeFocus == HOME_FOCUS_TILE)
            {
                if (input.nav != 0 && MoveHomeFocus(shell, home, input.nav))
                    ;
                else if (pressed & XINPUT_GAMEPAD_B)
                {
                    exitRequested = ExitMenu();
                    acted = !exitRequested;
                }
                else if (pressed & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_X | XINPUT_GAMEPAD_START))
                    acted = HomeTileWidgetAction(shell, lib, gamesPath, pressed, home);
            }
            else if (shell.homeFocus == HOME_FOCUS_STORAGE)
            {
                if (input.nav != 0 && MoveHomeFocus(shell, home, input.nav))
                    ;
                else if (pressed & XINPUT_GAMEPAD_B)
                {
                    exitRequested = ExitMenu();
                    acted = !exitRequested;
                }
                else if (pressed & XINPUT_GAMEPAD_A)
                    RunTileAction(shell, lib, gamesPath, TILE_GO_STORAGE, -1); // measured on the way in; B back here
            }
            else if (shell.homeFocus == HOME_FOCUS_DOWNLOAD)
            {
                if (input.nav != 0 && MoveHomeFocus(shell, home, input.nav))
                    ;
                else if (pressed & XINPUT_GAMEPAD_B)
                {
                    exitRequested = ExitMenu();
                    acted = !exitRequested;
                }
                else if (pressed & XINPUT_GAMEPAD_A)
                    EnterPage(shell, SHELL_PAGE_QUEUE, false);
                else if ((pressed & XINPUT_GAMEPAD_X) && g_homeDownloadJob >= 0)
                {
                    // Pause or resume it, as A on its Queue row does - a disc's
                    // or a file job has no pause.
                    const int id = g_homeDownloadJob;
                    if (!IsDiscJobId(id) && !IsFileJobId(id))
                    {
                        if (g_homeDownloadPaused)
                        {
                            if (IsGameJobId(id))
                                ResumeGameJob(id);
                            else
                                ResumeQueueJob(id);
                        }
                        else if (IsGameJobId(id))
                            PauseGameJob(id);
                        else
                            PauseQueueJob(id);
                    }
                }
            }
            else if (shell.homeFocus == HOME_FOCUS_DISC)
            {
                if (input.nav != 0 && MoveHomeFocus(shell, home, input.nav))
                    ;
                else if (pressed & XINPUT_GAMEPAD_B)
                {
                    exitRequested = ExitMenu();
                    acted = !exitRequested;
                }
                else if (pressed & XINPUT_GAMEPAD_Y)
                {
                    ToggleDiscTray(); // out, or back in
                    acted = true;
                }
                else if ((pressed & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_X | XINPUT_GAMEPAD_START)) && shell.hasDisc)
                {
                    // What the disc's tile does: play, its page, install.
                    HomeRecentView tile;
                    memset(&tile, 0, sizeof(tile));
                    tile.disc = true;
                    tile.titleId = shell.disc.state == DISC_READY ? shell.disc.titleId : 0;
                    tile.name = shell.discName;
                    acted = HomeTileAction(shell, lib, gamesPath, pressed, tile);
                }
            }
            else if (shell.homeFocus == HOME_FOCUS_PROFILE)
            {
                if (input.nav != 0 && MoveHomeFocus(shell, home, input.nav))
                    ;
                else if (pressed & XINPUT_GAMEPAD_B)
                {
                    exitRequested = ExitMenu();
                    acted = !exitRequested;
                }
                else if (pressed & XINPUT_GAMEPAD_A)
                {
                    // The Guide's own sign-in: pick a profile, switch, or sign
                    // out. The widget follows within a second (SignedInGamertag).
                    const DWORD r = XShowSigninUI(1, XSSUI_FLAGS_ALLOW_SIGNOUT);
                    if (r != ERROR_SUCCESS)
                        dprintf("[profile] sign-in UI: %08lX\n", (unsigned long)r);
                    acted = true;
                }
            }
            else if (shell.homeFocus == HOME_FOCUS_NAV)
            {
                // Off the row's ends, and down off it, to whatever's nearest.
                // A column goes by place every way: up and down it, and off
                // its sides.
                if (UiHomePagesColumn() && input.nav != 0)
                {
                    if (!MoveHomeFocus(shell, home, input.nav) && input.nav == toGames && home.recentCount > 0 &&
                        !homeLay.carouselHidden)
                        shell.homeFocus = HOME_FOCUS_RECENTS;
                }
                else if ((input.nav == toGames || input.nav == toPages ||
                     (input.nav == XINPUT_GAMEPAD_DPAD_LEFT && shell.homeNavFocus == 0) ||
                     (input.nav == XINPUT_GAMEPAD_DPAD_RIGHT && shell.homeNavFocus + 1 >= home.navCount)) &&
                    MoveHomeFocus(shell, home, input.nav))
                    ;
                else if (input.nav == XINPUT_GAMEPAD_DPAD_LEFT && shell.homeNavFocus > 0)
                    shell.homeNavFocus--;
                else if (input.nav == XINPUT_GAMEPAD_DPAD_RIGHT && shell.homeNavFocus + 1 < home.navCount)
                    shell.homeNavFocus++;
                else if (input.nav == toGames && home.recentCount > 0 && !homeLay.carouselHidden)
                    shell.homeFocus = HOME_FOCUS_RECENTS;
                else if ((pressed & XINPUT_GAMEPAD_A) && home.navCount > 0)
                {
                    // Straight into the page's content. Landing in the
                    // sidebar (Games and the Queue have it) rather than on
                    // the page would be a stop on the way to nowhere.
                    // Home's own button: you're here - down to the games.
                    const HomeNavView &button = home.nav[shell.homeNavFocus];
                    if (button.action < 0)
                    {
                        if (home.recentCount > 0)
                            shell.homeFocus = HOME_FOCUS_RECENTS;
                    }
                    else
                    {
                        // What the icon tile of its name opens - a page, or a
                        // picker that comes back here.
                        RunTileAction(shell, lib, gamesPath, button.action, -1);
                        if (shell.page != SHELL_PAGE_HOME)
                            shell.homeReturnToNav = true;
                    }
                }
                else if (pressed & XINPUT_GAMEPAD_B)
                {
                    // Home is the root, so B here is what B on the sidebar is
                    // everywhere else.
                    exitRequested = ExitMenu();
                    acted = !exitRequested;
                }
            }
            else
            {
                const int across = HomeRecentsAcross();
                // The carousel has no ends - past the last is the first -
                // unless it's set to stop at them.
                const bool wrap = home.recentCount > 1 && g_carouselEnds == 0;

                // Glide when idle: left alone a minute, on to the next game
                // every four seconds. Any press is input, and stops it.
                static DWORD glidedAt = 0;
                if (g_carouselAttract && home.recentCount > 1 && pressed == 0 && input.nav == 0 &&
                    UiIdleMs() > 60000 && GetTickCount() - glidedAt > 4000)
                {
                    glidedAt = GetTickCount();
                    shell.homeSelected = shell.homeSelected + 1 < home.recentCount ? shell.homeSelected + 1 : 0;
                }

                // LT and RT: to the next letter's first game, or back to the
                // start of this one's (the one before's, from its start).
                const bool letterJump = home.recentCount > 1 &&
                                        (input.triggers == UI_TRIGGER_LEFT || input.triggers == UI_TRIGGER_RIGHT) &&
                                        UiTriggersHeld() != (UI_TRIGGER_LEFT | UI_TRIGGER_RIGHT);
                if (letterJump)
                {
                    const int n = home.recentCount, at = shell.homeSelected;
                    const char here = CarouselLetter(home.recents[at].name);
                    int to = at;
                    if (input.triggers == UI_TRIGGER_RIGHT)
                    {
                        for (int k = 1; k < n; ++k)
                        {
                            const int i = at + k;
                            if (i >= n && !wrap)
                                break;
                            if (CarouselLetter(home.recents[i % n].name) != here)
                            {
                                to = i % n;
                                break;
                            }
                        }
                    }
                    else
                    {
                        // Back to this letter's first; from there, the last letter's first.
                        int i = at;
                        const bool atStart = at == 0 || CarouselLetter(home.recents[at - 1].name) != here;
                        if (atStart && (at > 0 || wrap))
                        {
                            i = (at - 1 + n) % n;
                            const char prev = CarouselLetter(home.recents[i].name);
                            while (i > 0 && CarouselLetter(home.recents[i - 1].name) == prev)
                                --i;
                        }
                        else
                            while (i > 0 && CarouselLetter(home.recents[i - 1].name) == here)
                                --i;
                        to = i;
                    }
                    shell.homeSelected = to;
                }
                // Along the games, and off them: left and right along a row,
                // up and down a column.
                const bool down = HomeGamesDown(home);
                const WORD prev = down ? XINPUT_GAMEPAD_DPAD_UP : XINPUT_GAMEPAD_DPAD_LEFT;
                const WORD next = down ? XINPUT_GAMEPAD_DPAD_DOWN : XINPUT_GAMEPAD_DPAD_RIGHT;
                const bool off = input.nav != 0 && input.nav != prev && input.nav != next;

                // Off their sides - and off the row's ends, when it has them -
                // to whatever's nearest.
                if ((off || (!wrap && input.nav == prev && shell.homeSelected == 0) ||
                     (!wrap && input.nav == next && shell.homeSelected + 1 >= home.recentCount)) &&
                    MoveHomeFocus(shell, home, input.nav))
                    ;
                else if (input.nav == prev && (shell.homeSelected > 0 || wrap))
                    shell.homeSelected = shell.homeSelected > 0 ? shell.homeSelected - 1 : home.recentCount - 1;
                else if (input.nav == next && (shell.homeSelected + 1 < home.recentCount || wrap))
                    shell.homeSelected = shell.homeSelected + 1 < home.recentCount ? shell.homeSelected + 1 : 0;
                else if ((down ? off : input.nav == toPages) && UiHomePagesShown())
                    shell.homeFocus = HOME_FOCUS_NAV; // a column: sideways to nothing, up to the page buttons
                else if (pressed & XINPUT_GAMEPAD_B)
                {
                    // Home is the root, so B here leaves the app wherever
                    // focus is on it - the dialog is what catches a slip.
                    exitRequested = ExitMenu();
                    acted = !exitRequested;
                }
                else if (pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER))
                {
                    shell.homeSelected += (pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) ? across : -across;
                    if (wrap)
                        shell.homeSelected = ((shell.homeSelected % home.recentCount) + home.recentCount) %
                                             home.recentCount;
                    if (shell.homeSelected > home.recentCount - 1) shell.homeSelected = home.recentCount - 1;
                    if (shell.homeSelected < 0) shell.homeSelected = 0;
                }
                else if (home.recents[shell.homeSelected].empty != HOME_EMPTY_NONE)
                {
                    // The stand-in tile: no games at all - A the Store, X the
                    // folders the library is read from; or none Show picks -
                    // A its options.
                    const int why = home.recents[shell.homeSelected].empty;
                    if ((pressed & XINPUT_GAMEPAD_A) && why == HOME_EMPTY_LIBRARY)
                        EnterPage(shell, SHELL_PAGE_STORE, false);
                    else if ((pressed & XINPUT_GAMEPAD_X) && why == HOME_EMPTY_LIBRARY)
                    {
                        EnterPage(shell, SHELL_PAGE_SETTINGS, false);
                        shell.sidebarFocused = false;
                        shell.settings.section = SETTINGS_SECTION_ASSETS;
                        shell.settings.focusRow = 0;
                        shell.settings.focusCol = 0;
                        shell.settings.scroll = 0.0f;
                        BuildSettingsPage(shell.settings, lib, gamesPath);
                    }
                    else if ((pressed & XINPUT_GAMEPAD_A) && why == HOME_EMPTY_FILTER)
                        OpenCarouselShowOptions();
                }
                else if (pressed & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_X | XINPUT_GAMEPAD_START))
                {
                    // START is the disc's install, as it is in the grid.
                    acted = HomeTileAction(shell, lib, gamesPath, pressed, home.recents[shell.homeSelected]);
                }
                else if ((pressed & XINPUT_GAMEPAD_Y) && home.recents[shell.homeSelected].app)
                {
                    // The app page's Options: rename.
                    int s = 0, i = 0;
                    if (FindHomeApp(home.recents[shell.homeSelected], &s, &i))
                    {
                        g_shelves[s].selected = i;
                        ShelfItemOptions(g_shelves[s]);
                        acted = true;
                    }
                }
                else if ((pressed & XINPUT_GAMEPAD_Y) && !home.recents[shell.homeSelected].disc)
                {
                    // The same Options as on the grid: favourite, rename, trainer.
                    const int index = LibraryIndexForTitle(lib, home.recents[shell.homeSelected].titleId);
                    if (index >= 0)
                    {
                        TitleUpdateAuth auth = { &haveAuth, authHeader, sizeof(authHeader) };
                        LibraryGameOptions(shell, lib, index, gamesPath, auth);
                        acted = true;
                    }
                }
            }
        }
        else if (shell.sidebarFocused && shell.sidebarOnStorage)
        {
            // The storage ring at the foot of the sidebar: A opens Storage.
            if (input.nav == XINPUT_GAMEPAD_DPAD_UP)
                shell.sidebarOnStorage = false;
            else if (pressed & XINPUT_GAMEPAD_A)
                EnterStoragePage(shell, lib, gamesPath, SidebarPage(shell), true);
            else if (pressed & XINPUT_GAMEPAD_B)
                EnterPage(shell, SHELL_PAGE_HOME, false);
        }
        else if (shell.sidebarFocused && shell.page == SHELL_PAGE_SETTINGS)
        {
            // Settings' own sections, shown as the highlight moves. No storage
            // ring under them: Settings has its own Storage section.
            if (input.nav == XINPUT_GAMEPAD_DPAD_UP || input.nav == XINPUT_GAMEPAD_DPAD_DOWN)
                StepSettingsSection(shell.settings, input.nav == XINPUT_GAMEPAD_DPAD_UP ? -1 : 1, lib, gamesPath);
            else if (pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER))
                StepSettingsSection(shell.settings, (pressed & XINPUT_GAMEPAD_LEFT_SHOULDER) ? -1 : 1, lib, gamesPath);
            else if (input.nav == XINPUT_GAMEPAD_DPAD_RIGHT || (pressed & XINPUT_GAMEPAD_A))
                shell.sidebarFocused = false;
            else if (pressed & XINPUT_GAMEPAD_B)
                EnterPage(shell, SHELL_PAGE_HOME, false);
        }
        else if (shell.sidebarFocused)
        {
            if (input.nav == XINPUT_GAMEPAD_DPAD_UP)
                ShowSidebarPage(shell, NextShownPage(SidebarPage(shell), -1));
            else if (input.nav == XINPUT_GAMEPAD_DPAD_DOWN)
            {
                const ShellPage next = NextShownPage(SidebarPage(shell), 1);
                if (next == SidebarPage(shell) && shell.storage.used >= 0.0f)
                    shell.sidebarOnStorage = true; // past the last page, the storage ring
                else
                    ShowSidebarPage(shell, next);
            }
            else if ((input.nav == XINPUT_GAMEPAD_DPAD_RIGHT || (pressed & XINPUT_GAMEPAD_A)) &&
                     PageTakesFocus(shell, shell.page))
            {
                shell.sidebarFocused = false;
                if (shell.page == SHELL_PAGE_QUEUE && shell.queueCount == 0)
                    shell.queueOnRecents = true; // no cards: the row is all there is
            }
            else if (pressed & XINPUT_GAMEPAD_B)
                EnterPage(shell, SHELL_PAGE_HOME, false); // the root, as B is everywhere but Home
        }
        else if (shell.page == SHELL_PAGE_LIBRARY && !shell.libraryInGame)
        {
            // Left from the first column goes to the sidebar, as B does.
            // B leaves the page for Home, the root. Left from the first
            // column goes to the sidebar, which is this page's own chrome.
            const bool toHome = (pressed & XINPUT_GAMEPAD_B) != 0;
            bool toSidebar = false;

            // The disc's tile, when there is one, is item 0 and the games
            // follow it - all of them, or on Favourites just those.
            const int discItems = LibraryDiscItems(shell);
            const int itemCount = LibraryShownGames(shell, lib) + discItems;
            const bool onDisc = discItems > 0 && shell.librarySelected == 0;
            const int chosenGame = LibraryGameAt(shell, lib, shell.librarySelected);
            const bool hasFilters = !shell.libraryFavourites && g_filterOfferedCount > 0;
            // On the row at the start of the frame: its press is spent there,
            // even when it took focus down into the games.
            const bool onFilters = hasFilters && shell.libraryOnFilters;

            if (onFilters)
            {
                // The filter row: left and right choose - the grid follows
                // at once, as on the dashboard - left off the first is the
                // sidebar, and down or A goes into the games.
                if (input.nav == XINPUT_GAMEPAD_DPAD_LEFT && !StepLibraryFilter(shell, -1))
                    FocusSidebar(shell);
                else if (input.nav == XINPUT_GAMEPAD_DPAD_RIGHT)
                    StepLibraryFilter(shell, 1);
                else if ((input.nav == XINPUT_GAMEPAD_DPAD_DOWN || (pressed & XINPUT_GAMEPAD_A)) && itemCount > 0)
                    shell.libraryOnFilters = false;
                else if (toHome)
                    FocusSidebar(shell); // B: to the sidebar, then from there Home
            }
            else if (hasFilters && input.nav == XINPUT_GAMEPAD_DPAD_UP &&
                     shell.librarySelected < LibraryGridColumns())
            {
                shell.libraryOnFilters = true; // up off the first row
            }
            else if (StepGrid(input, itemCount, LibraryPageVisibleRows(MakeLibraryView(shell, lib, gamesPath)),
                              shell.librarySelected))
                toSidebar = true;

            if (onFilters || shell.libraryOnFilters)
            {
                // Spent on the row, or on reaching it.
            }
            else if (toHome)
            {
                // B steps back out: to the sidebar first, and B there goes
                // Home - so a B pressed out of habit doesn't leave the page.
                FocusSidebar(shell);
            }
            else if (toSidebar)
            {
                FocusSidebar(shell);
            }
            else if (onDisc && (pressed & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_X | XINPUT_GAMEPAD_START)))
            {
                acted = DiscTileAction(shell, lib, gamesPath, pressed);
            }
            else if ((pressed & XINPUT_GAMEPAD_A) && chosenGame >= 0)
            {
                // The library is what you have, so A plays it - as the
                // dashboard and Aurora do.
                PlayLibraryGame(lib.games[chosenGame]);
                acted = true;
            }
            else if ((pressed & XINPUT_GAMEPAD_X) && chosenGame >= 0)
            {
                // Its page, with its DLC and title updates a button away - X,
                // as on the disc's tile.
                const InstalledGame &chosen = lib.games[chosenGame];
                dprintf("Selected: %s (Title ID %08lX)\n", chosen.displayName, chosen.titleId);
                shell.gameFromHome = false;
                OpenLibraryGame(shell, lib, chosen);
            }
            else if ((pressed & XINPUT_GAMEPAD_Y) && chosenGame >= 0)
            {
                // On a game: favourite it, or rename it.
                TitleUpdateAuth auth = { &haveAuth, authHeader, sizeof(authHeader) };
                LibraryGameOptions(shell, lib, chosenGame, gamesPath, auth);
                acted = true;
            }
            else if ((pressed & XINPUT_GAMEPAD_Y) && !shell.libraryFavourites)
            {
                // A shortcut, for the empty library, whose Y badge sends you
                // to Settings: to the paths the library is read from.
                shell.page = SHELL_PAGE_SETTINGS;
                shell.sidebarFocused = false;
                shell.settings.section = lib.count == 0 ? SETTINGS_SECTION_ASSETS : SETTINGS_SECTION_GENERAL;
                shell.settings.focusRow = 0;
                shell.settings.focusCol = 0;
                shell.settings.scroll = 0.0f;
                BuildSettingsPage(shell.settings, lib, gamesPath);
            }
        }
        else if (shell.page == SHELL_PAGE_APPS || shell.page == SHELL_PAGE_HOMEBREW ||
                 shell.page == SHELL_PAGE_EMULATORS)
        {
            ShelfKind kind = SHELF_APPS;
            ShelfForPage(shell.page, &kind);
            Shelf &shelf = g_shelves[kind];
            const int count = g_shelvesRead ? shelf.count : 0;

            if (pressed & XINPUT_GAMEPAD_B)
            {
                FocusSidebar(shell); // B there goes Home
            }
            else if (StepGrid(input, count, LibraryPageVisibleRows(MakeShelfView(shell, kind)), shelf.selected))
            {
                FocusSidebar(shell);
            }
            else if ((pressed & XINPUT_GAMEPAD_A) && count > 0)
            {
                PlayApp(shelf.items[shelf.selected]);
                acted = true;
            }
            else if ((pressed & XINPUT_GAMEPAD_Y) && count > 0)
            {
                ShelfItemOptions(shelf);
                acted = true;
            }
        }
        else if (GamePageOpen(shell))
        {
            const int f = shell.storeGameFocus;
            if ((pressed & XINPUT_GAMEPAD_B) && shell.page == SHELL_PAGE_LIBRARY)
            {
                shell.libraryInGame = false; // back to the library's grid
                if (shell.gameFromHome)
                    EnterPage(shell, SHELL_PAGE_HOME, false); // or to Home, where it was opened
            }
            else if ((pressed & XINPUT_GAMEPAD_B) && shell.page == SHELL_PAGE_STORE && g_storeGameBackCount > 0)
            {
                // Back to the game whose More like this opened this one.
                const StoreGame previous = g_storeGameBack[--g_storeGameBackCount];
                g_openingFromSimilar = true;
                OpenStoreGame(shell, previous);
                g_openingFromSimilar = false;
                // On the tile it was left by.
                shell.storeGameFocus = g_storeGameBackFocus[g_storeGameBackCount][0];
                shell.storeSimilarScroll = g_storeGameBackFocus[g_storeGameBackCount][1];
                if (shell.storeGameFocus - STORE_GAME_FOCUS_SIMILAR >= g_similarCount)
                    shell.storeGameFocus = STORE_GAME_FOCUS_SIMILAR;
            }
            else if (pressed & XINPUT_GAMEPAD_B)
            {
                // Back to the letter it was opened from, or the front page.
                shell.storeInGame = false;
                if (!shell.storeInLetter && !shell.storeInSection)
                    RequestFeaturedArt();
            }
            else if (pressed & XINPUT_GAMEPAD_A)
            {
                float installFraction = 0.0f;
                bool partial = false;
                const StoreInstallState installState =
                    StoreVersionState(lib, shell.storeVersionChosen, &installFraction, &partial);
                if (f >= STORE_GAME_FOCUS_SHOTS && f < STORE_GAME_FOCUS_ABOUT)
                {
                    ShowScreenshotsUI(g_gameShotsKey, g_gameShots, g_gameShotCount, f - STORE_GAME_FOCUS_SHOTS);
                    acted = true;
                }
                else if (f == STORE_GAME_FOCUS_ACHIEVEMENTS)
                {
                    ShowGameAchievements();
                    acted = true;
                }
                else if (f == STORE_GAME_FOCUS_ABOUT)
                {
                    // The whole synopsis, where the page has room for six lines.
                    const char *close[] = { Tr(STR_SYSTEM_CLOSE) };
                    ShowAlertButtonsUI(g_storeGame.name, g_gameAbout, NULL, close, 1, 20);
                    acted = true;
                }
                else if (f >= STORE_GAME_FOCUS_SIMILAR)
                {
                    // Copied out first: opening it fills the row afresh.
                    if (f - STORE_GAME_FOCUS_SIMILAR < g_similarCount)
                    {
                        const StoreGame next = g_similarGames[f - STORE_GAME_FOCUS_SIMILAR];
                        // The page being left, for B - on the Store only:
                        // a library page may be a game the Store hasn't got.
                        if (shell.page == SHELL_PAGE_STORE && g_storeArcade == NULL)
                        {
                            if (g_storeGameBackCount == STORE_GAME_BACK_MAX)
                            {
                                memmove(g_storeGameBack, g_storeGameBack + 1, sizeof(StoreGame) * (STORE_GAME_BACK_MAX - 1));
                                memmove(g_storeGameBackFocus, g_storeGameBackFocus + 1, sizeof(int) * 2 * (STORE_GAME_BACK_MAX - 1));
                                g_storeGameBackCount--;
                            }
                            g_storeGameBackFocus[g_storeGameBackCount][0] = f;
                            g_storeGameBackFocus[g_storeGameBackCount][1] = shell.storeSimilarScroll;
                            g_storeGameBack[g_storeGameBackCount++] = g_storeGame;
                        }
                        g_openingFromSimilar = true;
                        OpenStoreGame(shell, next);
                        g_openingFromSimilar = false;
                    }
                }
                else if (f == STORE_GAME_FOCUS_BUTTONS && installState == STORE_INSTALL_AVAILABLE &&
                         DiscInDriveFor(shell, g_storeGame.titleId))
                {
                    // Install from disc: the same install the disc's tile
                    // starts, without going back to it.
                    if (StartDiscInstall(shell, gamesPath))
                        acted = true;
                }
                else if (f == STORE_GAME_FOCUS_BUTTONS && StoreVersionCount() > 0 && GamePagePlays(shell, lib))
                {
                    PlayLibraryGame(*PageLibraryGame(lib));
                    acted = true;
                }
                else if (f == STORE_GAME_FOCUS_BUTTONS && StoreVersionCount() > 0 &&
                         (installState == STORE_INSTALL_QUEUED || installState == STORE_INSTALL_INSTALLING))
                {
                    // On its way: where to watch it.
                    shell.page = SHELL_PAGE_QUEUE;
                    shell.sidebarFocused = false;
                }
                else if (f == STORE_GAME_FOCUS_BUTTONS && StoreVersionCount() > 0 &&
                         installState != STORE_INSTALL_AVAILABLE)
                {
                    ShowShellToast(Tr(STR_ALREADY_INSTALLED), g_storeGame.name, UI_TOAST_INFO);
                }
                else if (f == STORE_GAME_FOCUS_BUTTONS && StoreVersionCount() > 0)
                {
                    // The keys, the first time - the keyboard, if they aren't saved.
                    // A slow install's question takes over the screen, so
                    // resync after it too.
                    const bool hadAuth = haveAuth;
                    bool viewQueue = false;
                    if (EnsureAuthHeader(haveAuth, authHeader, sizeof(authHeader)) &&
                        InstallStoreVersion(shell, lib, authHeader, &viewQueue))
                        acted = true;
                    if (!hadAuth)
                        acted = true;
                    if (viewQueue)
                    {
                        // Chosen in its question. On the cards, where it now
                        // is - shell.queueCount doesn't count it until the
                        // next refresh, so EnterPage alone would see an
                        // empty Queue and pick the recents row.
                        EnterPage(shell, SHELL_PAGE_QUEUE, false);
                        shell.sidebarFocused = false;
                        shell.queueOnRecents = false;
                        shell.queueSelected = 0;
                    }
                }
                else if (f == STORE_GAME_FOCUS_BUTTONS + STORE_GAME_BUTTON_VERSIONS && StoreVersionCount() > 1)
                {
                    ChooseStoreVersion(shell);
                    acted = true;
                }
                else if ((f == STORE_GAME_FOCUS_BUTTONS + STORE_GAME_BUTTON_DLC ||
                          f == STORE_GAME_FOCUS_BUTTONS + STORE_GAME_BUTTON_UPDATES) && !StoreGameIsIndie() &&
                         !StoreGameIsXbox())
                {
                    // The library's pickers, open over this page. The version
                    // chosen can name a different game to the entry - the
                    // entry is named for a title ID, and GTA IV shares one
                    // with Episodes from Liberty City - so its edition goes
                    // to the search as a second name to look under.
                    char edition[128] = "";
                    if (g_storeArcade == NULL)
                        ReleaseEdition(StoreReleaseOf(&g_storeGame, shell.storeVersionChosen), edition,
                                       sizeof(edition));
                    // Title updates: what's installed first, with the search
                    // a row away.
                    const bool updates = (f == STORE_GAME_FOCUS_BUTTONS + STORE_GAME_BUTTON_UPDATES);
                    if (updates)
                    {
                        acted = true;
                        TitleUpdateAuth auth = { &haveAuth, authHeader, sizeof(authHeader) };
                        ManageTitleUpdates(g_storeGame.titleId, g_storeGame.name, edition,
                                           InstalledMediaId(lib, g_storeGame.titleId), auth);
                    }
                    else
                    {
                        // DLC: what's installed and what's online, in
                        // dialogs over this page.
                        acted = true;
                        TitleUpdateAuth auth = { &haveAuth, authHeader, sizeof(authHeader) };
                        ManageDlc(g_storeGame.titleId, g_storeGame.name, edition, auth);
                    }
                }
                else if (f == STORE_GAME_FOCUS_BUTTONS + STORE_GAME_BUTTON_MANAGE && GamePageManages(lib))
                {
                    // Its parts on every drive, a page over this one.
                    // An indie game by the key the library knows it by.
                    ManageGameStorage(shell, lib, gamesPath,
                                      StoreGameIsIndie() ? IndieGameKey(g_storeArcade->name) : g_storeGame.titleId,
                                      g_storeGame.name);
                    acted = true;
                }
            }
            else if (input.nav != 0)
            {
                StepStoreGame(input.nav, shell, lib);
            }
        }
        else if (shell.page == SHELL_PAGE_STORE && shell.storeInHomebrew)
        {
            int &row = shell.homebrewRow;
            int &place = shell.homebrewPlace;
            const int across = StoreRowTilesAcross();
            if (pressed & XINPUT_GAMEPAD_B)
            {
                shell.storeInHomebrew = false; // back to the front page, on its button
            }
            else if (input.nav == XINPUT_GAMEPAD_DPAD_LEFT && place == 0)
            {
                FocusSidebar(shell);
            }
            else if ((pressed & XINPUT_GAMEPAD_A) && HomebrewRowCount(row) > 0)
            {
                ShowHomebrewItem(shell, HomebrewItemAt(row, place));
                RefreshHomebrewPage(); // its folder may be new
                acted = true;
            }
            else if (input.nav == XINPUT_GAMEPAD_DPAD_LEFT)
            {
                place--;
            }
            else if (input.nav == XINPUT_GAMEPAD_DPAD_RIGHT && place + 1 < HomebrewRowCount(row))
            {
                place++;
            }
            else if (input.nav == XINPUT_GAMEPAD_DPAD_UP || input.nav == XINPUT_GAMEPAD_DPAD_DOWN)
            {
                // The next row with something in it, on the tile in the same
                // place on screen - or its last, if it's shorter.
                const int step = (input.nav == XINPUT_GAMEPAD_DPAD_UP) ? -1 : 1;
                for (int next = row + step; next >= 0 && next < HOMEBREW_KIND_COUNT; next += step)
                {
                    if (HomebrewRowCount(next) == 0)
                        continue;
                    const int column = place - shell.homebrewRowScroll[row];
                    place = shell.homebrewRowScroll[next] + column;
                    if (place > HomebrewRowCount(next) - 1)
                        place = HomebrewRowCount(next) - 1;
                    row = next;
                    break;
                }
            }
            else if (pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER))
            {
                // A screenful along the row.
                place += (pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) ? across : -across;
                if (place > HomebrewRowCount(row) - 1)
                    place = HomebrewRowCount(row) - 1;
                if (place < 0)
                    place = 0;
            }
        }
        else if (shell.page == SHELL_PAGE_STORE && shell.storeInLetter && shell.storeFilterOpen)
        {
            if (pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_Y))
            {
                shell.storeFilterOpen = false;
                if (shell.storeFilterChanged)
                    SaveFilter();
                shell.storeFilterChanged = false;
            }
            else if (StepFilterPanel(input, shell))
            {
                shell.storeFilterChanged = true;
                RefilterLetter(shell);
            }
        }
        else if (shell.page == SHELL_PAGE_STORE && shell.storeInLetter)
        {
            if (pressed & XINPUT_GAMEPAD_B)
            {
                // Back to the page it was opened from, on the same letter.
                shell.storeInLetter = false;
                if (!shell.storeInSection)
                    RequestFeaturedArt();
            }
            else if ((pressed & XINPUT_GAMEPAD_Y) && shell.storeSearch)
            {
                acted = OpenStoreSearch(shell);
            }
            else if ((pressed & XINPUT_GAMEPAD_Y) && LetterFilterable(shell))
            {
                shell.storeFilterOpen = true;
                if (FilterRowDisabled(shell, shell.storeFilterFocus))
                    shell.storeFilterFocus = FILTER_ROW_REGIONS;
            }
            else if ((pressed & XINPUT_GAMEPAD_X) && LetterFiltersEmptied(shell))
            {
                // Reset, as the panel's button - and as there, back to the
                // default rather than to nothing, which leaves the games we
                // don't have showing.
                memset(&g_filter, 0, sizeof(g_filter));
                g_filter.showMissing = true;
                SaveFilter();
                RefilterLetter(shell);
            }
            else if ((pressed & XINPUT_GAMEPAD_A) && shell.storeGameCount > 0)
            {
                if (shell.storeSearch)
                {
                    // Only a search's results are in g_searchHits - All games has more.
                    const StoreHit &hit = g_searchHits[shell.storeSelected];
                    if (hit.game != NULL)
                        OpenStoreGame(shell, *hit.game);
                    else
                        OpenArcadeGame(shell, *hit.arcade);
                }
                else if (shell.storeLetterArcade)
                    OpenArcadeGame(shell, *g_arcadeGames[shell.storeSelected]);
                else
                    OpenStoreGame(shell, g_storeGames[shell.storeSelected]);
            }
            else
                StepStoreLetter(input, shell);
        }
        else if (shell.page == SHELL_PAGE_STORE && shell.storeInSection)
        {
            const int set = shell.storeSection;
            const int focusBefore = shell.sectionFocus[set];
            if (pressed & XINPUT_GAMEPAD_B)
            {
                shell.storeInSection = false; // back to the front page, on its button
                RequestFeaturedArt();
            }
            else if (pressed & XINPUT_GAMEPAD_Y)
            {
                acted = OpenStoreSearch(shell); // as on the front page; B from the results comes back here
            }
            else if ((pressed & XINPUT_GAMEPAD_A) && shell.sectionRow >= 0 && SectionHasRows(set))
            {
                // A game in a row: its page, over this one.
                const SectionRowSet &rows = SectionRows(set);
                if (set == SECTION_XBLA)
                    OpenArcadeGame(shell, *rows.arcade[shell.sectionRow][shell.sectionPlace]);
                else
                    OpenStoreGame(shell, rows.discs[shell.sectionRow][shell.sectionPlace]);
            }
            else if (pressed & XINPUT_GAMEPAD_A)
            {
                const int l = shell.sectionFocus[set];
                if (g_sectionLetterCounts[set][l] > 0)
                    OpenStoreLetter(shell, kStoreLetters[l], set);
                else
                    ShowShellToast(Tr(STR_NO_GAMES_HERE), Tr(STR_NOTHING_IN_THE_COLLECTION_STARTS), UI_TOAST_INFO);
            }
            else if (input.nav != 0 && shell.sectionRow >= 0 && SectionHasRows(set))
                StepSectionRows(input.nav, shell);
            else if (input.nav != 0)
                StepSectionFocus(input.nav, shell);

            if (shell.storeInSection && !shell.storeInLetter && shell.sectionFocus[set] != focusBefore)
                PrefetchLetterCovers(kStoreLetters[shell.sectionFocus[set]], set);
        }
        else if (shell.page == SHELL_PAGE_STORE)
        {
            const int focusBefore = shell.storeFocus;
            if (shell.keysSaved)
                shell.storeOnSignIn = false; // signed in: the banner's gone
            if (pressed & XINPUT_GAMEPAD_B)
                EnterPage(shell, SHELL_PAGE_HOME, false);
            else if (pressed & XINPUT_GAMEPAD_Y)
                acted = OpenStoreSearch(shell); // from anywhere on the page
            else if (shell.storeOnSignIn)
            {
                // The sign-in banner: A asks, down goes back to the games.
                if (pressed & XINPUT_GAMEPAD_A)
                {
                    SignInToArchiveOrg(false);
                    acted = true;
                }
                else if (input.nav == XINPUT_GAMEPAD_DPAD_DOWN)
                    shell.storeOnSignIn = false;
            }
            else if (pressed & XINPUT_GAMEPAD_A)
                acted = ActOnStoreFocus(shell);
            else if (input.nav != 0)
            {
                StepStoreFocus(input.nav, shell);
                // Up off the featured games, which are the top: the banner.
                if (input.nav == XINPUT_GAMEPAD_DPAD_UP && shell.storeFocus == focusBefore && !shell.keysSaved &&
                    shell.storeFocus < STORE_FOCUS_BUTTONS)
                    shell.storeOnSignIn = true;
            }

            if (!shell.storeInLetter && shell.storeFocus != focusBefore && shell.storeFocus >= STORE_FOCUS_LETTERS &&
                shell.storeFocus < STORE_FOCUS_SPOTLIGHT)
                PrefetchLetterCovers(kStoreLetters[shell.storeFocus - STORE_FOCUS_LETTERS], -1);
        }
        else if (shell.page == SHELL_PAGE_STORAGE)
        {
            g_filesLibrary = &lib;
            acted = shell.filesOpen     ? FilesInput(shell, input)
                    : shell.storageParts ? StoragePartsInput(shell, input, lib, gamesPath)
                    : shell.storageList ? StorageListInput(shell, input, lib, gamesPath)
                                        : StoragePageInput(shell, input, lib, gamesPath);
        }
        else if (shell.page == SHELL_PAGE_QUEUE)
        {
            // Up off the first card steps into the row of installs above it;
            // down out of the row comes back to it. Left there walks the row
            // before it reaches the sidebar, the way a row of tiles should.
            if (shell.queueOnRecents)
            {
                if (input.nav == XINPUT_GAMEPAD_DPAD_DOWN && shell.queueCount > 0)
                {
                    shell.queueOnRecents = false;
                    shell.queueSelected = 0;
                    shell.queueSelectedId = shell.queueJobs[shell.queueSelected].id;
                }
                else if (input.nav == XINPUT_GAMEPAD_DPAD_LEFT)
                {
                    if (shell.queueRecentFocus > 0)
                        shell.queueRecentFocus--;
                    else
                        FocusSidebar(shell); // the row's start, so out to the chrome
                }
                else if (input.nav == XINPUT_GAMEPAD_DPAD_RIGHT &&
                         shell.queueRecentFocus < shell.queueRecentCount - 1)
                    shell.queueRecentFocus++;
            }
            else
            {
                const int was = shell.queueSelected;
                StepSelection(input.nav, shell.queueCount, shell.queueSelected);
                if (input.nav == XINPUT_GAMEPAD_DPAD_UP && shell.queueSelected == was &&
                    shell.queueRecentCount > 0)
                    shell.queueOnRecents = true;
                if (shell.queueCount > 0)
                    shell.queueSelectedId = shell.queueJobs[shell.queueSelected].id;
            }

            if (pressed & XINPUT_GAMEPAD_B)
            {
                FocusSidebar(shell); // B there goes Home
            }
            else if (pressed & XINPUT_GAMEPAD_Y)
            {
                // Night mode, from anywhere on the page - this is where you
                // are when you've just queued the night's downloads. A, B
                // and X are all taken here; Y isn't. See NightMode.h.
                if (ArmNightMode() == NIGHT_ARMED)
                {
                    // Black straight away - that is the indicator - and
                    // acted so this frame doesn't go on to draw the Queue
                    // page over the top of it.
                    DrawNightFrame(0, true);
                    acted = true;
                }
                else
                    ShowShellToast(Tr(STR_NOTHING_IS_DOWNLOADING),
                                   Tr(STR_NIGHT_MODE_TURNS_THE_CONSOLE),
                                   UI_TOAST_INFO);
            }
            else if (input.nav == XINPUT_GAMEPAD_DPAD_LEFT && !shell.queueOnRecents)
            {
                FocusSidebar(shell);
            }
            else if ((pressed & XINPUT_GAMEPAD_X) && shell.queueOnRecents && shell.queueRecentCount > 0)
            {
                // The same removal a finished card's X did: the tile is the
                // job, so clearing one clears the other.
                const int id = shell.queueRecents[shell.queueRecentFocus].id;
                if (IsGameJobId(id))
                    RemoveGameJob(id);
                else if (IsDiscJobId(id))
                    RemoveDiscJob(id);
                else
                    RemoveQueueJob(id);
            }
            else if ((pressed & XINPUT_GAMEPAD_A) && !shell.queueOnRecents && shell.queueCount > 0)
            {
                // Pause and resume, not asked about: nothing is lost either
                // way, and the row says which it is now.
                const QueueJobSnapshot &job = shell.queueJobs[shell.queueSelected];

                if (job.state == QUEUE_FINISHED || IsDiscJobId(job.id) || IsFileJobId(job.id))
                {
                    // Nothing to pause.
                }
                else if (job.state == QUEUE_PAUSED)
                {
                    if (IsGameJobId(job.id))
                        ResumeGameJob(job.id);
                    else
                        ResumeQueueJob(job.id);
                }
                else if (IsGameJobId(job.id))
                    PauseGameJob(job.id);
                else
                    PauseQueueJob(job.id);
            }
            else if ((pressed & XINPUT_GAMEPAD_X) && !shell.queueOnRecents && shell.queueCount > 0)
            {
                const QueueJobSnapshot &job = shell.queueJobs[shell.queueSelected];

                if (job.state == QUEUE_FINISHED)
                {
                    if (IsGameJobId(job.id))
                        RemoveGameJob(job.id);
                    else if (IsDiscJobId(job.id))
                        RemoveDiscJob(job.id);
                    else if (IsFileJobId(job.id))
                        RemoveFileJob(job.id);
                    else
                        RemoveQueueJob(job.id);
                }
                else if (IsFileJobId(job.id))
                {
                    // A stopped copy takes back what it had copied, so asked.
                    if (ShowConfirmUI(Tr(STR_FILES_STOP), job.gameName, Tr(STR_FILES_STOP_DETAIL), Tr(STR_STOP)))
                        CancelFileJob(job.id);
                    acted = true;
                }
                else if (IsGameJobId(job.id))
                {
                    if (ShowConfirmUI(Tr(STR_STOP_INSTALLING), job.gameName,
                                      Tr(STR_THE_GAME_WONT_BE_INSTALLED),
                                      Tr(STR_STOP)))
                        CancelGameJob(job.id);
                    acted = true;
                }
                else if (IsDiscJobId(job.id))
                {
                    if (ShowConfirmUI(Tr(STR_STOP_INSTALLING), job.gameName,
                                      Tr(STR_THE_GAME_WONT_BE_INSTALLED_2),
                                      Tr(STR_STOP)))
                        CancelDiscJob(job.id);
                    acted = true;
                }
                else
                {
                    // Asked, like stopping a disc install: a big pack can be
                    // most of the way there. The download carries on while the
                    // question is up - it's on its own thread now.
                    if (ShowConfirmUI(Tr(STR_STOP_DOWNLOADING), job.title,
                                      job.kind == QUEUE_JOB_DLC_PACK ? Tr(STR_FILES_THAT_ALREADY_FINISHED_STAY)
                                                                     : Tr(STR_THE_UPDATE_WONT_BE_INSTALLED),
                                      Tr(STR_STOP)))
                        CancelQueueJob(job.id);
                    acted = true;
                }
            }
        }
        else if (shell.page == SHELL_PAGE_SETTINGS)
        {
            SettingsPage &settings = shell.settings;
            const SettingsRowView *row = settings.count > 0 ? &settings.rows[settings.focusRow] : NULL;
            const SettingsControlView *control =
                (row != NULL && settings.focusCol < row->controlCount) ? &row->controls[settings.focusCol] : NULL;
            const bool onValue = (control != NULL && control->kind == SETTINGS_CONTROL_VALUE);

            if (settings.section == SETTINGS_SECTION_STORAGE)
            {
                // The Storage page, in the section's place: B, LB and RB as on
                // any section, left off its first column to the sections; the
                // rest is the page's own. What it opens - a drive's list, a
                // game's parts, the files - takes the screen as before, and
                // coming back out of it lands here.
                if (pressed & XINPUT_GAMEPAD_B)
                    FocusSidebar(shell);
                else if (pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER))
                    StepSettingsSection(settings, (pressed & XINPUT_GAMEPAD_LEFT_SHOULDER) ? -1 : 1, lib, gamesPath);
                else if (input.nav == XINPUT_GAMEPAD_DPAD_LEFT && shell.storageColumn == 0)
                    FocusSidebar(shell);
                else
                {
                    g_filesLibrary = &lib;
                    acted = StoragePageInput(shell, input, lib, gamesPath);
                    if (shell.storageList || shell.storageParts || shell.filesOpen)
                    {
                        shell.page = SHELL_PAGE_STORAGE;
                        shell.storageReturn = SHELL_PAGE_SETTINGS;
                        shell.storageFromRing = false;
                        shell.storageFromGame = false;
                    }
                }
            }
            else if (pressed & XINPUT_GAMEPAD_B)
            {
                // To the sections first - where left would go, if left
                // weren't changing a value - and B there goes Home.
                FocusSidebar(shell);
            }
            else if (pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER))
            {
                StepSettingsSection(settings, (pressed & XINPUT_GAMEPAD_LEFT_SHOULDER) ? -1 : 1, lib, gamesPath);
            }
            else if (row == NULL)
            {
                FocusSidebar(shell);
            }
            else if ((pressed & XINPUT_GAMEPAD_X) && row->kind == SETTINGS_VIEW_FOLDER &&
                     settings.args[settings.focusRow] >= 0)
            {
                // Remove, straight from the row (issue #23).
                SettingsOutcome changed = { false, false };
                RemoveFolderRow(settings.args[settings.focusRow], lib, gamesPath, changed);
                if (changed.rescanLibrary)
                    RequestAnnouncedRescan(shell);
                if (changed.rescanShelves)
                    shell.rescanShelves = true;
                shell.settingsStale = true;
                acted = true;
            }
            else if (input.nav == XINPUT_GAMEPAD_DPAD_UP || input.nav == XINPUT_GAMEPAD_DPAD_DOWN)
            {
                StepSettingsRow(settings, input.nav == XINPUT_GAMEPAD_DPAD_UP ? -1 : 1);
            }
            else if (input.nav == XINPUT_GAMEPAD_DPAD_LEFT || input.nav == XINPUT_GAMEPAD_DPAD_RIGHT)
            {
                // A value changes in place; otherwise along the row, and off
                // its left end to the sidebar.
                const bool right = (input.nav == XINPUT_GAMEPAD_DPAD_RIGHT);
                if (onValue && row->kind == SETTINGS_VIEW_FOLDER)
                {
                    // What the folder holds: shown at once, saved once you
                    // stop (SavePendingFolderKind, below).
                    if (StepFolderKind(settings.args[settings.focusRow], right ? 1 : -1))
                    {
                        PlayUiSound(UI_SOUND_MOVE);
                        shell.settingsStale = true;
                    }
                    else if (!right)
                        FocusSidebar(shell); // past the first kind, on to the sidebar, as other rows do
                }
                else if (onValue && settings.actions[settings.focusRow][settings.focusCol] == SETTINGS_ROW_CLOCK)
                {
                    StepClock(right ? 1 : -1);
                    shell.stale = true;
                }
                else if (onValue &&
                         settings.actions[settings.focusRow][settings.focusCol] == SETTINGS_ROW_UPDATES_AT_START)
                {
                    StepUpdatesAtStart(right ? 1 : -1);
                    shell.settingsStale = true;
                }
                else if (onValue && settings.actions[settings.focusRow][settings.focusCol] == SETTINGS_ROW_HOME_BACKGROUND)
                {
                    StepHomeBackground(right ? 1 : -1);
                    shell.stale = true;
                }
                else if (onValue && settings.actions[settings.focusRow][settings.focusCol] == SETTINGS_ROW_ACCENT)
                {
                    StepAccent(right ? 1 : -1);
                    shell.stale = true;
                }
                else if (onValue && settings.actions[settings.focusRow][settings.focusCol] == SETTINGS_ROW_TEXT_SIZE)
                {
                    StepTextSize(right ? 1 : -1);
                    shell.stale = true;
                }
                else if (onValue && settings.actions[settings.focusRow][settings.focusCol] == SETTINGS_ROW_TILE_STYLE)
                {
                    StepTileStyle(right ? 1 : -1);
                    shell.stale = true;
                }
                else if (onValue && settings.actions[settings.focusRow][settings.focusCol] == SETTINGS_ROW_HOME_VIEW)
                {
                    StepHomeView(right ? 1 : -1);
                    FocusLastPlayedOnHome(shell, lib);
                    shell.stale = true;
                }
                else if (onValue && settings.actions[settings.focusRow][settings.focusCol] == SETTINGS_ROW_CAROUSEL_STYLE)
                {
                    StepCarouselStyle(right ? 1 : -1);
                    shell.stale = true;
                }
                else if (onValue && settings.actions[settings.focusRow][settings.focusCol] == SETTINGS_ROW_INSTALL_TYPE)
                {
                    // Right is Folder, left GOD; past either end does nothing.
                    if (InstallAsFolderSetting() != right)
                        ToggleInstallType();
                    shell.stale = true;
                }
                else if (onValue)
                {
                    StepDiscSpeed(right ? 1 : -1);
                    shell.stale = true;
                }
                else if (right && row->kind != SETTINGS_VIEW_FOLDER && settings.focusCol + 1 < row->controlCount)
                    settings.focusCol++;
                else if (!right && settings.focusCol > 0 && row->kind != SETTINGS_VIEW_FOLDER)
                    settings.focusCol--;
                else if (!right)
                    FocusSidebar(shell);
            }
            else if ((pressed & XINPUT_GAMEPAD_A) && !(onValue && row->kind != SETTINGS_VIEW_FOLDER) &&
                     settings.actions[settings.focusRow][row->kind == SETTINGS_VIEW_FOLDER ? 0 : settings.focusCol] !=
                         SETTINGS_ROW_NONE)
            {
                const int col = (row->kind == SETTINGS_VIEW_FOLDER) ? 0 : settings.focusCol;
                // A tick in place takes over the screen only to rescan, so it
                // sounds here; anything that opens something has its own.
                if (row->kind == SETTINGS_VIEW_FOLDER || (control != NULL && control->kind == SETTINGS_CONTROL_CHECK))
                    PlayUiSound(UI_SOUND_SELECT);
                SettingsOutcome changed = RunSettingsRow(settings.actions[settings.focusRow][col],
                                                         settings.args[settings.focusRow], lib, gamesPath,
                                                         sizeof(gamesPath));

                if (changed.rescanLibrary)
                    RequestAnnouncedRescan(shell);
                if (changed.rescanShelves)
                    shell.rescanShelves = true;

                // A different library makes the old row number meaningless.
                if (changed.libraryChanged)
                {
                    shell.librarySelected = 0;
                    shell.libraryScroll = -1;
                }

                // The cached header was built from the old keys - or from
                // keys that no longer exist.
                if (changed.keysChanged)
                    haveAuth = false;

                if (changed.openStorage)
                    EnterStoragePage(shell, lib, gamesPath, SHELL_PAGE_SETTINGS, false);
                if (changed.editHome)
                {
                    EnterPage(shell, SHELL_PAGE_HOME, false);
                    OpenHomeEdit();
                }

                acted = true;
            }
        }
        else
        {
            // Nothing should land here. Leave for Home rather than leave the
            // pad doing nothing.
            if (pressed & XINPUT_GAMEPAD_B)
                EnterPage(shell, SHELL_PAGE_HOME, false);
        }

        if (exitRequested || g_tileExitAsked)
        {
            dprintf("Exiting\n");
            break;
        }

        // Genre and rating last only while the Store's open. A letter left
        // open behind is shown again without them.
        if (shell.page != SHELL_PAGE_STORE)
        {
            if (shell.storeFilterOpen)
            {
                shell.storeFilterOpen = false;
                if (shell.storeFilterChanged)
                    SaveFilter();
                shell.storeFilterChanged = false;
            }
            if (ClearSessionFilters() && shell.storeInLetter && LetterFilterable(shell))
                RefilterLetter(shell);
        }

        // A sound for a press that changed something - none when a dialog
        // or the keyboard took over, as those have their own.
        if (!acted && (pressed != 0 || input.nav != 0) && FocusSignature(shell) != focusBefore)
        {
            if (pressed & XINPUT_GAMEPAD_A)
                PlayUiSound(UI_SOUND_SELECT);
            else if (pressed & XINPUT_GAMEPAD_B)
                PlayUiSound(UI_SOUND_BACK);
            else
                PlayUiSound(shell.page != pageBefore ? UI_SOUND_PAGE : UI_SOUND_MOVE);
        }

        if (acted)
        {
            ResyncUiInput();
            shell.stale = true;
            continue; // refresh first, then draw
        }

        // --- Draw ---
        UiHint hints[8];
        int hintCount = 0;

        if (shell.sidebarFocused)
        {
            if (shell.sidebarOnStorage && shell.storage.used >= 0.0f)
                hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_STORAGE_TITLE));
            else if (PageTakesFocus(shell, shell.page))
                hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_SELECT));
            hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_NAV_HOME));
        }

        switch (shell.page)
        {
        case SHELL_PAGE_HOME:
        {
            if (g_carouselRefocus)
            {
                shell.homeSelected = 0;
                g_carouselRefocus = false;
            }
            HomePageView view = MakeHomeView(shell, lib);

            // BACK opens the System panel from anywhere on Home - said, so
            // it's found. First, with START beside it when there is one: the
            // two small buttons in the middle of the pad, then the face
            // buttons, then B.
            // The hints widget can leave these two out: they're always the same.
            UiHomeLayout hintLay;
            UiGetHomeLayout(&hintLay);
            const bool system = hintLay.opt[UI_OPT_HINTS_SYSTEM] != 0;
            if (system)
                hintCount = AddHint(hints, hintCount, UI_BUTTON_BACK, TrW(STR_SYSTEM));
            if (system && !(shell.homeFocus == HOME_FOCUS_RECENTS && view.recentCount > 0 &&
                            view.recents[view.recentFocus].disc) &&
                !(shell.homeFocus == HOME_FOCUS_DISC && shell.hasDisc)) // Start installs there
                hintCount = AddHint(hints, hintCount, UI_BUTTON_START, TrW(STR_EDIT_HOME));

            if (shell.homeFocus == HOME_FOCUS_NAV)
            {
                if (view.navCount > 0)
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_OPEN));
                hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_EXIT));
            }
            else if (shell.homeFocus == HOME_FOCUS_STORAGE)
            {
                hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_OPEN));
                hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_EXIT));
            }
            else if (shell.homeFocus == HOME_FOCUS_DOWNLOAD)
            {
                hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_VIEW_IN_THE_QUEUE), TrW(STR_NAV_QUEUE));
                if (g_homeDownloadJob >= 0 && !IsDiscJobId(g_homeDownloadJob) && !IsFileJobId(g_homeDownloadJob))
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_X,
                                        TrW(g_homeDownloadPaused ? STR_RESUME : STR_PAUSE), NULL);
                hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_EXIT));
            }
            else if (shell.homeFocus == HOME_FOCUS_DISC)
            {
                if (shell.hasDisc)
                    hintCount = AddDiscHints(shell, hints, hintCount);
                hintCount = AddHint(hints, hintCount, UI_BUTTON_Y, TrW(DiscTrayOpen() ? STR_CLOSE_TRAY : STR_OPEN_TRAY));
                hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_EXIT));
            }
            else if (shell.homeFocus == HOME_FOCUS_PROFILE)
            {
                hintCount = AddHint(hints, hintCount, UI_BUTTON_A,
                                    TrW(view.gamertag != NULL ? STR_SWITCH_PROFILE : STR_SIGN_IN));
                hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_EXIT));
            }
            else if (shell.homeFocus == HOME_FOCUS_TILE)
            {
                UiHomeLayout tileLay;
                UiGetHomeLayout(&tileLay);
                const int t = shell.homeTile >= 0 && shell.homeTile < UI_HOME_TILES_MAX ? shell.homeTile : 0;
                const bool game = (tileLay.tiles[t].kind == UI_TILE_KIND_GAME || tileLay.tiles[t].kind == UI_TILE_KIND_RECENT) &&
                                  view.tiles[t].titleId != 0;
                if (game)
                {
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_PLAY));
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_X, TrW(STR_VIEW_GAME), TrW(STR_VIEW));
                }
                else if (tileLay.tiles[t].kind == UI_TILE_KIND_ACTION || view.tiles[t].favourites)
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_OPEN));
                hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_EXIT));
            }
            else if (view.recentCount > 0 && view.recents[view.recentFocus].empty == HOME_EMPTY_LIBRARY)
            {
                hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_NAV_STORE));
                hintCount = AddHint(hints, hintCount, UI_BUTTON_X, TrW(STR_HOME_FOLDERS));
                hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_EXIT));
            }
            else if (view.recentCount > 0 && view.recents[view.recentFocus].empty == HOME_EMPTY_FILTER)
            {
                hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_FILTER));
                hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_EXIT));
            }
            else
            {
                // On the disc's tile the buttons say what its state allows,
                // the same as they do on the grid.
                const bool onDisc = view.recentCount > 0 && view.recents[view.recentFocus].disc;
                if (onDisc)
                    hintCount = AddDiscHints(shell, hints, hintCount);
                else if (view.recentCount > 0 && view.recents[view.recentFocus].app)
                {
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_START));
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_Y, TrW(STR_OPTIONS));
                }
                else if (view.recentCount > 0)
                {
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_PLAY));
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_X, TrW(STR_VIEW_GAME), TrW(STR_VIEW));
                    if (!view.recents[view.recentFocus].favourites)
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_Y, TrW(STR_OPTIONS));
                }
                hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_EXIT));
            }
            if (shell.systemPopup)
                ShowSystemPopup();
            RenderHomeFrame(view, hints, hintCount);
            break;
        }

        case SHELL_PAGE_LIBRARY:
            if (shell.libraryInGame)
            {
                RenderGamePageFrame(shell, lib, hints, hintCount);
            }
            else
            {
                LibraryPageView view = MakeLibraryView(shell, lib, gamesPath);

                if (!shell.sidebarFocused)
                {
                    // The console's own A, X, B order. On the disc's tile they
                    // say what the disc's state allows.
                    const int itemCount = LibraryShownGames(shell, lib) + LibraryDiscItems(shell);
                    const bool onDisc = LibraryDiscItems(shell) > 0 && shell.librarySelected == 0;

                    if (view.filterFocused)
                    {
                        // On the filter row: left and right choose, and the
                        // grid follows as they do.
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_DPAD_LR, TrW(STR_FILTER));
                    }
                    else if (onDisc)
                    {
                        switch (view.discTile)
                        {
                        case DISC_TILE_READY:
                            hintCount = AddHint(hints, hintCount, UI_BUTTON_START, TrW(STR_INSTALL_TO_HARD_DRIVE), TrW(STR_INSTALL));
                            hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_PLAY));
                            hintCount = AddHint(hints, hintCount, UI_BUTTON_X, TrW(STR_VIEW_GAME), TrW(STR_VIEW));
                            break;
                        case DISC_TILE_INSTALLED:
                            hintCount = AddHint(hints, hintCount, UI_BUTTON_START, TrW(STR_INSTALL_AGAIN), TrW(STR_REINSTALL));
                            hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_PLAY));
                            hintCount = AddHint(hints, hintCount, UI_BUTTON_X, TrW(STR_VIEW_GAME), TrW(STR_VIEW));
                            break;
                        case DISC_TILE_INSTALLING:
                            hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_VIEW_IN_THE_QUEUE), TrW(STR_NAV_QUEUE));
                            break;
                        case DISC_TILE_UNREADABLE:
                            hintCount = AddHint(hints, hintCount, UI_BUTTON_A_SHOWN, TrW(STR_WHY));
                            break;
                        default:
                            break;
                        }
                    }
                    else if (LibraryGameAt(shell, lib, shell.librarySelected) >= 0)
                    {
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_PLAY));
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_X, TrW(STR_VIEW_GAME), TrW(STR_VIEW));
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_Y, TrW(STR_OPTIONS));
                    }
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_B, shell.sidebarFocused ? TrW(STR_NAV_HOME) : TrW(STR_BUTTON_BACK));
                    const int pageItems = LibraryPageVisibleRows(view) * LibraryGridColumns();
                    if (itemCount > pageItems)
                        hintCount = AddHint(hints, hintCount, PageHintButton(shell.librarySelected, pageItems, itemCount),
                                            TrW(STR_PAGE));
                }

                RenderLibraryFrame(view, hints, hintCount);

                shell.librarySelected = view.selected;
                shell.libraryScroll = view.scroll;
            }
            break;

        case SHELL_PAGE_APPS:
        case SHELL_PAGE_HOMEBREW:
        case SHELL_PAGE_EMULATORS:
        {
            ShelfKind kind = SHELF_APPS;
            ShelfForPage(shell.page, &kind);
            Shelf &shelf = g_shelves[kind];
            LibraryPageView view = MakeShelfView(shell, kind);

            if (!shell.sidebarFocused)
            {
                if (view.count > 0)
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_START));
                if (view.count > 0)
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_Y, TrW(STR_OPTIONS));
                hintCount = AddHint(hints, hintCount, UI_BUTTON_B, shell.sidebarFocused ? TrW(STR_NAV_HOME) : TrW(STR_BUTTON_BACK));
                const int pageItems = LibraryPageVisibleRows(view) * LibraryGridColumns();
                if (view.count > pageItems)
                    hintCount = AddHint(hints, hintCount, PageHintButton(shelf.selected, pageItems, view.count),
                                        TrW(STR_PAGE));
            }

            RenderLibraryFrame(view, hints, hintCount);

            shelf.selected = view.selected;
            shelf.scroll = view.scroll;
            break;
        }

        case SHELL_PAGE_STORE:
            if (shell.storeInGame)
            {
                RenderGamePageFrame(shell, lib, hints, hintCount);
            }
            else if (shell.storeInHomebrew)
            {
                if (!shell.sidebarFocused)
                {
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_VIEW_APP), TrW(STR_VIEW));
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_BUTTON_BACK));
                    if (HomebrewRowCount(shell.homebrewRow) > StoreRowTilesAcross())
                        hintCount = AddHint(hints, hintCount,
                                            PageHintButton(shell.homebrewPlace, StoreRowTilesAcross(),
                                                           HomebrewRowCount(shell.homebrewRow)),
                                            TrW(STR_PAGE));
                }

                StoreRowsView view = MakeHomebrewView(shell);
                RenderStoreRowsFrame(view, hints, hintCount);
                shell.homebrewRow = view.focusRow;
                shell.homebrewPlace = view.focusPlace;
                shell.homebrewScroll = view.scroll;
                for (int k = 0; k < HOMEBREW_KIND_COUNT; ++k)
                    shell.homebrewRowScroll[k] = view.rows[k].scroll;
            }
            else if (shell.storeInLetter)
            {
                if (shell.storeFilterOpen)
                {
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_SELECT));
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_DONE));
                }
                else if (!shell.sidebarFocused)
                {
                    if (shell.storeGameCount > 0)
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_VIEW_GAME), TrW(STR_VIEW));
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_BUTTON_BACK));
                    if (shell.storeSearch)
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_Y, TrW(STR_SEARCH_AGAIN), TrW(STR_SEARCH));
                    else if (LetterFilterable(shell))
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_Y, TrW(STR_STORE_FILTER_SORT), TrW(STR_FILTER));
                    if (LetterFiltersEmptied(shell))
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_X, TrW(STR_RESET_FILTERS), TrW(STR_RESET));
                    const int letterPage = StoreLetterVisibleRows() * StoreGridColumns();
                    if (shell.storeGameCount > letterPage)
                        hintCount = AddHint(hints, hintCount,
                                            PageHintButton(shell.storeSelected, letterPage, shell.storeGameCount),
                                            TrW(STR_PAGE));
                    if (LetterJumps(shell))
                    {
                        // Faint on the side that can't go further: LT on the
                        // very first game, RT anywhere in the last letter.
                        const int sel = shell.storeSelected;
                        const bool back = sel > 0;
                        const bool on = g_storeTiles[sel].letter != g_storeTiles[shell.storeGameCount - 1].letter;
                        const UiButton button = back == on ? UI_BUTTON_LTRT
                                                : on       ? UI_BUTTON_LTRT_NEXT
                                                           : UI_BUTTON_LTRT_PREV;
                        hintCount = AddHint(hints, hintCount, button, TrW(STR_LETTER));
                    }
                }

                StoreLetterView view = MakeStoreLetterView(shell);
                // Which of the tiles on screen are in the library - only
                // those, as a letter can hold thousands of games.
                {
                    const int cols = StoreGridColumns();
                    const int from = shell.storeLetterScroll * cols;
                    const int to = from + (StoreLetterVisibleRows() + 2) * cols;
                    for (int t = from; t < to && t < shell.storeGameCount; ++t)
                        g_storeTiles[t].installed = g_storeTiles[t].gameTitleId != 0 &&
                                                    LibraryGameByTitleId(lib, g_storeTiles[t].gameTitleId) != NULL;
                }
                RenderStoreLetterFrame(view, hints, hintCount);
                shell.storeSelected = view.selected;
                shell.storeLetterScroll = view.scroll;
            }
            else if (shell.storeInSection)
            {
                const int l = shell.sectionFocus[shell.storeSection];
                const bool withRows = SectionHasRows(shell.storeSection);
                if (!shell.sidebarFocused)
                {
                    static WCHAR browse[32];
                    if (withRows && shell.sectionRow >= 0)
                    {
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_VIEW_GAME), TrW(STR_VIEW));
                    }
                    else if (g_sectionLetterCounts[shell.storeSection][l] > 0)
                    {
                        BrowseHint(browse, 32, kStoreLetters[l]);
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, browse, TrW(STR_BROWSE));
                    }
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_BUTTON_BACK));
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_Y, TrW(STR_SEARCH));
                }

                if (withRows)
                {
                    // The Arcade's and the Original Xbox's: letters, then rows, on one page.
                    StoreRowsView view = MakeSectionRowsView(shell);
                    RenderStoreRowsFrame(view, hints, hintCount);
                    if (shell.sectionRow >= 0)
                    {
                        shell.sectionRow = view.focusRow;
                        shell.sectionPlace = view.focusPlace;
                    }
                    shell.sectionScroll = view.scroll;
                    for (int r = 0; r < view.rowCount; ++r)
                        shell.sectionRowScroll[r] = view.rows[r].scroll;
                }
                else
                {
                    StoreSectionView view = MakeSectionView(shell);
                    RenderStoreSectionFrame(view, hints, hintCount);
                    shell.sectionFocus[shell.storeSection] = view.focus;
                }
            }
            else
            {
                if (!shell.sidebarFocused)
                {
                    // What A does where the focus is - nothing, on a button
                    // that isn't ready.
                    static WCHAR browse[32];
                    const int i = shell.storeFocus;
                    if (shell.storeOnSignIn && !shell.keysSaved)
                    {
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_SIGN_IN));
                    }
                    else if (i < STORE_FOCUS_BUTTONS)
                    {
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_VIEW_GAME), TrW(STR_VIEW));
                    }
                    else if (i < STORE_FOCUS_LETTERS)
                    {
                        if (!kStoreButtons[i - STORE_FOCUS_BUTTONS].disabled)
                            hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_BROWSE), TrW(STR_BROWSE));
                    }
                    else if (i < STORE_FOCUS_SPOTLIGHT)
                    {
                        BrowseHint(browse, 32, kStoreLetters[i - STORE_FOCUS_LETTERS]);
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, browse, TrW(STR_BROWSE));
                    }
                    else if (i < STORE_FOCUS_ROWS)
                    {
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_VIEW_COLLECTION), TrW(STR_VIEW));
                    }
                    else
                    {
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_VIEW_GAME), TrW(STR_VIEW));
                    }
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_NAV_HOME));
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_Y, TrW(STR_SEARCH));
                }

                // Which of the rows' games are in the library, for their
                // "Installed" pill - a few hundred lookups at most.
                for (int rw = 0; rw < g_rowCount; ++rw)
                {
                    for (int t = 0; t < g_rowCounts[rw]; ++t)
                        g_rowTiles[rw][t].installed = g_rowTiles[rw][t].gameTitleId != 0 &&
                                                      LibraryGameByTitleId(lib, g_rowTiles[rw][t].gameTitleId) != NULL;
                }
                StorePageView view = MakeStoreView(shell);
                RenderStoreFrame(view, hints, hintCount);
                shell.storeFocus = view.focus;
                shell.storeScroll = view.scroll;
                for (int r = 0; r < view.rowCount; ++r)
                    shell.storeRowScroll[r] = view.rows[r].scroll;
                for (int cr = 0; cr < view.cardRowCount; ++cr)
                    shell.storeCardScroll[cr] = view.cardRows[cr].scroll;
            }
            break;

        case SHELL_PAGE_QUEUE:
            if (shell.queueCount == 0 && shell.queueRecentCount == 0)
            {
                RenderPlaceholderFrame(Tr(STR_NAV_QUEUE), Tr(STR_NOTHING_IS_DOWNLOADING),
                                       Tr(STR_DLC_AND_TITLE_UPDATES_YOU),
                                       hints, hintCount);
            }
            else
            {
                if (!shell.sidebarFocused)
                {
                    if (shell.queueOnRecents)
                    {
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_X, TrW(STR_CLEAR_FROM_LIST), TrW(STR_CLEAR));
                    }
                    else
                    {
                        const QueueJobSnapshot &sel = shell.queueJobs[shell.queueSelected];
                        const bool finished = (sel.state == QUEUE_FINISHED);

                        // A disc install copies from the drive and has no
                        // pause - there is nothing to keep and nothing to
                        // carry on from.
                        if (!finished && !IsDiscJobId(sel.id))
                            hintCount = AddHint(hints, hintCount, UI_BUTTON_A_SHOWN,
                                                sel.state == QUEUE_PAUSED ? TrW(STR_RESUME) : TrW(STR_PAUSE));

                        hintCount = finished ? AddHint(hints, hintCount, UI_BUTTON_X, TrW(STR_CLEAR_FROM_LIST), TrW(STR_CLEAR))
                                             : AddHint(hints, hintCount, UI_BUTTON_X, TrW(STR_STOP_DOWNLOAD), TrW(STR_STOP));
                    }

                    // Only worth offering while something would finish - it
                    // is refused otherwise.
                    if (RunningJobCount() > 0)
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_Y, TrW(STR_TURN_OFF_WHEN_DONE), TrW(STR_NIGHT_MODE));

                    hintCount = AddHint(hints, hintCount, UI_BUTTON_B, shell.sidebarFocused ? TrW(STR_NAV_HOME) : TrW(STR_BUTTON_BACK));
                }

                QueuePageView view;
                view.games = lib.games;
                view.gameCount = lib.count;
                view.rows = shell.queueRows;
                view.count = shell.queueCount;
                view.selected = shell.queueSelected;
                view.scroll = shell.queueScroll;
                view.focused = !shell.sidebarFocused;
                view.recents = shell.queueRecentRows;
                view.recentCount = shell.queueRecentCount;
                view.recentFocus = shell.queueRecentFocus;
                view.recentScroll = shell.queueRecentScroll;
                view.recentFocused = shell.queueOnRecents && !shell.sidebarFocused;

                char notice[NOTICE_MAX];
                GetServiceNotice(notice, sizeof(notice));
                // Nothing else to say, something downloading, and a 360 S or
                // E on its own Wi-Fi: that's the ceiling, and a cable lifts it
                // five times over. The link checked once a second.
                if (notice[0] == '\0' && RunningJobCount() > 0)
                {
                    static DWORD wifiCheckedAt = 0;
                    static bool builtInWifi = false;
                    if (wifiCheckedAt == 0 || GetTickCount() - wifiCheckedAt > 1000)
                    {
                        builtInWifi = OnBuiltInWifiNow();
                        wifiCheckedAt = GetTickCount() | 1;
                    }
                    if (builtInWifi)
                    {
                        _snprintf(notice, sizeof(notice), "%s", Tr(STR_QUEUE_BUILT_IN_WIFI));
                        notice[sizeof(notice) - 1] = '\0';
                    }
                }
                view.notice = notice;

                RenderQueueFrame(view, hints, hintCount);

                shell.queueSelected = view.selected;
                shell.queueScroll = view.scroll;
                shell.queueRecentFocus = view.recentFocus;
                shell.queueRecentScroll = view.recentScroll;
            }
            break;

        case SHELL_PAGE_STORAGE:
        if (shell.filesOpen)
        {
            g_filesLibrary = &lib;
            FilesPageView view = MakeFilesView(shell);
            hintCount = FilesHints(shell, hints, hintCount);
            RenderFilesFrame(view, hints, hintCount);
            for (int p = 0; p < 2; ++p)
            {
                shell.filesSelected[p] = view.panes[p].selected;
                shell.filesScroll[p] = view.panes[p].scroll;
            }
        }
        else if (shell.storageParts)
        {
            StorageListView view = MakeStoragePartsView(shell, lib);
            hintCount = StoragePartsHints(shell, hints, hintCount);
            RenderStorageListFrame(view, hints, hintCount);
            shell.storagePartsSelected = view.selected;
            shell.storagePartsScroll = view.scroll;
        }
        else if (shell.storageList)
        {
            StorageListView view = MakeStorageListView(shell, lib);
            hintCount = StorageListHints(shell, hints, hintCount);
            RenderStorageListFrame(view, hints, hintCount);
            shell.storageListSelected = view.selected;
            shell.storageListScroll = view.scroll;
        }
        else
        {
            StoragePageView view = MakeStorageView(shell);
            if (!(view.column == 0 && view.row == STORAGE_ACTION_RESCAN && StorageScanRunning()))
                hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_SELECT));
            hintCount = AddHint(hints, hintCount, UI_BUTTON_B, TrW(STR_BUTTON_BACK));
            RenderStorageFrame(view, hints, hintCount);
            shell.storageColumn = view.column;
            shell.storageRow = view.row;
        }
        break;

        case SHELL_PAGE_SETTINGS:
        {
            SettingsPage &settings = shell.settings;
            if (settings.section == SETTINGS_SECTION_STORAGE)
            {
                StoragePageView view = MakeStorageView(shell);
                view.focused = !shell.sidebarFocused;
                if (!shell.sidebarFocused &&
                    !(view.column == 0 && view.row == STORAGE_ACTION_RESCAN && StorageScanRunning()))
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_SELECT));
                hintCount = AddHint(hints, hintCount, UI_BUTTON_B, shell.sidebarFocused ? TrW(STR_NAV_HOME) : TrW(STR_BUTTON_BACK));
                hintCount = AddHint(hints, hintCount, UI_BUTTON_LBRB, TrW(STR_SECTION_HINT));
                RenderStorageFrame(view, hints, hintCount);
                shell.storageColumn = view.column;
                shell.storageRow = view.row;
                break;
            }
            if (!shell.sidebarFocused && settings.count > 0)
            {
                const SettingsRowView &row = settings.rows[settings.focusRow];
                const int col = (row.kind == SETTINGS_VIEW_FOLDER) ? 0 : settings.focusCol;
                const SettingsRow action = settings.actions[settings.focusRow][col];
                const SettingsControlView *control = col < row.controlCount ? &row.controls[col] : NULL;
                // The footer names what A does in the button's own words; a
                // value is changed with left and right only, so A says nothing.
                static WCHAR buttonLabel[48];
                if (row.kind == SETTINGS_VIEW_FOLDER)
                {
                    // A folder you added: its options, removing it, what it
                    // holds. Where a kind installs: its depth. A Content
                    // folder: nothing - the help line says why.
                    const int index = settings.args[settings.focusRow];
                    const bool valid = index >= 0 && index < g_folderRowCount;
                    if (valid && g_folderRows[index].role == FOLDER_ROLE_ADDED)
                    {
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_OPTIONS));
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_X, TrW(STR_REMOVE));
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_DPAD_LR, TrW(STR_CHANGE));
                    }
                    else if (valid && g_folderRows[index].installs != 0)
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_SCAN_DEPTH));
                }
                else if (control != NULL && control->kind == SETTINGS_CONTROL_VALUE)
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_DPAD_LR, TrW(STR_CHANGE));
                else if (action == SETTINGS_ROW_LANGUAGE)
                {
                    // One language is in use at a time; picking it again does nothing.
                    if (control != NULL && !control->on)
                        hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_USE));
                }
                else if (control != NULL && control->kind == SETTINGS_CONTROL_CHECK)
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_A, control->on ? TrW(STR_TURN_OFF) : TrW(STR_TURN_ON));
                else if (action != SETTINGS_ROW_NONE && control != NULL && control->label != NULL && control->label[0] != '\0')
                {
                    Utf8ToWideText(control->label, buttonLabel, 48);
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_A, buttonLabel);
                }
                else if (action != SETTINGS_ROW_NONE)
                    hintCount = AddHint(hints, hintCount, UI_BUTTON_A, TrW(STR_SELECT));
                hintCount = AddHint(hints, hintCount, UI_BUTTON_B, shell.sidebarFocused ? TrW(STR_NAV_HOME) : TrW(STR_BUTTON_BACK));
                hintCount = AddHint(hints, hintCount, UI_BUTTON_LBRB, TrW(STR_SECTION_HINT));
            }

            SettingsPageView view;
            view.title = kSettingsSectionNames[settings.section];
            view.subtitle = settings.subtitle[0] != '\0' ? settings.subtitle : NULL;
            view.rows = settings.rows;
            view.count = settings.count;
            view.focusRow = settings.focusRow;
            view.focusCol = settings.focusCol;
            view.scroll = settings.scroll;
            view.focused = !shell.sidebarFocused;

            RenderSettingsFrame(view, hints, hintCount);
            settings.scroll = view.scroll;
            break;
        }

        default:
            break;
        }

        static bool firstFrameLogged = false;
        if (!firstFrameLogged)
        {
            StartupStep("first library frame");
            firstFrameLogged = true;
        }

        // Which part of a slow frame took the time, for the next frame to
        // log. Screens that wait on the user land in "input + draw".
        const double partEnd = ImageTimerMs();
        lastParts[PART_DOWNLOADS] = partDisc - partStart;
        lastParts[PART_DISC] = partRefresh - partDisc;
        lastParts[PART_REFRESH] = partPumps - partRefresh;
        lastParts[PART_QUEUE] = partFilters - partPumps;
        lastParts[PART_FILTERS] = partCovers - partFilters;
        lastParts[PART_COVERS] = partStoreArt - partCovers;
        lastParts[PART_STORE_ART] = partHelperScan - partStoreArt;
        lastParts[PART_HELPER_SCAN] = partRest - partHelperScan;
        lastParts[PART_DRAW] = partEnd - partRest;
        lastEnd = partEnd;

        // Device is created with D3DPRESENT_INTERVAL_IMMEDIATE (no vsync), so
        // pace the loop by hand instead of hammering Present() as fast as the
        // CPU can spin. Not a real vsync wait - just ~60fps.
        PaceFrame();
    }

    // Stop the worker before anything it uses goes away. A transfer stops at
    // its next progress report; a request already waiting on archive.org
    // can't be interrupted, so this is bounded rather than waited out.
    if (g_exitAction == EXIT_RESTART || g_exitAction == EXIT_TURN_OFF)
        RenderStatusFrame(Tr(g_exitAction == EXIT_RESTART ? STR_RESTARTING : STR_TURNING_OFF),
                          Tr(STR_STOPPING_DOWNLOADS_AND_INSTALLS_FIRST), NULL);
    else if (PendingDownloadCount() + PendingDiscJobCount() + PendingGameJobCount() + PendingFileJobCount() > 0)
        RenderStatusFrame(Tr(STR_STOPPING), Tr(STR_STOPPING_DOWNLOADS_AND_INSTALLS), Tr(STR_FILES_THAT_ALREADY_FINISHED_STAY));
    StopDownloadQueue(15000);

    // An install stops at its next 816KB and removes what it copied.
    StopDiscWorker(15000);

    // A game install's connections stop at their next progress report, and
    // the converter at its next 816KB. What it had downloaded stays on the
    // drive - choosing that game again picks it up where this left it.
    StopGameInstaller(20000);

    // A search still out would only be thrown away - a short wait is plenty.
    StopSearchWorker(3000);

    // An FTP transfer is cut off, as quitting Aurora would.
    StopFtpServer(3000);

    // A copy in progress stops at its next megabyte and removes what it had
    // copied; a move's original is only gone once its copy was all there.
    StopFileJobs(10000);

    // Likewise a cover download: it's fetched again next time.
    StopCoverArt(3000);
    StopStoreArt(3000);

    free(lib.games);

    // Neither returns when it works. If one does, the console is still on,
    // and leaving to the dashboard is better than a frozen last frame.
    if (g_exitAction == EXIT_RESTART)
        RestartConsole();
    else if (g_exitAction == EXIT_TURN_OFF)
        PowerOffConsole();

    // The stock dashboard by its path, past DashLaunch's default - as a game
    // is started, with the UI still up. Doesn't return when it works; if
    // it's refused, ending is the old Exit.
    if (g_exitAction == EXIT_TO_XBOX_DASHBOARD)
        LaunchXboxDashboard();

    dprintf("Done.\n");

    ShutdownGameListUI();

    LogFlush();
    return EXIT_SUCCESS;
}

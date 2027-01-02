/*
FILE : FolderGames.cpp
PROJECT : Omni360
DESCRIPTION : Games kept as extracted disc folders. See FolderGames.h.
*/

#include "FolderGames.h"
#include "GodConvert.h" // GodReadExecutableFile
#include "OutputConsole.h" // dprintf
#include "ScanProgress.h" // a library read's progress, issue #21
#include "StfsParser.h" // EnumerateInstalledGames, for packages kept under named folders

#include <xtl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// (DWORD)-1 is GetFileAttributes' failure value; the XDK lacks
// INVALID_FILE_ATTRIBUTES.
static bool IsFile(const char *path)
{
    const DWORD attributes = GetFileAttributesA(path);
    return attributes != (DWORD)-1 && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

// A Content folder's title or profile folder - eight or sixteen hex digits -
// holds packages, not game folders, so isn't looked in.
static bool IsHexFolderName(const char *name)
{
    const size_t len = strlen(name);
    if (len != 8 && len != 16)
        return false;
    for (size_t i = 0; i < len; ++i)
    {
        const char c = name[i];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f')))
            return false;
    }
    return true;
}

// "Disc1", "Disc 2", "disk_1", "DVD1", "CD2": a disc of a game whose folder
// is the one above.
static bool IsDiscFolderName(const char *name)
{
    static const char *const prefixes[] = { "disc", "disk", "dvd", "cd" };
    for (int p = 0; p < 4; ++p)
    {
        const size_t n = strlen(prefixes[p]);
        if (_strnicmp(name, prefixes[p], n) != 0)
            continue;
        const char *rest = name + n;
        while (*rest == ' ' || *rest == '_' || *rest == '-')
            rest++;
        if (*rest < '0' || *rest > '9')
            return false;
        while (*rest >= '0' && *rest <= '9')
            rest++;
        return *rest == '\0';
    }
    return false;
}

// The last part of a path: "Halo 3" of "Hdd1:\Games\Halo 3". Empty for a
// drive.
static const char *LastPart(const char *path)
{
    const char *slash = strrchr(path, '\\');
    const char *part = (slash != NULL) ? slash + 1 : path;
    return strchr(part, ':') != NULL ? "" : part;
}

// A game's executable when it isn't default.xex (issue #124): ports are often
// SM64.xex or the like. Fed each file in dir, it keeps the largest .xex and
// the one named after the folder; the one named after its folder, else the
// only one, else the largest of several, is the game's. Dev and beta builds
// (issue #146) often come as evolve_release.xex beside evolve_profile.xex:
// the largest is the game, and Y → Start from file picks another.
struct OtherXex
{
    const char *folderName;
    int count;
    unsigned long long loneSize;
    char lone[MAX_PATH]; // the largest so far - the only one, if count is 1
    char named[MAX_PATH];
    char noted[MAX_PATH]; // the maker's choice, from FOLDER_GAME_XEX_NOTE (OtherXexNoted)
};

static void OtherXexStart(OtherXex &x, const char *dir)
{
    const char *slash = strrchr(dir, '\\');
    x.folderName = slash != NULL ? slash + 1 : dir;
    x.count = 0;
    x.loneSize = 0;
    x.lone[0] = x.named[0] = x.noted[0] = '\0';
}

static void OtherXexNote(OtherXex &x, const WIN32_FIND_DATAA &found)
{
    const char *file = found.cFileName;
    const size_t len = strlen(file);
    if (len <= 4 || _stricmp(file + len - 4, ".xex") != 0)
        return;
    const unsigned long long size = ((unsigned long long)found.nFileSizeHigh << 32) | found.nFileSizeLow;
    if (x.count++ == 0 || size > x.loneSize)
    {
        _snprintf(x.lone, sizeof(x.lone), "%s", file);
        x.lone[sizeof(x.lone) - 1] = '\0';
        x.loneSize = size;
    }
    const size_t folderLen = strlen(x.folderName);
    if (folderLen == len - 4 && _strnicmp(file, x.folderName, folderLen) == 0)
    {
        _snprintf(x.named, sizeof(x.named), "%s", file);
        x.named[sizeof(x.named) - 1] = '\0';
    }
}

// The .xex a port's maker says to start, from FOLDER_GAME_XEX_NOTE in dir
// (Store installs write it: Deus Ex's DXLauncher.xex beside its larger
// DXEngine.xex), into out (MAX_PATH) when that file is there; else empty.
static void ReadNotedXex(const char *dir, char *out)
{
    out[0] = '\0';
    char path[700];
    _snprintf(path, sizeof(path), "%s\\" FOLDER_GAME_XEX_NOTE, dir);
    path[sizeof(path) - 1] = '\0';
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return;
    char name[MAX_PATH] = "";
    const size_t len = fread(name, 1, sizeof(name) - 1, f);
    fclose(f);
    name[len] = '\0';
    name[strcspn(name, "\r\n")] = '\0';
    const size_t n = strlen(name);
    if (n <= 4 || _stricmp(name + n - 4, ".xex") != 0 || strpbrk(name, "\\/:*?\"<>|") != NULL)
        return;
    _snprintf(path, sizeof(path), "%s\\%s", dir, name);
    path[sizeof(path) - 1] = '\0';
    if (IsFile(path))
        memcpy(out, name, n + 1);
}

static void OtherXexNoted(OtherXex &x, const char *dir)
{
    ReadNotedXex(dir, x.noted);
}

// Its file name, or NULL. A lone one only when lone is allowed - not in a
// library folder's own top, where a stray .xex would stand for the lot.
static const char *OtherXexPick(const OtherXex &x, bool lone)
{
    if (x.noted[0] != '\0')
        return x.noted;
    if (x.named[0] != '\0')
        return x.named;
    return lone && x.count >= 1 ? x.lone : NULL; // the only one, or the largest
}

bool FolderGameExecutable(const char *dir, char *out, size_t outSize)
{
    // One added from Files is its own, not a folder with one in it.
    if (IsExecutablePath(dir) && IsFile(dir))
    {
        _snprintf(out, outSize, "%s", dir);
        out[outSize - 1] = '\0';
        return true;
    }
    static const char *const defaults[] = { "default.xex", "default.xbe" };
    for (int i = 0; i < 2; ++i)
    {
        _snprintf(out, outSize, "%s\\%s", dir, defaults[i]);
        out[outSize - 1] = '\0';
        if (IsFile(out))
            return true;
    }
    OtherXex x;
    OtherXexStart(x, dir);
    OtherXexNoted(x, dir);
    char pattern[600];
    _snprintf(pattern, sizeof(pattern), "%s\\*.xex", dir);
    pattern[sizeof(pattern) - 1] = '\0';
    WIN32_FIND_DATAA found;
    HANDLE h = FindFirstFileA(pattern, &found);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                OtherXexNote(x, found);
        } while (FindNextFileA(h, &found));
        FindClose(h);
    }
    const char *file = OtherXexPick(x, true);
    if (file == NULL)
    {
        out[0] = '\0';
        return false;
    }
    _snprintf(out, outSize, "%s\\%s", dir, file);
    out[outSize - 1] = '\0';
    return true;
}

void NoteFolderGameExecutable(const char *dir, const char *xex)
{
    char path[700];
    _snprintf(path, sizeof(path), "%s\\" FOLDER_GAME_XEX_NOTE, dir);
    path[sizeof(path) - 1] = '\0';
    if (xex == NULL || xex[0] == '\0')
    {
        remove(path);
        return;
    }
    FILE *f = fopen(path, "wb");
    if (f == NULL)
        return;
    fputs(xex, f);
    fclose(f);
}

// Not looked in: a Content folder's title folders, a Games on Demand
// package's .data folder, and the system's $SystemUpdate and the like.
static bool SkippedFolder(const char *name)
{
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return true;
    const size_t len = strlen(name);
    return IsHexFolderName(name) || name[0] == '$' || (len > 5 && _stricmp(name + len - 5, ".data") == 0);
}

struct FolderScan
{
    InstalledGame *out;
    int max;
    int count;
    int foldersSeen;
    int unreadable;
    int packageFolders; // named folders read as Content trees - see Visit
    int packageGames;
    int maxDepth;
    int empty; // folders with nothing found in them - see NoteEmptyFolder
    void (*print)(const char *_format, ...);
};

// The first few folders a scan found nothing in, with what's in them -
// where a game that isn't showing usually is (issue #35). Only the deepest:
// a folder whose subfolders were listed already isn't listed again. Capped,
// so a folder of music or a backup doesn't fill the log.
#define EMPTY_FOLDERS_LOGGED 25
static void NoteEmptyFolder(FolderScan &scan, const char *dir, int files, int folders, const char *firstFile)
{
    scan.empty++;
    if (scan.empty <= EMPTY_FOLDERS_LOGGED)
        scan.print("  %s -> no game found (%d file(s), %d folder(s)%s%s)\n", dir, files, folders,
                   firstFile[0] != '\0' ? ", e.g. " : "", firstFile);
    else if (scan.empty == EMPTY_FOLDERS_LOGGED + 1)
        scan.print("  ... more folders with no game found aren't listed\n");
}

// The package scan's own lines, less its per-folder summary: a library
// sorted into a folder a game has hundreds of them (issue #20, 355). The
// lines saying something went wrong still come through.
static void (*g_nestedPrint)(const char *_format, ...) = NULL;

static void NestedPackagePrint(const char *format, ...)
{
    if (g_nestedPrint == NULL || strncmp(format, "Scan summary", 12) == 0)
        return;
    char line[700];
    va_list args;
    va_start(args, format);
    _vsnprintf(line, sizeof(line) - 1, format, args);
    va_end(args);
    line[sizeof(line) - 1] = '\0';
    g_nestedPrint("%s", line);
}

// What exe is by its first bytes: GOD_CONTENT_GAMES_ON_DEMAND for an
// Xbox 360 executable, GOD_CONTENT_XBOX_ORIGINAL for an Original Xbox one,
// 0 for neither - an empty or half-copied file.
static unsigned long ExecutableKind(const char *exe)
{
    unsigned char magic[4];
    FILE *file = fopen(exe, "rb");
    if (file == NULL)
        return 0;
    const bool read = fread(magic, 1, sizeof(magic), file) == sizeof(magic);
    fclose(file);
    if (read && memcmp(magic, "XEX2", 4) == 0)
        return GOD_CONTENT_GAMES_ON_DEMAND;
    if (read && memcmp(magic, "XBEH", 4) == 0)
        return GOD_CONTENT_XBOX_ORIGINAL;
    return 0;
}

// The game in dir, whose executable is exe. Each disc folder is an entry of
// its own - its path the disc's folder, which is what starts - named for the
// folder above it; the library folds a game's discs together.
static void AddGame(FolderScan &scan, const char *dir, const char *exe)
{
    GodTitleInfo info;
    const GodResult result = GodReadExecutableFile(exe, &info);
    if (result != GOD_OK)
    {
        // Homebrew often has no execution ID - no title or media ID - and
        // still starts, so an executable that's really one is listed, named
        // for its folder. Issue #38.
        const unsigned long kind = ExecutableKind(exe);
        if (kind == 0)
        {
            scan.print("  %s -> not readable as a game (%s)\n", exe, GodResultText(result));
            scan.unreadable++;
            ScanProgressSkipped();
            return;
        }
        scan.print("  %s -> no title ID (%s), listed anyway\n", exe, GodResultText(result));
        memset(&info, 0, sizeof(info));
        info.contentType = kind;
    }

    // A disc folder's game is named for the folder above it - when there is
    // one.
    char folder[512];
    _snprintf(folder, sizeof(folder), "%s", dir);
    folder[sizeof(folder) - 1] = '\0';
    if (IsDiscFolderName(LastPart(folder)))
    {
        char *slash = strrchr(folder, '\\');
        if (slash != NULL && slash > folder && slash[-1] != ':')
            *slash = '\0';
    }

    if (scan.count >= scan.max)
        return;

    InstalledGame &game = scan.out[scan.count++];
    ScanProgressGame();
    memset(&game, 0, sizeof(game));
    game.titleId = info.titleId;
    game.contentType = info.contentType;
    game.folder = true;
    game.mediaId = info.contentType == GOD_CONTENT_XBOX_ORIGINAL ? 0 : info.mediaId;
    game.discNumber = info.discNumber;
    game.discCount = info.discCount;
    _snprintf(game.packagePath, sizeof(game.packagePath), "%s", dir);
    game.packagePath[sizeof(game.packagePath) - 1] = '\0';
    game.addedAt = FileAddedAt(game.packagePath);

    const char *name = info.name[0] != '\0' ? info.name : LastPart(folder);
    if (name[0] != '\0')
        _snprintf(game.displayName, sizeof(game.displayName), "%s", name);
    else
        _snprintf(game.displayName, sizeof(game.displayName), "Title %08lX", info.titleId);
    game.displayName[sizeof(game.displayName) - 1] = '\0';

    NoteDiscFromName(game); // a folder named Disc 2, where the executable doesn't say
}

void FolderGameTopFolder(const char *packagePath, char *out, size_t outSize)
{
    _snprintf(out, outSize, "%s", packagePath);
    out[outSize - 1] = '\0';
    if (IsDiscFolderName(LastPart(out)))
    {
        char *slash = strrchr(out, '\\');
        if (slash != NULL && slash > out && slash[-1] != ':')
            *slash = '\0';
    }
}

static void Visit(FolderScan &scan, const char *dir, int depth)
{
    if (scan.count >= scan.max)
        return;
    scan.foldersSeen++;

    // A game: its executable at the top. Its own folders aren't looked in -
    // a game can have hundreds.
    char exe[600];
    _snprintf(exe, sizeof(exe), "%s\\default.xex", dir);
    exe[sizeof(exe) - 1] = '\0';
    if (IsFile(exe))
    {
        AddGame(scan, dir, exe);
        return;
    }
    _snprintf(exe, sizeof(exe), "%s\\default.xbe", dir);
    exe[sizeof(exe) - 1] = '\0';
    if (IsFile(exe))
    {
        AddGame(scan, dir, exe);
        return;
    }

    char pattern[600];
    _snprintf(pattern, sizeof(pattern), "%s\\*", dir);
    pattern[sizeof(pattern) - 1] = '\0';
    WIN32_FIND_DATAA found;
    HANDLE h = FindFirstFileA(pattern, &found);
    if (h == INVALID_HANDLE_VALUE)
        return;

    // Below the scan depth, the folder is only looked at to say what's in
    // it, if nothing's found.
    const bool tooDeep = depth >= scan.maxDepth;
    const int countBefore = scan.count;
    const int emptyBefore = scan.empty;
    int files = 0, folders = 0;
    char firstFile[64] = "";
    bool titleFolders = false;
    OtherXex here; // about 500 bytes a level, six levels at most
    OtherXexStart(here, dir);
    do
    {
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        {
            OtherXexNote(here, found);
            if (files++ == 0)
            {
                _snprintf(firstFile, sizeof(firstFile), "%s", found.cFileName);
                firstFile[sizeof(firstFile) - 1] = '\0';
            }
            continue;
        }
        const char *name = found.cFileName;
        if (strcmp(name, ".") != 0 && strcmp(name, "..") != 0)
            folders++;
        if (tooDeep)
            continue;
        if (strlen(name) == 8 && IsHexFolderName(name))
            titleFolders = true;
        if (SkippedFolder(name))
            continue;

        char sub[600];
        _snprintf(sub, sizeof(sub), "%s\\%s", dir, name);
        sub[sizeof(sub) - 1] = '\0';
        Visit(scan, sub, depth + 1);
    } while (scan.count < scan.max && FindNextFileA(h, &found));
    FindClose(h);

    // Title folders below the top - "Games\Xbox 360\Halo 3\4D5307E6\00007000"
    // and its package - are packages kept in a folder a game, as some sort a
    // big library (issue #20: 355 of them). Read as a Content folder is. At
    // the top they're the library folder's own Content tree, which the
    // package scan has read already.
    if (titleFolders && depth > 0 && scan.count < scan.max)
    {
        g_nestedPrint = scan.print;
        int packages = EnumerateInstalledGames(dir, scan.out + scan.count, scan.max - scan.count,
                                               NestedPackagePrint);
        g_nestedPrint = NULL;

        // Not indie games: the XNA launcher is told only the package's file
        // name and looks for it in the Content folder itself, so one kept
        // anywhere else "is missing or corrupt" (tried 2026-11-25).
        int kept = 0;
        for (int i = 0; i < packages; ++i)
        {
            InstalledGame &game = scan.out[scan.count + i];
            if (IsIndieGame(game.titleId, game.contentType))
            {
                scan.print("  %s -> an indie game outside a Content folder can't be started, skipped\n",
                           game.packagePath);
                FreeInstalledGames(&game, 1);
                continue;
            }
            if (kept != i)
                scan.out[scan.count + kept] = game;
            kept++;
        }
        packages = kept;
        scan.count += packages;
        scan.packageFolders++;
        scan.packageGames += packages;
    }

    // No default.xex, but a .xex of its own name - or the only one there,
    // or the largest of several - and nothing found under it: a port,
    // SM64.xex beside its files (#124), or a dev build (#146).
    if (scan.count == countBefore && scan.count < scan.max)
    {
        OtherXexNoted(here, dir);
        const char *file = OtherXexPick(here, depth > 0);
        if (file != NULL)
        {
            char exe[600];
            _snprintf(exe, sizeof(exe), "%s\\%s", dir, file);
            exe[sizeof(exe) - 1] = '\0';
            AddGame(scan, dir, exe);
            if (scan.count > countBefore)
                return;
        }
    }

    // Nothing here, and nothing said about anything below it: worth a line.
    // The library folder itself has the summary.
    if (depth > 0 && scan.count == countBefore && scan.empty == emptyBefore && scan.count < scan.max)
        NoteEmptyFolder(scan, dir, files, folders, firstFile);
}

int EnumerateFolderGames(const char *root, InstalledGame *outGames, int maxGames, int maxDepth,
                         void printFunction(const char *_format, ...))
{
    const DWORD startedAt = GetTickCount();
    FolderScan scan;
    memset(&scan, 0, sizeof(scan));
    scan.out = outGames;
    scan.max = maxGames;
    scan.print = printFunction;
    scan.maxDepth = maxDepth;

    Visit(scan, root, 0);

    if (scan.count > 0 || scan.unreadable > 0 || scan.empty > 0)
        printFunction("Folder scan of %s: %d folder(s), %d game(s) (%d of them packages, in %d named folder(s)), "
                      "%d unreadable, %d with no game found, %lu ms\n",
                      root, scan.foldersSeen, scan.count, scan.packageGames, scan.packageFolders, scan.unreadable,
                      scan.empty, (unsigned long)(GetTickCount() - startedAt));
    return scan.count;
}

// The app at exe, in dir.
static void AddApp(FolderScan &scan, const char *dir, const char *exe)
{
    if (scan.count >= scan.max)
        return;

    GodTitleInfo info;
    const GodResult result = GodReadExecutableFile(exe, &info);
    if (result != GOD_OK)
    {
        // Homebrew isn't always built as a retail executable is; it can
        // still be started.
        scan.print("  %s -> header not readable (%s), listed anyway\n", exe, GodResultText(result));
        scan.unreadable++;
        memset(&info, 0, sizeof(info));
    }

    InstalledGame &app = scan.out[scan.count++];
    memset(&app, 0, sizeof(app));
    app.titleId = info.titleId;
    app.contentType = info.contentType;
    app.folder = true;
    _snprintf(app.packagePath, sizeof(app.packagePath), "%s", exe);
    app.packagePath[sizeof(app.packagePath) - 1] = '\0';
    app.addedAt = FileAddedAt(app.packagePath);

    const char *name = info.name[0] != '\0' ? info.name : LastPart(dir);
    if (name[0] == '\0')
        name = LastPart(exe); // an app at the top of a drive
    _snprintf(app.displayName, sizeof(app.displayName), "%s", name);
    app.displayName[sizeof(app.displayName) - 1] = '\0';
}

static void VisitApps(FolderScan &scan, const char *dir, int depth)
{
    if (scan.count >= scan.max)
        return;
    scan.foldersSeen++;

    static const char *const defaults[] = { "default.xex", "default.xbe" };
    char exe[600];
    for (int i = 0; i < 2; ++i)
    {
        _snprintf(exe, sizeof(exe), "%s\\%s", dir, defaults[i]);
        exe[sizeof(exe) - 1] = '\0';
        if (IsFile(exe))
        {
            AddApp(scan, dir, exe);
            return;
        }
    }

    // The .xex a Store install noted as the one to start, when its port has
    // several (Deus Ex's DXLauncher.xex; Ibara's ibara360.xex, not the
    // ibara.xex named after its folder).
    char noted[MAX_PATH];
    ReadNotedXex(dir, noted);
    if (noted[0] != '\0')
    {
        _snprintf(exe, sizeof(exe), "%s\\%s", dir, noted);
        exe[sizeof(exe) - 1] = '\0';
        AddApp(scan, dir, exe);
        return;
    }

    char pattern[600];
    _snprintf(pattern, sizeof(pattern), "%s\\*", dir);
    pattern[sizeof(pattern) - 1] = '\0';

    // First its files: one .xex, and it's an app. Several - a folder of
    // emulator cores, say - and it's left to its folders. Not a lone one in
    // the folder named in settings.txt, which a stray .xex would otherwise
    // hide; but one named after that folder is its own app - Usb0:\Aurora
    // added as a folder, with Aurora.xex in it (issue #95).
    WIN32_FIND_DATAA found;
    HANDLE h = FindFirstFileA(pattern, &found);
    if (h == INVALID_HANDLE_VALUE)
        return;
    // Several, but one named after the folder - Valkyrie\valkyrie.xex beside
    // its own FtpDll.xex - and that one is the app.
    const char *folderName = strrchr(dir, '\\');
    folderName = folderName != NULL ? folderName + 1 : dir;
    const size_t folderLen = strlen(folderName);
    int xexCount = 0;
    char lone[MAX_PATH];
    char named[MAX_PATH];
    lone[0] = named[0] = '\0';
    do
    {
        const size_t len = strlen(found.cFileName);
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && len > 4 &&
            _stricmp(found.cFileName + len - 4, ".xex") == 0)
        {
            if (xexCount++ == 0)
            {
                _snprintf(lone, sizeof(lone), "%s", found.cFileName);
                lone[sizeof(lone) - 1] = '\0';
            }
            if (folderLen == len - 4 && _strnicmp(found.cFileName, folderName, folderLen) == 0)
            {
                _snprintf(named, sizeof(named), "%s", found.cFileName);
                named[sizeof(named) - 1] = '\0';
            }
        }
    } while (FindNextFileA(h, &found));
    FindClose(h);

    if ((depth > 0 && xexCount == 1) || named[0] != '\0')
    {
        _snprintf(exe, sizeof(exe), "%s\\%s", dir, xexCount == 1 ? lone : named);
        exe[sizeof(exe) - 1] = '\0';
        AddApp(scan, dir, exe);
        return;
    }

    if (depth >= scan.maxDepth)
        return;

    h = FindFirstFileA(pattern, &found);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || SkippedFolder(found.cFileName))
            continue;
        char sub[600];
        _snprintf(sub, sizeof(sub), "%s\\%s", dir, found.cFileName);
        sub[sizeof(sub) - 1] = '\0';
        VisitApps(scan, sub, depth + 1);
    } while (scan.count < scan.max && FindNextFileA(h, &found));
    FindClose(h);
}

int EnumerateFolderApps(const char *root, InstalledGame *outApps, int maxApps, int maxDepth,
                        void printFunction(const char *_format, ...))
{
    const DWORD startedAt = GetTickCount();
    FolderScan scan;
    memset(&scan, 0, sizeof(scan));
    scan.out = outApps;
    scan.max = maxApps;
    scan.print = printFunction;
    scan.maxDepth = maxDepth;

    VisitApps(scan, root, 0);

    printFunction("App scan of %s: %d folder(s), %d app(s), %d without a readable header, %lu ms\n", root,
                  scan.foldersSeen, scan.count, scan.unreadable, (unsigned long)(GetTickCount() - startedAt));
    return scan.count;
}

// Deletes path and everything in it. The files removed; *outOk false if
// anything couldn't be.
static int DeleteTree(const char *path, int depth, bool *outOk)
{
    if (depth > 32)
    {
        *outOk = false;
        return 0;
    }

    int removed = 0;
    char pattern[600];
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
            char child[600];
            _snprintf(child, sizeof(child), "%s\\%s", path, found.cFileName);
            child[sizeof(child) - 1] = '\0';
            if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                removed += DeleteTree(child, depth + 1, outOk);
                continue;
            }
            SetFileAttributesA(child, FILE_ATTRIBUTE_NORMAL); // a read-only file won't delete
            if (DeleteFileA(child))
                removed++;
            else
                *outOk = false;
        } while (FindNextFileA(h, &found));
        FindClose(h);
    }
    if (!RemoveDirectoryA(path))
        *outOk = false;
    return removed;
}

static void IgnoreLog(const char *, ...)
{
}

bool IsExecutablePath(const char *path)
{
    if (path == NULL)
        return false;
    const size_t len = strlen(path);
    return len > 4 && (_stricmp(path + len - 4, ".xex") == 0 || _stricmp(path + len - 4, ".xbe") == 0);
}

bool ReadPinnedExecutable(const char *exe, bool asGame, InstalledGame *out)
{
    if (exe == NULL || exe[0] == '\0' || out == NULL || !IsExecutablePath(exe) || !IsFile(exe))
        return false;
    GodTitleInfo info;
    const GodResult result = GodReadExecutableFile(exe, &info);
    if (result != GOD_OK)
    {
        memset(&info, 0, sizeof(info));
        if (asGame)
        {
            unsigned long kind = ExecutableKind(exe);
            if (kind == 0)
            {
                const size_t len = strlen(exe);
                kind = (len > 4 && _stricmp(exe + len - 4, ".xbe") == 0)
                           ? GOD_CONTENT_XBOX_ORIGINAL
                           : GOD_CONTENT_GAMES_ON_DEMAND;
            }
            info.contentType = kind;
        }
    }

    memset(out, 0, sizeof(*out));
    out->titleId = info.titleId;
    out->contentType = info.contentType;
    out->folder = true;
    out->pinned = true;
    out->mediaId = info.contentType == GOD_CONTENT_XBOX_ORIGINAL ? 0 : info.mediaId;
    out->discNumber = info.discNumber;
    out->discCount = info.discCount;
    _snprintf(out->packagePath, sizeof(out->packagePath), "%s", exe);
    out->packagePath[sizeof(out->packagePath) - 1] = '\0';
    out->addedAt = FileAddedAt(out->packagePath);

    // Prefer the header name; else for a non-default executable use its own
    // file stem (e.g. RetroArch.xex -> RetroArch), and for default.xex/xbe
    // use the parent folder's name.
    if (info.name[0] != '\0')
    {
        _snprintf(out->displayName, sizeof(out->displayName), "%s", info.name);
    }
    else
    {
        const char *file = LastPart(exe);
        const bool isDefault = (_stricmp(file, "default.xex") == 0 || _stricmp(file, "default.xbe") == 0);
        char dir[512];
        _snprintf(dir, sizeof(dir), "%s", exe);
        dir[sizeof(dir) - 1] = '\0';
        char *slash = strrchr(dir, '\\');
        if (slash != NULL)
            *slash = '\0';
        else
            dir[0] = '\0';
        const char *folderName = LastPart(dir);
        if (isDefault && folderName[0] != '\0')
        {
            _snprintf(out->displayName, sizeof(out->displayName), "%s", folderName);
        }
        else
        {
            char stem[256];
            _snprintf(stem, sizeof(stem), "%s", file);
            stem[sizeof(stem) - 1] = '\0';
            const size_t slen = strlen(stem);
            if (slen > 4)
                stem[slen - 4] = '\0';
            _snprintf(out->displayName, sizeof(out->displayName), "%s", stem[0] != '\0' ? stem : file);
        }
    }
    out->displayName[sizeof(out->displayName) - 1] = '\0';
    return true;
}

void RemoveUnfinishedFolder(const char *path)
{
    bool ok = true;
    const int removed = DeleteTree(path, 0, &ok);
    dprintf("[library] took away the unfinished %s: %d file(s)%s\n", path, removed, ok ? "" : ", some couldn't be");
}

int RemoveFolderGame(const InstalledGame &game)
{
    // Never a drive, a pinned executable file, nor a folder that no longer
    // holds this game - the scan, run again on just that folder, has to find
    // it there.
    const char *path = game.packagePath;
    if (!game.folder || game.pinned || LastPart(path)[0] == '\0')
        return 0;
    InstalledGame check;
    if (EnumerateFolderGames(path, &check, 1, 0, IgnoreLog) != 1 || check.titleId != game.titleId ||
        _stricmp(check.packagePath, path) != 0)
    {
        dprintf("[library] not removing %s: it doesn't hold %08lX any more\n", path, game.titleId);
        return 0;
    }

    bool ok = true;
    const int removed = DeleteTree(path, 0, &ok);
    dprintf("[library] removed %s: %d file(s)%s\n", path, removed, ok ? "" : ", some couldn't be");
    return removed;
}

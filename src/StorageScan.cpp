/*
FILE : StorageScan.cpp
PROJECT : Omni360
DESCRIPTION : What's taking the space on each drive - see StorageScan.h.
*/

#include "StorageScan.h"
#include "StfsParser.h"    // StfsReadTitleInfo, for Cache\TU_ files
#include "OutputConsole.h" // dprintf
#include "parsing.h"       // LogEscapePercent

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef INVALID_FILE_ATTRIBUTES // not in the XDK's headers
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#endif

#define CONTENT_SUFFIX "\\Content\\0000000000000000"
#define XNA_RUNTIME_TITLE 0x584E07D2UL // indie games install as its "DLC"

static const char *const kDrives[STORAGE_MAX_DRIVES] = { "Hdd1", "Usb0", "Usb1", "Usb2", "OnBoardMU", "Mu0", "Mu1" };
static const char *const kPartialFolders[] = { "Omni360Staging", "Omni360-partial" };

// Two snapshots: the one handed out, and the one the next scan fills.
static StorageSnapshot g_buffers[2];
static StorageSnapshot *g_published = &g_buffers[0];
static StorageSnapshot *g_work = &g_buffers[1];
static CRITICAL_SECTION g_lock;
static bool g_lockReady = false;
static volatile LONG g_running = 0;
static int g_generation = 0;
static StorageScanRequest g_request;     // the running scan's, then the last one's
static StorageScanRequest g_nextRequest; // asked for while one ran - g_lock
static bool g_again = false;             // ...and so it runs again when done

static void EnsureLock()
{
    if (!g_lockReady)
    {
        InitializeCriticalSection(&g_lock);
        g_lockReady = true;
    }
}

// ---------------------------------------------------------------------------
// Walking
// ---------------------------------------------------------------------------

static bool IsDots(const char *name)
{
    return name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'));
}

// Eight hex digits, as title ID and content type folders are named.
static bool ParseHex8(const char *name, unsigned long *out)
{
    if (strlen(name) != 8)
        return false;
    char *end = NULL;
    unsigned long v = strtoul(name, &end, 16);
    if (end == NULL || *end != '\0')
        return false;
    *out = v;
    return true;
}

// Everything under dir, added up. *topItems (if given) counts what's directly
// in it, less the ".data" folders that belong to a package file beside them.
static unsigned long long FolderSize(const char *dir, int *topItems, bool subfolders = true)
{
    char pattern[600];
    _snprintf(pattern, sizeof(pattern), "%s\\*", dir);
    pattern[sizeof(pattern) - 1] = '\0';

    unsigned long long total = 0;
    WIN32_FIND_DATAA found;
    HANDLE h = FindFirstFileA(pattern, &found);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    do
    {
        if (IsDots(found.cFileName))
            continue;
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            if (!subfolders)
                continue;
            char sub[600];
            _snprintf(sub, sizeof(sub), "%s\\%s", dir, found.cFileName);
            sub[sizeof(sub) - 1] = '\0';
            total += FolderSize(sub, NULL);
            const size_t len = strlen(found.cFileName);
            const bool dataFolder = len > 5 && _stricmp(found.cFileName + len - 5, ".data") == 0;
            if (topItems != NULL && !dataFolder)
                (*topItems)++;
        }
        else
        {
            total += ((unsigned long long)found.nFileSizeHigh << 32) | found.nFileSizeLow;
            if (topItems != NULL)
                (*topItems)++;
        }
    } while (FindNextFileA(h, &found));
    FindClose(h);
    return total;
}

static StorageKind KindOf(unsigned long titleId, unsigned long contentType)
{
    switch (contentType)
    {
    case 0x00001000: // Xbox 360 Title
    case 0x00005000: // Original Xbox
    case 0x00007000: // Games on Demand
    case 0x00080000: // Game Demo
    case 0x000A0000: // Game Title
    case 0x000D0000: // Arcade
    case 0x000E0000: // XNA indie - but under the indie games' title, their saves (StfsParser's IsIndieSave)
        return titleId == XNA_RUNTIME_TITLE ? STORAGE_SAVES : STORAGE_GAME;
    case 0x00004000:
        return STORAGE_DISC_INSTALL;
    case 0x00000002:
        return titleId == XNA_RUNTIME_TITLE ? STORAGE_GAME : STORAGE_DLC;
    case 0x000B0000:
        return STORAGE_UPDATE;
    case 0x00000001:
        return STORAGE_SAVES;
    default:
        return STORAGE_OTHER;
    }
}

// The same for one title's parts, where avatar items are listed as its DLC:
// Omni360 installs them for a game that has nothing else (issue #228), so
// they have to be seen and removed somewhere. Only there, each by name. In
// the scan they stay "other", so neither Clean up nor removing a whole game
// takes what an avatar may be wearing.
static StorageKind PartKindOf(unsigned long titleId, unsigned long contentType)
{
    if (contentType == 0x00009000 && titleId != XNA_RUNTIME_TITLE && (titleId >> 16) != 0xFFFE)
        return STORAGE_DLC;
    return KindOf(titleId, contentType);
}

// Which class a game's package counts as, by its content type - the same
// split the library's filters make (FilterOfGame, main.cpp).
static StorageGameClass ClassOf(unsigned long titleId, unsigned long contentType)
{
    switch (contentType)
    {
    case 0x00005000: // Original Xbox
        return STORAGE_GAME_ORIGINAL_XBOX;
    case 0x000D0000: // Arcade
    case 0x000E0000: // XNA indie
        return STORAGE_GAME_INDIE_XBLA;
    case 0x00000002:
        return titleId == XNA_RUNTIME_TITLE ? STORAGE_GAME_INDIE_XBLA : STORAGE_GAME_360;
    default:
        return STORAGE_GAME_360;
    }
}

// The class a title's content on one drive counts as: homebrew if its folder
// game says so, else Original Xbox if any of it is, else Arcade or indie if
// any of it is, else Xbox 360. A title installed both as a disc install and
// as Games on Demand stays one class.
static StorageGameClass TitleClass(const StorageTitle &t, const unsigned long long byClass[STORAGE_GAME_CLASS_COUNT])
{
    if (byClass[STORAGE_GAME_HOMEBREW] > 0)
        return STORAGE_GAME_HOMEBREW;
    if (byClass[STORAGE_GAME_ORIGINAL_XBOX] > 0)
        return STORAGE_GAME_ORIGINAL_XBOX;
    if (byClass[STORAGE_GAME_INDIE_XBLA] > 0)
        return STORAGE_GAME_INDIE_XBLA;
    (void)t;
    return STORAGE_GAME_360;
}

// Each (title, drive) record's game bytes by class, while the walk runs.
// On the heap: the scan thread's stack is small.
struct ClassTally
{
    unsigned long long (*at)[STORAGE_GAME_CLASS_COUNT];
    ClassTally() : at((unsigned long long (*)[STORAGE_GAME_CLASS_COUNT])calloc(STORAGE_MAX_TITLES, sizeof(*at))) {}
    ~ClassTally() { free(at); }
};
static unsigned long long (*g_tally)[STORAGE_GAME_CLASS_COUNT] = NULL;

static StorageTitle *TitleRecord(StorageSnapshot &snap, unsigned long titleId, int drive)
{
    for (int i = 0; i < snap.titleCount; ++i)
    {
        if (snap.titles[i].titleId == titleId && snap.titles[i].drive == drive)
            return &snap.titles[i];
    }
    if (snap.titleCount >= STORAGE_MAX_TITLES)
    {
        snap.titlesFull = true;
        return NULL;
    }
    StorageTitle *t = &snap.titles[snap.titleCount++];
    memset(t, 0, sizeof(*t));
    t->titleId = titleId;
    t->drive = drive;
    t->system = (titleId >> 16) == 0xFFFE || titleId == XNA_RUNTIME_TITLE;
    return t;
}

static int DriveOf(const char *path)
{
    const char *colon = strchr(path, ':');
    if (colon == NULL)
        return -1;
    const size_t n = (size_t)(colon - path);
    for (int d = 0; d < STORAGE_MAX_DRIVES; ++d)
    {
        if (strlen(kDrives[d]) == n && _strnicmp(path, kDrives[d], n) == 0)
            return d;
    }
    return -1;
}

// One content-layout root: TitleID\ContentType\... for every title in it.
static void WalkContentRoot(StorageSnapshot &snap, const char *root, int drive)
{
    char pattern[600];
    _snprintf(pattern, sizeof(pattern), "%s\\*", root);
    pattern[sizeof(pattern) - 1] = '\0';

    WIN32_FIND_DATAA titleFound;
    HANDLE th = FindFirstFileA(pattern, &titleFound);
    if (th == INVALID_HANDLE_VALUE)
        return;
    do
    {
        unsigned long titleId = 0;
        if (!(titleFound.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !ParseHex8(titleFound.cFileName, &titleId))
            continue; // a folder game's folder, or anything else that isn't a title

        char titleDir[600];
        _snprintf(titleDir, sizeof(titleDir), "%s\\%s", root, titleFound.cFileName);
        titleDir[sizeof(titleDir) - 1] = '\0';
        _snprintf(pattern, sizeof(pattern), "%s\\*", titleDir);
        pattern[sizeof(pattern) - 1] = '\0';

        WIN32_FIND_DATAA typeFound;
        HANDLE yh = FindFirstFileA(pattern, &typeFound);
        if (yh == INVALID_HANDLE_VALUE)
            continue;
        do
        {
            unsigned long contentType = 0;
            if (!(typeFound.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !ParseHex8(typeFound.cFileName, &contentType))
                continue;
            char typeDir[600];
            _snprintf(typeDir, sizeof(typeDir), "%s\\%s", titleDir, typeFound.cFileName);
            typeDir[sizeof(typeDir) - 1] = '\0';

            int items = 0;
            const unsigned long long bytes = FolderSize(typeDir, &items);
            if (items == 0 && bytes == 0)
                continue; // an empty folder left behind
            StorageTitle *t = TitleRecord(snap, titleId, drive);
            if (t == NULL)
                continue;
            const StorageKind kind = KindOf(titleId, contentType);
            t->bytes[kind] += bytes;
            t->items[kind] += items;
            if ((kind == STORAGE_GAME || kind == STORAGE_DISC_INSTALL) && g_tally != NULL)
                g_tally[t - snap.titles][ClassOf(titleId, contentType)] += bytes;
        } while (FindNextFileA(yh, &typeFound));
        FindClose(yh);
    } while (FindNextFileA(th, &titleFound));
    FindClose(th);
}

// The shared Cache's uppercase title updates: whose they are is only in the
// package header.
static void WalkCacheUpdates(StorageSnapshot &snap, int drive)
{
    char pattern[64];
    _snprintf(pattern, sizeof(pattern), "%s:\\Cache\\TU_*", kDrives[drive]);
    pattern[sizeof(pattern) - 1] = '\0';

    WIN32_FIND_DATAA found;
    HANDLE h = FindFirstFileA(pattern, &found);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        char path[600];
        _snprintf(path, sizeof(path), "%s:\\Cache\\%s", kDrives[drive], found.cFileName);
        path[sizeof(path) - 1] = '\0';

        StfsTitleInfo info;
        memset(&info, 0, sizeof(info));
        if (!StfsReadTitleInfo(path, &info))
        {
            dprintf("[storage] couldn't read %s's header\n", found.cFileName);
            continue;
        }
        const unsigned long titleId = info.titleId;
        StfsFreeTitleInfo(&info);

        StorageTitle *t = TitleRecord(snap, titleId, drive);
        if (t == NULL)
            continue;
        t->bytes[STORAGE_UPDATE] += ((unsigned long long)found.nFileSizeHigh << 32) | found.nFileSizeLow;
        t->items[STORAGE_UPDATE]++;
    } while (FindNextFileA(h, &found));
    FindClose(h);
}

static void SameRootKey(const char *in, char *out, size_t outSize)
{
    _snprintf(out, outSize, "%s", in);
    out[outSize - 1] = '\0';
    size_t n = strlen(out);
    while (n > 0 && out[n - 1] == '\\')
        out[--n] = '\0';
}

#define STORAGE_ALL_ROOTS (STORAGE_MAX_DRIVES + STORAGE_MAX_ROOTS)

// Room for every root, malloc'd and freed with the scope it's in.
struct RootList
{
    char (*at)[512];
    RootList() : at((char (*)[512])malloc(sizeof(char[512]) * STORAGE_ALL_ROOTS)) {}
    ~RootList() { free(at); }
};

// Every readable drive's own content folder, then the request's extra roots,
// each once. present[d] says which drives answered.
static int ContentRoots(const StorageScanRequest &req, char (*roots)[512], bool *present)
{
    int rootCount = 0;
    for (int d = 0; d < STORAGE_MAX_DRIVES; ++d)
    {
        if (!present[d])
            continue;
        _snprintf(roots[rootCount], 512, "%s:" CONTENT_SUFFIX, kDrives[d]);
        rootCount++;
    }
    for (int r = 0; r < req.rootCount && r < STORAGE_MAX_ROOTS; ++r)
    {
        char key[512];
        SameRootKey(req.roots[r], key, sizeof(key));
        bool seen = false;
        for (int i = 0; i < rootCount && !seen; ++i)
            seen = _stricmp(roots[i], key) == 0;
        if (!seen && key[0] != '\0')
        {
            memcpy(roots[rootCount], key, sizeof(key));
            rootCount++;
        }
    }
    return rootCount;
}

static void Scan(StorageSnapshot &snap, const StorageScanRequest &req)
{
    const DWORD start = GetTickCount();
    memset(&snap, 0, sizeof(snap));
    ClassTally tally;
    g_tally = tally.at;
    snap.driveCount = STORAGE_MAX_DRIVES;

    // Every drive's capacity, then the content folders on them.
    RootList rootList; // on the heap: a root for every nested package folder is too many for the stack
    char (*roots)[512] = rootList.at;
    if (roots == NULL)
    {
        g_tally = NULL;
        return;
    }
    bool present[STORAGE_MAX_DRIVES];
    for (int d = 0; d < STORAGE_MAX_DRIVES; ++d)
    {
        StorageDrive &drive = snap.drives[d];
        _snprintf(drive.name, sizeof(drive.name), "%s", kDrives[d]);
        char root[16];
        _snprintf(root, sizeof(root), "%s:\\", kDrives[d]);
        ULARGE_INTEGER freeToCaller, total;
        if (GetDiskFreeSpaceExA(root, &freeToCaller, &total, NULL) && total.QuadPart > 0)
        {
            drive.present = true;
            drive.capacity = total.QuadPart;
            drive.freeBytes = freeToCaller.QuadPart;
        }
        present[d] = drive.present;
    }
    const int rootCount = ContentRoots(req, roots, present);

    // One line for the lot: with a library of nested packages there's a
    // root for each game. A slow one gets its own.
    const DWORD walkStart = GetTickCount();
    int walked = 0;
    for (int r = 0; r < rootCount; ++r)
    {
        const int d = DriveOf(roots[r]);
        if (d < 0 || !snap.drives[d].present)
            continue;
        const DWORD t0 = GetTickCount();
        WalkContentRoot(snap, roots[r], d);
        walked++;
        if (GetTickCount() - t0 > 500)
            dprintf("[storage] walked %s in %lu ms\n", roots[r], GetTickCount() - t0);
    }
    dprintf("[storage] walked %d content folder(s) in %lu ms\n", walked, GetTickCount() - walkStart);

    for (int d = 0; d < STORAGE_MAX_DRIVES; ++d)
    {
        if (!snap.drives[d].present)
            continue;
        WalkCacheUpdates(snap, d);
        for (int p = 0; p < sizeof(kPartialFolders) / sizeof(kPartialFolders[0]); ++p)
        {
            char dir[64];
            _snprintf(dir, sizeof(dir), "%s:\\%s", kDrives[d], kPartialFolders[p]);
            dir[sizeof(dir) - 1] = '\0';
            snap.drives[d].partialBytes += FolderSize(dir, &snap.drives[d].partialItems);
        }
    }

    for (int f = 0; f < req.folderCount && f < STORAGE_MAX_FOLDERS; ++f)
    {
        const int d = DriveOf(req.folders[f].path);
        if (d < 0 || !snap.drives[d].present)
            continue;
        StorageTitle *t = TitleRecord(snap, req.folders[f].titleId, d);
        if (t == NULL)
            continue;
        if (req.folders[f].pinned)
        {
            t->items[STORAGE_GAME]++;
            continue;
        }
        const unsigned long long bytes = FolderSize(req.folders[f].path, NULL);
        t->bytes[STORAGE_GAME] += bytes;
        t->items[STORAGE_GAME]++;
        const int c = req.folders[f].gameClass < STORAGE_GAME_CLASS_COUNT ? req.folders[f].gameClass : STORAGE_GAME_360;
        if (g_tally != NULL)
            g_tally[t - snap.titles][c] += bytes;
    }

    // Apps, homebrew, emulators and ports: each one's folder, once, unless a
    // folder game already counted it. Not title records - they're never
    // leftovers or removed from here - but a list of their own. One loose in
    // the folder the others' folders are in has only the files beside it.
    for (int h = 0; h < req.homebrewCount && h < STORAGE_MAX_HOMEBREW; ++h)
    {
        const char *path = req.homebrew[h].path;
        const int d = DriveOf(path);
        if (d < 0 || !snap.drives[d].present)
            continue;
        char key[512];
        SameRootKey(path, key, sizeof(key));
        bool counted = strchr(key, '\\') == NULL || strchr(key, '\\') == key + strlen(key) - 1; // a drive's top: never sized whole
        const size_t keyLen = strlen(key);
        bool holdsOthers = false;
        for (int g = 0; g < req.homebrewCount && g < STORAGE_MAX_HOMEBREW && !counted; ++g)
        {
            const char *other = req.homebrew[g].path;
            if (_strnicmp(other, key, keyLen) != 0)
                continue;
            if (other[keyLen] == '\0')
                counted = g < h; // the same folder
            else if (other[keyLen] == '\\')
                holdsOthers = true;
        }
        for (int f = 0; f < req.folderCount && f < STORAGE_MAX_FOLDERS && !counted; ++f)
        {
            char other[512];
            SameRootKey(req.folders[f].path, other, sizeof(other));
            counted = _stricmp(other, key) == 0;
        }
        if (counted)
            continue;
        const unsigned long long bytes = FolderSize(key, NULL, !holdsOthers);
        snap.drives[d].gameBytes[STORAGE_GAME_HOMEBREW] += bytes;
        StorageApp &app = snap.apps[snap.appCount++];
        app.key = req.homebrew[h].key;
        app.drive = d;
        app.bytes = bytes;
    }

    // Whether each title has a game on any drive, and each drive's totals.
    for (int i = 0; i < snap.titleCount; ++i)
    {
        StorageTitle &t = snap.titles[i];
        if (g_tally != NULL)
        {
            const unsigned long long games = t.bytes[STORAGE_GAME] + t.bytes[STORAGE_DISC_INSTALL];
            if (games > 0)
            {
                snap.drives[t.drive].gameBytes[TitleClass(t, g_tally[i])] += games;
            }
        }
        for (int j = 0; j < snap.titleCount && !t.hasGameAnywhere; ++j)
        {
            const StorageTitle &o = snap.titles[j];
            t.hasGameAnywhere = o.titleId == t.titleId && (o.items[STORAGE_GAME] > 0 || o.items[STORAGE_DISC_INSTALL] > 0);
        }
        for (int k = 0; k < STORAGE_KIND_COUNT; ++k)
            snap.drives[t.drive].bytes[k] += t.bytes[k];
    }

    g_tally = NULL;
    snap.scanMs = (double)(GetTickCount() - start);
}

static DWORD WINAPI StorageScanEntry(LPVOID)
{
    for (;;)
    {
        Scan(*g_work, g_request);

        EnterCriticalSection(&g_lock);
        g_work->generation = ++g_generation;
        StorageSnapshot *done = g_work;
        g_work = g_published;
        g_published = done;
        dprintf("[storage] scan %d done: %d titles in %.0f ms\n", done->generation, done->titleCount, done->scanMs);

        // Asked for again meanwhile - after a removal, say: once more, so
        // what's shown isn't from before it.
        const bool again = g_again;
        if (again)
        {
            g_request = g_nextRequest;
            g_again = false;
        }
        else
            InterlockedExchange(&g_running, 0);
        LeaveCriticalSection(&g_lock);
        if (!again)
            return 0;
    }
}

bool StartStorageScan(const StorageScanRequest &request)
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    if (g_running != 0)
    {
        // The running scan goes again with this once it's done.
        g_nextRequest = request;
        g_again = true;
        LeaveCriticalSection(&g_lock);
        return true;
    }
    g_running = 1;
    LeaveCriticalSection(&g_lock);

    g_request = request;
    HANDLE thread = CreateThread(NULL, 256 * 1024, StorageScanEntry, NULL, 0, NULL);
    // Reading every drive's folders, clear of the UI's core 0.
    if (thread != NULL)
        XSetThreadProcessor(thread, 2);
    if (thread == NULL)
    {
        dprintf("[storage] CreateThread failed (%lu)\n", GetLastError());
        InterlockedExchange(&g_running, 0);
        return false;
    }
    CloseHandle(thread);
    return true;
}

void SetStorageScanFolders(const StorageScanRequest &request)
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    if (g_running == 0)
        g_request = request;
    LeaveCriticalSection(&g_lock);
}

bool StorageScanRunning()
{
    return g_running != 0;
}

const StorageSnapshot *StorageSnapshotAcquire()
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    if (g_published->generation == 0)
    {
        LeaveCriticalSection(&g_lock);
        return NULL;
    }
    return g_published;
}

void StorageSnapshotRelease()
{
    LeaveCriticalSection(&g_lock);
}

// ---------------------------------------------------------------------------
// Removing
// ---------------------------------------------------------------------------

// path and everything under it. False if anything is left.
static bool DeleteTree(const char *path, unsigned long long *freed, int depth)
{
    if (depth > 16)
        return false;
    char pattern[600];
    _snprintf(pattern, sizeof(pattern), "%s\\*", path);
    pattern[sizeof(pattern) - 1] = '\0';

    bool ok = true;
    WIN32_FIND_DATAA found;
    HANDLE h = FindFirstFileA(pattern, &found);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (IsDots(found.cFileName))
                continue;
            char child[600];
            _snprintf(child, sizeof(child), "%s\\%s", path, found.cFileName);
            child[sizeof(child) - 1] = '\0';
            if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                ok = DeleteTree(child, freed, depth + 1) && ok;
            else if (DeleteFileA(child))
            {
                if (freed != NULL)
                    *freed += ((unsigned long long)found.nFileSizeHigh << 32) | found.nFileSizeLow;
            }
            else
            {
                dprintf("[storage] couldn't delete %s (%lu)\n", child, GetLastError());
                ok = false;
            }
        } while (FindNextFileA(h, &found));
        FindClose(h);
    }
    if (!RemoveDirectoryA(path) && GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES)
        ok = false;
    return ok;
}

// A folder game's path that is a drive's root or a library folder itself -
// never deleted: a game's own folder is always somewhere under one.
static bool UnsafeFolderGame(const char *path, const StorageScanRequest &req, char (*roots)[512], int rootCount)
{
    char key[512];
    SameRootKey(path, key, sizeof(key));
    const char *colon = strchr(key, ':');
    bool unsafe = colon == NULL || strchr(colon, '\\') == NULL || colon[2] == '\0';
    for (int r = 0; r < rootCount && !unsafe; ++r)
        unsafe = _stricmp(roots[r], key) == 0;
    for (int r = 0; r < req.rootCount && !unsafe; ++r)
    {
        char root[512];
        SameRootKey(req.roots[r], root, sizeof(root));
        unsafe = _stricmp(root, key) == 0;
    }
    return unsafe;
}

// The last scan's request, and the content folders on one drive from it.
static int RootsOnDrive(int drive, StorageScanRequest &req, char (*roots)[512])
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    req = g_request;
    LeaveCriticalSection(&g_lock);

    bool present[STORAGE_MAX_DRIVES];
    for (int d = 0; d < STORAGE_MAX_DRIVES; ++d)
        present[d] = (d == drive);
    return ContentRoots(req, roots, present);
}

bool RemoveTitleContent(unsigned long titleId, int drive, unsigned kindMask, unsigned long long *freed)
{
    if (drive < 0 || drive >= STORAGE_MAX_DRIVES || (titleId >> 16) == 0xFFFE || titleId == XNA_RUNTIME_TITLE)
        return false;
    kindMask &= STORAGE_REMOVABLE_KINDS; // never saves, never the rest

    // The folders the last scan walked. Copied under the lock: a scan going
    // again swaps its request there.
    static StorageScanRequest req;
    EnsureLock();
    EnterCriticalSection(&g_lock);
    req = g_request;
    LeaveCriticalSection(&g_lock);

    RootList rootList; // on the heap: a root for every nested package folder is too many for the stack
    char (*roots)[512] = rootList.at;
    if (roots == NULL)
        return false;
    bool present[STORAGE_MAX_DRIVES];
    for (int d = 0; d < STORAGE_MAX_DRIVES; ++d)
        present[d] = (d == drive);
    const int rootCount = ContentRoots(req, roots, present);

    bool ok = true;
    char titleHex[16];
    _snprintf(titleHex, sizeof(titleHex), "%08lX", titleId);
    for (int r = 0; r < rootCount; ++r)
    {
        if (DriveOf(roots[r]) != drive)
            continue;
        char titleDir[600], pattern[620];
        _snprintf(titleDir, sizeof(titleDir), "%s\\%s", roots[r], titleHex);
        titleDir[sizeof(titleDir) - 1] = '\0';
        _snprintf(pattern, sizeof(pattern), "%s\\*", titleDir);
        pattern[sizeof(pattern) - 1] = '\0';

        WIN32_FIND_DATAA found;
        HANDLE h = FindFirstFileA(pattern, &found);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        do
        {
            unsigned long contentType = 0;
            if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !ParseHex8(found.cFileName, &contentType))
                continue;
            if (!(kindMask & (1u << KindOf(titleId, contentType))))
                continue;
            char typeDir[600];
            _snprintf(typeDir, sizeof(typeDir), "%s\\%s", titleDir, found.cFileName);
            typeDir[sizeof(typeDir) - 1] = '\0';
            const bool removed = DeleteTree(typeDir, freed, 0);
            dprintf("[storage] removed %s%s\n", typeDir, removed ? "" : " - not all of it");
            ok = removed && ok;
        } while (FindNextFileA(h, &found));
        FindClose(h);
        RemoveDirectoryA(titleDir); // only goes if nothing's left - saves stay
    }

    // Its uppercase updates in the shared Cache.
    if (kindMask & (1u << STORAGE_UPDATE))
    {
        char pattern[64];
        _snprintf(pattern, sizeof(pattern), "%s:\\Cache\\TU_*", kDrives[drive]);
        pattern[sizeof(pattern) - 1] = '\0';
        WIN32_FIND_DATAA found;
        HANDLE h = FindFirstFileA(pattern, &found);
        if (h != INVALID_HANDLE_VALUE)
        {
            do
            {
                if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                    continue;
                char path[600];
                _snprintf(path, sizeof(path), "%s:\\Cache\\%s", kDrives[drive], found.cFileName);
                path[sizeof(path) - 1] = '\0';
                StfsTitleInfo info;
                memset(&info, 0, sizeof(info));
                if (!StfsReadTitleInfo(path, &info))
                    continue;
                const bool ours = info.titleId == titleId;
                StfsFreeTitleInfo(&info);
                if (!ours)
                    continue;
                if (DeleteFileA(path))
                {
                    if (freed != NULL)
                        *freed += ((unsigned long long)found.nFileSizeHigh << 32) | found.nFileSizeLow;
                    dprintf("[storage] removed %s\n", path);
                }
                else
                    ok = false;
            } while (FindNextFileA(h, &found));
            FindClose(h);
        }
    }

    // Its folder game, as the library found it.
    if (kindMask & (1u << STORAGE_GAME))
    {
        for (int f = 0; f < req.folderCount && f < STORAGE_MAX_FOLDERS; ++f)
        {
            const StorageFolderGame &folder = req.folders[f];
            if (folder.pinned || folder.titleId != titleId || DriveOf(folder.path) != drive)
                continue;

            if (UnsafeFolderGame(folder.path, req, roots, rootCount))
            {
                dprintf("[storage] not removing %s - it's a drive or library folder\n", folder.path);
                ok = false;
                continue;
            }
            const bool removed = DeleteTree(folder.path, freed, 0);
            dprintf("[storage] removed %s%s\n", folder.path, removed ? "" : " - not all of it");
            ok = removed && ok;
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// One title's parts
// ---------------------------------------------------------------------------

static void AddPart(StoragePart *out, int max, int &count, StoragePartSource source, StorageKind kind,
                    unsigned long titleId, int drive, const char *path, const char *fallbackName,
                    unsigned long long bytes, bool folder)
{
    if (count >= max)
        return;
    StoragePart &part = out[count++];
    memset(&part, 0, sizeof(part));
    part.source = source;
    part.kind = kind;
    part.titleId = titleId;
    part.drive = drive;
    part.bytes = bytes;
    part.folder = folder;
    _snprintf(part.path, sizeof(part.path), "%s", path);
    part.path[sizeof(part.path) - 1] = '\0';

    // A package names itself; a folder is its name.
    StfsTitleInfo info;
    memset(&info, 0, sizeof(info));
    if (!folder && StfsReadTitleInfo(path, &info))
    {
        _snprintf(part.name, sizeof(part.name), "%s", info.displayName);
        part.art = info.contentThumbnail; // kept: the rest goes
        part.artSize = info.contentThumbnailSize;
        info.contentThumbnail = NULL;
        StfsFreeTitleInfo(&info);
    }
    if (part.name[0] == '\0')
        _snprintf(part.name, sizeof(part.name), "%s", fallbackName);
    part.name[sizeof(part.name) - 1] = '\0';
}

static int ComparePartsByKind(const void *a, const void *b)
{
    const StoragePart &x = *(const StoragePart *)a;
    const StoragePart &y = *(const StoragePart *)b;
    if (x.kind != y.kind)
        return x.kind < y.kind ? -1 : 1;
    return _stricmp(x.name, y.name);
}

const char *StorageDriveName(int drive)
{
    return (drive >= 0 && drive < STORAGE_MAX_DRIVES) ? kDrives[drive] : "";
}

bool StorageTitleHasContent(unsigned long titleId)
{
    if ((titleId >> 16) == 0xFFFE || titleId == XNA_RUNTIME_TITLE || titleId == 0)
        return false;
    static StorageScanRequest req;
    RootList rootList; // on the heap: a root for every nested package folder is too many for the stack
    char (*roots)[512] = rootList.at;
    if (roots == NULL)
        return false;
    EnsureLock();
    EnterCriticalSection(&g_lock);
    req = g_request;
    LeaveCriticalSection(&g_lock);
    bool present[STORAGE_MAX_DRIVES];
    for (int d = 0; d < STORAGE_MAX_DRIVES; ++d)
        present[d] = true; // a drive that isn't there just finds nothing
    const int rootCount = ContentRoots(req, roots, present);

    for (int r = 0; r < rootCount; ++r)
    {
        char pattern[620];
        _snprintf(pattern, sizeof(pattern), "%s\\%08lX\\*", roots[r], titleId);
        pattern[sizeof(pattern) - 1] = '\0';
        WIN32_FIND_DATAA found;
        HANDLE h = FindFirstFileA(pattern, &found);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        bool any = false;
        do
        {
            unsigned long contentType = 0;
            if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !ParseHex8(found.cFileName, &contentType) ||
                !(STORAGE_REMOVABLE_KINDS & (1u << PartKindOf(titleId, contentType))))
                continue;
            char typePattern[640];
            _snprintf(typePattern, sizeof(typePattern), "%s\\%08lX\\%s\\*", roots[r], titleId, found.cFileName);
            typePattern[sizeof(typePattern) - 1] = '\0';
            WIN32_FIND_DATAA inner;
            HANDLE ih = FindFirstFileA(typePattern, &inner);
            if (ih == INVALID_HANDLE_VALUE)
                continue;
            do
                any = !IsDots(inner.cFileName);
            while (!any && FindNextFileA(ih, &inner));
            FindClose(ih);
        } while (!any && FindNextFileA(h, &found));
        FindClose(h);
        if (any)
            return true;
    }
    for (int f = 0; f < req.folderCount && f < STORAGE_MAX_FOLDERS; ++f)
    {
        if (!req.folders[f].pinned && req.folders[f].titleId == titleId &&
            GetFileAttributesA(req.folders[f].path) != INVALID_FILE_ATTRIBUTES)
            return true;
    }
    return false;
}

void FreeTitleParts(StoragePart *parts, int count)
{
    for (int i = 0; parts != NULL && i < count; ++i)
    {
        free(parts[i].art);
        parts[i].art = NULL;
        parts[i].artSize = 0;
    }
}

int ListTitleParts(unsigned long titleId, int drive, StoragePart *out, int max)
{
    if (drive < 0 || drive >= STORAGE_MAX_DRIVES || out == NULL || max <= 0)
        return 0;
    static StorageScanRequest req;
    RootList rootList; // on the heap: a root for every nested package folder is too many for the stack
    char (*roots)[512] = rootList.at;
    if (roots == NULL)
        return 0;
    const int rootCount = RootsOnDrive(drive, req, roots);

    int count = 0;
    for (int r = 0; r < rootCount; ++r)
    {
        if (DriveOf(roots[r]) != drive)
            continue;
        char titleDir[600], pattern[620];
        _snprintf(titleDir, sizeof(titleDir), "%s\\%08lX", roots[r], titleId);
        titleDir[sizeof(titleDir) - 1] = '\0';
        _snprintf(pattern, sizeof(pattern), "%s\\*", titleDir);
        pattern[sizeof(pattern) - 1] = '\0';

        WIN32_FIND_DATAA typeFound;
        HANDLE th = FindFirstFileA(pattern, &typeFound);
        if (th == INVALID_HANDLE_VALUE)
            continue;
        do
        {
            unsigned long contentType = 0;
            if (!(typeFound.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !ParseHex8(typeFound.cFileName, &contentType))
                continue;
            const StorageKind kind = PartKindOf(titleId, contentType);
            if (!(STORAGE_REMOVABLE_KINDS & (1u << kind)))
                continue;

            char typeDir[600];
            _snprintf(typeDir, sizeof(typeDir), "%s\\%s", titleDir, typeFound.cFileName);
            typeDir[sizeof(typeDir) - 1] = '\0';
            _snprintf(pattern, sizeof(pattern), "%s\\*", typeDir);
            pattern[sizeof(pattern) - 1] = '\0';

            // Each package, with the ".data" folder of parts beside it that
            // a Games on Demand one has.
            WIN32_FIND_DATAA found;
            HANDLE h = FindFirstFileA(pattern, &found);
            if (h == INVALID_HANDLE_VALUE)
                continue;
            do
            {
                if (IsDots(found.cFileName))
                    continue;
                const bool dir = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                const size_t len = strlen(found.cFileName);
                if (dir && len > 5 && _stricmp(found.cFileName + len - 5, ".data") == 0)
                    continue; // counted with its package
                char path[600];
                _snprintf(path, sizeof(path), "%s\\%s", typeDir, found.cFileName);
                path[sizeof(path) - 1] = '\0';
                unsigned long long bytes;
                if (dir)
                    bytes = FolderSize(path, NULL);
                else
                {
                    bytes = ((unsigned long long)found.nFileSizeHigh << 32) | found.nFileSizeLow;
                    char data[620];
                    _snprintf(data, sizeof(data), "%s.data", path);
                    data[sizeof(data) - 1] = '\0';
                    bytes += FolderSize(data, NULL);
                }
                AddPart(out, max, count, STORAGE_PART_CONTENT, kind, titleId, drive, path, found.cFileName, bytes, dir);
            } while (FindNextFileA(h, &found));
            FindClose(h);
        } while (FindNextFileA(th, &typeFound));
        FindClose(th);
    }

    // Uppercase updates in the shared Cache.
    char pattern[64];
    _snprintf(pattern, sizeof(pattern), "%s:\\Cache\\TU_*", kDrives[drive]);
    pattern[sizeof(pattern) - 1] = '\0';
    WIN32_FIND_DATAA found;
    HANDLE h = FindFirstFileA(pattern, &found);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;
            char path[600];
            _snprintf(path, sizeof(path), "%s:\\Cache\\%s", kDrives[drive], found.cFileName);
            path[sizeof(path) - 1] = '\0';
            StfsTitleInfo info;
            memset(&info, 0, sizeof(info));
            if (!StfsReadTitleInfo(path, &info))
                continue;
            const bool ours = info.titleId == titleId;
            StfsFreeTitleInfo(&info);
            if (ours)
                AddPart(out, max, count, STORAGE_PART_CACHE, STORAGE_UPDATE, titleId, drive, path, found.cFileName,
                        ((unsigned long long)found.nFileSizeHigh << 32) | found.nFileSizeLow, false);
        } while (FindNextFileA(h, &found));
        FindClose(h);
    }

    // Its folder game.
    for (int f = 0; f < req.folderCount && f < STORAGE_MAX_FOLDERS; ++f)
    {
        const StorageFolderGame &folder = req.folders[f];
        if (folder.pinned || folder.titleId != titleId || DriveOf(folder.path) != drive)
            continue;
        const char *slash = strrchr(folder.path, '\\');
        AddPart(out, max, count, STORAGE_PART_FOLDER_GAME, STORAGE_GAME, titleId, drive, folder.path,
                slash != NULL ? slash + 1 : folder.path, FolderSize(folder.path, NULL), true);
    }

    if (count > 1)
        qsort(out, count, sizeof(StoragePart), ComparePartsByKind);
    return count;
}

int ListIndieGameParts(const char *const *files, int fileCount, int drive, StoragePart *out, int max)
{
    if (drive < 0 || drive >= STORAGE_MAX_DRIVES || out == NULL || max <= 0 || files == NULL)
        return 0;
    static StorageScanRequest req;
    RootList rootList; // on the heap: a root for every nested package folder is too many for the stack
    char (*roots)[512] = rootList.at;
    if (roots == NULL)
        return 0;
    const int rootCount = RootsOnDrive(drive, req, roots);

    int count = 0;
    for (int r = 0; r < rootCount; ++r)
    {
        if (DriveOf(roots[r]) != drive)
            continue;
        for (int i = 0; i < fileCount; ++i)
        {
            if (files[i] == NULL || files[i][0] == '\0' || strchr(files[i], '\\') != NULL)
                continue;
            char path[600];
            _snprintf(path, sizeof(path), "%s\\%08lX\\00000002\\%s", roots[r], XNA_RUNTIME_TITLE, files[i]);
            path[sizeof(path) - 1] = '\0';
            WIN32_FILE_ATTRIBUTE_DATA attrs;
            if (!GetFileAttributesExA(path, GetFileExInfoStandard, &attrs) ||
                (attrs.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                continue;
            AddPart(out, max, count, STORAGE_PART_CONTENT, STORAGE_GAME, XNA_RUNTIME_TITLE, drive, path, files[i],
                    ((unsigned long long)attrs.nFileSizeHigh << 32) | attrs.nFileSizeLow, false);
        }
    }
    return count;
}

// A part ListIndieGameParts found: a package straight in the Indie Games
// title's 00000002 folder. The only parts of that title ever removed.
static bool IsIndieGamePart(const StoragePart &part)
{
    char marker[32];
    _snprintf(marker, sizeof(marker), "\\%08lX\\00000002\\", XNA_RUNTIME_TITLE);
    marker[sizeof(marker) - 1] = '\0';
    const size_t n = strlen(marker);
    const char *at = NULL;
    for (const char *p = part.path; *p != '\0' && at == NULL; ++p)
        if (_strnicmp(p, marker, n) == 0)
            at = p + n;
    return part.titleId == XNA_RUNTIME_TITLE && part.kind == STORAGE_GAME && part.source == STORAGE_PART_CONTENT &&
           !part.folder && at != NULL && *at != '\0' && strchr(at, '\\') == NULL;
}

bool RemoveStoragePart(const StoragePart &part, unsigned long long *freed)
{
    if (part.drive < 0 || part.drive >= STORAGE_MAX_DRIVES || (part.titleId >> 16) == 0xFFFE ||
        (part.titleId == XNA_RUNTIME_TITLE && !IsIndieGamePart(part)) ||
        !(STORAGE_REMOVABLE_KINDS & (1u << part.kind)))
        return false;

    static StorageScanRequest req;
    RootList rootList; // on the heap: a root for every nested package folder is too many for the stack
    char (*roots)[512] = rootList.at;
    if (roots == NULL)
        return false;
    const int rootCount = RootsOnDrive(part.drive, req, roots);

    // Only where ListTitleParts would have found it: inside the title's
    // folder in a content folder on that drive, the Cache's TU_ files, or
    // the library's folder game for it.
    bool where = false;
    if (part.source == STORAGE_PART_CONTENT)
    {
        for (int r = 0; r < rootCount && !where; ++r)
        {
            char prefix[600];
            _snprintf(prefix, sizeof(prefix), "%s\\%08lX\\", roots[r], part.titleId);
            prefix[sizeof(prefix) - 1] = '\0';
            const size_t n = strlen(prefix);
            where = DriveOf(roots[r]) == part.drive && _strnicmp(part.path, prefix, n) == 0 &&
                    strchr(part.path + n, '\\') != NULL && strstr(part.path, "..") == NULL;
        }
    }
    else if (part.source == STORAGE_PART_CACHE)
    {
        char prefix[64];
        _snprintf(prefix, sizeof(prefix), "%s:\\Cache\\TU_", kDrives[part.drive]);
        prefix[sizeof(prefix) - 1] = '\0';
        where = _strnicmp(part.path, prefix, strlen(prefix)) == 0 && strchr(part.path + strlen(prefix), '\\') == NULL;
    }
    else if (part.source == STORAGE_PART_FOLDER_GAME)
    {
        for (int f = 0; f < req.folderCount && f < STORAGE_MAX_FOLDERS && !where; ++f)
            where = !req.folders[f].pinned && req.folders[f].titleId == part.titleId &&
                    _stricmp(req.folders[f].path, part.path) == 0;
        if (where && UnsafeFolderGame(part.path, req, roots, rootCount))
            where = false;
    }
    if (!where)
    {
        dprintf("[storage] not removing %s - not one of the title's parts\n", part.path);
        return false;
    }

    bool ok;
    if (part.folder)
        ok = DeleteTree(part.path, freed, 0);
    else
    {
        WIN32_FILE_ATTRIBUTE_DATA attrs;
        const unsigned long long size = GetFileAttributesExA(part.path, GetFileExInfoStandard, &attrs)
                                            ? ((unsigned long long)attrs.nFileSizeHigh << 32) | attrs.nFileSizeLow : 0;
        ok = DeleteFileA(part.path) != FALSE;
        if (ok && freed != NULL)
            *freed += size;
        char data[620];
        _snprintf(data, sizeof(data), "%s.data", part.path);
        data[sizeof(data) - 1] = '\0';
        if (ok && GetFileAttributesA(data) != INVALID_FILE_ATTRIBUTES)
            ok = DeleteTree(data, freed, 0);
    }
    dprintf("[storage] removed %s%s\n", part.path, ok ? "" : " - not all of it");

    // Its content-type folder and title folder, if that left them empty.
    if (part.source == STORAGE_PART_CONTENT)
    {
        char dir[600];
        _snprintf(dir, sizeof(dir), "%s", part.path);
        dir[sizeof(dir) - 1] = '\0';
        for (int up = 0; up < 2; ++up)
        {
            char *slash = strrchr(dir, '\\');
            if (slash == NULL)
                break;
            *slash = '\0';
            RemoveDirectoryA(dir); // only goes if nothing's left
        }
    }
    return ok;
}

bool ClearPartialDownloads(unsigned long long *freed)
{
    bool ok = true;
    for (int d = 0; d < STORAGE_MAX_DRIVES; ++d)
    {
        for (int p = 0; p < sizeof(kPartialFolders) / sizeof(kPartialFolders[0]); ++p)
        {
            char dir[64];
            _snprintf(dir, sizeof(dir), "%s:\\%s", kDrives[d], kPartialFolders[p]);
            dir[sizeof(dir) - 1] = '\0';
            if (GetFileAttributesA(dir) == INVALID_FILE_ATTRIBUTES)
                continue;
            const bool removed = DeleteTree(dir, freed, 0);
            dprintf("[storage] cleared %s%s\n", dir, removed ? "" : " - not all of it");
            ok = removed && ok;
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// The log summary
// ---------------------------------------------------------------------------

static void Size(unsigned long long bytes, char *out, size_t outSize)
{
    if (bytes >= 1024ULL * 1024 * 1024)
        _snprintf(out, outSize, "%.1f GB", (double)bytes / (1024.0 * 1024 * 1024));
    else
        _snprintf(out, outSize, "%.1f MB", (double)bytes / (1024.0 * 1024));
    out[outSize - 1] = '\0';
}

static unsigned long long TitleTotal(const StorageTitle &t)
{
    unsigned long long total = 0;
    for (int k = 0; k < STORAGE_KIND_COUNT; ++k)
        total += t.bytes[k];
    return total;
}

static const StorageSnapshot *g_sortSnap;
static int CompareBySize(const void *a, const void *b)
{
    const unsigned long long x = TitleTotal(g_sortSnap->titles[*(const int *)a]);
    const unsigned long long y = TitleTotal(g_sortSnap->titles[*(const int *)b]);
    return x < y ? 1 : x > y ? -1 : 0;
}

static void LogTitle(const StorageSnapshot &snap, const StorageTitle &t, const char *(*nameOf)(unsigned long))
{
    const char *name = nameOf != NULL ? nameOf(t.titleId) : NULL;
    char escaped[300];
    if (name == NULL || !LogEscapePercent(name, escaped, sizeof(escaped)))
        _snprintf(escaped, sizeof(escaped), "?");
    escaped[sizeof(escaped) - 1] = '\0';

    char total[24], game[24], disc[24], dlc[24], upd[24];
    Size(TitleTotal(t), total, sizeof(total));
    Size(t.bytes[STORAGE_GAME], game, sizeof(game));
    Size(t.bytes[STORAGE_DISC_INSTALL], disc, sizeof(disc));
    Size(t.bytes[STORAGE_DLC], dlc, sizeof(dlc));
    Size(t.bytes[STORAGE_UPDATE], upd, sizeof(upd));
    dprintf("[storage]   %s %08lX %s: %s (game %s x%d, disc install %s, DLC %s x%d, updates %s x%d, saves x%d, other x%d)\n",
            snap.drives[t.drive].name, t.titleId, escaped, total, game, t.items[STORAGE_GAME], disc, dlc,
            t.items[STORAGE_DLC], upd, t.items[STORAGE_UPDATE], t.items[STORAGE_SAVES], t.items[STORAGE_OTHER]);
}

void LogStorageSnapshot(const char *(*nameOf)(unsigned long titleId))
{
    const StorageSnapshot *snap = StorageSnapshotAcquire();
    if (snap == NULL)
    {
        dprintf("[storage] no scan yet\n");
        return;
    }

    static const char *const kKindNames[STORAGE_KIND_COUNT] = { "games", "disc installs", "DLC", "updates", "saves",
                                                                "other" };
    for (int d = 0; d < snap->driveCount; ++d)
    {
        const StorageDrive &drive = snap->drives[d];
        if (!drive.present)
            continue;
        char cap[24], fr[24], part[24];
        Size(drive.capacity, cap, sizeof(cap));
        Size(drive.freeBytes, fr, sizeof(fr));
        Size(drive.partialBytes, part, sizeof(part));
        dprintf("[storage] %s: %s free of %s, partial downloads %s (%d)\n", drive.name, fr, cap, part,
                drive.partialItems);
        for (int k = 0; k < STORAGE_KIND_COUNT; ++k)
        {
            char b[24];
            Size(drive.bytes[k], b, sizeof(b));
            dprintf("[storage]   %s: %s\n", kKindNames[k], b);
        }
    }

    static int order[STORAGE_MAX_TITLES];
    for (int i = 0; i < snap->titleCount; ++i)
        order[i] = i;
    g_sortSnap = snap;
    qsort(order, snap->titleCount, sizeof(int), CompareBySize);

    dprintf("[storage] biggest:\n");
    for (int i = 0; i < snap->titleCount && i < 25; ++i)
        LogTitle(*snap, snap->titles[order[i]], nameOf);

    dprintf("[storage] DLC/updates with no game on any drive:\n");
    int leftovers = 0;
    for (int i = 0; i < snap->titleCount; ++i)
    {
        const StorageTitle &t = snap->titles[order[i]];
        if (StorageTitleIsLeftover(t))
        {
            LogTitle(*snap, t, nameOf);
            leftovers++;
        }
    }
    dprintf("[storage] %d leftover candidates, %d titles%s\n", leftovers, snap->titleCount,
            snap->titlesFull ? " (list full - some dropped)" : "");
    StorageSnapshotRelease();
}

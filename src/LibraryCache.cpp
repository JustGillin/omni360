/*
FILE : LibraryCache.cpp
PROJECT : Omni360
DESCRIPTION : The library as last read, kept for the next start. See LibraryCache.h.
*/

#include "LibraryCache.h"
#include "OutputConsole.h" // dprintf

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef LIBRARY_CACHE_FILE
#define LIBRARY_CACHE_FILE "game:\\Library.cache"
#endif
#ifndef LIBRARY_CACHE_TEMP_FILE
#define LIBRARY_CACHE_TEMP_FILE "game:\\Library.cache.tmp"
#endif

// Bumped whenever what's written changes, so an old file is ignored rather
// than misread.
// OLC2 (0.30): each entry's media ID and disc, and a multi-disc game's
// other discs.
// OLC3: each disc kept as its own entry, plus the Play/Install hint, so
// grouping can be turned off without reading the drive again. An OLC2 file
// is ignored and the library rebuilt.
// OLC4: when each was added. An OLC3 file is still read, without that.
#define LIBRARY_CACHE_MAGIC 0x4F4C4334UL   // "OLC4"
#define LIBRARY_CACHE_NO_DATES 0x4F4C4333UL // "OLC3"

// The apps' lists: the folders they're of, then each list's folders' counts
// and its items.
#ifndef SHELF_CACHE_FILE
#define SHELF_CACHE_FILE "game:\\Apps.cache"
#endif
#ifndef SHELF_CACHE_TEMP_FILE
#define SHELF_CACHE_TEMP_FILE "game:\\Apps.cache.tmp"
#endif
#define SHELF_CACHE_MAGIC 0x4F414331UL // "OAC1"

// More than this many discs to one game is a damaged file.
#define MAX_CACHED_DISCS 16

// An image bigger than this isn't one a package holds - the file is damaged.
#define MAX_CACHED_IMAGE (64 * 1024)

// The file as it's put together, in memory: grown as needed.
struct CacheBuffer
{
    unsigned char *data;
    unsigned long size;
    unsigned long capacity;
};

static bool WriteBytes(CacheBuffer *b, const void *data, unsigned long size)
{
    if (size == 0)
        return true;
    if (b->size + size > b->capacity)
    {
        unsigned long capacity = b->capacity != 0 ? b->capacity : 256 * 1024;
        while (capacity < b->size + size)
            capacity *= 2;
        unsigned char *grown = (unsigned char *)realloc(b->data, capacity);
        if (grown == NULL)
            return false;
        b->data = grown;
        b->capacity = capacity;
    }
    memcpy(b->data + b->size, data, size);
    b->size += size;
    return true;
}

static bool WriteLong(CacheBuffer *f, unsigned long value)
{
    return WriteBytes(f, &value, sizeof(value));
}

static bool WriteString(CacheBuffer *f, const char *s)
{
    const unsigned long len = (unsigned long)strlen(s);
    return WriteLong(f, len) && WriteBytes(f, s, len);
}

// ---------------------------------------------------------------------------
// The writer: one thread, one file waiting at most
// ---------------------------------------------------------------------------

static CRITICAL_SECTION g_cacheLock;
static HANDLE g_cacheWake = NULL;  // set when a file is waiting
static HANDLE g_cacheIdle = NULL;  // set while nothing is waiting or being written
static HANDLE g_cacheThread = NULL;
static CacheBuffer g_cacheWaiting = {NULL, 0, 0};
static int g_cacheWaitingCount = 0;
static bool g_cacheWriting = false;

static bool WriteWholeFile(const CacheBuffer &b, const char *path, const char *tempPath)
{
    FILE *f = fopen(tempPath, "wb");
    if (f == NULL)
    {
        dprintf("[library cache] couldn't write %s\n", tempPath);
        return false;
    }
    bool ok = fwrite(b.data, 1, b.size, f) == b.size;
    ok = (fclose(f) == 0) && ok;
    if (!ok)
    {
        dprintf("[library cache] writing %s failed\n", tempPath);
        remove(tempPath);
        return false;
    }

    remove(path); // rename won't replace an existing file
    if (rename(tempPath, path) != 0)
    {
        dprintf("[library cache] couldn't rename %s into place\n", tempPath);
        return false;
    }
    return true;
}

static bool WriteCacheFile(const CacheBuffer &b, int count)
{
    const DWORD started = GetTickCount();
    if (!WriteWholeFile(b, LIBRARY_CACHE_FILE, LIBRARY_CACHE_TEMP_FILE))
        return false;
    dprintf("[library cache] kept %d games (%lu KB, written in %lu ms)\n", count, b.size / 1024,
            GetTickCount() - started);
    return true;
}

static DWORD WINAPI CacheWriterEntry(LPVOID)
{
    for (;;)
    {
        WaitForSingleObject(g_cacheWake, INFINITE);
        EnterCriticalSection(&g_cacheLock);
        CacheBuffer b = g_cacheWaiting;
        const int count = g_cacheWaitingCount;
        g_cacheWaiting.data = NULL;
        g_cacheWaiting.size = g_cacheWaiting.capacity = 0;
        g_cacheWriting = b.data != NULL;
        LeaveCriticalSection(&g_cacheLock);

        if (b.data != NULL)
            WriteCacheFile(b, count);
        free(b.data);

        EnterCriticalSection(&g_cacheLock);
        g_cacheWriting = false;
        if (g_cacheWaiting.data == NULL)
            SetEvent(g_cacheIdle);
        LeaveCriticalSection(&g_cacheLock);
    }
}

static bool StartCacheWriter()
{
    if (g_cacheThread != NULL)
        return true;
    if (g_cacheWake == NULL)
    {
        InitializeCriticalSection(&g_cacheLock);
        g_cacheWake = CreateEvent(NULL, FALSE, FALSE, NULL);
        g_cacheIdle = CreateEvent(NULL, TRUE, TRUE, NULL);
        if (g_cacheWake == NULL || g_cacheIdle == NULL)
            return false;
    }
    g_cacheThread = CreateThread(NULL, 64 * 1024, CacheWriterEntry, NULL, CREATE_SUSPENDED, NULL);
    if (g_cacheThread == NULL)
        return false;
    // Beside the library's own rescan: off the UI's core, and clear of
    // XAudio2's 4 and 5 (the sound crackle, #96).
    XSetThreadProcessor(g_cacheThread, 2);
    ResumeThread(g_cacheThread);
    return true;
}

void FinishLibraryCacheWrite(unsigned long ms)
{
    if (g_cacheThread == NULL)
        return;
    const DWORD started = GetTickCount();
    if (WaitForSingleObject(g_cacheIdle, ms) != WAIT_OBJECT_0)
        dprintf("[library cache] still being written after %lu ms; leaving anyway\n", ms);
    else if (GetTickCount() - started > 50)
        dprintf("[library cache] waited %lu ms for it to be written\n", GetTickCount() - started);
}

static bool ReadBytes(FILE *f, void *data, unsigned long size)
{
    return size == 0 || fread(data, 1, size, f) == size;
}

static bool ReadLong(FILE *f, unsigned long *value)
{
    return ReadBytes(f, value, sizeof(*value));
}

// Into out (outSize bytes, terminated); false if it's longer than that.
static bool ReadString(FILE *f, char *out, size_t outSize)
{
    unsigned long len = 0;
    if (!ReadLong(f, &len) || len >= outSize || !ReadBytes(f, out, len))
        return false;
    out[len] = '\0';
    return true;
}

// An image as malloc'd bytes, NULL for none.
static bool ReadImage(FILE *f, unsigned char **image, unsigned long *size)
{
    *image = NULL;
    *size = 0;
    unsigned long len = 0;
    if (!ReadLong(f, &len) || len > MAX_CACHED_IMAGE)
        return false;
    if (len == 0)
        return true;
    *image = (unsigned char *)malloc(len);
    if (*image == NULL || !ReadBytes(f, *image, len))
    {
        free(*image);
        *image = NULL;
        return false;
    }
    *size = len;
    return true;
}

bool SaveLibraryCache(const char *folders, const InstalledGame *games, int count, const int *folderFound,
                      int folderCount)
{
    CacheBuffer buffer = {NULL, 0, 0};
    CacheBuffer *f = &buffer;
    bool ok = WriteLong(f, LIBRARY_CACHE_MAGIC) && WriteString(f, folders) &&
              WriteLong(f, (unsigned long)folderCount);
    for (int i = 0; ok && i < folderCount; ++i)
        ok = WriteLong(f, (unsigned long)folderFound[i]);

    ok = ok && WriteLong(f, (unsigned long)count);
    for (int i = 0; ok && i < count; ++i)
    {
        const InstalledGame &g = games[i];
        // 2 and 4 were the DLC and title update flags, no longer kept; older
        // files' are ignored.
        const unsigned char flags = (g.folder ? 1 : 0) | (g.pinned ? 8 : 0);
        ok = WriteLong(f, g.titleId) && WriteLong(f, g.contentType) && WriteBytes(f, &flags, 1) &&
             WriteString(f, g.displayName) && WriteString(f, g.packagePath) &&
             WriteLong(f, g.titleThumbnailSize) && WriteBytes(f, g.titleThumbnail, g.titleThumbnailSize) &&
             WriteLong(f, g.contentThumbnailSize) && WriteBytes(f, g.contentThumbnail, g.contentThumbnailSize) &&
             WriteLong(f, g.mediaId) && WriteBytes(f, &g.discNumber, 1) && WriteBytes(f, &g.discCount, 1) &&
             WriteBytes(f, &g.discHint, 1) && WriteBytes(f, &g.addedAt, sizeof(g.addedAt)) &&
             WriteLong(f, (unsigned long)g.otherDiscCount);
        for (int d = 0; ok && d < g.otherDiscCount; ++d)
        {
            const InstalledDisc &disc = g.otherDiscs[d];
            const unsigned char discFlags = disc.folder ? 1 : 0;
            ok = WriteBytes(f, &disc.number, 1) && WriteBytes(f, &discFlags, 1) && WriteLong(f, disc.mediaId) &&
                 WriteBytes(f, &disc.hint, 1) && WriteString(f, disc.path);
        }
    }

    if (!ok)
    {
        dprintf("[library cache] out of memory putting it together\n");
        free(buffer.data);
        return false;
    }

    // No thread for it: written here, the old way.
    if (!StartCacheWriter())
    {
        ok = WriteCacheFile(buffer, count);
        free(buffer.data);
        return ok;
    }

    EnterCriticalSection(&g_cacheLock);
    free(g_cacheWaiting.data); // older than this one: never written
    g_cacheWaiting = buffer;
    g_cacheWaitingCount = count;
    ResetEvent(g_cacheIdle);
    LeaveCriticalSection(&g_cacheLock);
    SetEvent(g_cacheWake);
    return true;
}

int LoadLibraryCache(const char *folders, InstalledGame *games, int maxGames, int *folderFound, int folderCount)
{
    FILE *f = fopen(LIBRARY_CACHE_FILE, "rb");
    if (f == NULL)
        return -1;

    int count = 0;
    bool ok = true;
    char keptFolders[2048];
    unsigned long magic = 0, keptFolderCount = 0, keptCount = 0;

    if (!ReadLong(f, &magic) || (magic != LIBRARY_CACHE_MAGIC && magic != LIBRARY_CACHE_NO_DATES) ||
        !ReadString(f, keptFolders, sizeof(keptFolders)) || strcmp(keptFolders, folders) != 0 ||
        !ReadLong(f, &keptFolderCount) || keptFolderCount != (unsigned long)folderCount)
    {
        dprintf("[library cache] not for these folders, or from another version - reading the drive\n");
        fclose(f);
        return -1;
    }

    for (int i = 0; ok && i < folderCount; ++i)
    {
        unsigned long found = 0;
        ok = ReadLong(f, &found);
        folderFound[i] = (int)found;
    }

    ok = ok && ReadLong(f, &keptCount) && keptCount <= (unsigned long)maxGames;
    for (unsigned long i = 0; ok && i < keptCount; ++i)
    {
        InstalledGame &g = games[count];
        memset(&g, 0, sizeof(g));
        unsigned char flags = 0;
        ok = ReadLong(f, &g.titleId) && ReadLong(f, &g.contentType) && ReadBytes(f, &flags, 1) &&
             ReadString(f, g.displayName, sizeof(g.displayName)) &&
             ReadString(f, g.packagePath, sizeof(g.packagePath)) &&
             ReadImage(f, &g.titleThumbnail, &g.titleThumbnailSize) &&
             ReadImage(f, &g.contentThumbnail, &g.contentThumbnailSize);

        unsigned long discs = 0;
        ok = ok && ReadLong(f, &g.mediaId) && ReadBytes(f, &g.discNumber, 1) && ReadBytes(f, &g.discCount, 1) &&
             ReadBytes(f, &g.discHint, 1) &&
             (magic == LIBRARY_CACHE_NO_DATES || ReadBytes(f, &g.addedAt, sizeof(g.addedAt))) &&
             ReadLong(f, &discs) && discs <= MAX_CACHED_DISCS;
        if (ok && discs > 0)
        {
            g.otherDiscs = (InstalledDisc *)calloc(discs, sizeof(InstalledDisc));
            ok = g.otherDiscs != NULL;
            for (unsigned long d = 0; ok && d < discs; ++d)
            {
                InstalledDisc &disc = g.otherDiscs[d];
                unsigned char discFlags = 0;
                ok = ReadBytes(f, &disc.number, 1) && ReadBytes(f, &discFlags, 1) && ReadLong(f, &disc.mediaId) &&
                     ReadBytes(f, &disc.hint, 1) && ReadString(f, disc.path, sizeof(disc.path));
                disc.folder = (discFlags & 1) != 0;
                g.otherDiscCount = (int)d + 1;
            }
        }
        if (!ok)
        {
            FreeInstalledGames(&g, 1);
            break;
        }
        g.folder = (flags & 1) != 0;
        g.pinned = (flags & 8) != 0;
        count++;
    }
    fclose(f);

    if (!ok)
    {
        dprintf("[library cache] damaged - reading the drive\n");
        FreeInstalledGames(games, count);
        return -1;
    }
    return count;
}

// ---------------------------------------------------------------------------
// The Apps, Homebrew, Emulators and Ports pages
// ---------------------------------------------------------------------------

// What the file holds, as a hash of it: 0 for not known.
static unsigned long g_shelfFileHash = 0;

static unsigned long HashOf(const CacheBuffer &b)
{
    unsigned long hash = 2166136261UL;
    for (unsigned long i = 0; i < b.size; ++i)
        hash = (hash ^ b.data[i]) * 16777619UL;
    return hash != 0 ? hash : 1;
}

static bool PutShelves(CacheBuffer *f, const char *folders, const KeptShelf *shelves, int shelfCount)
{
    bool ok = WriteLong(f, SHELF_CACHE_MAGIC) && WriteString(f, folders) && WriteLong(f, (unsigned long)shelfCount);
    for (int s = 0; ok && s < shelfCount; ++s)
    {
        const KeptShelf &shelf = shelves[s];
        ok = WriteLong(f, (unsigned long)shelf.foundCount);
        for (int i = 0; ok && i < shelf.foundCount; ++i)
            ok = WriteLong(f, (unsigned long)shelf.found[i]);
        ok = ok && WriteLong(f, (unsigned long)*shelf.count);
        for (int i = 0; ok && i < *shelf.count; ++i)
        {
            const InstalledGame &g = shelf.items[i];
            const unsigned char flags = (g.folder ? 1 : 0) | (g.pinned ? 8 : 0);
            ok = WriteLong(f, g.titleId) && WriteLong(f, g.contentType) && WriteBytes(f, &flags, 1) &&
                 WriteString(f, g.displayName) && WriteString(f, g.packagePath) &&
                 WriteBytes(f, &g.addedAt, sizeof(g.addedAt));
        }
    }
    return ok;
}

bool SaveShelfCache(const char *folders, const KeptShelf *shelves, int shelfCount)
{
    CacheBuffer buffer = {NULL, 0, 0};
    bool ok = PutShelves(&buffer, folders, shelves, shelfCount);
    const unsigned long hash = ok ? HashOf(buffer) : 0;
    if (ok && hash != g_shelfFileHash)
    {
        ok = WriteWholeFile(buffer, SHELF_CACHE_FILE, SHELF_CACHE_TEMP_FILE);
        g_shelfFileHash = ok ? hash : 0;
        if (ok)
            dprintf("[library cache] kept the apps' lists (%lu KB)\n", (buffer.size + 1023) / 1024);
    }
    free(buffer.data);
    return ok;
}

bool LoadShelfCache(const char *folders, KeptShelf *shelves, int shelfCount)
{
    FILE *f = fopen(SHELF_CACHE_FILE, "rb");
    if (f == NULL)
        return false;

    char keptFolders[4096];
    unsigned long magic = 0, keptShelves = 0;
    bool ok = ReadLong(f, &magic) && magic == SHELF_CACHE_MAGIC &&
              ReadString(f, keptFolders, sizeof(keptFolders)) && strcmp(keptFolders, folders) == 0 &&
              ReadLong(f, &keptShelves) && keptShelves == (unsigned long)shelfCount;
    for (int s = 0; ok && s < shelfCount; ++s)
    {
        KeptShelf &shelf = shelves[s];
        unsigned long value = 0;
        ok = ReadLong(f, &value) && value == (unsigned long)shelf.foundCount;
        for (int i = 0; ok && i < shelf.foundCount; ++i)
        {
            ok = ReadLong(f, &value);
            shelf.found[i] = (int)value;
        }
        unsigned long count = 0;
        ok = ok && ReadLong(f, &count) && count <= (unsigned long)shelf.maxItems;
        for (unsigned long i = 0; ok && i < count; ++i)
        {
            InstalledGame &g = shelf.items[i];
            memset(&g, 0, sizeof(g));
            unsigned char flags = 0;
            ok = ReadLong(f, &g.titleId) && ReadLong(f, &g.contentType) && ReadBytes(f, &flags, 1) &&
                 ReadString(f, g.displayName, sizeof(g.displayName)) &&
                 ReadString(f, g.packagePath, sizeof(g.packagePath)) &&
                 ReadBytes(f, &g.addedAt, sizeof(g.addedAt));
            g.folder = (flags & 1) != 0;
            g.pinned = (flags & 8) != 0;
        }
        *shelf.count = ok ? (int)count : 0;
    }
    fclose(f);
    if (!ok)
    {
        for (int s = 0; s < shelfCount; ++s)
            *shelves[s].count = 0;
        dprintf("[library cache] the apps' lists aren't for these folders, or don't read back - reading the drive\n");
        return false;
    }

    // So a read that finds the same writes nothing.
    CacheBuffer buffer = {NULL, 0, 0};
    g_shelfFileHash = PutShelves(&buffer, folders, shelves, shelfCount) ? HashOf(buffer) : 0;
    free(buffer.data);
    return true;
}

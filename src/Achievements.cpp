/*
FILE : Achievements.cpp
PROJECT : Omni360
DESCRIPTION : A game's achievements from the signed-in profile. See
              Achievements.h.
*/

#include "Achievements.h"
#include "OutputConsole.h" // dprintf
#include "PngDecode.h"
#include "HttpPlain.h" // HttpGetPlain, for Xbox Live's copy of a picture

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// XAM's own, which xapilib exports and the XDK's headers leave out - the
// XUser versions refuse any title but the running one. Signatures as
// xkelib has them; tried on hardware 2026-11-29.
extern "C" DWORD XamUserCreateAchievementEnumerator(DWORD titleId, DWORD userIndex, XUID xuid, DWORD detailFlags,
                                                    DWORD startingIndex, DWORD count, PDWORD bufferSize,
                                                    PHANDLE handle);
extern "C" DWORD XamReadTile(DWORD tileType, DWORD titleId, ULONGLONG tileId, DWORD userIndex, PBYTE buffer,
                             PDWORD bufferSize, PXOVERLAPPED overlapped);

// Xbox Live's copy of every achievement's picture, locked ones too - the
// profile keeps one only once it's earned. The image number is in hex.
// Kept in the Store's folder, so Clear cache takes them with its other art.
#define ACH_IMAGE_URL   "http://image.xboxlive.com/global/t.%08lx/ach/0/%lx"
#define ACH_IMAGE_CACHE "game:\\Store\\%08lX.ach%lX.png"

#define ACH_PAGE        32          // read this many at a time
#define TILE_ACHIEVEMENT 0          // XamReadTile's type for an achievement's picture
#define TILE_MAX_BYTES  (64 * 1024) // a 64x64 PNG is about 10 KB

struct IconSlot
{
    unsigned long *pixels; // waiting to be taken; NULL when there's none
    unsigned long w, h;
};

static CRITICAL_SECTION g_lock;
static bool g_lockMade = false;

// What's asked for, and what's been read for it. g_generation goes up with
// each request: a worker still reading an older title's drops its results.
static unsigned long g_title = 0;
static DWORD g_user = 0;
static LONG g_generation = 0;
static bool g_pictures = false; // asked for with their pictures
static AchievementsState g_state = ACHIEVEMENTS_NONE;
static AchievementInfo g_list[ACH_MAX];
static int g_count = 0;
static IconSlot g_icons[ACH_ICONS];

static void EnsureLock()
{
    if (!g_lockMade)
    {
        InitializeCriticalSection(&g_lock);
        g_lockMade = true;
    }
}

// UTF-16 from XAM to UTF-8, cut short to fit.
static void WideToUtf8(const WCHAR *in, char *out, size_t outSize)
{
    size_t o = 0;
    for (size_t i = 0; in != NULL && in[i] != 0; ++i)
    {
        unsigned long c = in[i];
        if (c >= 0xD800 && c <= 0xDBFF && in[i + 1] >= 0xDC00 && in[i + 1] <= 0xDFFF)
        {
            c = 0x10000 + ((c - 0xD800) << 10) + (in[i + 1] - 0xDC00);
            ++i;
        }
        unsigned char bytes[4];
        size_t n;
        if (c < 0x80)
        {
            bytes[0] = (unsigned char)c;
            n = 1;
        }
        else if (c < 0x800)
        {
            bytes[0] = (unsigned char)(0xC0 | (c >> 6));
            bytes[1] = (unsigned char)(0x80 | (c & 0x3F));
            n = 2;
        }
        else if (c < 0x10000)
        {
            bytes[0] = (unsigned char)(0xE0 | (c >> 12));
            bytes[1] = (unsigned char)(0x80 | ((c >> 6) & 0x3F));
            bytes[2] = (unsigned char)(0x80 | (c & 0x3F));
            n = 3;
        }
        else
        {
            bytes[0] = (unsigned char)(0xF0 | (c >> 18));
            bytes[1] = (unsigned char)(0x80 | ((c >> 12) & 0x3F));
            bytes[2] = (unsigned char)(0x80 | ((c >> 6) & 0x3F));
            bytes[3] = (unsigned char)(0x80 | (c & 0x3F));
            n = 4;
        }
        if (o + n >= outSize)
            break;
        memcpy(out + o, bytes, n);
        o += n;
    }
    if (outSize > 0)
        out[o] = '\0';
}

static bool Later(const FILETIME &a, const FILETIME &b)
{
    return a.dwHighDateTime != b.dwHighDateTime ? a.dwHighDateTime > b.dwHighDateTime
                                                : a.dwLowDateTime > b.dwLowDateTime;
}

// Earned first, newest first; then the rest in the game's own order.
static void SortForPage(AchievementInfo *list, int count)
{
    for (int i = 1; i < count; ++i)
    {
        AchievementInfo key = list[i];
        int j = i - 1;
        for (; j >= 0; --j)
        {
            const bool keyEarned = AchievementIsEarned(key), jEarned = AchievementIsEarned(list[j]);
            const bool before = keyEarned && (!jEarned || Later(key.when, list[j].when));
            if (!before)
                break;
            list[j + 1] = list[j];
        }
        list[j + 1] = key;
    }
}

// Every one, a page at a time. How many were read; -1 if the profile has
// nothing for the title.
static int ReadAll(unsigned long titleId, DWORD user, AchievementInfo *out)
{
    int count = 0;
    for (DWORD start = 0; count < ACH_MAX; start += ACH_PAGE)
    {
        DWORD size = 0;
        HANDLE h = INVALID_HANDLE_VALUE;
        DWORD r = XamUserCreateAchievementEnumerator(titleId, user, INVALID_XUID, XACHIEVEMENT_DETAILS_ALL, start,
                                                     ACH_PAGE, &size, &h);
        if (r != ERROR_SUCCESS)
        {
            if (start == 0)
                dprintf("[achievements] %08lX: couldn't list them (%08lX)\n", titleId, r);
            return start == 0 ? -1 : count;
        }
        unsigned char *buffer = (unsigned char *)malloc(size);
        DWORD got = 0;
        r = buffer != NULL ? XEnumerate(h, buffer, size, &got, NULL) : ERROR_OUTOFMEMORY;
        CloseHandle(h);
        if (r != ERROR_SUCCESS)
            got = 0; // ERROR_NO_MORE_FILES past the end
        const XACHIEVEMENT_DETAILS *a = (const XACHIEVEMENT_DETAILS *)buffer;
        for (DWORD i = 0; i < got && count < ACH_MAX; ++i)
        {
            AchievementInfo &o = out[count++];
            memset(&o, 0, sizeof(o));
            o.cred = a[i].dwCred;
            o.flags = a[i].dwFlags;
            o.imageId = a[i].dwImageId;
            if (o.flags & XACHIEVEMENT_DETAILS_ACHIEVED)
                o.when = a[i].ftAchieved;
            WideToUtf8(a[i].pwszLabel, o.label, sizeof(o.label));
            WideToUtf8((o.flags & XACHIEVEMENT_DETAILS_ACHIEVED) ? a[i].pwszDescription : a[i].pwszUnachieved, o.text,
                       sizeof(o.text));
        }
        free(buffer);
        if (got < ACH_PAGE)
            break;
    }
    return count;
}

// The picture's PNG from the cache, or else Xbox Live - saved for next time.
// size: the buffer's room in, the PNG's length out. False if neither has it.
static bool PictureFromXboxLive(unsigned long titleId, unsigned long imageId, unsigned char *png, DWORD *size,
                                int *outStatus = NULL)
{
    if (outStatus != NULL)
        *outStatus = 200;
    char path[64];
    _snprintf(path, sizeof(path), ACH_IMAGE_CACHE, titleId, imageId);
    path[sizeof(path) - 1] = '\0';
    FILE *f = fopen(path, "rb");
    if (f != NULL)
    {
        const size_t n = fread(png, 1, *size, f);
        fclose(f);
        if (n > 8)
        {
            *size = (DWORD)n;
            return true;
        }
    }

    char url[96];
    _snprintf(url, sizeof(url), ACH_IMAGE_URL, titleId, imageId);
    url[sizeof(url) - 1] = '\0';
    unsigned long long len = 0;
    // HttpGetPlain wants room for a terminator past the capacity.
    const int status = HttpGetPlain(url, NULL, (char *)png, *size - 1, &len);
    if (outStatus != NULL)
        *outStatus = status;
    if (status != 200 || len < 8 || png[0] != 0x89 || png[1] != 'P')
    {
        if (status != 404)
            dprintf("[achievements] %08lX image %lX: Xbox Live answered %d\n", titleId, imageId, status);
        return false;
    }
    *size = (DWORD)len;
    CreateDirectoryA("game:\\Store", NULL); // fails harmlessly once it exists
    f = fopen(path, "wb");
    if (f != NULL)
    {
        fwrite(png, 1, (size_t)len, f);
        fclose(f);
    }
    return true;
}

#define ACH_IDS_CACHE      "game:\\Store\\%08lX.achids"
#define ACH_PROBE_LEAD     16 // misses allowed before the first picture
#define ACH_PROBE_TRAIL    4  // misses in a row after one that end the count

// The pictures' numbers for a game nobody has played here: from the file
// that keeps them, else by asking Xbox Live for each in turn - the pictures
// found are saved as they come, for the row. How many; 0 for none; -1 if
// Xbox Live couldn't be reached, so nothing is kept and it's tried again.
static int ProbePictures(unsigned long titleId, AchievementInfo *out)
{
    char path[64];
    _snprintf(path, sizeof(path), ACH_IDS_CACHE, titleId);
    path[sizeof(path) - 1] = '\0';
    int count = 0;
    FILE *f = fopen(path, "r");
    if (f != NULL)
    {
        unsigned long id = 0;
        while (count < ACH_MAX && fscanf(f, "%lx", &id) == 1)
        {
            memset(&out[count], 0, sizeof(out[count]));
            out[count].imageId = id;
            out[count].flags = XACHIEVEMENT_DETAILS_SHOWUNACHIEVED; // not secret: there's a picture
            count++;
        }
        fclose(f);
        return count;
    }

    unsigned char *png = (unsigned char *)malloc(TILE_MAX_BYTES);
    if (png == NULL)
        return -1;
    int misses = 0;
    bool reached = true;
    for (unsigned long id = 1; id <= ACH_MAX && count < ACH_MAX; ++id)
    {
        DWORD size = TILE_MAX_BYTES;
        int status = 0;
        if (PictureFromXboxLive(titleId, id, png, &size, &status))
        {
            memset(&out[count], 0, sizeof(out[count]));
            out[count].imageId = id;
            out[count].flags = XACHIEVEMENT_DETAILS_SHOWUNACHIEVED;
            count++;
            misses = 0;
            continue;
        }
        if (status != 404)
        {
            reached = false; // not an answer: don't keep a count it didn't finish
            break;
        }
        if (++misses >= (count == 0 ? ACH_PROBE_LEAD : ACH_PROBE_TRAIL))
            break;
    }
    free(png);
    if (!reached)
        return -1;

    CreateDirectoryA("game:\\Store", NULL); // fails harmlessly once it exists
    f = fopen(path, "w");
    if (f != NULL)
    {
        for (int i = 0; i < count; ++i)
            fprintf(f, "%lX\n", out[i].imageId);
        fclose(f);
    }
    dprintf("[achievements] %08lX: not played here - %d pictures on Xbox Live\n", titleId, count);
    return count;
}

struct Job
{
    unsigned long titleId;
    DWORD user;
    LONG generation;
    bool pictures;
    bool haveList; // read already, for its count: only the pictures are wanted
};

static DWORD WINAPI ReadEntry(LPVOID param)
{
    Job job = *(Job *)param;
    free(param);

    AchievementInfo *list = (AchievementInfo *)malloc(sizeof(AchievementInfo) * ACH_MAX);
    int count = -1;
    bool preview = false;
    if (job.haveList)
    {
        EnterCriticalSection(&g_lock);
        if (list != NULL && job.generation == g_generation)
        {
            count = g_count;
            memcpy(list, g_list, sizeof(AchievementInfo) * count);
        }
        LeaveCriticalSection(&g_lock);
    }
    else if (list != NULL)
        count = ReadAll(job.titleId, job.user, list);
    if (count > 0 && !job.haveList)
        SortForPage(list, count);
    else if (count <= 0 && list != NULL && job.pictures && job.generation == g_generation)
    {
        // Not played on this profile: what Xbox Live can show of them.
        count = ProbePictures(job.titleId, list);
        preview = true;
    }

    EnterCriticalSection(&g_lock);
    const bool current = (job.generation == g_generation);
    if (current && !job.haveList)
    {
        if (count > 0)
            memcpy(g_list, list, sizeof(AchievementInfo) * count);
        g_count = count > 0 ? count : 0;
        g_state = count <= 0 ? ACHIEVEMENTS_EMPTY : preview ? ACHIEVEMENTS_PREVIEW : ACHIEVEMENTS_READY;
    }
    LeaveCriticalSection(&g_lock);
    if (current && !job.haveList)
        dprintf("[achievements] %08lX: %d%s\n", job.titleId, count > 0 ? count : 0,
                job.pictures ? "" : ", for their count");

    // The row's pictures, in its order. A secret one still locked has none
    // to show.
    unsigned char *png = job.pictures ? (unsigned char *)malloc(TILE_MAX_BYTES) : NULL;
    for (int i = 0; current && png != NULL && i < count && i < ACH_ICONS; ++i)
    {
        if (job.generation != g_generation)
            break;
        if (!AchievementIsEarned(list[i]) && AchievementIsSecret(list[i]))
            continue;
        // The profile's own copy first - no network - then Xbox Live's.
        DWORD size = TILE_MAX_BYTES;
        const DWORD r = XamReadTile(TILE_ACHIEVEMENT, job.titleId, (ULONGLONG)list[i].imageId, job.user, png, &size,
                                    NULL);
        if (r != ERROR_SUCCESS || size == 0 || size > TILE_MAX_BYTES)
        {
            size = TILE_MAX_BYTES;
            if (!PictureFromXboxLive(job.titleId, list[i].imageId, png, &size))
                continue;
        }
        unsigned long *pixels = NULL, w = 0, h = 0;
        const char *error = NULL;
        if (!PngDecodeToArgb(png, size, &pixels, &w, &h, &error))
            continue;
        EnterCriticalSection(&g_lock);
        if (job.generation == g_generation)
        {
            if (g_icons[i].pixels != NULL)
                PngFree(g_icons[i].pixels);
            g_icons[i].pixels = pixels;
            g_icons[i].w = w;
            g_icons[i].h = h;
            pixels = NULL;
        }
        LeaveCriticalSection(&g_lock);
        if (pixels != NULL)
            PngFree(pixels);
    }
    free(png);
    free(list);
    return 0;
}

void RequestAchievements(unsigned long titleId, DWORD userIndex, bool pictures)
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    const bool same = titleId == g_title && userIndex == g_user && g_state != ACHIEVEMENTS_NONE;
    if (same && (g_pictures || !pictures))
    {
        LeaveCriticalSection(&g_lock);
        return;
    }
    // Home had their count, and now the game's page wants the rest: the list
    // stays as it is, and up.
    const bool haveList = same && g_state == ACHIEVEMENTS_READY;
    g_title = titleId;
    g_user = userIndex;
    g_pictures = pictures;
    g_generation++;
    if (!haveList)
    {
        g_count = 0;
        g_state = titleId != 0 ? ACHIEVEMENTS_LOADING : ACHIEVEMENTS_NONE;
    }
    for (int i = 0; i < ACH_ICONS; ++i)
    {
        if (g_icons[i].pixels != NULL)
            PngFree(g_icons[i].pixels);
        g_icons[i].pixels = NULL;
    }
    const LONG generation = g_generation;
    LeaveCriticalSection(&g_lock);
    if (titleId == 0)
        return;

    Job *job = (Job *)malloc(sizeof(Job));
    if (job == NULL)
        return;
    job->titleId = titleId;
    job->user = userIndex;
    job->generation = generation;
    job->pictures = pictures;
    job->haveList = haveList;
    HANDLE thread = CreateThread(NULL, 128 * 1024, ReadEntry, job, CREATE_SUSPENDED, NULL);
    if (thread == NULL)
    {
        free(job);
        EnterCriticalSection(&g_lock);
        if (generation == g_generation && !haveList)
            g_state = ACHIEVEMENTS_EMPTY;
        LeaveCriticalSection(&g_lock);
        return;
    }
    XSetThreadProcessor(thread, 3); // off the UI's core, which a thread otherwise starts on, and XAudio2's
    ResumeThread(thread);
    CloseHandle(thread);
}

AchievementsState AchievementsFor(unsigned long titleId, const AchievementInfo **list, int *count)
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    AchievementsState state = (titleId == g_title) ? g_state : ACHIEVEMENTS_NONE;
    *list = g_list; // only written while the state is LOADING, and then by the worker under the lock
    *count = (state == ACHIEVEMENTS_READY || state == ACHIEVEMENTS_PREVIEW) ? g_count : 0;
    LeaveCriticalSection(&g_lock);
    return state;
}

bool TakeAchievementIcon(unsigned long titleId, int *index, unsigned long **pixels, unsigned long *w,
                         unsigned long *h)
{
    EnsureLock();
    bool took = false;
    EnterCriticalSection(&g_lock);
    for (int i = 0; titleId == g_title && i < ACH_ICONS && !took; ++i)
    {
        if (g_icons[i].pixels == NULL)
            continue;
        *index = i;
        *pixels = g_icons[i].pixels;
        *w = g_icons[i].w;
        *h = g_icons[i].h;
        g_icons[i].pixels = NULL;
        took = true;
    }
    LeaveCriticalSection(&g_lock);
    return took;
}

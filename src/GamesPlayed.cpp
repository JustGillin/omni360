/*
FILE : GamesPlayed.cpp
PROJECT : Omni360
DESCRIPTION : See GamesPlayed.h.
*/

#include "GamesPlayed.h"
#include "OutputConsole.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Not in the XDK's headers; xapilib.lib, linked already, exports it.
extern "C" DWORD XamUserCreateTitlesPlayedEnumerator(DWORD titleId, DWORD userIndex, XUID xuid, DWORD startingIndex,
                                                     DWORD count, PDWORD bufferSize, PHANDLE handle);

// A title's line in the profile, as the enumerator gives it.
struct TitlePlayedEntry
{
    DWORD titleId;
    DWORD achievements, earned;
    DWORD cred, credEarned;
    BYTE avatarAwards[8]; // earned and to be had, by sex
    DWORD flags;
    FILETIME last;
    WCHAR name[64];
};
C_ASSERT(sizeof(TitlePlayedEntry) == 168);

#define READ_AT_ONCE 64

static CRITICAL_SECTION g_lock;
static bool g_lockMade = false;
static GamePlayed g_list[GAMES_PLAYED_MAX];
static int g_count = 0, g_generation = 0;
static bool g_reading = false, g_again = false;
static DWORD g_user = 0;
static XUID g_listOf = 0; // whose the list is

static void EnsureLock()
{
    if (!g_lockMade) // only ever from the UI thread, before there's another
    {
        InitializeCriticalSection(&g_lock);
        g_lockMade = true;
    }
}

static int ReadAll(DWORD user, GamePlayed *list)
{
    int count = 0;
    DWORD size = 0;
    HANDLE h = NULL;
    const DWORD made = XamUserCreateTitlesPlayedEnumerator(0, user, INVALID_XUID, 0, READ_AT_ONCE, &size, &h);
    if (made != ERROR_SUCCESS || h == NULL)
    {
        dprintf("[profile] couldn't list the games played: %08lX\n", (unsigned long)made);
        return 0;
    }
    TitlePlayedEntry *entries = (TitlePlayedEntry *)malloc(size);
    while (entries != NULL && count < GAMES_PLAYED_MAX)
    {
        // Synchronous: a pending read whose buffer goes takes the console
        // with it.
        DWORD got = 0;
        if (XEnumerate(h, entries, size, &got, NULL) != ERROR_SUCCESS || got == 0)
            break;
        for (DWORD i = 0; i < got && count < GAMES_PLAYED_MAX; ++i)
        {
            const TitlePlayedEntry &e = entries[i];
            if (e.titleId == 0 || (e.titleId >> 24) == 0xFF) // the dashboard and its like
                continue;
            GamePlayed &g = list[count];
            memset(&g, 0, sizeof(g));
            g.titleId = e.titleId;
            g.achievements = e.achievements;
            g.earned = e.earned;
            g.cred = e.cred;
            g.credEarned = e.credEarned;
            g.last = e.last;
            WCHAR name[65];
            memcpy(name, e.name, sizeof(e.name));
            name[64] = 0;
            WideCharToMultiByte(CP_UTF8, 0, name, -1, g.name, sizeof(g.name) - 1, NULL, NULL);
            ++count;
        }
    }
    free(entries);
    CloseHandle(h);
    return count;
}

static DWORD WINAPI ReadEntry(LPVOID)
{
    GamePlayed *list = (GamePlayed *)malloc(sizeof(GamePlayed) * GAMES_PLAYED_MAX);
    for (;;)
    {
        EnterCriticalSection(&g_lock);
        const DWORD user = g_user;
        g_again = false;
        LeaveCriticalSection(&g_lock);

        const DWORD started = GetTickCount();
        XUID xuid = INVALID_XUID;
        XUserGetXUID(user, &xuid);
        const int count = list != NULL ? ReadAll(user, list) : 0;

        EnterCriticalSection(&g_lock);
        const bool again = g_again;
        if (!again)
        {
            if (count > 0)
                memcpy(g_list, list, sizeof(GamePlayed) * count);
            g_count = count;
            g_listOf = xuid;
            g_generation++;
            g_reading = false;
            dprintf("[profile] %d games played, read in %lu ms\n", count, GetTickCount() - started);
        }
        LeaveCriticalSection(&g_lock);
        if (!again)
            break;
    }
    free(list);
    return 0;
}

void RequestGamesPlayed(DWORD user)
{
    EnsureLock();
    XUID xuid = INVALID_XUID;
    XUserGetXUID(user, &xuid);
    EnterCriticalSection(&g_lock);
    if (xuid != g_listOf)
    {
        g_count = 0; // someone else's
        g_listOf = 0;
        g_generation++;
    }
    g_user = user;
    const bool running = g_reading;
    g_again = running;
    g_reading = true;
    LeaveCriticalSection(&g_lock);
    if (running)
        return;

    HANDLE thread = CreateThread(NULL, 128 * 1024, ReadEntry, NULL, CREATE_SUSPENDED, NULL);
    if (thread == NULL)
    {
        EnterCriticalSection(&g_lock);
        g_reading = false;
        LeaveCriticalSection(&g_lock);
        return;
    }
#ifdef _XBOX
    XSetThreadProcessor(thread, 2); // away from the UI's core, and from XAudio2's
#endif
    ResumeThread(thread);
    CloseHandle(thread);
}

bool GamesPlayedReading()
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    const bool reading = g_reading && g_count == 0;
    LeaveCriticalSection(&g_lock);
    return reading;
}

int CopyGamesPlayed(GamePlayed *out, int max)
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    const int count = g_count < max ? g_count : max;
    memcpy(out, g_list, sizeof(GamePlayed) * count);
    LeaveCriticalSection(&g_lock);
    return count;
}

int GamesPlayedGeneration()
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    const int generation = g_generation;
    LeaveCriticalSection(&g_lock);
    return generation;
}

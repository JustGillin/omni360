/*
FILE : Recents.cpp
PROJECT : Omni360
DESCRIPTION : The games played most recently, for the Home page. See Recents.h.
*/

#include "Recents.h"
#include "OutputConsole.h" // dprintf

#include <xtl.h>
#include <stdio.h>
#include <string.h>

#define RECENTS_FILE "game:\\Recents.txt"

// One line a game: title ID, content type, the FILETIME halves, and the
// copy's two keys, all hex. Plain text so it can be read - and deleted - over
// FTP without a tool. The keys are last, and missing from an older line: an
// older Omni360 reads the first four and leaves the rest.
#define RECENTS_LINE_FORMAT "%08lX %08lX %08lX %08lX %08lX %08lX\n"

static void WriteRecent(FILE *f, const RecentGame &game)
{
    fprintf(f, RECENTS_LINE_FORMAT, game.titleId, game.contentType, game.playedLow, game.playedHigh, game.copyKey,
            game.nameKey);
}

// Whether two lines are one game: the same title, and the same copy of it
// unless one of them doesn't say which.
static bool SameRecent(const RecentGame &a, const RecentGame &b)
{
    return a.titleId == b.titleId && (a.copyKey == 0 || b.copyKey == 0 || a.copyKey == b.copyKey);
}

int LoadRecents(RecentGame *out, int max)
{
    if (out == NULL || max <= 0)
        return 0;

    FILE *f = fopen(RECENTS_FILE, "r");
    if (f == NULL)
        return 0;

    int count = 0;
    char line[128];
    while (count < max && fgets(line, sizeof(line), f) != NULL)
    {
        RecentGame game;
        memset(&game, 0, sizeof(game));
        if (sscanf(line, "%lX %lX %lX %lX %lX %lX", &game.titleId, &game.contentType, &game.playedLow,
                   &game.playedHigh, &game.copyKey, &game.nameKey) < 2)
            continue; // a blank or half-written line; skip it rather than stop
        if (game.titleId == 0)
            continue;

        // A game twice would show twice on the page.
        bool seen = false;
        for (int i = 0; i < count && !seen; ++i)
            seen = SameRecent(out[i], game);
        if (seen)
            continue;

        out[count++] = game;
    }

    fclose(f);
    return count;
}

void NoteGamePlayed(unsigned long titleId, unsigned long contentType, unsigned long copyKey, unsigned long nameKey)
{
    if (titleId == 0)
        return;

    RecentGame games[MAX_RECENTS];
    const int had = LoadRecents(games, MAX_RECENTS);

    RecentGame now;
    memset(&now, 0, sizeof(now));
    now.titleId = titleId;
    now.contentType = contentType;
    now.copyKey = copyKey;
    now.nameKey = nameKey;

    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    now.playedLow = ft.dwLowDateTime;
    now.playedHigh = ft.dwHighDateTime;

    FILE *f = fopen(RECENTS_FILE, "w");
    if (f == NULL)
    {
        // Not worth stopping the game starting over.
        dprintf("[recents] %s wouldn't open to write\n", RECENTS_FILE);
        return;
    }

    WriteRecent(f, now);

    // The rest behind it, this game's old entry dropped, oldest trimmed off
    // the end by the count.
    int written = 1;
    for (int i = 0; i < had && written < MAX_RECENTS; ++i)
    {
        if (SameRecent(games[i], now))
            continue;
        WriteRecent(f, games[i]);
        written++;
    }

    fclose(f);
}

/*
FILE : GamesPlayed.h
PROJECT : Omni360
DESCRIPTION : The games the signed-in profile has played, with what it has
              earned in each - for the profile's page.

The profile keeps a line for every game started on it, on this console or
not: its name, and its achievements and gamerscore earned and to be had. XAM
lists them, the last played first, when asked for the signed-in player
(INVALID_XUID - its real XUID is refused). Original Xbox games are there too,
with nothing to earn. On an offline profile only they say when they were last
played: a 360 game's date is blank (console, 2026-12-31). Homebrew and
anything started with nobody signed in aren't there.
*/

#ifndef GAMES_PLAYED_H
#define GAMES_PLAYED_H

#include <xtl.h>

#define GAMES_PLAYED_MAX 1024

struct GamePlayed
{
    unsigned long titleId;
    unsigned long achievements, earned; // to be had, and had
    unsigned long cred, credEarned;     // gamerscore, the same
    FILETIME last;                      // when it was last played; zero if it isn't said, as a 360 game's often isn't
    char name[96];                      // UTF-8
};

// Reads the list for the profile signed in as user, on a thread of its own.
// What was read last stays until the new one is in, when it's the same
// profile's.
void RequestGamesPlayed(DWORD user);

// Whether the list asked for is still being read, with nothing to show yet.
bool GamesPlayedReading();

// The list, the last played first, into out: how many there are. The
// generation changes with every read, so a caller can keep what it makes of
// them.
int CopyGamesPlayed(GamePlayed *out, int max);
int GamesPlayedGeneration();

#endif

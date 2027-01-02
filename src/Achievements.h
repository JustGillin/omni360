/*
FILE : Achievements.h
PROJECT : Omni360
DESCRIPTION : A game's achievements for the signed-in profile, read from the
              profile on a worker thread - for the game page's Achievements
              section and its list.

The profile holds every game it has played: XAM's achievement enumerator
reads any of them by title ID when asked for the signed-in player
(INVALID_XUID) - the documented XUser call refuses any title but the one
running - and XamReadTile gives each achievement's picture as PNG bytes.
A game the profile hasn't played has nothing to read, and no section.
*/

#ifndef ACHIEVEMENTS_H
#define ACHIEVEMENTS_H

#include <xtl.h>

#define ACH_MAX   200 // the most a game has is well under this
#define ACH_ICONS ACH_MAX // pictures read, in the page's order: the row's first, then the rest for the dialog

struct AchievementInfo
{
    char label[96];   // UTF-8
    char text[320];   // how it's earned - or, locked, what the game says until then
    unsigned long cred;
    unsigned long flags;  // XACHIEVEMENT_DETAILS_*
    FILETIME when;        // when it was earned; zero if it wasn't
    unsigned long imageId;
};

inline bool AchievementIsEarned(const AchievementInfo &a) { return (a.flags & 0x00020000UL) != 0; }
// A secret one: its name and how to earn it stay hidden until it's earned.
inline bool AchievementIsSecret(const AchievementInfo &a) { return (a.flags & 0x00000008UL) == 0; }

enum AchievementsState
{
    ACHIEVEMENTS_NONE,    // nothing asked, or nobody signed in
    ACHIEVEMENTS_LOADING,
    ACHIEVEMENTS_READY,
    ACHIEVEMENTS_PREVIEW, // the profile hasn't played it (or nobody's signed in): only
                          // their pictures, from Xbox Live - no names, nothing earned
    ACHIEVEMENTS_EMPTY    // none to show: not played, and Xbox Live has no pictures
};

// A game the profile hasn't played still shows its pictures: Xbox Live's
// image server numbers them from 1 (sometimes from further on - Deadpool's
// start at 11), so they're found by counting up until they run out, and the
// numbers found are kept in game:\\Store\\<TID>.achids so it's done once.
//
// Reads titleId's for the profile signed in as userIndex, unless it's what's
// already read or being read. Each new title drops the last one's.
//
// pictures: their pictures too, and those of a game not played. Home has only
// the count to show, and says false: it asked for the front game's pictures
// as well, each one a file to find in the Store's folder among thousands, and
// the apps folders read at the same time took 18 s rather than 2 (GTA IV's 65
// in front, 2027-01-02).
void RequestAchievements(unsigned long titleId, DWORD userIndex, bool pictures);

// Where titleId's are. When ready, list is its achievements in the page's
// order - earned ones newest first, then the rest as the game lists them -
// valid until the next RequestAchievements for another title.
AchievementsState AchievementsFor(unsigned long titleId, const AchievementInfo **list, int *count);

// A picture read since the last call, for the row's index-th achievement:
// 64x64-ish ARGB pixels the caller frees with PngFree. False when there's
// none waiting.
bool TakeAchievementIcon(unsigned long titleId, int *index, unsigned long **pixels, unsigned long *w,
                         unsigned long *h);

#endif

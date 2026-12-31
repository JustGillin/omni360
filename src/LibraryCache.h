#ifndef LIBRARY_CACHE_H
#define LIBRARY_CACHE_H

#include "StfsParser.h" // InstalledGame

// ---------------------------------------------------------------------------
// The library as last read, kept for the next start
// ---------------------------------------------------------------------------
//
// Reading the library takes seconds on a hard drive - every directory open is
// about 20ms - so startup shows the list kept from last time, one file read,
// and reads the drive behind it. The file holds each game as the scan found
// it, images included, and how many games each library folder had.
//
// folders names the folders it was read from, one string; a cache read with
// different folders is ignored, as the list would be another library's.

// Saving is in two halves. The file is put together in memory here, on the
// caller's thread, which takes milliseconds; a thread of its own writes it to
// the drive. Written on the UI thread it took 16.5 s once (b876, 2026-12-22)
// while a download was writing 32 MB pieces to the same drive, and the
// screen stood still that long after every install the queue finished - a
// "freeze" that clears up by itself. A save made while one is still being
// written replaces the one waiting; only the newest is written. False if the
// file couldn't be put together.
bool SaveLibraryCache(const char *folders, const InstalledGame *games, int count, const int *folderFound,
                      int folderCount);

// Waits up to ms for a save still being written, before Omni360 leaves (a
// game, a restart, Exit): the next start would show the list from before it.
// A write cut off midway leaves the last whole file, as the new one is
// written beside it and renamed into place.
void FinishLibraryCacheWrite(unsigned long ms);

// The games kept, into games (up to maxGames; their images malloc'd, as a
// scan's are), or -1 if there's no cache, it's for other folders, or it
// doesn't read back whole.
int LoadLibraryCache(const char *folders, InstalledGame *games, int maxGames, int *folderFound, int folderCount);

// The Apps, Homebrew, Emulators and Ports pages' lists, kept the same way in a
// file of their own: Home can have some of theirs in its first row, and
// reading their folders before it could be shown took seconds.
struct KeptShelf
{
    InstalledGame *items; // no images
    int maxItems;
    int *count;
    int *found; // how many each of its folders had
    int foundCount;
};

// Written here, on the caller's thread - the one that read the folders, not
// the UI's - and only when it isn't what the file has already.
bool SaveShelfCache(const char *folders, const KeptShelf *shelves, int shelfCount);
bool LoadShelfCache(const char *folders, KeptShelf *shelves, int shelfCount);

#endif

#ifndef GAME_MARKS_H
#define GAME_MARKS_H

#include <string>
#include <vector>

#include <stddef.h>

// ---------------------------------------------------------------------------
// Favourites, hidden and renamed games, collections
// ---------------------------------------------------------------------------
//
// What the user has said about their own games, kept in game:\GameMarks.txt
// beside the XEX:
//
//   fav    4D5307E6  Halo 3
//   hide   4D5307E6  Halo 3
//   page   FFFF0360  Omni360          (an app hidden from its own page too)
//   name   4D5307E6  Halo 3  Halo 3 (Campaign disc)
//   exe    55530837  Hdd1:\Games\Watch_Dogs  game.xex
//   disc   545408A7  Grand Theft Auto V  Hdd1:\Games\GTAV Disc 2  1A2B3C4D  2
//   pin    00000000  Hdd1:\Homebrew\MyTool\tool.xex  apps
//   lists  00000002  -              (the next collection's ID)
//   list   00000001  Co-op night
//   in     4D5307E6  Halo 3  00000001
//
// Fields are separated by tabs. A game is known by its title ID and the
// name its package gives it, not the title ID alone: one title ID can be two
// games - GTA IV and Episodes from Liberty City share 545407F2 - and marking
// one shouldn't mark the other. Neither changes when a game is reinstalled
// or the library is rescanned, so the marks outlive both.
//
// A rename changes what Omni360 shows, nothing more: the package and its
// folder keep their name, and the Store, DLC and title updates still go by
// the original - except where two games have one title ID, when the new name
// can say which this is (StoreGameForInstalled, main.cpp).

// Reads the file. Once at startup; the rest keeps it in memory and writes
// it back on each change.
void LoadGameMarks();

bool IsFavourite(unsigned long titleId, const char *name);
// False if the file couldn't be written - the change still holds until
// Omni360 closes.
bool SetFavourite(unsigned long titleId, const char *name, bool favourite);
int FavouriteCount();

// A hidden game stays installed, but the library's lists leave it out - All
// and each kind on Games, Favourites, Home's carousels - and Games lists it
// under a Hidden filter of its own instead (issue #73).
bool IsHidden(unsigned long titleId, const char *name);
bool SetHidden(unsigned long titleId, const char *name, bool hidden);

// An app, homebrew, emulator or port is hidden from Home alone, staying on
// its own page, or from both, when its page lists it under a Hidden filter as
// Games does (issue #210). IsHidden is true of either, and is all Home asks.
enum AppHidden
{
    APP_HIDDEN_NOWHERE,
    APP_HIDDEN_FROM_HOME,
    APP_HIDDEN_EVERYWHERE,
    APP_HIDDEN_COUNT
};
AppHidden AppHiddenFrom(unsigned long titleId, const char *name);
bool SetAppHidden(unsigned long titleId, const char *name, AppHidden from);

// The name the user gave the game, or NULL for none.
const char *RenamedTo(unsigned long titleId, const char *name);
// newName NULL or empty goes back to the original.
bool SetRename(unsigned long titleId, const char *name, const char *newName);

// The file a folder game starts from, picked in its options' Start from file
// (issue #70) - "game.xex", in the game's folder - or NULL for the usual
// default.xex. Known by its folder, so two copies of one game can differ.
const char *LaunchFileFor(unsigned long titleId, const char *folder);
// file NULL or empty goes back to the usual.
bool SetLaunchFile(unsigned long titleId, const char *folder, const char *file);

// The disc A starts for a multi-disc game without asking, picked with X on
// Choose a disc. Known by title ID and the name without the disc part, so
// GTA IV and Episodes from Liberty City each have their own. path is the
// disc's folder or package; discNumber, or mediaId for a disc without one,
// finds it again after Y → Move to default moves the files.
struct PreferredDisc
{
    char path[512];
    unsigned long mediaId;
    unsigned char discNumber;
};
bool PreferredDiscFor(unsigned long titleId, const char *baseName, PreferredDisc *out);
// path NULL or empty clears the mark.
bool SetPreferredDisc(unsigned long titleId, const char *baseName, const char *path, unsigned long mediaId,
                      unsigned char discNumber);

// An app whose "It may not get online" question was answered with Start it
// - asked once, as plenty of homebrew never goes online. Known by its path.
bool SocketsAsked(unsigned long titleId, const char *path);
bool SetSocketsAsked(unsigned long titleId, const char *path);

// Collections: lists of games you name yourself, as many as you like (up to
// COLLECTIONS_MAX), each a choice in a carousel's Show (issue #107). Known
// by an ID that never changes, so renaming one keeps every carousel showing
// it; in the order they were made. A game is in one by its title ID and
// package name, as a favourite is.
#define COLLECTIONS_MAX     32
#define COLLECTION_NAME_MAX 40 // bytes of UTF-8

int CollectionCount();
unsigned long CollectionIdAt(int index); // 0 past the end
const char *CollectionName(unsigned long id); // NULL if there's none by that ID
int CollectionSize(unsigned long id);
// Its ID, or 0 if the name is empty, there are COLLECTIONS_MAX already, or
// the file couldn't be written.
unsigned long AddCollection(const char *name);
bool RenameCollection(unsigned long id, const char *name);
bool DeleteCollection(unsigned long id); // and every game's place in it
bool InCollection(unsigned long id, unsigned long titleId, const char *name);
bool SetInCollection(unsigned long id, unsigned long titleId, const char *name, bool in);

// Executables (.xex / .xbe) pinned straight from Files into Games, Apps,
// Homebrew, Emulators or Ports, without adding their folder to Settings.
// Known by full executable path (case-insensitive), so pins survive rescans.
enum PinTarget
{
    PIN_NONE = -1,
    PIN_GAMES = 0,
    PIN_APPS,
    PIN_HOMEBREW,
    PIN_EMULATORS,
    PIN_PORTS,
    PIN_TARGET_COUNT
};
#define PINNED_PATH_MAX 255 // a longer path can't be pinned
PinTarget PinnedTargetFor(const char *exePath);
// target PIN_NONE removes the pin; another target moves it there.
bool SetPinnedExecutable(const char *exePath, PinTarget target);
// A page's, copied out: the reads of the drives ask on threads of their own.
// Everything else here is the UI thread's.
void PinnedExecutables(PinTarget target, std::vector<std::string> &out);
// Files moved or renamed from, a file or a folder, to to - or deleted it,
// with to NULL: the pins on it or in it go with it. Whether any changed.
bool MovePinnedExecutables(const char *from, const char *to);

#endif

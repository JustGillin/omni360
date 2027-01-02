#ifndef FOLDER_GAMES_H
#define FOLDER_GAMES_H

#include "StfsParser.h" // InstalledGame

#include <stddef.h>

// ---------------------------------------------------------------------------
// Games kept as extracted disc folders
// ---------------------------------------------------------------------------
//
// The way Aurora, FreeStyle Dash and XeXMenu users often keep games: a folder
// holding a disc's files, default.xex at its top - or an Original Xbox
// game's default.xbe - rather than a Games on Demand package. Found by
// looking for those files a few folders down from a library folder, e.g.
//
//   Hdd1:\Games\Halo 3\default.xex
//   Hdd1:\Games\Shooters\Gears of War\default.xex
//   Usb0:\Games\Mass Effect 2\Disc1\default.xex, ...\Disc2\default.xex
//
// A game's title ID is read from its executable's header, which is plain on
// a retail game, so no keys are needed. A game in disc folders - Disc1,
// "Disc 2", DVD1 - is one game, its folder the one they're in. Its DLC and
// title updates are in the Content folder like any game's.

// Walks root and the folders under it, maxDepth deep, for games,
// into outGames (caller-allocated, up to maxGames). Each is marked folder,
// its packagePath the game's folder and its name the folder's - or an
// Original Xbox game's own, from default.xbe. A game's own folders aren't
// looked in, nor a Content folder's title folders.
// maxDepth is how many folders down from root a game can be: 0 is root
// itself, 1 a folder in it, and so on. Settings' Scan depth, a path's own.
#define FOLDER_GAME_DEPTH 3      // a path's, until it's set
#define FOLDER_GAME_DEPTH_MAX 6
int EnumerateFolderGames(const char *root, InstalledGame *outGames, int maxGames, int maxDepth,
                         void printFunction(const char *_format, ...));

// A folder game's own folder, from its packagePath: the folder above it
// when that's a disc folder (Disc1, "Disc 2", DVD1), which is where a
// multi-disc game's discs all are; else the path itself.
void FolderGameTopFolder(const char *packagePath, char *out, size_t outSize);

// A folder game's executable, into out: default.xex, default.xbe, else the
// .xex named in the folder's FOLDER_GAME_XEX_NOTE, a .xex named after the
// folder, the only .xex there - a port's SM64.xex (issue #124) - or the
// largest of several, a dev build's (#146). False, and out empty, when
// there's none.
bool FolderGameExecutable(const char *dir, char *out, size_t outSize);

// Written by a Store install for a port whose featured.json entry names its
// "xex", holding that file's name: the one to start when the folder has
// several (Deus Ex's DXLauncher.xex and DXEngine.xex, Ibara's four).
#define FOLDER_GAME_XEX_NOTE "Omni360-xex.txt"
// Writes the note in dir, or with xex empty takes it away.
void NoteFolderGameExecutable(const char *dir, const char *xex);

// Apps and homebrew, for the Apps and Homebrew pages: the same walk, but a
// folder is one when it holds default.xex or default.xbe at its top - or,
// without those, the one FOLDER_GAME_XEX_NOTE names or exactly one other
// .xex, as Aurora's Aurora.xex. Each is
// marked folder, its packagePath the executable - LaunchApp starts it - and
// its name the folder's, or an Original Xbox one's own. One whose header
// can't be read is still listed, with title ID 0.
int EnumerateFolderApps(const char *root, InstalledGame *outApps, int maxApps, int maxDepth,
                        void printFunction(const char *_format, ...));

// True if path ends with .xex or .xbe (case-insensitive).
bool IsExecutablePath(const char *path);

// Reads a single .xex or .xbe pinned from Files into out. packagePath is
// the executable path itself. For Games (asGame == true), contentType is
// filled from the header or file magic so it files under Xbox 360 or
// Original Xbox. Returns false if the file isn't there (unplugged drive).
bool ReadPinnedExecutable(const char *exe, bool asGame, InstalledGame *out);

// Deletes a folder game's folder and everything in it - once it's checked the
// folder still holds that game. The number of files removed; 0 if it wasn't
// removed.
int RemoveFolderGame(const InstalledGame &game);

// Takes away a folder an install made and couldn't finish, and what it had
// put there. Only for one that wasn't there before it: nothing's checked.
void RemoveUnfinishedFolder(const char *path);

#endif

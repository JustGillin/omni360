#ifndef STFS_PARSER_H
#define STFS_PARSER_H

#include "MultiDisc.h"

// Reads the metadata (Title ID, display name, embedded icon) directly out of
// an installed Xbox 360 content package (STFS format: "CON "/"LIVE"/"PIRS"),
// and enumerates installed titles from the console's own Content folder. This
// is entirely local/offline - no network, no dependency on Aurora - since the
// console already has this information on disk for every installed title.
//
// Header field offsets are from the Free60 wiki's STFS page. Metadata
// Version 1 and 2 both work - the fields this file actually reads (Content
// Type, Title ID, Display Name) sit before where the two layouts diverge, so
// only the max embedded-thumbnail size differs between them (handled
// internally). Confirmed against real Games-on-Demand packages this session,
// which - despite the "Version 2 = TV/series content" framing in some docs -
// use v2 metadata too. Display Name's on-disk encoding is ambiguous between
// sources (the wiki says UTF-8, established tooling historically treats it
// as UTF-16BE) - StfsReadTitleInfo detects which one it actually is per-file
// rather than assuming.

struct StfsTitleInfo
{
    unsigned long titleId;      // 8-hex-digit title ID, e.g. 0x415607FF - matches the Content\...\{TitleID} folder name
    unsigned long contentType;  // e.g. 0x00000002 = Marketplace Content (DLC), 0x00007000 = Game on Demand, etc.
    char displayName[256];      // UTF-8, decoded from whichever encoding the package actually used

    // From the header's execution info (0x354): which release and which disc.
    // 0 where the header leaves them out.
    unsigned long mediaId;
    unsigned char discNumber;   // 1-based
    unsigned char discCount;    // discs in its set

    unsigned char *titleThumbnail;   // malloc'd PNG bytes (the box art icon) - NULL if the package has none. Caller must free().
    unsigned long titleThumbnailSize;

    // The package's OTHER embedded image. STFS carries two: the Title
    // Thumbnail above (artwork for the game as a whole) and this one, the
    // Thumbnail Image, which is artwork for this specific piece of content.
    // For an installed game package the two are usually similar or identical,
    // so this exists mainly as a second chance: GOD conversion tools very
    // often leave the Title Thumbnail zeroed or garbage while this one
    // survives, and it costs nothing to read - it already sits inside the
    // same header block StfsReadTitleInfo reads.
    unsigned char *contentThumbnail;
    unsigned long contentThumbnailSize;
};

// Reads just the metadata (not the actual file contents) from one content
// package at packagePath. Returns false if packagePath isn't a recognized
// STFS package or uses the (unsupported here) Version 2 metadata layout.
bool StfsReadTitleInfo(const char *packagePath, StfsTitleInfo *outInfo);

// The same, from a package's first bytes already in memory (up to 0x971A of
// them): a DLC's, unpacked just that far out of its RAR, say.
bool StfsParseTitleInfo(const unsigned char *header, unsigned long length, StfsTitleInfo *outInfo);

// Frees outInfo->titleThumbnail if set.
void StfsFreeTitleInfo(StfsTitleInfo *info);

// One more disc of a multi-disc game: where it is, as packagePath and folder
// say for the game's own (first) disc.
struct InstalledDisc
{
    unsigned char number; // 1-based
    bool folder;
    unsigned long mediaId;
    unsigned char hint; // DISC_HINT_* from the name, 0 if none
    char path[512];
};

struct InstalledGame
{
    unsigned long titleId;
    unsigned long contentType;
    char displayName[256];
    char packagePath[512]; // the package this info was read from - or a folder game's folder (its disc's, for a disc folder)
    bool folder;           // an extracted game's folder (FolderGames.h), not a package
    bool pinned;           // one executable added from Files (GameMarks.h): folder too, packagePath the file itself

    // Which release and disc packagePath is, from its header; 0 where it
    // doesn't say. An Original Xbox game's media ID is always 0.
    unsigned long mediaId;
    unsigned char discNumber;
    unsigned char discCount; // discs in its set, per the header
    unsigned char discHint;  // Play / Install / Content from the name, else 0

    // A multi-disc game is one entry: packagePath its lowest disc found, the
    // rest here, by number. malloc'd, NULL for none. The scan lists each disc
    // as an entry of its own; the library folds them together while Group
    // multi-disc games is on (RebuildLibraryView, main.cpp).
    InstalledDisc *otherDiscs;
    int otherDiscCount;

    // The package's two embedded images, kept from the scan so drawing the
    // library doesn't read every header a second time. malloc'd PNG bytes,
    // NULL where the package has none; FreeInstalledGames frees them.
    unsigned char *titleThumbnail;
    unsigned long titleThumbnailSize;
    unsigned char *contentThumbnail;
    unsigned long contentThumbnailSize;

    // When it went on its drive, a FILETIME: its package's, its folder's, or
    // an app's executable's. Read by the scan, on its thread: asking for a
    // thousand of them where they're sorted held the screen up for seconds.
    // 0: not known (a library kept by an Omni360 that didn't keep it).
    unsigned long long addedAt;

    // The key its cover is drawn by, when it isn't its title ID: one that
    // shares its title ID with another entry (Episodes from Liberty City
    // with GTA IV, a second disc of another release) and was given a cover
    // of its own (CoverArt.h's EntryCoverKey). 0: by titleId. Set by the
    // library, not the scan (main.cpp's RequestLibraryCovers).
    unsigned long coverKey;

    // The key its wallpaper and logo are drawn and kept by, when it isn't
    // its title ID: its EntryCoverKey for one without a title ID, or one that
    // shares its title ID with another (#77) - whose own art falls back to
    // the title's (StoreArt.h's SetArtFallback). 0: by titleId. Set with
    // coverKey.
    unsigned long artKey;
};

// When a file or folder was made, or failing that last written to, as
// InstalledGame.addedAt; 0 if it can't be read.
unsigned long long FileAddedAt(const char *path);

// The key a library game's cover is drawn by.
inline unsigned long GameCoverKey(const InstalledGame &game)
{
    return game.coverKey != 0 ? game.coverKey : game.titleId;
}

// The key its wallpaper and logo are drawn and saved by: its title ID, or
// its own entry key (artKey) - for a game without a title ID (homebrew,
// ports) or one sharing its title ID with another (#77) - so neither shares
// another's art.
inline unsigned long GameArtKey(const InstalledGame &game)
{
    return game.artKey != 0 ? game.artKey : game.titleId;
}

// The game as grouping sees it. It points into game, so it's good only as
// long as game is.
inline MultiDiscEntry DiscEntryOf(const InstalledGame &game)
{
    MultiDiscEntry entry;
    entry.titleId = game.titleId;
    entry.contentType = game.contentType;
    entry.discNumber = game.discNumber;
    entry.discCount = game.discCount;
    entry.discHint = game.discHint;
    entry.alone = false;
    entry.displayName = game.displayName;
    entry.path = game.packagePath;
    return entry;
}

// Which disc it is, from its name or folder, where the header doesn't say.
// The scans call it for each game they find.
inline void NoteDiscFromName(InstalledGame &game)
{
    MultiDiscEntry entry = DiscEntryOf(game);
    ApplyDiscNameFallback(&entry);
    game.discNumber = entry.discNumber;
    game.discHint = entry.discHint;
}

// Frees the images and disc lists held by games[0..count). Call before
// scanning into the same array again.
void FreeInstalledGames(InstalledGame *games, int count);

// Content types worth listing as "games" in the picker - deliberately
// excludes Profile/Theme/GamerPicture/SavedGame/Cache/etc, which also live
// under the Content folder but aren't titles someone would pick DLC for.
bool IsGameContentType(unsigned long contentType);

// Indie games are content of one title, the Indie Games marketplace's, as
// Marketplace Content - 584E07D2\00000002\<content ID>, every one of them.
// The scan lists each package there as a game; IsIndieGame tells them apart.
#define INDIE_GAMES_TITLE_ID     0x584E07D2UL
#define INDIE_GAMES_CONTENT_TYPE 0x00000002UL
bool IsIndieGame(unsigned long titleId, unsigned long contentType);

// Walks contentBasePath (e.g. "Hdd1:\Content\0000000000000000") for
// TitleID\ContentType\* entries, opens every package in a game content-type
// folder, and fills outGames (caller-allocated, up to maxGames). A title's
// packages are each an entry - a multi-disc game's discs, or two games that
// share a title ID (GTA IV and Episodes from Liberty City) - for the caller
// to fold together or keep apart.
//
// Only content-type folders whose name is a game content type are opened -
// DLC, title updates, avatar items and the rest are passed over by name,
// without reading a byte of them. The dashboard always installs a package
// into the folder named for its type, so this finds the same games as
// opening everything did, at a fraction of the reads. Known gap:
// Games-on-Demand-style split packages (a folder of numbered parts instead
// of one file) aren't handled yet - such titles are silently skipped rather
// than mis-parsed; worth revisiting once tested against a real console
// library, since how common that layout is on a JTAG/RGH+Aurora setup wasn't
// verified this session.
int EnumerateInstalledGames(const char *contentBasePath, InstalledGame *outGames, int maxGames,
                            void printFunction(const char *_format, ...));

#endif

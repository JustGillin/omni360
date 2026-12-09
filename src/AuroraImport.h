#ifndef AURORA_IMPORT_H
#define AURORA_IMPORT_H

// ---------------------------------------------------------------------------
// What Aurora knows, read from its own files (issue #68)
// ---------------------------------------------------------------------------
//
// Aurora (the dashboard) keeps its library in two SQLite files under its
// folder, Data\Databases\:
//
//   content.db   ContentItems - a row per game it found: Id, Directory (from
//                the drive's root), Executable, TitleId, TitleName, ...,
//                ContentType, ScanPathId. DvdCache - the same for discs it
//                has seen. MountedDevices - DeviceId to "Hdd1:" and so on.
//   settings.db  ScanPaths (Path, DeviceId, Depth, ScriptData: "Emulators",
//                "Homebrew" or "" for games), UserFavorites (ContentId,
//                ProfileId), UserRecentGames (DateTime as a FILETIME,
//                ContentId, ProfileId).
//
// Each game's art is in Data\GameData\<TitleID>_<Id>\ (both %08X) - the
// cover in GC<TitleID>.asset, read by AuroraAsset.h. An indie game is
// TitleId 584E07D2 with its package's file name as the Executable.
//
// Read only: nothing here writes to Aurora's folder. FSD keeps a different
// database and isn't read.

#define AURORA_MAX_GAMES 2048
#define AURORA_MAX_PATHS 32

struct AuroraGame
{
    long long id;           // ContentItems.Id (or DvdCache's)
    unsigned long titleId;
    unsigned long contentType;
    char path[300];         // its folder: "Hdd1:\Content\...", empty if its drive isn't known
    char executable[96];
    char name[128];
    bool favourite;         // for any profile
    unsigned long long played; // the latest UserRecentGames time, 0 if never
};

enum AuroraPathKind
{
    AURORA_PATH_GAMES,
    AURORA_PATH_HOMEBREW,
    AURORA_PATH_EMULATORS
};

struct AuroraScanPath
{
    char path[300]; // "Hdd1:\Games"
    int depth;
    AuroraPathKind kind;
};

struct AuroraData
{
    char root[260];      // Aurora's folder, "Hdd1:\Aurora"
    AuroraGame *games;   // malloc'd
    int count;
    AuroraScanPath paths[AURORA_MAX_PATHS];
    int pathCount;
};

// Where Aurora is: a folder holding Data\Databases\content.db, looked for in
// <drive>\Aurora, <drive>\Apps\Aurora, then one level down in <drive>\Apps
// and <drive>\ on each drive. False if none.
bool FindAurora(char *root, int rootSize);

// Reads its games, favourites, recents and folders. False if content.db
// can't be read; settings.db missing only leaves those out.
bool ReadAurora(const char *root, AuroraData *out);
void FreeAurora(AuroraData *data);

// The game's cover insert as ARGB (malloc'd), or NULL if Aurora has none.
unsigned long *ReadAuroraCover(const AuroraData &data, const AuroraGame &game, int *w, int *h);

#endif

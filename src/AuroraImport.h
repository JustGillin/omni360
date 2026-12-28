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
// cover in GC<TitleID>.asset and the background in BK<TitleID>.asset, read by
// AuroraAsset.h. The pictures someone gave Aurora itself for a wallpaper are
// in User\Backgrounds, as they are. An indie game is
// TitleId 584E07D2 with its package's file name as the Executable.
//
// Title updates, once Aurora has scanned for them (Settings → Content →
// Title Updates → Scan Now; it doesn't on its own by default):
//
//   content.db   TitleUpdates - a row per update found: FileName,
//                LiveDeviceId and LivePath (where the console loads it:
//                "\Cache\" or "\Content\0000000000000000\<TitleID>\000B0000\"),
//                TitleId, Hash (the package's content ID at 0x32C, as
//                TitleUpdates.h reads it) and BackupPath - Aurora's own copy,
//                "Game:\Data\TitleUpdates\<DeviceId>\<TitleID>\<Hash>\<FileName>",
//                Game: being Aurora's folder. The scan copies every update.
//   settings.db  ActiveTitleUpdates - TitleUpdateId, a row per one turned on.
//
// Starting a game from Aurora makes its updates match: one that's on is
// copied back from BackupPath, one that's off is deleted where the console
// loads it (tested on hardware 2026-12-10). Turning one on or off in Aurora
// moves nothing until then.
//
// Read only: nothing here writes to Aurora's folder. FSD keeps a different
// database and isn't read.

#define AURORA_MAX_GAMES 4096 // as many as the library lists (MAX_INSTALLED_GAMES)
#define AURORA_MAX_PATHS 32
#define AURORA_MAX_UPDATES 128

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
    AURORA_PATH_EMULATORS,
    AURORA_PATH_APPS // Aurora's "Applications"
};

struct AuroraScanPath
{
    char path[300]; // "Hdd1:\Games"
    int depth;
    AuroraPathKind kind;
};

// A title update turned on in Aurora.
struct AuroraTitleUpdate
{
    unsigned long titleId;
    char contentId[41];   // Hash: the package's content ID, in hex
    char livePath[300];   // where the console loads it, "Hdd1:\Cache\TU_..."; empty if its drive isn't known
    char backupPath[300]; // Aurora's copy, "Usb0:\Apps\Aurora\Data\TitleUpdates\..."
    char name[96];        // DisplayName
};

struct AuroraData
{
    char root[260];      // Aurora's folder, "Hdd1:\Aurora"
    AuroraGame *games;   // malloc'd
    int count;
    AuroraTitleUpdate *updates; // malloc'd: those turned on
    int updateCount;
    AuroraScanPath paths[AURORA_MAX_PATHS];
    int pathCount;
};

// Where Aurora is: a folder holding Data\Databases\content.db, looked for in
// <drive>\Aurora, <drive>\Apps\Aurora, then one level down in <drive>\Apps
// and <drive>\ on each drive. False if none.
bool FindAurora(char *root, int rootSize);

// Reads its games, favourites, recents, folders and the title updates turned
// on. False if content.db can't be read; settings.db missing only leaves
// those out.
bool ReadAurora(const char *root, AuroraData *out);
void FreeAurora(AuroraData *data);

// The game's cover insert as ARGB (malloc'd), or NULL if Aurora has none.
unsigned long *ReadAuroraCover(const AuroraData &data, const AuroraGame &game, int *w, int *h);

// Whether Aurora has a cover for it - its asset file has a picture in the
// cover slot - reading only the file's header: for first setup's Import
// step, before anything's brought over.
bool AuroraHasCover(const AuroraData &data, const AuroraGame &game);

// The same for the background Aurora shows behind the game.
unsigned long *ReadAuroraBackground(const AuroraData &data, const AuroraGame &game, int *w, int *h);
bool AuroraHasBackground(const AuroraData &data, const AuroraGame &game);

#endif

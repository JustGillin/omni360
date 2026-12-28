#ifndef GAME_INSTALLER_H
#define GAME_INSTALLER_H

#include <xtl.h> // DWORD
#include "DownloadQueue.h" // QueueJobSnapshot - a game install is a row on the Queue page too

// ---------------------------------------------------------------------------
// Installing a game from archive.org as Games on Demand
// ---------------------------------------------------------------------------
//
// The Redump games are zips holding one deflate-compressed disc image. archive.org
// will only hand out the image from its start, and the GoD converter reads the
// disc's file system out of order, so a game is installed in two halves:
//
//   1. The zip is downloaded into a staging folder on the games drive, in
//      32MB pieces, two at a time - one connection runs at about 2.7 MB/s,
//      two at about 5, and more don't add anything. As the pieces land in
//      order, the image is decompressed once to index it (InflateSource.h)
//      and to check its CRC.
//   2. The converter reads the image out of the downloaded zip through that
//      index, and writes the game where the dashboard and Aurora find it.
//
// The staging folder is removed once the game is installed, and when the user
// stops a job or what came down turns out to be no good. It is kept when the
// app closes part way through, when archive.org gives up and when the drive
// fills: choosing that game again then carries on from the pieces already
// there rather than fetching 7-9GB a second time. Space needed is the zip and
// the installed game; the image itself is never written out.
//
// What is kept is tied to the file it came from by a note beside the pieces,
// so a file replaced on archive.org since can't be stitched onto an old
// download. A compressed RAR is the exception: its pieces are consumed as it
// unpacks, and the unpacking has no restart point, so those start over.
//
// One game at a time, on a worker of its own, so a game doesn't hold up DLC
// and title updates or a disc install. Jobs are reported in the download
// queue's terms, for the Queue page.

#define GAME_JOB_ID_BASE 2000000
#define MAX_GAME_JOBS 8

inline bool IsGameJobId(int id) { return id >= GAME_JOB_ID_BASE; }

struct GameRequest
{
    char item[96];      // the archive.org item, e.g. "microsoft_xbox360_b_part2"
    char zipName[256];  // the file in it, e.g. "Blitz - The League (USA).zip"
    unsigned long long zipSize;
    char name[128];     // what the dashboard shows, UTF-8
    unsigned long titleId; // for the Queue's box art; 0 if not known yet
    // Another version of the game, removed once this one has installed - a
    // line each, as GameZipInstalledPath gives them: a GOD package's header
    // or a folder game's folder. Empty for none. A path the install itself
    // wrote is never removed.
    char replaces[1024];
    // The games folder this one installs to, when it was picked for it (Ask
    // each time, issue #50). Empty for the installer's own - the games path.
    // A folder install goes to that drive's Games folder, as ever.
    char installTo[256];
};

// gamesPath is where games install. Also clears out staging folders no
// download can pick up again - the ones from before downloads were kept, and
// any whose note is missing.
bool StartGameInstaller(const char *gamesPath);
bool StopGameInstaller(DWORD timeoutMs);
void SetGameInstallerGamesPath(const char *gamesPath);

enum GameEnqueueResult
{
    GAME_QUEUED,
    GAME_ALREADY_QUEUED,
    GAME_QUEUE_FULL,
    GAME_INSTALLER_UNAVAILABLE
};

// authHeader is copied into the job.
GameEnqueueResult EnqueueGameInstall(const GameRequest &request, const char *authHeader);

// Queues again whatever install was still to do when the app last closed -
// see QueueState.h. Its download is still on the drive, so it carries on
// rather than starting over. Call it once, after StartGameInstaller.
void RestoreGameInstalls(const char *authHeader);

// Once the PC helper is running and paired, asks it for the games queued on
// its "Download games on this PC" page and queues each one not already
// installed, as a normal Store install. Polls on a thread of its own so a
// game queued or finished on the PC while the console is on is picked up too.
// authHeader is the archive.org Authorization value for jobs (may be empty:
// the helper has its own keys and serves the file from the PC's cache).
//
// The page lists Arcade and indie games too, which aren't disc images: arcade,
// if given, queues one as the Store's Install does (main.cpp knows how) and
// sets *handled; left false, the entry goes to the disc installer.
typedef GameEnqueueResult (*PcQueueArcadeFn)(const char *item, const char *file, const char *authHeader,
                                              bool *handled);
void StartPcQueueSync(const char *authHeader, PcQueueArcadeFn arcade = NULL);

// The active job first, then waiting ones in order, then finished, newest first.
// A game job's snapshot has the zip's name as its title.
int SnapshotGameJobs(QueueJobSnapshot *out, int maxJobs);

// Whether this zip has been installed from, and the game it made is still
// there. Every install is noted in game:\Store\Installed.txt with the title
// and media ID read from its disc; a note is believed while that disc's
// package is in the games folder. Cheap - the notes are read once, at start.
bool IsGameZipInstalled(const char *zipName);

// The same, with the title and media ID of the package it made - where it is,
// for uninstalling: <games folder>\TITLEID\00007000\MEDIAID - or for an
// Original Xbox game, ...\00005000\TITLEID, its media ID being its title ID.
bool GameZipInstalledAs(const char *zipName, unsigned long *outTitleId, unsigned long *outMediaId);

// What an installed zip made, as a path: its package's header, or for one
// installed as a folder game, its folder. For GameRequest.replaces.
bool GameZipInstalledPath(const char *zipName, char *out, size_t outSize);

// Drops the notes whose games are no longer on the drive - after Storage or
// Manage removes something, so the Store stops calling it installed.
void RecheckInstalledZips();

// Where a folder game installs: a RAR of a game's files (the ZTM sets)
// rather than its disc is unpacked to <this>\<game's name>, on the drive the
// games folder is on. main.cpp makes sure the library scans it.
#define FOLDER_GAMES_FOLDER "Games"
void FolderGamesRoot(const char *gamesPath, char *out, size_t outSize);

// How a disc image installs: as a Games on Demand package (the default), or
// its files copied out to a folder game, launched from default.xex. Original
// Xbox discs are always GOD - the 360 runs them no other way - and the XBLA
// compilation discs are always a folder game, as their GOD packages crash
// (issue #11). Set from Settings; takes effect from the next install.
void SetGameInstallAsFolder(bool asFolder);

// Where an install disc's or DLC disc's packages go: the add-ons drive's
// Content\0000000000000000 (Settings > Where new things go). Until it's set,
// the games folder.
void SetGameInstallerContentPath(const char *contentBasePath);

// What starts a folder game of this title in place of default.xex - "game.xex"
// for Watch_Dogs, whose install disc is merged into its play disc's folder -
// or NULL for default.xex.
const char *FolderGameLaunchName(unsigned long titleId);

// Whether this title ID is one of the XBLA compilation discs.
bool IsCompilationDisc(unsigned long titleId);

// Whether a disc of this title - from the Store or the drive - installs as a
// folder game, by the rules above.
struct GodTitleInfo;
bool InstallDiscAsFolderGame(const GodTitleInfo &title);

// Where a disc install's files are copied before they become a folder game:
// in the staging folder on the games drive, so moving them is a rename. A
// leftover one is cleared out at the next start.
void DiscExtractDir(const char *gamesPath, char *out, size_t outSize);

// For a compilation disc's copied-out files: moves every Arcade game package
// on it (content type 000D0000; its demos and videos are left) to
// <gamesPath>\<TitleID>\<ContentType>\,
// so each is a game of its own, as the disc's menu can't launch them from the
// hard drive (issue #11). A package already installed is left as it is.
// Returns how many are now in place, those included, or -1 if one couldn't
// be moved. 0 means the disc held none - install it as a folder game then.
int InstallCompilationPackages(const char *extractedDir, const char *gamesPath);

// For a content disc's copied-out content folder (GodIsContentDisc): every
// package in it moved to the add-ons drive's Content folder, under the title
// ID and content type its header says - fallbackTitleId and 00000002 where the
// header names neither. Returns how many are in place, or -1 if one couldn't
// be moved; firstPath (may be NULL) gets the first.
int InstallContentDiscPackages(const char *extractedDir, const char *gamesPath, unsigned long fallbackTitleId,
                               char *firstPath, size_t firstPathSize);

// For a play disc's copied-out content folder: only the packages for its own
// game (titleId), moved as InstallContentDiscPackages moves them. Some games
// install these from the disc themselves - Need for Speed: Rivals' HD
// content (#158) - which a Games on Demand install has no disc for. Returns
// how many are in place, or -1 if one couldn't be moved.
int InstallPlayDiscPackages(const char *extractedDir, const char *gamesPath, unsigned long titleId);

// Removes a folder and everything in it.
void RemoveFolderTree(const char *dir);

// Moves fromDir to <drive>:\Games\<name>, beside any folder of that name
// rather than over it. outTarget gets where it went.
bool MoveIntoFolderGames(const char *gamesPath, const char *name, const char *fromDir,
                         char *outTarget, size_t outTargetSize);

// The same for one disc of a multi-disc game (discCount > 1, from its
// default.xex): to <drive>:\Games\<name>\Disc<N>, where autoswap and the
// library find the other discs. A single disc goes as MoveIntoFolderGames.
bool MoveDiscIntoFolderGames(const char *gamesPath, const char *name, int discNumber, int discCount,
                             const char *fromDir, char *outTarget, size_t outTargetSize);

// After an uninstall: the zip's note is dropped, here and in Installed.txt.
void ForgetInstalledZip(const char *zipName);
int PendingGameJobCount();

// The same, without the paused ones: installs that will finish if left
// alone. What night mode waits on - see NightMode.h.
int RunnableGameJobCount();
void CancelGameJob(int id);

// Sets an install aside without giving it up: the download stops like a
// cancel, but its pieces are kept and the job stays in the queue, paused
// across a restart too. Resuming puts it back to waiting, and it carries on
// from the pieces rather than starting over.
void PauseGameJob(int id);
void ResumeGameJob(int id);
void RemoveGameJob(int id);
bool TakeFinishedGameJob(QueueJobSnapshot *out);

#endif

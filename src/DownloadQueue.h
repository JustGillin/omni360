#ifndef DOWNLOAD_QUEUE_H
#define DOWNLOAD_QUEUE_H

#include <xtl.h> // DWORD
#include "ArchiveOrgDLC.h"
#include "Featured.h" // PortGameFile

// ---------------------------------------------------------------------------
// The download queue: DLC packs and title updates, installed one at a time on
// a worker thread while the UI carries on
// ---------------------------------------------------------------------------
//
// Choosing a pack or an update in a picker adds a job here and returns at
// once. A single worker thread takes the jobs in the order they were added -
// one at a time, since two at once would only split the same connection - and
// the UI reads their progress through SnapshotDownloadQueue every frame.
//
// The worker never draws, never reads the controller and never shows a
// message: everything it has to say goes into its job, for the Queue page to
// show and for main.cpp to raise as a popup. That keeps D3D and XInput on the
// UI thread, where they have to stay.
//
// It is also the only thread that calls ListDlcMembers, DownloadDlcMember and
// DownloadTitleUpdate - see the threading note on ArchiveOrgDiskFull in
// ArchiveOrgDLC.h, which depends on that.

#define MAX_QUEUE_JOBS 32

enum QueueJobKind
{
    QUEUE_JOB_DLC_PACK,
    QUEUE_JOB_TITLE_UPDATE,
    QUEUE_JOB_DISC_INSTALL, // not this queue's: DiscWorker's, in the same terms so the Queue page lists both
    QUEUE_JOB_GAME_INSTALL, // likewise GameInstaller's
    QUEUE_JOB_HOMEBREW,       // an app, homebrew game or emulator from the ConsoleMods repo
    QUEUE_JOB_FILE,           // FileJobs.h's: a copy, move or delete from the file manager
    QUEUE_JOB_LOCAL_TRANSFER  // a game prepared on the PC helper's local page
};

enum QueueJobState
{
    QUEUE_WAITING,
    QUEUE_ACTIVE,
    QUEUE_FINISHED, // see outcome for how
    QUEUE_PAUSED    // set aside by the user; waits for the word to carry on
};

enum QueueOutcome
{
    QUEUE_OUTCOME_NONE,              // not finished yet
    QUEUE_OUTCOME_INSTALLED,
    QUEUE_OUTCOME_ALREADY_INSTALLED, // every file was already on the console
    QUEUE_OUTCOME_PARTIAL,           // some files of a pack failed
    QUEUE_OUTCOME_FAILED,
    QUEUE_OUTCOME_KEYS_REJECTED,     // archive.org refused the keys - fixed in Settings
    QUEUE_OUTCOME_NO_SPACE,
    QUEUE_OUTCOME_CANCELLED
};

// One job, copied out under the queue's lock - safe to read at leisure.
struct QueueJobSnapshot
{
    int id;
    QueueJobKind kind;
    QueueJobState state;
    QueueOutcome outcome;

    unsigned long titleId;
    char gameName[128];
    char title[256]; // the pack's or update's filename

    // While active: what it's doing ("Reading the file list", "File 3 of
    // 12", "Downloading"), and the live numbers for the file in hand.
    char phase[64];
    unsigned long long bytesDone;
    unsigned long long bytesTotal;    // 0 when unknown
    unsigned long long bytesPerSec;   // both evened out (TransferMeter.h), and 0 when unknown
    unsigned long long secondsLeft;
    float fraction;                   // the whole job, 0..1; negative when unknown

    // A job of more than one step - finding a game's files, downloading,
    // installing - says which it's on, as the Queue's bar has a segment for
    // each. fraction is then across all of them, each counted by its share
    // of the usual time (JobFraction), so 100% is only ever the end.
    // stepCount 0 or 1 is a job of one step, whose fraction is all there is.
    int step;                         // 0-based
    int stepCount;
    float stepFraction;               // this step, 0..1; negative when unknown
    bool downloadedAhead;            // a game all downloaded before its turn: only waiting to be installed
    bool installsAsItComes;           // a game that installs while it downloads: little is left after

    // Once finished: a short verdict ("Installed", "Not enough space") and
    // the line under it.
    char resultText[64];
    char resultDetail[160];

    // The PC helper (PcHelper.h). viaPc: this download is coming through it
    // right now. pcKnown/pcPercent: a waiting job the PC is fetching ahead,
    // and how much of it is there (100: all of it).
    bool viaPc;
    bool pcKnown;
    int pcPercent;

    // Whether finishing deserves a popup. False for a cancel - the user did
    // that themselves - and for jobs failed alongside one whose keys were
    // refused, which already raised one.
    bool notify;
};

// The whole job's fraction for a job of steps: the steps before this one in
// full, and this one as far as it's got (nothing, while that's unknown).
// shares are each step's part of the usual time, adding up to 1.
inline float JobFraction(const float *shares, int step, float stepFraction)
{
    float done = 0.0f;
    for (int i = 0; i < step; ++i)
        done += shares[i];
    if (stepFraction > 0.0f)
        done += shares[step] * (stepFraction > 1.0f ? 1.0f : stepFraction);
    return done;
}

// Starts the worker. contentBasePath is where DLC and title updates install.
// Returns false if the thread couldn't be created - every Enqueue call then
// returns ENQUEUE_UNAVAILABLE.
bool StartDownloadQueue(const char *contentBasePath);

// Games have a queue of their own (GameInstaller.h), so a game and something
// from this one can download at once, sharing the console's connection. With
// one download at a time on (issue #222), they take turns: TakeLine is false
// while the other queue is downloading, and the caller asks again, twice a
// second. When both are waiting, the one that didn't go last goes next: a game,
// then its DLC, then the next game. What's already downloading is left alone
// when the setting changes.
enum DownloadLane
{
    LANE_GAMES,
    LANE_ADDONS // DLC, title updates, apps and homebrew
};
void SetOneDownloadAtATime(bool on);
bool TakeLine(DownloadLane lane);
void LeaveLine(DownloadLane lane);
bool LineInUse(); // either queue is downloading
#define LINE_ASK_AGAIN_MS 500

// After the install folder is changed in Settings. A download already
// running keeps the path it started with; the next one picks this up.
void SetDownloadQueueContentPath(const char *contentBasePath);

// Cancels every job and waits up to timeoutMs for the worker to stop. A
// transfer stops at its next progress report, but a request already waiting
// on archive.org can't be interrupted, so this can take a few seconds.
// Returns false if the worker was still busy when the time ran out - the app
// can exit anyway; the transfer's staging file is simply left for the next
// download to overwrite.
bool StopDownloadQueue(DWORD timeoutMs);

enum EnqueueResult
{
    ENQUEUE_ADDED,
    ENQUEUE_ALREADY_QUEUED, // the same pack or update is waiting or downloading
    ENQUEUE_FULL,
    ENQUEUE_UNAVAILABLE     // the worker never started
};

// authHeader is copied into the job, so a job keeps the keys it was queued
// with even if they're changed in Settings while it waits. contentBase is the
// Content folder this one installs to - its game's drive's (issue #50) - or
// NULL for the one Settings has.
EnqueueResult EnqueueDlcPack(const DlcRarMatch &pack, const char *gameName, unsigned long titleId,
                             const char *authHeader, const char *contentBase = NULL);
EnqueueResult EnqueueTitleUpdate(const TitleUpdateMatch &update, const char *gameName, unsigned long titleId,
                                 const char *authHeader, const char *contentBase = NULL);

// A game prepared on the PC helper's local page (ISO converted to GOD, or a
// GOD / folder / XBLA package). Queued by LocalTransfer.cpp's poller so it
// gets progress, pause/cancel, surfaced errors, and Night Mode / update
// protection alongside every other install.
struct LocalTransferRequest
{
    char id[48];
    char kind[16];        // "god360", "godog", "xbla", "folder"
    char name[128];
    char titleId[16];
    char contentType[16];
    char platform[16];
    unsigned long long size;
    int fileCount;
};

EnqueueResult EnqueueLocalTransfer(const LocalTransferRequest &req);

// A homebrew install: each .7z (or .zip) downloaded in turn into kindFolder,
// unpacked into kindFolder\folder - over what's there, as Aurora's Homebrew
// Store does - and deleted. The ConsoleMods repo's come from consolemods.org;
// the Store's featured homebrew from a GitHub Release, through github.com's
// redirect, which is asked for again on every run. With a mirror ("http://192.168.1.10:8000"), each
// archive is fetched from there by its file name instead of from its URL -
// for testing against a folder of them served over the LAN.
//
// An archive stopped part way through is kept, under a name of its own taken
// from its URL, and queueing that homebrew again asks its server for the
// rest with a Range request instead of fetching all of it again. The
// largest of them is 287 MB. A cancel throws the part away; a pause, the app
// closing or a dropped connection keep it. The LAN mirror always starts over
// - its client has no Range, and over the LAN it doesn't need one.
#define HOMEBREW_MAX_URLS 4

struct HomebrewJobSpec
{
    char title[128];
    char urls[HOMEBREW_MAX_URLS][256];
    int urlCount;
    char kindFolder[512];
    char folder[64];
    char mirror[256]; // empty for none
    // The size of urls[0]'s file when the Store knows it (a featured
    // homebrew's or a port's), else 0. A download that ends short of it is
    // kept to carry on from rather than unpacked: a 7z keeps its index at
    // the end, so a short one only said "not a 7z archive" (issue #198).
    unsigned long long size;
    // Each URL's file's size, where the Store knows it (a port of several
    // files, Featured.h): each is held to its own, as urls[0] is to size.
    unsigned long long sizes[HOMEBREW_MAX_URLS];

    // A port's (Featured.h): the release zip's folder to unpack, if not
    // folder's name, and the game it plays - its files fetched from
    // Internet Archive after the port, with the keys, and unzipped beside
    // it. gameCount 0 for none. A release that is a bare .xex is saved as
    // it is.
    char unpack[48];
    char xex[48]; // the .xex to start, noted in the folder once it's in (FOLDER_GAME_XEX_NOTE); empty for none
    PortGameFile games[PORT_GAME_FILES_MAX];
    int gameCount;
};

// An archive sent to the console from a browser rather than downloaded (a
// port copy's, PhoneSignIn.h): its url is phone://<code>/<name>.zip or .7z,
// and the file is where that url's download would wait, PhoneFilePath's, put
// there before the job's queued. The job only unpacks it.
#define PHONE_FILE_PREFIX "phone://"
bool IsPhoneFile(const char *url);
void PhoneFilePath(const char *kindFolder, const char *url, char *out, size_t outSize);

// authHeader: archive.org's, for a port's game; NULL or "" for none.
EnqueueResult EnqueueHomebrew(const HomebrewJobSpec &spec, const char *authHeader = NULL);

// Queues again whatever was still waiting when the app last closed, in the
// order it was waiting in - see QueueState.h. Call it once, after
// StartDownloadQueue; it does nothing if the worker never started or there is
// nothing kept. authHeader is given to every restored archive.org job, so
// keys changed since are the ones used.
void RestoreDownloadQueue(const char *authHeader);

// Copies the jobs out in the order the Queue page lists them: the active one,
// then the waiting ones in the order they'll run, then finished ones, most
// recent first. Returns how many were written.
int SnapshotDownloadQueue(QueueJobSnapshot *out, int maxJobs);

// Waiting and active jobs - the sidebar's count.
int PendingDownloadCount();

// The same, without the paused ones: jobs that will finish if left alone.
// Night mode waits on this rather than the count above, since a paused job
// never finishes and waiting for one would leave the console on all night.
// See NightMode.h.
int RunnableDownloadCount();

// A waiting job is cancelled on the spot; the active one stops at its next
// progress report. Files that already finished stay installed.
void CancelQueueJob(int id);

// Sets a job aside without giving it up. A waiting job is paused on the spot;
// the active one stops at its next progress report, like a cancel, but what
// it has downloaded is kept and the job stays in the queue. Resuming puts it
// back to waiting, at the end of the queue's order rather than its old place
// - the jobs that have been waiting all along go first.
//
// A paused job is kept paused across a restart: it is the one thing in the
// queue that doesn't start itself again.
void PauseQueueJob(int id);
void ResumeQueueJob(int id);

// Drops a finished job from the list. Does nothing to one that hasn't
// finished.
void RemoveQueueJob(int id);

// Hands back each job that has finished since the last call, oldest first,
// one per call; false when there are none. main.cpp drains this every frame
// to refresh what may have changed on disk and to raise the popup.
bool TakeFinishedQueueJob(QueueJobSnapshot *out);

#endif

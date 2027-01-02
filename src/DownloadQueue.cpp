/*
FILE : DownloadQueue.cpp
PROJECT : Omni360
DESCRIPTION : the download queue - DLC packs and title updates, installed one
              at a time on a worker thread so the UI stays usable while they
              download. See DownloadQueue.h.
*/

#include "DownloadQueue.h"
#include "Strings.h" // Tr() - every string the UI shows
#include "PcHelper.h" // a cancelled pack dropped from the PC, and its progress there
#include "LocalTransfer.h"
#include "parsing.h" // LogEscapePercent
#include "downloadFile.h" // FormatBytes, DownloadProgressFn
#include "HttpPlain.h"    // HttpDownloadPlain, for a homebrew mirror
#include "SevenZip.h"
#include "TransferMeter.h" // the speed and time left on the Queue
#include "ZipExtract.h"
#include "Behind.h"       // RunBehind - a cancelled download deleted
#include "QueueState.h"   // the jobs, kept between runs
#include "OutputConsole.h"
#include "zlib/zlib.h"    // crc32, to name a download's staging file

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Featured.h" // NotePortGame, PortGameNoted
#include "FolderGames.h" // NoteFolderGameExecutable
#include "XboxCompat.h"  // NoteXefuInstall

// Enough for the largest pack seen so far with room to spare; ListDlcMembers
// stops at this many.

// Free space kept in hand beyond a pack's own size, so a pack that only just
// fits doesn't leave the drive at zero.
#define PACK_SPACE_MARGIN (4ULL * 1024 * 1024)

struct QueueJob
{
    bool used;
    int id;
    unsigned long sequence;    // order added - the order jobs run in
    unsigned long finishedSeq; // order finished - newest listed first

    QueueJobKind kind;
    QueueJobState state;
    QueueOutcome outcome;
    bool cancelRequested;
    bool pauseRequested; // stop like a cancel, but keep the job - see FinishJob
    bool handedOver;     // finished, and already returned by TakeFinishedQueueJob
    bool told;           // a record, and already counted in a startup summary

    DlcRarMatch pack;          // QUEUE_JOB_DLC_PACK
    TitleUpdateMatch update;   // QUEUE_JOB_TITLE_UPDATE
    HomebrewJobSpec homebrew;      // QUEUE_JOB_HOMEBREW
    LocalTransferRequest local;    // QUEUE_JOB_LOCAL_TRANSFER
    char authHeader[IAS3_AUTH_HEADER_MAX];
    // The Content folder this one installs to - its game's drive's, with
    // "Same drive as the game" on (issue #50). Empty for Settings' one.
    char contentBase[512];

    // The worker's own counters, kept here so its progress callbacks - which
    // get nothing but byte counts - can turn them into a fraction for the
    // whole job.
    int fileIndex;
    int fileCount;
    TransferMeter meter; // the speed and time left, read off as the UI asks

    QueueJobSnapshot view; // everything the UI reads; id/kind/state/outcome mirrored in
};

static QueueJob g_jobs[MAX_QUEUE_JOBS];
static CRITICAL_SECTION g_lock;
static HANDLE g_wake = NULL;   // set when a job is added, or to shut down
static HANDLE g_thread = NULL;
static bool g_running = false;
static bool g_shutdown = false;
static int g_nextId = 1;
static unsigned long g_nextSequence = 1;
static unsigned long g_nextFinishedSeq = 1;
// Where the job being run installs to. Written only by the worker, when it
// picks a job up, from g_settingsContentPath - so a path changed in Settings
// halfway through a download can't move the rest of that download, and the
// next job gets the new one.
static char g_contentBasePath[512] = "";

// The content path as Settings has it. Written by the UI thread under the
// lock; read by the worker at job pickup.
static char g_settingsContentPath[512] = "";

// The job the worker is running, as a slot in g_jobs; -1 when idle. Written
// only by the worker, under the lock.
static int g_activeSlot = -1;

// Worker-only. Static rather than on the worker's stack: 128 members is 66KB.
static DlcMember g_members[MAX_DLC_MEMBERS];

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

// Bounded, always NUL-terminated - _snprintf on this toolchain doesn't
// terminate on truncation, and strncpy doesn't either.
static void CopyText(char *out, size_t outSize, const char *in)
{
    if (outSize == 0)
        return;
    strncpy(out, in != NULL ? in : "", outSize - 1);
    out[outSize - 1] = '\0';
}

// "Hdd1:" from "Hdd1:\Content\...", or the fallback if the path names no drive.
static void DriveLabel(const char *path, char *out, size_t outSize, const char *fallback)
{
    CopyText(out, outSize, fallback);

    const char *colon = strchr(path, ':');
    if (colon != NULL && (size_t)(colon - path) < outSize - 1)
    {
        memcpy(out, path, (size_t)(colon - path) + 1);
        out[colon - path + 1] = '\0';
    }
}

static void NoSpaceDetailForPath(const char *path, char *out, size_t outSize,
                                 unsigned long long needed, unsigned long long freeSpace)
{
    char drive[16];
    DriveLabel(path != NULL && path[0] != '\0' ? path : g_contentBasePath, drive, sizeof(drive), "the drive");

    char neededText[64] = "", freeText[64] = "";
    FormatBytes(needed, neededText, sizeof(neededText));
    FormatBytes(freeSpace, freeText, sizeof(freeText));

    TrFormat(out, outSize, STR_NEEDS_SPACE, neededText, drive, freeText);
    out[outSize - 1] = '\0';
}

static void NoSpaceDetail(char *out, size_t outSize, unsigned long long needed, unsigned long long freeSpace)
{
    NoSpaceDetailForPath(g_contentBasePath, out, outSize, needed, freeSpace);
}

static void SyncView(QueueJob &job)
{
    job.view.id = job.id;
    job.view.kind = job.kind;
    job.view.state = job.state;
    job.view.outcome = job.outcome;
}

// ---------------------------------------------------------------------------
// The queue, kept between runs - see QueueState.h
// ---------------------------------------------------------------------------

#define QUEUE_STATE_FILE "game:\\QueuedDownloads.txt"
#define QUEUE_STATE_MAX  (160 * 1024) // 32 jobs, a port with eight game files (about 3.5 KB) being the longest

// How many finished rows are kept, the oldest dropped. The jobs still to do
// are written first and are never dropped for a record's sake.
#define MAX_FINISHED_KEPT 12

// Under the lock. Writes every job still to do, which is what the next run
// reads, and a record of each one that finished. Nothing is written while the
// app is closing: closing cancels every job, and the file has to keep them.
static void SaveQueueStateLocked()
{
    if (!g_running || g_shutdown)
        return;

    char *text = (char *)malloc(QUEUE_STATE_MAX);
    if (text == NULL)
        return;

    size_t at = 0;
    text[0] = '\0';
    AppendQueueStateText(text, QUEUE_STATE_MAX, &at,
                         "# Omni360 - the downloads still to do when this was written\nformat=1\n");

    int jobs = 0;
    for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
    {
        const QueueJob &job = g_jobs[i];
        if (!job.used || job.state == QUEUE_FINISHED)
            continue;

        // pauseRequested counts as paused even before the transfer has
        // noticed: the app closing in between must not restart it.
        const int paused = (job.state == QUEUE_PAUSED || job.pauseRequested) ? 1 : 0;

        if (job.kind == QUEUE_JOB_DLC_PACK)
        {
            AppendQueueStateText(text, QUEUE_STATE_MAX, &at,
                                 "job=dlc\ngame=%s\ntitleid=%08lX\nitem=%s\nonly=%s\nfile=%s\nsize=%I64u\nscore=%d\n",
                                 job.view.gameName, job.view.titleId, job.pack.item, job.pack.only,
                                 job.pack.filename, job.pack.size, job.pack.score);
            if (job.pack.pickOf > 0)
                AppendQueueStateText(text, QUEUE_STATE_MAX, &at, "pickof=%d\npicks=%08lX,%08lX,%08lX,%08lX\n",
                                     job.pack.pickOf, job.pack.picks[0], job.pack.picks[1], job.pack.picks[2],
                                     job.pack.picks[3]);
        }
        else if (job.kind == QUEUE_JOB_TITLE_UPDATE)
        {
            AppendQueueStateText(text, QUEUE_STATE_MAX, &at,
                                 "job=update\ngame=%s\ntitleid=%08lX\nfile=%s\nsize=%I64u\nscore=%d\nver=%d\n"
                                 "region=%s\n",
                                 job.view.gameName, job.view.titleId, job.update.filename, job.update.size,
                                 job.update.score, job.update.version, job.update.region);
        }
        else if (job.kind == QUEUE_JOB_HOMEBREW)
        {
            AppendQueueStateText(text, QUEUE_STATE_MAX, &at, "job=homebrew\ntitle=%s\nkind=%s\nfolder=%s\nmirror=%s\n",
                                 job.homebrew.title, job.homebrew.kindFolder, job.homebrew.folder,
                                 job.homebrew.mirror);
            if (job.homebrew.size > 0)
                AppendQueueStateText(text, QUEUE_STATE_MAX, &at, "size=%I64u\n", job.homebrew.size);
            for (int u = 0; u < job.homebrew.urlCount && u < HOMEBREW_MAX_URLS; ++u)
            {
                AppendQueueStateText(text, QUEUE_STATE_MAX, &at, "url=%s\n", job.homebrew.urls[u]);
                if (job.homebrew.sizes[u] > 0)
                    AppendQueueStateText(text, QUEUE_STATE_MAX, &at, "url-size=%I64u\n", job.homebrew.sizes[u]);
            }
            if (job.homebrew.unpack[0] != '\0')
                AppendQueueStateText(text, QUEUE_STATE_MAX, &at, "port-unpack=%s\n", job.homebrew.unpack);
            if (job.homebrew.xex[0] != '\0')
                AppendQueueStateText(text, QUEUE_STATE_MAX, &at, "port-xex=%s\n", job.homebrew.xex);
            // Each of the game's files from its port-url on.
            for (int g = 0; g < job.homebrew.gameCount && g < PORT_GAME_FILES_MAX; ++g)
            {
                const PortGameFile &game = job.homebrew.games[g];
                AppendQueueStateText(text, QUEUE_STATE_MAX, &at,
                                     "port-url=%s\nport-take=%s\nport-as=%s\nport-size=%lu\nport-crc=%08lX\n"
                                     "port-zip=%I64u\n",
                                     game.url, game.types, game.saveAs, game.size, game.crc, game.zipSize);
            }
        }
        else
        {
            continue; // disc and game installs are their own workers' to keep
        }

        if (job.contentBase[0] != '\0')
            AppendQueueStateText(text, QUEUE_STATE_MAX, &at, "content=%s\n", job.contentBase);
        if (paused)
            AppendQueueStateText(text, QUEUE_STATE_MAX, &at, "paused=1\n");
        if (job.view.fraction >= 0.0f)
            AppendQueueStateText(text, QUEUE_STATE_MAX, &at, "progress=%d\n", (int)(job.view.fraction * 1000.0f));

        jobs++;
    }

    // Then what finished, as records rather than as jobs. The difference is
    // the whole point. A job put back is a job run again, and one that failed
    // would fail again on every launch - which is why finished jobs were left
    // out of this file to begin with. A record is never run: it is the row
    // saying what happened, and nothing more.
    //
    // Without them, a night of downloads ends with the console off, a game
    // not installed and nothing on screen saying why. A crash or the power
    // going at the wall loses them the same way, so this is worth having
    // whether or not anything switches the console off on purpose.
    //
    // Cancelled ones are left out: the user did that one and knows.
    int order[MAX_QUEUE_JOBS];
    int records = 0;

    for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
    {
        const QueueJob &job = g_jobs[i];
        if (!job.used || job.state != QUEUE_FINISHED || job.outcome == QUEUE_OUTCOME_CANCELLED)
            continue;
        if (job.kind != QUEUE_JOB_DLC_PACK && job.kind != QUEUE_JOB_TITLE_UPDATE && job.kind != QUEUE_JOB_HOMEBREW)
            continue;

        // Kept in the order they finished as they are found. There are 32
        // slots at the most, so an insertion sort is the whole of it.
        int pos = records;
        while (pos > 0 && g_jobs[order[pos - 1]].finishedSeq > job.finishedSeq)
        {
            order[pos] = order[pos - 1];
            pos--;
        }
        order[pos] = i;
        records++;
    }

    // The newest MAX_FINISHED_KEPT of them, written oldest first so that
    // reading the file back in order gives them their finished order again.
    int first = records - MAX_FINISHED_KEPT;
    if (first < 0)
        first = 0;

    for (int i = first; i < records; ++i)
    {
        const QueueJob &job = g_jobs[order[i]];
        AppendQueueStateText(text, QUEUE_STATE_MAX, &at,
                             "done=%s\ngame=%s\ntitleid=%08lX\ntitle=%s\noutcome=%d\nresult=%s\ndetail=%s\n",
                             job.kind == QUEUE_JOB_DLC_PACK       ? "dlc"
                             : job.kind == QUEUE_JOB_TITLE_UPDATE ? "update"
                                                                  : "homebrew",
                             job.view.gameName, job.view.titleId, job.view.title, (int)job.outcome,
                             job.view.resultText, job.view.resultDetail);

        // Written only once it is true, like paused: a file from the build
        // before this one has no told= line anywhere, and every record in it
        // reads as not yet counted. That is one more summary on the first
        // launch after updating, and silence from then on.
        if (job.told)
            AppendQueueStateText(text, QUEUE_STATE_MAX, &at, "told=1\n");
    }

    if (jobs > 0 || records > 0)
        WriteQueueStateFile(QUEUE_STATE_FILE, text);
    else
        DeleteQueueStateFile(QUEUE_STATE_FILE);

    free(text);
}

// ---------------------------------------------------------------------------
// Worker side - everything below until the public API runs on the worker
// ---------------------------------------------------------------------------

// Under the lock. Whether this job should stop what it is doing, for any
// reason. Every progress callback asks this and nothing else: a callback
// returning false is the only thing that stops a transfer, so one that tests
// a flag of its own instead is a pause or a cancel that does nothing but
// change the words on screen.
static bool JobShouldStop(const QueueJob &job)
{
    return job.cancelRequested || job.pauseRequested || g_shutdown;
}

// Why the job in hand is stopping: for now - the app closing, or the user
// pausing it - rather than for good. What a half-finished download leaves
// behind turns on this, the same way a game install's staging does.
static bool ActiveJobStoppingForNow()
{
    EnterCriticalSection(&g_lock);
    const bool forNow = g_shutdown || (g_activeSlot >= 0 && g_jobs[g_activeSlot].pauseRequested &&
                                       !g_jobs[g_activeSlot].cancelRequested);
    LeaveCriticalSection(&g_lock);
    return forNow;
}

// True once the job in hand should stop, whether for good or for now: a
// pause stops the transfer exactly as a cancel does, and FinishJob is where
// the two part company.
static bool ActiveJobCancelled()
{
    EnterCriticalSection(&g_lock);
    bool cancelled = g_shutdown || (g_activeSlot >= 0 && JobShouldStop(g_jobs[g_activeSlot]));
    LeaveCriticalSection(&g_lock);
    return cancelled;
}

// A DLC pack's two steps, and each one's share of the whole job's
// percentage - and of the Queue's bar (SnapshotQueue's kPackWidths): reading
// the file list walks the archive's headers, a request each; the files are
// the rest. A title update is one step.
enum PackStep
{
    PACK_STEP_LISTING,
    PACK_STEP_FILES,
    PACK_STEP_COUNT
};
static const float kPackStepShares[PACK_STEP_COUNT] = { 0.10f, 0.90f };

// The active job's progress, under the lock: as a pack's step, or as the
// whole of a title update.
static void SetJobProgress(QueueJob &job, float stepFraction)
{
    job.view.stepFraction = stepFraction;
    job.view.fraction = (job.view.stepCount > 1) ? JobFraction(kPackStepShares, job.view.step, stepFraction)
                                                 : stepFraction;
}

// stepCount is PACK_STEP_COUNT for a pack, or 1 for a title update.
static void SetActivePhase(const char *phase, int step, int stepCount, int fileIndex, int fileCount, float stepFraction)
{
    EnterCriticalSection(&g_lock);
    if (g_activeSlot >= 0)
    {
        QueueJob &job = g_jobs[g_activeSlot];
        job.fileIndex = fileIndex;
        job.fileCount = fileCount;

        // Asked to pause, and the transfer hasn't come back round to noticing
        // yet. Say so, rather than go on reporting a download the user has
        // already stopped.
        CopyText(job.view.phase, sizeof(job.view.phase),
                 (job.pauseRequested && !job.cancelRequested) ? Tr(STR_PAUSING) : phase);
        job.view.bytesDone = 0;
        job.view.bytesTotal = 0;
        MeterRebase(job.meter); // often the next file of several, at much the same speed
        job.view.step = step;
        job.view.stepCount = stepCount;
        SetJobProgress(job, stepFraction);
    }
    LeaveCriticalSection(&g_lock);
}

// From downloadFile.cpp's read loop, about every 100ms. Kept to a few stores
// under the lock - this runs between socket reads, so anything slow here
// costs download speed.
// A resumed transfer reports only the range it asked for. This is what was
// already on the drive before it started, added back so the bar carries on
// from where it stopped rather than starting over. Worker-only, like
// everything else in this section, and zero for a transfer from the start.
static unsigned long long g_progressBase = 0;

static bool WorkerDownloadProgress(unsigned long long bytesDone, unsigned long long bytesTotal,
                                   unsigned long long bytesPerSec, unsigned long long)
{
    bool keepGoing = true;
    const bool unpacking = ArchiveOrgUnpacking();

    bytesDone += g_progressBase;
    if (bytesTotal > 0)
        bytesTotal += g_progressBase;

    EnterCriticalSection(&g_lock);
    if (g_activeSlot >= 0)
    {
        QueueJob &job = g_jobs[g_activeSlot];

        job.view.bytesDone = bytesDone;
        job.view.bytesTotal = bytesTotal;
        // An unpacker that gives no speed has none shown.
        if (unpacking && bytesPerSec == 0)
            MeterReset(job.meter);
        else
            MeterNote(job.meter, GetTickCount(), unpacking ? 2 : 1, bytesDone, bytesTotal);

        // Across the whole job rather than the current file, so the bar moves
        // forward steadily instead of snapping back to zero on each of a
        // dozen files.
        if (job.fileCount > 0)
        {
            float withinFile = (bytesTotal > 0) ? (float)((double)bytesDone / (double)bytesTotal) : 0.0f;
            SetJobProgress(job, ((float)job.fileIndex + withinFile) / (float)job.fileCount);
        }

        keepGoing = !JobShouldStop(job);
    }
    LeaveCriticalSection(&g_lock);

    return keepGoing;
}

// After each header ListDlcMembers reads. The fraction is how far through the
// archive the walk is - it moves in uneven jumps, since each step skips a
// whole member's data.
static bool WorkerListProgress(unsigned long long bytesScanned, unsigned long long archiveSize,
                               int filesToInstall, int avatarItemsSkipped)
{
    (void)filesToInstall;
    (void)avatarItemsSkipped;

    bool keepGoing = true;

    EnterCriticalSection(&g_lock);
    if (g_activeSlot >= 0)
    {
        QueueJob &job = g_jobs[g_activeSlot];
        SetJobProgress(job, (archiveSize > 0) ? (float)((double)bytesScanned / (double)archiveSize) : -1.0f);
        keepGoing = !JobShouldStop(job);
    }
    LeaveCriticalSection(&g_lock);

    return keepGoing;
}

// The result of one job, filled in by the Run functions below and stored into
// the job by the worker loop.
struct JobResult
{
    QueueOutcome outcome;
    char text[64];
    char detail[160];
};

static void SetResult(JobResult &result, QueueOutcome outcome, const char *text, const char *detail)
{
    result.outcome = outcome;
    CopyText(result.text, sizeof(result.text), text);
    CopyText(result.detail, sizeof(result.detail), detail);
}

static void SetKeysRejected(JobResult &result)
{
    // Not "could not read the pack" or "the file failed" - those send someone
    // to try a different one, which will be refused the same way.
    SetResult(result, QUEUE_OUTCOME_KEYS_REJECTED, Tr(STR_KEYS_NOT_ACCEPTED),
              Tr(STR_ARCHIVE_ORG_TURNED_DOWN_YOUR));
}

// A pack's file as it downloads - and, for a ZIP's member, as it unpacks
// after (DownloadDlcMember): the phase says which, changed only when it
// changes. Which file of how many is set before each one.
static int g_packFile = 0, g_packFiles = 1;
static bool g_packUnpacking = false;

static bool PackFileProgress(unsigned long long bytesDone, unsigned long long bytesTotal,
                             unsigned long long bytesPerSec, unsigned long long secondsRemaining)
{
    const bool unpacking = ArchiveOrgUnpacking();
    if (unpacking != g_packUnpacking)
    {
        g_packUnpacking = unpacking;
        if (unpacking)
            SetActivePhase(Tr(STR_UNPACKING), PACK_STEP_FILES, PACK_STEP_COUNT, g_packFile, g_packFiles,
                           (float)g_packFile / (float)g_packFiles);
    }
    return WorkerDownloadProgress(bytesDone, bytesTotal, bytesPerSec, secondsRemaining);
}

// The same for the files of a solid pack, which are one download
// (DownloadDlcBlock): the bytes are of all of it, and the file named is the one
// being downloaded. The bar is the block's.
static const DlcBlock *g_packBlock = NULL;

static void FileOfPhase(int file, int files, char *out, size_t outSize)
{
    char n1[16], n2[16];
    _snprintf(n1, sizeof(n1), "%d", file + 1);
    n1[sizeof(n1) - 1] = '\0';
    _snprintf(n2, sizeof(n2), "%d", files);
    n2[sizeof(n2) - 1] = '\0';
    TrFormat(out, outSize, STR_DOWNLOADING_FILE_OF, n1, n2);
}

static int BlockFileAt(unsigned long long bytesDone)
{
    int at = 0;
    while (at + 1 < g_packBlock->count &&
           g_members[g_packBlock->members[at]].dataEnd <= g_packBlock->from + bytesDone)
        ++at;
    return g_packBlock->members[at];
}

static bool PackBlockProgress(unsigned long long bytesDone, unsigned long long bytesTotal,
                              unsigned long long bytesPerSec, unsigned long long secondsRemaining)
{
    const bool unpacking = ArchiveOrgUnpacking();
    if (unpacking && !g_packUnpacking)
    {
        g_packUnpacking = true;
        SetActivePhase(Tr(STR_UNPACKING), PACK_STEP_FILES, PACK_STEP_COUNT, 0, 1, 0.0f);
    }
    else if (!unpacking && BlockFileAt(bytesDone) != g_packFile)
    {
        g_packFile = BlockFileAt(bytesDone);
        char phase[64];
        FileOfPhase(g_packFile, g_packFiles, phase, sizeof(phase));
        EnterCriticalSection(&g_lock);
        if (g_activeSlot >= 0 && !g_jobs[g_activeSlot].pauseRequested)
            CopyText(g_jobs[g_activeSlot].view.phase, sizeof(g_jobs[g_activeSlot].view.phase), phase);
        LeaveCriticalSection(&g_lock);
    }
    return WorkerDownloadProgress(bytesDone, bytesTotal, bytesPerSec, secondsRemaining);
}

// Every file inside one pack. What DownloadOnePack in main.cpp used to do on
// the UI thread, with every message it showed turned into a result instead.
static void RunDlcPack(const QueueJob &job, JobResult &result)
{
    const DlcRarMatch &pack = job.pack;
    const char *auth = job.authHeader;

    SetActivePhase(Tr(STR_READING_THE_FILE_LIST), PACK_STEP_LISTING, PACK_STEP_COUNT, 0, 0, -1.0f);

    std::vector<RarHeaderCopy> headers;
    int memberCount = ListDlcMembers(pack, g_members, MAX_DLC_MEMBERS, auth, dprintf, WorkerListProgress, &headers);

    if (ActiveJobCancelled())
    {
        SetResult(result, QUEUE_OUTCOME_CANCELLED, Tr(STR_CANCELLED), Tr(STR_NOTHING_WAS_INSTALLED));
        return;
    }

    // Just one file of the pack - the indie games' runtime update, out of
    // the RAR that carries it: the rest of the list is left out.
    if (pack.only[0] != '\0' && memberCount > 0)
    {
        int kept = 0;
        for (int f = 0; f < memberCount; ++f)
        {
            const char *slash = strrchr(g_members[f].contentPath, '\\');
            const char *name = (slash != NULL) ? slash + 1 : g_members[f].contentPath;
            if (_stricmp(name, pack.only) == 0)
                g_members[kept++] = g_members[f];
        }
        if (kept == 0)
            dprintf("%s doesn't hold %s\n", pack.filename, pack.only);
        memberCount = kept;
    }

    // Just the members picked from the list - unless the list isn't the one
    // they were picked from, when the whole pack is safer than the wrong part.
    if (pack.pickOf > 0 && memberCount > 0)
    {
        if (memberCount != pack.pickOf)
            dprintf("%s lists %d files now, not the %d picked from - installing all of them\n", pack.filename,
                    memberCount, pack.pickOf);
        else
        {
            int kept = 0;
            for (int f = 0; f < memberCount; ++f)
            {
                if (DlcPackPicked(pack, f))
                    g_members[kept++] = g_members[f];
            }
            dprintf("%s: %d of %d files picked\n", pack.filename, kept, memberCount);
            memberCount = kept;
        }
    }

    if (memberCount <= 0)
    {
        // Reading the file list is the first thing that sends the keys, so
        // this is where wrong ones usually show up.
        if (ArchiveOrgKeysRejected())
            SetKeysRejected(result);
        else
            SetResult(result, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_READ_THE_PACK),
                      Tr(STR_THE_FILE_LIST_FOR_THIS));
        return;
    }

    // Checked once for the whole pack, before any of it downloads: running out
    // partway would leave a pack half installed, after a long wait. Files
    // already on the console don't count - they won't be fetched again. A
    // file unpacked here has its download on the drive beside it until it's
    // done, one file at a time, so the biggest of those counts too - and a
    // solid pack's is all of it, less what an earlier try left there.
    static bool settled[MAX_DLC_MEMBERS]; // installed, or nothing more to try
    DlcBlock block;
    bool inBlock = false;
    unsigned long long needed = 0;
    unsigned long long biggestDownload = 0;
    int alreadyThere = 0;
    for (int f = 0; f < memberCount; ++f)
    {
        settled[f] = DlcMemberIsInstalled(g_members[f], g_contentBasePath);
        alreadyThere += settled[f] ? 1 : 0;
    }
    for (int f = 0; f < memberCount; ++f)
    {
        if (settled[f])
            continue;
        needed += g_members[f].unpSize;
        unsigned long long download = DlcMemberUnpackedHere(g_members[f]) ? DlcMemberDownloadSize(g_members[f]) : 0;
        if (inBlock && g_members[f].solidStart == block.from)
            continue; // counted with the block's first
        inBlock = DlcBlockOf(pack, g_members, settled, memberCount, f, g_contentBasePath, &block);
        if (inBlock)
            download = block.to - block.from - block.staged;
        if (download > biggestDownload)
            biggestDownload = download;
    }
    needed += biggestDownload;

    unsigned long long freeSpace = 0;
    if (needed > 0 && DriveFreeSpace(g_contentBasePath, &freeSpace) && freeSpace < needed + PACK_SPACE_MARGIN)
    {
        dprintf("Not enough space for %s: needs %I64u bytes, %I64u free\n", pack.filename, needed, freeSpace);
        char detail[160];
        NoSpaceDetail(detail, sizeof(detail), needed, freeSpace);
        SetResult(result, QUEUE_OUTCOME_NO_SPACE, Tr(STR_NOT_ENOUGH_SPACE), detail);
        return;
    }

    int failures = 0;
    int tooLarge = 0;
    int installedNow = 0;

    for (int f = 0; f < memberCount; ++f)
    {
        // Already on disk at the right size - skip it. This is what makes
        // queueing a pack again cheap instead of a full re-download, and makes
        // a cancelled pack resume from the file it stopped on. The size check
        // inside DlcMemberIsInstalled is what stops a half-written file from
        // being mistaken for a finished one. Or it went with a solid pack's
        // others.
        if (settled[f])
            continue;

        g_packFile = f;
        g_packFiles = memberCount;
        g_packUnpacking = false;

        int failed = 1;
        bool together = DlcBlockOf(pack, g_members, settled, memberCount, f, g_contentBasePath, &block);
        if (together)
        {
            // The rest of a solid pack, in one go. The bar starts from what
            // an earlier try got.
            g_packBlock = &block;
            g_packFile = BlockFileAt(block.staged);
            char phase[64];
            FileOfPhase(g_packFile, memberCount, phase, sizeof(phase));
            SetActivePhase(phase, PACK_STEP_FILES, PACK_STEP_COUNT, 0, 1,
                           (float)((double)block.staged / (double)(block.to - block.from)));

            const DlcBlockResult got = DownloadDlcBlock(pack, g_members, block, headers, g_contentBasePath, auth, dprintf,
                                                        PackBlockProgress, settled);
            failed = 0;
            for (int i = 0; i < block.count; ++i)
            {
                const int m = block.members[i];
                if (settled[m])
                    installedNow++;
                else if (got == DLC_BLOCK_UNSUPPORTED)
                    g_members[m].canUnpack = false; // archive.org can still be asked, a file at a time
                else
                {
                    settled[m] = true;
                    failed++;
                }
            }
            together = got != DLC_BLOCK_UNSUPPORTED;
            g_packBlock = NULL;
            g_packFile = f;
            g_packUnpacking = false;
        }
        if (!together)
        {
            // "Downloading" for a pack of one file - a game's - and which
            // file for more; "File 1 of 1" said nothing.
            char phase[64];
            if (memberCount == 1)
                CopyText(phase, sizeof(phase), Tr(STR_LIB_DOWNLOADING));
            else
                FileOfPhase(f, memberCount, phase, sizeof(phase));
            SetActivePhase(phase, PACK_STEP_FILES, PACK_STEP_COUNT, f, memberCount, (float)f / (float)memberCount);

            settled[f] = true;
            failed = DownloadDlcMember(pack, g_members[f], g_contentBasePath, auth, dprintf, PackFileProgress) ? 0 : 1;
            installedNow += 1 - failed;
        }
        if (failed == 0)
            continue;

        if (ActiveJobCancelled())
        {
            // For good, and what was coming isn't wanted: a solid pack's is
            // gigabytes.
            if (!ActiveJobStoppingForNow())
                ForgetDlcDownload(pack, &g_members[f], g_contentBasePath);
            SetResult(result, QUEUE_OUTCOME_CANCELLED, Tr(STR_CANCELLED),
                      installedNow > 0 ? Tr(STR_FILES_THAT_ALREADY_FINISHED_STAY) : Tr(STR_NOTHING_WAS_INSTALLED));
            return;
        }

        dprintf("  Failed: %s, %d file(s)\n", g_members[f].internalPath, failed);

        // Stop at the first refusal instead of trying the rest - they'd all
        // be refused, one slow round trip each.
        if (ArchiveOrgKeysRejected())
        {
            SetKeysRejected(result);
            return;
        }

        // The rest can't fit either, so stop and say why.
        unsigned long long fileNeeded = 0, fileFree = 0;
        if (ArchiveOrgDiskFull(&fileNeeded, &fileFree))
        {
            char detail[160];
            NoSpaceDetail(detail, sizeof(detail), fileNeeded, fileFree);
            SetResult(result, QUEUE_OUTCOME_NO_SPACE, Tr(STR_NOT_ENOUGH_SPACE), detail);
            return;
        }

        // Too big for archive.org to send - the rest of the pack may not be,
        // so carry on with it.
        if (ArchiveOrgDlcTooLarge())
            tooLarge++;

        failures += failed;
    }

    if (alreadyThere > 0)
        dprintf("  %d of %d file(s) were already installed\n", alreadyThere, memberCount);

    if (failures == 0 && alreadyThere == memberCount)
    {
        // Nothing was transferred. "Installed" would be true but misleading -
        // it reads as though work happened.
        SetResult(result, QUEUE_OUTCOME_ALREADY_INSTALLED, Tr(STR_ALREADY_INSTALLED),
                  Tr(STR_EVERY_FILE_IN_THIS_PACK));
    }
    else if (failures == 0)
    {
        // An arcade game shows up in the library straight away, and an indie
        // game is ready to play; DLC is there when its game next starts.
        const char *detail = Tr(STR_DLC_NEXT_TIME_YOU_PLAY);
        if (strncmp(pack.item, "XBOX_360_XBLIG", 14) == 0)
            detail = Tr(STR_INDIE_READY_TO_PLAY);
        else if (pack.item[0] != '\0')
            detail = Tr(STR_IN_YOUR_LIBRARY_NOW);
        else if (DlcMemberIsAvatarItem(g_members[0]))
            detail = Tr(STR_AVATAR_ITEMS_ONLY);
        SetResult(result, QUEUE_OUTCOME_INSTALLED, Tr(STR_INSTALLED), detail);
    }
    else if (tooLarge == failures)
    {
        // Every failure was a file over 1 GiB that archive.org only serves
        // unpacked, and its unpacking gives out at 1 GiB for a console.
        char detail[160];
        char n1[16], n2[16];
        _snprintf(n1, sizeof(n1), "%d", failures);
        n1[sizeof(n1) - 1] = '\0';
        _snprintf(n2, sizeof(n2), "%d", memberCount);
        n2[sizeof(n2) - 1] = '\0';
        if (failures == memberCount)
            TrFormat(detail, sizeof(detail), STR_DLC_TOO_BIG);
        else
            TrFormat(detail, sizeof(detail), STR_DLC_FILES_TOO_BIG, n1, n2);
        detail[sizeof(detail) - 1] = '\0';
        SetResult(result, failures == memberCount ? QUEUE_OUTCOME_FAILED : QUEUE_OUTCOME_PARTIAL,
                  failures == memberCount ? Tr(STR_TOO_BIG_TO_DOWNLOAD) : Tr(STR_FINISHED_WITH_ERRORS), detail);
    }
    else
    {
        char detail[160];
        char n1[16], n2[16];
        _snprintf(n1, sizeof(n1), "%d", failures);
        n1[sizeof(n1) - 1] = '\0';
        _snprintf(n2, sizeof(n2), "%d", memberCount);
        n2[sizeof(n2) - 1] = '\0';
        TrFormat(detail, sizeof(detail), STR_DLC_FILES_FAILED, n1, n2);
        detail[sizeof(detail) - 1] = '\0';
        SetResult(result, QUEUE_OUTCOME_PARTIAL, Tr(STR_FINISHED_WITH_ERRORS), detail);
    }
}

// A title update is the zip downloaded and then unpacked here, so its bar has
// a segment for each. Which one it is on is the one thing the worker can't
// see from outside DownloadTitleUpdate, and this is the only code of ours
// that runs while it is in there - so it asks, and sets the phase when the
// answer changes rather than on every report.
static int g_updateStep = -1;

static bool TitleUpdateProgress(unsigned long long bytesDone, unsigned long long bytesTotal,
                                unsigned long long bytesPerSec, unsigned long long secondsRemaining)
{
    const int step = ArchiveOrgUnpacking() ? 1 : 0;
    if (step != g_updateStep)
    {
        g_updateStep = step;
        SetActivePhase(step == 1 ? Tr(STR_UNPACKING) : Tr(STR_LIB_DOWNLOADING), step, 2, step, 2, (float)step / 2.0f);
    }

    return WorkerDownloadProgress(bytesDone, bytesTotal, bytesPerSec, secondsRemaining);
}

static void RunTitleUpdate(const QueueJob &job, JobResult &result)
{
    // The phase becomes "Downloading" with the first progress report, once
    // DownloadTitleUpdate has read the update's own file list.
    g_updateStep = -1;
    SetActivePhase(Tr(STR_READING_THE_UPDATE), 0, 2, 0, 2, -1.0f);

    if (DownloadTitleUpdate(job.update, job.view.titleId, g_contentBasePath, job.authHeader, dprintf,
                            TitleUpdateProgress))
    {
        // Nothing more to do: the game picks it up when it next starts.
        SetResult(result, QUEUE_OUTCOME_INSTALLED, Tr(STR_INSTALLED), "");
        return;
    }

    unsigned long long needed = 0, freeSpace = 0;

    if (ActiveJobCancelled())
    {
        SetResult(result, QUEUE_OUTCOME_CANCELLED, Tr(STR_CANCELLED), Tr(STR_NOTHING_WAS_INSTALLED));
    }
    else if (ArchiveOrgKeysRejected())
    {
        SetKeysRejected(result);
    }
    else if (ArchiveOrgDiskFull(&needed, &freeSpace))
    {
        char detail[160];
        NoSpaceDetail(detail, sizeof(detail), needed, freeSpace);
        SetResult(result, QUEUE_OUTCOME_NO_SPACE, Tr(STR_NOT_ENOUGH_SPACE), detail);
    }
    else
    {
        SetResult(result, QUEUE_OUTCOME_FAILED, Tr(STR_FAILED),
                  Tr(STR_SEE_THE_LOG_ARCHIVE_ORG));
    }
}

// Which of a homebrew job's archives is unpacking, for the bar: set before
// each, on the worker thread, which alone reads them.
static int g_unpackFile = 0, g_unpackFiles = 0;

// How far through unpacking the archive is - a zip says every megabyte, a
// 7z after each file. A big one (a port copy's 2 GB) is minutes on the
// drive, and the bar used to stand still for all of them.
static bool WorkerUnpackProgress(unsigned long long done, unsigned long long total)
{
    if (total > 0)
        SetActivePhase(Tr(STR_UNPACKING), 0, 1, g_unpackFile, g_unpackFiles,
                       (float)((double)(done < total ? done : total) / (double)total));
    return !ActiveJobCancelled();
}

// The last part of a URL: "RetroArch-360.7z".
static const char *UrlFileName(const char *url)
{
    const char *slash = strrchr(url, '/');
    return slash != NULL ? slash + 1 : url;
}

static bool UrlIsZip(const char *url)
{
    const size_t n = strlen(url);
    return n >= 4 && _stricmp(url + n - 4, ".zip") == 0;
}

// A file that isn't an archive - a port's .xex, or one of a port's loose
// files (Plants vs. Zombies 2's .pak files) - saved as it is.
static bool UrlIsBareFile(const char *url)
{
    const size_t n = strlen(url);
    return !UrlIsZip(url) && !(n >= 3 && _stricmp(url + n - 3, ".7z") == 0);
}

static unsigned long long FileSizeOf(const char *path)
{
    WIN32_FILE_ATTRIBUTE_DATA attrs;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &attrs))
        return 0;
    return ((unsigned long long)attrs.nFileSizeHigh << 32) | attrs.nFileSizeLow;
}

// Where one archive's download waits. A name of its own, from the URL, so a
// partial left behind can never be taken for another archive's - including
// the next part of this same install, which used to share the one name.
// FATX allows 42 characters, which these file names go past, so it is the
// URL's checksum rather than its name.
static void HomebrewStagingPath(const char *kindFolder, const char *url, char *out, size_t outSize)
{
    unsigned long key = crc32(0L, Z_NULL, 0);
    key = crc32(key, (const Bytef *)url, (uInt)strlen(url));
    _snprintf(out, outSize, "%s\\Omni360-%08lX.7z", kindFolder, key);
    out[outSize - 1] = '\0';
}

bool IsPhoneFile(const char *url)
{
    return url != NULL && strncmp(url, PHONE_FILE_PREFIX, sizeof(PHONE_FILE_PREFIX) - 1) == 0;
}

void PhoneFilePath(const char *kindFolder, const char *url, char *out, size_t outSize)
{
    HomebrewStagingPath(kindFolder, url, out, outSize);
}

// Where a URL leads. A featured homebrew's file is a GitHub Release's, which
// github.com sends on by a redirect to where it's kept - a signed address
// good for a few minutes, so it's asked for on every run, a resume included,
// and never kept. A port kept on Internet Archive (Featured.h's "url") is the
// same: archive.org/download/ sends on to the datanode holding the file.
// Without this its 302 was the download's answer, so 18woldemar's ports all
// failed with "302" (issue #163) - they had only been tried from the LAN
// mirror. Anything else is fetched as it is. The client hands a redirect's
// Location back rather than following it (downloadFile.h).
// Returns 200 with out set, or the status to report.
static bool RedirectingHost(const char *url)
{
    return _strnicmp(url, "https://github.com/", 19) == 0 || _strnicmp(url, "https://archive.org/", 20) == 0;
}

static int FollowRedirects(const char *url, char *out, size_t outSize)
{
    _snprintf(out, outSize, "%s", url);
    out[outSize - 1] = '\0';
    if (!RedirectingHost(url))
        return 200;

    const unsigned long long capacity = 8 * 1024; // GitHub's are about 950 characters
    char *buffer = (char *)malloc((size_t)capacity + 1);
    if (buffer == NULL)
        return -1;
    buffer[capacity] = '\0';
    int result = -1;
    for (int hop = 0; hop < 5; ++hop)
    {
        unsigned long long len = capacity;
        const int status = httpRequestHTTPS(out, HTTP_GET, NULL, "", "", buffer, &len, false, NULL, 0, dprintf);
        if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308)
        {
            // github.com or archive.org answering for itself: a 404 for a
            // release since taken down, say. A 200 is a file small enough to
            // fit, fetched again to the drive.
            result = status;
            break;
        }
        if (_strnicmp(buffer, "https://", 8) != 0 || strlen(buffer) >= outSize)
            break; // only ever on to another HTTPS address
        _snprintf(out, outSize, "%s", buffer);
        out[outSize - 1] = '\0';
        if (!RedirectingHost(out))
        {
            result = 200; // where it's kept
            break;
        }
    }
    free(buffer);
    return result;
}

// ---------------------------------------------------------------------------
// A port's game
// ---------------------------------------------------------------------------
//
// A port plays a game it doesn't come with (Featured.h's ports): Internet
// Archive's zip of it is fetched once the port is in, into the port's own
// folder, and just the files the port reads are taken out of it - its ROM,
// or its disc image - under the name it looks for. The zip records each
// file's CRC-32, so the version the port needs is checked as it unpacks,
// without reading the file again. A zip stopped part way is kept and carried
// on from, as a homebrew's archive is; a game already there, by its name and
// size, isn't fetched again.

static bool PortUnpackProgress(unsigned long long done, unsigned long long total)
{
    SetActivePhase(Tr(STR_UNPACKING_THE_GAME), 0, 1, 0, 0, total > 0 ? (float)((double)done / (double)total) : 0.0f);
    return !ActiveJobCancelled();
}

// archive.org's download address sends on to the server holding the file, by
// a redirect the client hands back rather than follows; the keys go to each.
// The status the last one answered, with out where the file is.
static int FindArchiveOrgServer(const char *url, const char *auth, char *out, size_t outSize)
{
    _snprintf(out, outSize, "%s", url);
    out[outSize - 1] = '\0';
    char headers[IAS3_AUTH_HEADER_MAX + 64];
    _snprintf(headers, sizeof(headers), "%sRange: bytes=0-0\r\n", auth != NULL ? auth : "");
    headers[sizeof(headers) - 1] = '\0';

    const unsigned long long capacity = 4 * 1024;
    char *buffer = (char *)malloc((size_t)capacity + 1);
    if (buffer == NULL)
        return -1;
    buffer[capacity] = '\0';
    int status = -1;
    for (int hop = 0; hop < 5; ++hop)
    {
        unsigned long long len = capacity;
        status = httpRequestHTTPS(out, HTTP_GET, NULL, headers, "", buffer, &len, false, NULL, 0, dprintf);
        if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308)
            break;
        if (_strnicmp(buffer, "https://", 8) != 0 || strlen(buffer) >= outSize)
        {
            status = -1;
            break;
        }
        _snprintf(out, outSize, "%s", buffer);
        out[outSize - 1] = '\0';
    }
    free(buffer);
    return status;
}

// One file of the game into dest, the port's folder: file `index` of
// `count`. False with result set if it couldn't be; true with it untouched
// once the file is there.
static bool FetchPortGameFile(const QueueJob &job, const char *dest, const PortGameFile &game, int index, int count,
                              JobResult &result)
{
    const HomebrewJobSpec &hb = job.homebrew;

    // The game's own file rather than a zip of it: downloaded under a name
    // of its own, then renamed once it's whole. Nothing to unpack. A port
    // whose game is a zip it reads as one (Sega Rally's srallyc.zip, a MAME
    // set) takes ".zip" and gets the zip itself.
    const size_t urlLen = strlen(game.url);
    const bool bare = !(urlLen > 4 && _stricmp(game.url + urlLen - 4, ".zip") == 0) ||
                      (strcspn(game.types, ";") == 4 && _strnicmp(game.types, ".zip", 4) == 0);

    // Where the zip is kept while it comes down, and after a pause - each
    // file its own, so a part kept from the third isn't taken for the first.
    char zipPath[700], nth[8] = "";
    if (index > 0)
        _snprintf(nth, sizeof(nth), "%d", index + 1);
    _snprintf(zipPath, sizeof(zipPath), bare ? "%s\\Omni360-game%s.part" : "%s\\Omni360-game%s.zip", dest, nth);
    zipPath[sizeof(zipPath) - 1] = '\0';
    unsigned long long staged = FileSizeOf(zipPath);

    // There already - a port installed again keeps the game it had: the
    // first type's file, by the name it's given or, without one, any of
    // that type. Not while a zip is waiting: its unpacking was stopped part
    // way, so what's there may be half a file.
    if (staged == 0)
    {
        char there[700];
        if (game.saveAs[0] != '\0')
            _snprintf(there, sizeof(there), "%s\\%s", dest, game.saveAs);
        else
        {
            const size_t typeLen = strcspn(game.types, ";");
            _snprintf(there, sizeof(there), "%s\\*%.*s", dest, (int)typeLen, game.types);
        }
        there[sizeof(there) - 1] = '\0';
        WIN32_FIND_DATAA found;
        HANDLE h = FindFirstFileA(there, &found);
        if (h != INVALID_HANDLE_VALUE)
        {
            FindClose(h);
            const unsigned long long size = ((unsigned long long)found.nFileSizeHigh << 32) | found.nFileSizeLow;
            if (size > 0 && (game.size == 0 || size == game.size))
            {
                dprintf("[port] %s is already in %s\n", found.cFileName, dest);
                return true;
            }
        }
    }

    // Room for the zip and what comes out of it, side by side until it's
    // unpacked. Without the game's size, twice the zip's - a ROM squeezes
    // to about two thirds.
    if (game.zipSize > 0)
    {
        const unsigned long long unpacked = bare ? 0 : game.size > 0 ? game.size : game.zipSize * 2;
        const unsigned long long needed = (game.zipSize > staged ? game.zipSize - staged : 0) + unpacked;
        unsigned long long freeSpace = 0;
        if (DriveFreeSpace(dest, &freeSpace) && freeSpace < needed + PACK_SPACE_MARGIN)
        {
            char detail[160];
            NoSpaceDetail(detail, sizeof(detail), needed, freeSpace);
            SetResult(result, QUEUE_OUTCOME_NO_SPACE, Tr(STR_NOT_ENOUGH_SPACE), detail);
            return false;
        }
    }

    SetActivePhase(Tr(STR_DOWNLOADING_THE_GAME), 0, 1, index, count, 0.0f); // the bar follows the files
    dprintf("[port] %s: %s\n", hb.title, game.url);
    static char server[2048];
    int status = FindArchiveOrgServer(game.url, job.authHeader, server, sizeof(server));

    // A big one over several connections, as an Arcade game is, unless the
    // PC helper has it. If that doesn't get all of it, the rest of this
    // carries on from what it did.
    bool finished = false;
    if ((status == 200 || status == 206) && game.zipSize >= staged + SHARED_DOWNLOAD_MIN &&
        game.zipSize <= SHARED_DOWNLOAD_MAX && !PcHelperWouldRoute(server))
    {
        g_progressBase = staged;
        const int shared = HttpGetRangeShared(server, job.authHeader, staged, game.zipSize - staged, zipPath,
                                              WorkerDownloadProgress, dprintf);
        g_progressBase = 0;
        staged = FileSizeOf(zipPath);
        finished = staged == game.zipSize || shared == HTTP_STATUS_CANCELLED;
        if (finished)
            status = shared;
    }

    if (!finished && (status == 200 || status == 206))
    {
        char headers[IAS3_AUTH_HEADER_MAX + 64];
        if (staged > 0)
        {
            dprintf("[port] %I64u bytes of the game are already here - asking for the rest\n", staged);
            _snprintf(headers, sizeof(headers), "%sRange: bytes=%I64u-\r\n", job.authHeader, staged);
        }
        else
            _snprintf(headers, sizeof(headers), "%s", job.authHeader);
        headers[sizeof(headers) - 1] = '\0';
        // A PC helper that starts part way through takes the rest: the
        // transfer stops, cut short, and the loop below asks it for the
        // rest. Only with the size known, to tell a cut-off file from a
        // whole one.
        HttpAllowFreshHandoff(game.zipSize > 0);
        g_progressBase = staged;
        status = httpRequestHTTPS(server, HTTP_GET, NULL, headers, zipPath, NULL, NULL, true, NULL, 0, dprintf, 0,
                                  WorkerDownloadProgress, staged > 0);
        g_progressBase = 0;
        if (staged > 0 && status == 416)
            status = 200; // it was whole already
        else if (staged > 0 && status != 200 && status != 206 && status != HTTP_STATUS_CANCELLED &&
                 !ActiveJobCancelled())
        {
            dprintf("[port] couldn't carry on (status %d) - fetching the game from the start\n", status);
            remove(zipPath);
            status = httpRequestHTTPS(server, HTTP_GET, NULL, job.authHeader, zipPath, NULL, NULL, true, NULL, 0,
                                      dprintf, 0, WorkerDownloadProgress);
        }
        for (int resume = 0; resume < 3 && game.zipSize > 0 && (status == 200 || status == 206) &&
                             !ActiveJobCancelled(); ++resume)
        {
            const unsigned long long have = FileSizeOf(zipPath);
            if (have == 0 || have >= game.zipSize)
                break;
            dprintf("[port] %I64u of %I64u bytes here - asking for the rest\n", have, game.zipSize);
            _snprintf(headers, sizeof(headers), "%sRange: bytes=%I64u-\r\n", job.authHeader, have);
            headers[sizeof(headers) - 1] = '\0';
            g_progressBase = have;
            status = httpRequestHTTPS(server, HTTP_GET, NULL, headers, zipPath, NULL, NULL, true, NULL, 0, dprintf,
                                      0, WorkerDownloadProgress, true);
            g_progressBase = 0;
        }
        HttpAllowFreshHandoff(false);
    }

    if (status != 200 && status != 206)
    {
        const bool cancelled = (status == HTTP_STATUS_CANCELLED || ActiveJobCancelled());
        if (status == 403 || status == 404 || (cancelled && !ActiveJobStoppingForNow()))
            remove(zipPath);
        if (cancelled)
            SetResult(result, QUEUE_OUTCOME_CANCELLED, Tr(STR_CANCELLED), Tr(STR_THE_PORT_IS_IN_ITS_GAME));
        else if (status == 401 || status == 403)
            SetKeysRejected(result);
        else
        {
            char detail[96], code[16];
            _snprintf(code, sizeof(code), "%d", status);
            code[sizeof(code) - 1] = '\0';
            TrFormat(detail, sizeof(detail), STR_ARCHIVE_ORG_ANSWERED_HTTP, code);
            detail[sizeof(detail) - 1] = '\0';
            SetResult(result, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_REACH_ARCHIVE_ORG), detail);
        }
        return false;
    }

    if (bare)
    {
        // Its size says whether it's the version wanted; then it takes its
        // name. A file of that name already there - one that wasn't the
        // version wanted, say - makes way for it. One in a folder of the
        // port's ("roms\\vf.zip") has the folder made first.
        char target[700];
        _snprintf(target, sizeof(target), "%s\\%s", dest, game.saveAs);
        target[sizeof(target) - 1] = '\0';
        const unsigned long long got = FileSizeOf(zipPath);
        if (game.size != 0 && got != game.size)
        {
            dprintf("[port] %s is %I64u bytes - wanted %lu\n", UrlFileName(game.url), got, game.size);
            remove(zipPath);
            SetResult(result, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_UNPACK_THE_GAME), ZipResultText(ZIP_WRONG_FILE));
            return false;
        }
        const char *slash = strrchr(target + strlen(dest) + 1, '\\');
        if (slash != NULL)
        {
            char folder[700];
            _snprintf(folder, sizeof(folder), "%.*s", (int)(slash - target), target);
            folder[sizeof(folder) - 1] = '\0';
            CreateDirectoryA(folder, NULL); // there already is fine
        }
        remove(target);
        if (!MoveFileA(zipPath, target))
        {
            dprintf("[port] couldn't rename the game to %s (error %lu)\n", game.saveAs, GetLastError());
            SetResult(result, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_UNPACK_THE_GAME), ZipResultText(ZIP_WRITE_FAILED));
            return false;
        }
        return true;
    }

    SetActivePhase(Tr(STR_UNPACKING_THE_GAME), 0, 1, 0, 0, 0.0f);
    ZipPick pick;
    pick.types = game.types;
    pick.saveAs = game.saveAs;
    pick.size = game.size;
    pick.crc = game.crc;
    const ZipResult unpacked = ExtractZipPicked(zipPath, dest, pick, PortUnpackProgress);
    if (unpacked == ZIP_CANCELLED && ActiveJobStoppingForNow())
    {
        SetResult(result, QUEUE_OUTCOME_CANCELLED, Tr(STR_CANCELLED), Tr(STR_THE_PORT_IS_IN_ITS_GAME));
        return false; // the zip is kept, to unpack next time
    }
    remove(zipPath);
    if (unpacked == ZIP_CANCELLED)
    {
        SetResult(result, QUEUE_OUTCOME_CANCELLED, Tr(STR_CANCELLED), Tr(STR_THE_PORT_IS_IN_ITS_GAME));
        return false;
    }
    if (unpacked != ZIP_OK)
    {
        dprintf("[port] %s: %s\n", UrlFileName(game.url), ZipResultText(unpacked));
        SetResult(result, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_UNPACK_THE_GAME), ZipResultText(unpacked));
        return false;
    }
    return true;
}

// The game into dest, the port's folder: each of its files in turn, then
// noted. False with result set if one couldn't be; true with it untouched
// once the game is there. Noted already is there, even if the port has
// since made its own files of it - unless a part of one is still waiting.
static bool FetchPortGame(const QueueJob &job, const char *dest, JobResult &result)
{
    const HomebrewJobSpec &hb = job.homebrew;
    bool waiting = false;
    for (int i = 0; i < hb.gameCount && !waiting; ++i)
    {
        char nth[8] = "", path[700];
        if (i > 0)
            _snprintf(nth, sizeof(nth), "%d", i + 1);
        _snprintf(path, sizeof(path), "%s\\Omni360-game%s.part", dest, nth);
        path[sizeof(path) - 1] = '\0';
        waiting = FileSizeOf(path) > 0;
        _snprintf(path, sizeof(path), "%s\\Omni360-game%s.zip", dest, nth);
        path[sizeof(path) - 1] = '\0';
        waiting = waiting || FileSizeOf(path) > 0;
    }
    if (!waiting && PortGameNoted(dest, hb.games[0].url))
    {
        dprintf("[port] the game is already in %s\n", dest);
        return true;
    }
    for (int i = 0; i < hb.gameCount; ++i)
    {
        if (!FetchPortGameFile(job, dest, hb.games[i], i, hb.gameCount, result))
            return false;
    }
    NotePortGame(dest, hb.games[0].url);
    return true;
}

// Each archive downloaded beside where it's going, unpacked, and deleted.
//
// A download that stops part way is kept, and the next run of the job asks
// ConsoleMods for the rest with a Range request rather than fetching the
// whole thing again - measured at 287 MB for the largest of them, which is a
// couple of minutes at the speed these consoles get. consolemods.org answers
// a Range request with a 206 and the right Content-Range, so this is a plain
// resume; the LAN test mirror's client has none, and a folder served over
// the LAN doesn't need one.
static void RunHomebrew(const QueueJob &job, JobResult &result)
{
    const HomebrewJobSpec &hb = job.homebrew;
    char archive[600], dest[600];
    static char fetchUrl[2048]; // where it's fetched from: a GitHub file's signed address runs to ~950 characters
    _snprintf(dest, sizeof(dest), "%s\\%s", hb.kindFolder, hb.folder);
    dest[sizeof(dest) - 1] = '\0';
    CreateDirectoryA(hb.kindFolder, NULL); // the first install of its kind; already there is fine
    // The Original Xbox emulator goes on HddX: itself, and a bare drive needs
    // its separator to be looked up: without it a drive that's there read as
    // missing, and the emulator couldn't be installed (issue #205).
    char kindProbe[600];
    const size_t kindLength = strlen(hb.kindFolder);
    _snprintf(kindProbe, sizeof(kindProbe), (kindLength > 0 && hb.kindFolder[kindLength - 1] == ':') ? "%s\\" : "%s",
              hb.kindFolder);
    kindProbe[sizeof(kindProbe) - 1] = '\0';
    const DWORD kindAttributes = GetFileAttributesA(kindProbe);
    if (kindAttributes == (DWORD)-1 || (kindAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
    {
        // A drive that isn't there - Hdd1: on a console without one. The
        // download couldn't be opened, which the client answers with 1, and
        // that read as "the server said 1".
        dprintf("[homebrew] %s isn't there and couldn't be made (error %lu)\n", hb.kindFolder, GetLastError());
        char detail[160];
        TrFormat(detail, sizeof(detail), STR_FILES_COULDNT_WRITE, hb.kindFolder);
        detail[sizeof(detail) - 1] = '\0';
        SetResult(result, QUEUE_OUTCOME_FAILED, Tr(STR_DOWNLOAD_FAILED), detail);
        return;
    }
    int skippedNames = 0;
    // The folder counts as the install, in the Store and the library: one
    // this makes and can't finish is taken away again. Only when the drive
    // says it wasn't there, not when it couldn't say.
    const bool newFolder = hb.folder[0] != '\0' && GetFileAttributesA(dest) == (DWORD)-1 &&
                           GetLastError() == ERROR_FILE_NOT_FOUND;

    // Before these had a name each, every homebrew download went through one
    // shared "Omni360-download.7z". A build from then that stopped part way
    // left one behind that nothing will ever pick up.
    _snprintf(archive, sizeof(archive), "%s\\Omni360-download.7z", hb.kindFolder);
    archive[sizeof(archive) - 1] = '\0';
    remove(archive);

    // The Original Xbox emulator's part of the drive is 256MB, and may be
    // damaged: its zip waits on the hard drive proper, so it only has to hold
    // the files, and what goes on it is read back (issue #225).
    const bool onHddX = _stricmp(hb.kindFolder, "HddX:") == 0;
    const char *stagingFolder = onHddX ? "Hdd1:" : hb.kindFolder;

    for (int i = 0; i < hb.urlCount; ++i)
    {
        char url[600];
        const bool fromPhone = IsPhoneFile(hb.urls[i]);
        if (hb.mirror[0] != '\0' && !fromPhone)
            _snprintf(url, sizeof(url), "%s/%s", hb.mirror, UrlFileName(hb.urls[i]));
        else
            _snprintf(url, sizeof(url), "%s", hb.urls[i]);
        url[sizeof(url) - 1] = '\0';

        char phase[64];
        if (hb.urlCount > 1)
        {
            char n1[16], n2[16];
            _snprintf(n1, sizeof(n1), "%d", i + 1);
            n1[sizeof(n1) - 1] = '\0';
            _snprintf(n2, sizeof(n2), "%d", hb.urlCount);
            n2[sizeof(n2) - 1] = '\0';
            TrFormat(phase, sizeof(phase), STR_DOWNLOADING_PART_OF, n1, n2);
        }
        else
            TrFormat(phase, sizeof(phase), STR_LIB_DOWNLOADING);
        phase[sizeof(phase) - 1] = '\0';
        SetActivePhase(phase, 0, 1, i, hb.urlCount, (float)i / (float)hb.urlCount);

        dprintf("[homebrew] %s: %s\n", hb.title, url);
        if (onHddX)
        {
            HomebrewStagingPath(hb.kindFolder, hb.urls[i], archive, sizeof(archive));
            remove(archive); // one left where it used to wait
        }
        HomebrewStagingPath(stagingFolder, hb.urls[i], archive, sizeof(archive));

        int status = 0;
        if (fromPhone)
        {
            // Here before the job was. Gone, if the drive's been cleared since.
            if (FileSizeOf(archive) == 0)
            {
                dprintf("[homebrew] the file sent for it isn't in %s any more\n", stagingFolder);
                SetResult(result, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_UNPACK_IT), Tr(STR_NOTHING_WAS_INSTALLED));
                return;
            }
            status = 200;
        }
        else if (_strnicmp(url, "http://", 7) == 0)
        {
            // The LAN mirror: no Range, so always from the start.
            remove(archive);
            status = HttpDownloadPlain(url, archive, WorkerDownloadProgress);
        }
        else if ((status = FollowRedirects(url, fetchUrl, sizeof(fetchUrl))) == 200)
        {
            const unsigned long long staged = FileSizeOf(archive);
            char range[64];

            if (staged > 0)
            {
                _snprintf(range, sizeof(range), "Range: bytes=%I64u-\r\n", staged);
                range[sizeof(range) - 1] = '\0';
                dprintf("[homebrew] %I64u bytes of %s are already here - asking for the rest\n", staged,
                        UrlFileName(url));
            }

            g_progressBase = staged; // so the bar carries on rather than restarting
            status = httpRequestHTTPS(fetchUrl, HTTP_GET, NULL, staged > 0 ? range : NULL, archive, NULL, NULL, true,
                                      NULL, 0, dprintf, 0, WorkerDownloadProgress, staged > 0);
            g_progressBase = 0;

            // 416 is the server saying there is nothing past what's here:
            // the archive was already whole when it stopped, and only the
            // unpacking is left. Anything else that isn't the range asked
            // for - a server that ignored Range and answered 200, which
            // httpRequestHTTPS refuses to append over a partial file -
            // starts the download over, once.
            if (staged > 0 && status == 416)
            {
                dprintf("[homebrew] %s was already complete\n", UrlFileName(url));
                status = 200;
            }
            else if (staged > 0 && status != 200 && status != 206 && status != HTTP_STATUS_CANCELLED &&
                     !ActiveJobCancelled())
            {
                dprintf("[homebrew] couldn't carry on (status %d) - fetching %s from the start\n", status,
                        UrlFileName(url));
                remove(archive);
                status = httpRequestHTTPS(fetchUrl, HTTP_GET, NULL, NULL, archive, NULL, NULL, true, NULL, 0, dprintf, 0,
                                          WorkerDownloadProgress);
            }
        }

        if (status != 200 && status != 206)
        {
            // What came down is kept unless the user gave up on it, or the
            // server says this URL will never deliver: a pause, the app
            // closing or a dropped connection all leave a partial the next
            // run carries on from.
            const bool cancelled = (status == HTTP_STATUS_CANCELLED || ActiveJobCancelled());
            if (status == 403 || status == 404 || (cancelled && !ActiveJobStoppingForNow()))
                remove(archive);
            else
                dprintf("[homebrew] keeping %I64u bytes of %s for next time\n", FileSizeOf(archive),
                        UrlFileName(url));

            if (cancelled)
            {
                SetResult(result, QUEUE_OUTCOME_CANCELLED, Tr(STR_CANCELLED),
                          i == 0 ? Tr(STR_NOTHING_WAS_INSTALLED) : Tr(STR_ITS_FIRST_PARTS_ARE_INSTALLED));
            }
            else if (status == 403 && hb.mirror[0] == '\0' && strstr(url, "consolemods.org") != NULL)
            {
                // Omni360 is allowed through the bot protection by its user
                // agent, so a 403 now means that arrangement has lapsed
                // rather than that it was never there.
                SetResult(result, QUEUE_OUTCOME_FAILED, Tr(STR_REFUSED_BY_CONSOLEMODS),
                          Tr(STR_CONSOLEMODS_ORG_TURNED_THIS_DOWNLOAD));
            }
            else
            {
                char detail[160];
                char code[16];
                _snprintf(code, sizeof(code), "%d", status);
                code[sizeof(code) - 1] = '\0';
                TrFormat(detail, sizeof(detail), status > 0 ? STR_SERVER_SAID : STR_SERVER_ERROR, UrlFileName(url), code);
                detail[sizeof(detail) - 1] = '\0';
                SetResult(result, QUEUE_OUTCOME_FAILED, Tr(STR_DOWNLOAD_FAILED), detail);
            }
            return;
        }

        // Short of the size the Store gave: the transfer ended early without
        // saying so - the PC helper taking over part way through a resumed
        // one answers 206 as if it were whole. Kept, so installing it again
        // asks for the rest, rather than unpacked into "not a 7z archive"
        // (issue #198). Longer than that is no good to carry on from.
        // The LAN mirror's files aren't held to it.
        const unsigned long long got = FileSizeOf(archive);
        const unsigned long long want = hb.sizes[i] > 0 ? hb.sizes[i] : i == 0 ? hb.size : 0;
        if (want > 0 && got != want && _strnicmp(url, "http://", 7) != 0)
        {
            dprintf("[homebrew] %s came down as %I64u bytes of %I64u - %s\n", UrlFileName(url), got, want,
                    got < want ? "keeping it to carry on from" : "throwing it away");
            if (got > want)
                remove(archive);
            char detail[160];
            TrFormat(detail, sizeof(detail), got < want ? STR_DOWNLOAD_ENDED_EARLY : STR_DOWNLOAD_TOO_BIG,
                     UrlFileName(url));
            detail[sizeof(detail) - 1] = '\0';
            SetResult(result, QUEUE_OUTCOME_FAILED, Tr(STR_DOWNLOAD_FAILED), detail);
            return;
        }

        // A port released as the .xex itself, or as loose files: saved as it
        // is, under its own name.
        if (UrlIsBareFile(hb.urls[i]))
        {
            char saved[700];
            _snprintf(saved, sizeof(saved), "%s\\%s", dest, UrlFileName(hb.urls[i]));
            saved[sizeof(saved) - 1] = '\0';
            CreateDirectoryA(dest, NULL);
            remove(saved);
            if (!MoveFileA(archive, saved))
            {
                dprintf("[homebrew] couldn't move %s to %s (error %lu)\n", archive, saved, GetLastError());
                remove(archive);
                SetResult(result, QUEUE_OUTCOME_FAILED, Tr(STR_DOWNLOAD_FAILED), ZipResultText(ZIP_WRITE_FAILED));
                return;
            }
            continue;
        }

        g_unpackFile = i + 1;
        g_unpackFiles = hb.urlCount;
        SetActivePhase(Tr(STR_UNPACKING), 0, 1, i + 1, hb.urlCount, 0.0f);
        int leftOut = 0;
        const char *unpackFolder = hb.unpack[0] != '\0' ? hb.unpack : hb.folder;
        // The ConsoleMods wiki's own uploads, the xefu packs among them, are
        // zips rather than the repo's .7z archives.
        const bool isZip = UrlIsZip(hb.urls[i]);
        // A port copy (Featured.h) that names no folder, or a .7z, whose
        // unpacker doesn't take the names with a * in them: the game's is the one
        // its .xex is in, and the packer's readme and links around it are
        // left out - and their folder, whose name can be too long for the
        // drive (Mario Kart Wii's is 50 characters).
        char xexFolder[600];
        if (fromPhone && (hb.unpack[0] == '\0' || !isZip))
        {
            if (isZip ? ZipXexFolder(archive, xexFolder, sizeof(xexFolder))
                      : SevenZipXexFolder(archive, xexFolder, sizeof(xexFolder)))
                unpackFolder = xexFolder[0] != '\0' ? xexFolder : NULL;
            dprintf("[homebrew] the game's .xex is %s\n", xexFolder[0] != '\0' ? "in a folder" : "at the top, or not found");
        }
        const ZipResult zipped =
            isZip ? ExtractZip(archive, dest, unpackFolder, WorkerUnpackProgress, &leftOut, onHddX) : ZIP_OK;
        const SevenZipResult unpacked =
            isZip ? (zipped == ZIP_OK ? SEVEN_ZIP_OK : zipped == ZIP_CANCELLED ? SEVEN_ZIP_CANCELLED : SEVEN_ZIP_CORRUPT)
                  : ExtractSevenZip(archive, dest, unpackFolder, WorkerUnpackProgress, &leftOut);
        skippedNames += leftOut;

        if (unpacked == SEVEN_ZIP_CANCELLED)
        {
            // Stopped during the unpacking, with the whole archive on the
            // drive. Set aside for now, that is worth keeping: carrying on
            // asks for a range past its end, is told 416, and unpacks what is
            // already here without fetching any of it again.
            const bool givenUp = !ActiveJobStoppingForNow();
            if (givenUp)
                remove(archive);
            const bool takenAway = givenUp && newFolder && i == 0 && !onHddX;
            if (takenAway)
                RemoveUnfinishedFolder(dest);
            SetResult(result, QUEUE_OUTCOME_CANCELLED, Tr(STR_CANCELLED),
                      Tr(takenAway ? STR_NOTHING_WAS_INSTALLED : STR_SOME_OF_ITS_FILES_MAY));
            return;
        }

        if (onHddX && (zipped == ZIP_WRITE_FAILED || zipped == ZIP_BAD_READ_BACK))
        {
            // The zip is good and where it went isn't: kept, for once that's
            // been erased and set up again, which the next try offers.
            dprintf("[homebrew] the emulator's files won't go on HddX - keeping the zip\n");
            // Every file is there, one of them wrong: without this one it
            // counts as missing, rather than as ready to play.
            if (zipped == ZIP_BAD_READ_BACK)
                remove("HddX:\\Compatibility\\xbox.xex");
            NoteXefuInstall(false);
            SetResult(result, QUEUE_OUTCOME_FAILED, Tr(STR_EMULATOR_WOULDNT_WRITE), Tr(STR_EMULATOR_START_A_GAME));
            return;
        }

        remove(archive); // unpacked, or no good - either way it is spent
        if (unpacked != SEVEN_ZIP_OK)
        {
            if (newFolder && i == 0 && !onHddX)
                RemoveUnfinishedFolder(dest);
            char detail[160];
            _snprintf(detail, sizeof(detail), "%s: %s.", UrlFileName(url),
                      isZip ? ZipResultText(zipped) : SevenZipResultText(unpacked));
            detail[sizeof(detail) - 1] = '\0';
            SetResult(result, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_UNPACK_IT), detail);
            return;
        }
    }

    // Which .xex to start, when the maker says: a port's folder may hold
    // several. Taken away when a release no longer says.
    NoteFolderGameExecutable(dest, hb.xex);
    if (onHddX)
        NoteXefuInstall(true);
    if (hb.gameCount > 0 && !FetchPortGame(job, dest, result))
        return;

    if (skippedNames > 0)
    {
        // Names longer than FATX's 42 characters, usually sample ROMs.
        char detail[160];
        char count[16];
        _snprintf(count, sizeof(count), "%d", skippedNames);
        count[sizeof(count) - 1] = '\0';
        TrFormat(detail, sizeof(detail), skippedNames == 1 ? STR_FILES_LEFT_OUT_ONE : STR_FILES_LEFT_OUT, count, dest);
        detail[sizeof(detail) - 1] = '\0';
        SetResult(result, QUEUE_OUTCOME_INSTALLED, Tr(STR_INSTALLED), detail);
        return;
    }
    SetResult(result, QUEUE_OUTCOME_INSTALLED, Tr(STR_INSTALLED), dest);
}

// A game from the PC is one download to whoever's watching, however many files
// it's in: the bar, the speed and the time left are the whole game's. Under
// the lock.
static void NoteLocalBytes(QueueJob &job, unsigned long long bytesDone)
{
    job.view.bytesDone = bytesDone;
    job.view.bytesTotal = job.local.size;
    MeterNote(job.meter, GetTickCount(), 1, bytesDone, job.local.size);
    SetJobProgress(job, job.local.size > 0 ? (float)((double)bytesDone / (double)job.local.size) : -1.0f);
}

static void LocalPhase(const char *phase, int fileIndex, int fileCount, unsigned long long bytesDone, bool found)
{
    EnterCriticalSection(&g_lock);
    if (g_activeSlot >= 0)
    {
        QueueJob &job = g_jobs[g_activeSlot];
        job.fileIndex = fileIndex;
        job.fileCount = fileCount;
        CopyText(job.view.phase, sizeof(job.view.phase),
                 (job.pauseRequested && !job.cancelRequested) ? Tr(STR_PAUSING) : phase);
        job.view.step = 0;
        job.view.stepCount = 1;
        if (found)
            MeterRebase(job.meter); // here since before a pause, so no part of the speed
        NoteLocalBytes(job, bytesDone);
    }
    LeaveCriticalSection(&g_lock);
}

static bool LocalProgress(unsigned long long bytesDone, unsigned long long, unsigned long long, unsigned long long)
{
    bool keepGoing = true;
    EnterCriticalSection(&g_lock);
    if (g_activeSlot >= 0)
    {
        NoteLocalBytes(g_jobs[g_activeSlot], g_progressBase + bytesDone);
        keepGoing = !JobShouldStop(g_jobs[g_activeSlot]);
    }
    LeaveCriticalSection(&g_lock);
    return keepGoing;
}

static void RunLocalTransfer(const QueueJob &job, JobResult &result)
{
    char dest[600];
    char errDetail[160];
    unsigned long long spaceNeeded = 0, spaceFree = 0;
    const LocalRunStatus st = RunLocalTransferJob(job.local, LocalProgress, ActiveJobCancelled, LocalPhase,
                                                  &g_progressBase,
                                                  dest, sizeof(dest), errDetail, sizeof(errDetail),
                                                  &spaceNeeded, &spaceFree);
    g_progressBase = 0;

    if (st == LOCAL_RUN_OK)
    {
        LocalTransferDone(job.local.id);
        SetResult(result, QUEUE_OUTCOME_INSTALLED, Tr(STR_INSTALLED), dest);
    }
    else if (st == LOCAL_RUN_CANCELLED)
    {
        // For good, it takes back what it copied; paused, or with the app
        // closing, that stays to carry on from.
        if (!ActiveJobStoppingForNow())
            LocalTransferStopped(job.local.id);
        SetResult(result, QUEUE_OUTCOME_CANCELLED, Tr(STR_CANCELLED), "");
    }
    else if (st == LOCAL_RUN_NO_SPACE)
    {
        LocalTransferFailed(job.local.id, "space");
        char detail[160];
        NoSpaceDetailForPath(dest, detail, sizeof(detail), spaceNeeded, spaceFree);
        SetResult(result, QUEUE_OUTCOME_NO_SPACE, Tr(STR_NOT_ENOUGH_SPACE), detail);
    }
    else
    {
        if (st == LOCAL_RUN_LOST)
            LocalTransferLost(job.local.id);
        else
            LocalTransferFailed(job.local.id, "failed");
        SetResult(result, QUEUE_OUTCOME_FAILED, Tr(STR_FAILED), errDetail);
    }
}

// Under the lock. The job's slot stays put while it's active - RemoveQueueJob
// refuses unfinished jobs - so the worker can write back to it afterwards.
//
// notify is whether it deserves a popup: not for a cancel, which the user did
// themselves, nor for the jobs failed alongside a refused one.
static void FinishJob(QueueJob &job, const JobResult &result, bool notify)
{
    // A pause stopped the transfer the same way a cancel would, but the job
    // isn't over: it goes back to the queue to wait for the word. Decided
    // here, under the lock, so no frame of the UI ever sees it finished -
    // one that did would raise a popup for a download that is only resting.
    if (result.outcome == QUEUE_OUTCOME_CANCELLED && job.pauseRequested && !job.cancelRequested && !g_shutdown)
    {
        job.state = QUEUE_PAUSED;
        job.view.phase[0] = '\0';
        // How far it got stays on the row (and in the file): the pieces
        // stay on the drive, and a bar emptied by Pause looks like losing them.
        SyncView(job);
        SaveQueueStateLocked();
        return;
    }

    job.state = QUEUE_FINISHED;
    job.outcome = result.outcome;
    job.finishedSeq = g_nextFinishedSeq++;
    job.handedOver = false;
    job.view.notify = notify;
    CopyText(job.view.resultText, sizeof(job.view.resultText), result.text);
    CopyText(job.view.resultDetail, sizeof(job.view.resultDetail), result.detail);
    job.view.phase[0] = '\0';
    SyncView(job);

    // A whole Arcade or indie game on the console now: if it came from the
    // PC helper's page, the helper drops it there and deletes its copy (an
    // entry that isn't on the page is left alone). One file of a pack, as the
    // indie runtime is, isn't the game.
    if (job.kind == QUEUE_JOB_DLC_PACK && job.pack.only[0] == '\0' && job.pack.item[0] != '\0' &&
        (result.outcome == QUEUE_OUTCOME_INSTALLED || result.outcome == QUEUE_OUTCOME_ALREADY_INSTALLED))
        PcHelperGameDone(job.pack.item, job.pack.filename);

    // One fewer job for the next run to pick up - unless this is the app
    // closing, which SaveQueueStateLocked sits out.
    SaveQueueStateLocked();
}

// Whose turn it is to download (TakeLine, in DownloadQueue.h).
struct DownloadLine
{
    CRITICAL_SECTION lock;
    bool oneAtATime;
    bool held[2];     // kept with the setting off too, for when it's turned on
    DWORD askedAt[2]; // when it was last told to wait; 0 when it isn't waiting
    int last;         // the lane that had it last
    DownloadLine() : oneAtATime(false), last(LANE_ADDONS)
    {
        InitializeCriticalSection(&lock);
        held[0] = held[1] = false;
        askedAt[0] = askedAt[1] = 0;
    }
};
static DownloadLine g_line;

void SetOneDownloadAtATime(bool on)
{
    EnterCriticalSection(&g_line.lock);
    g_line.oneAtATime = on;
    LeaveCriticalSection(&g_line.lock);
}

bool TakeLine(DownloadLane lane)
{
    const int other = lane == LANE_GAMES ? LANE_ADDONS : LANE_GAMES;
    const DWORD now = GetTickCount();
    EnterCriticalSection(&g_line.lock);
    // One that has stopped asking - its job paused or stopped - isn't waiting.
    const bool otherWaits = g_line.askedAt[other] != 0 && now - g_line.askedAt[other] < 4 * LINE_ASK_AGAIN_MS;
    const bool mine = !g_line.oneAtATime || (!g_line.held[other] && !(otherWaits && g_line.last == lane));
    if (mine)
    {
        g_line.held[lane] = true;
        g_line.last = lane;
        g_line.askedAt[lane] = 0;
    }
    else
    {
        if (g_line.askedAt[lane] == 0)
            dprintf("[queue] one download at a time: %s waiting\n", lane == LANE_GAMES ? "a game is" : "an add-on or app is");
        g_line.askedAt[lane] = now != 0 ? now : 1;
    }
    LeaveCriticalSection(&g_line.lock);
    return mine;
}

void LeaveLine(DownloadLane lane)
{
    EnterCriticalSection(&g_line.lock);
    g_line.held[lane] = false;
    LeaveCriticalSection(&g_line.lock);
}

bool LineInUse()
{
    EnterCriticalSection(&g_line.lock);
    const bool inUse = g_line.held[LANE_GAMES] || g_line.held[LANE_ADDONS];
    LeaveCriticalSection(&g_line.lock);
    return inUse;
}

static DWORD WINAPI WorkerEntry(LPVOID)
{
    // A copy of the job being run, so the long-running work reads its inputs
    // without holding the lock. Static, like g_members: only this thread
    // touches it, and it keeps a couple of KB off the worker's stack.
    static QueueJob work;

    for (;;)
    {
        int slot = -1;
        bool gameFirst = false; // something to do, but it's a game's turn

        EnterCriticalSection(&g_lock);

        if (g_shutdown)
        {
            LeaveCriticalSection(&g_lock);
            break;
        }

        // The oldest waiting job.
        for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
        {
            if (g_jobs[i].used && g_jobs[i].state == QUEUE_WAITING &&
                (slot < 0 || g_jobs[i].sequence < g_jobs[slot].sequence))
                slot = i;
        }
        if (slot >= 0 && !TakeLine(LANE_ADDONS))
        {
            slot = -1;
            gameFirst = true;
        }

        if (slot >= 0)
        {
            g_jobs[slot].state = QUEUE_ACTIVE;
            MeterReset(g_jobs[slot].meter);
            SyncView(g_jobs[slot]);
            g_activeSlot = slot;
            work = g_jobs[slot];
            CopyText(g_contentBasePath, sizeof(g_contentBasePath),
                     work.contentBase[0] != '\0' ? work.contentBase : g_settingsContentPath);
        }

        LeaveCriticalSection(&g_lock);

        if (slot < 0)
        {
            // Nothing to do until a job is added (or the app is leaving).
            WaitForSingleObject(g_wake, gameFirst ? LINE_ASK_AGAIN_MS : INFINITE);
            continue;
        }

        // A game's or a folder's name can have a '%' in it, which the log
        // would take for a format: see LogEscapePercent in parsing.h.
        char safe[400];
        dprintf("[queue] starting job %d: %s\n", work.id,
                LogEscapePercent(work.view.title, safe, sizeof(safe)) ? safe : "(long name)");

        JobResult result;
        SetResult(result, QUEUE_OUTCOME_FAILED, Tr(STR_FAILED), "");

        if (work.kind == QUEUE_JOB_DLC_PACK)
            RunDlcPack(work, result);
        else if (work.kind == QUEUE_JOB_HOMEBREW)
            RunHomebrew(work, result);
        else if (work.kind == QUEUE_JOB_LOCAL_TRANSFER)
            RunLocalTransfer(work, result);
        else
            RunTitleUpdate(work, result);
        LeaveLine(LANE_ADDONS);

        dprintf("[queue] job %d finished: %s - %s\n", work.id, result.text,
                LogEscapePercent(result.detail, safe, sizeof(safe)) ? safe : "(long detail)");

        EnterCriticalSection(&g_lock);

        // A cancel is the user's own doing - it gets no popup.
        FinishJob(g_jobs[slot], result, result.outcome != QUEUE_OUTCOME_CANCELLED);
        g_activeSlot = -1;

        // Refused keys: everything still waiting was queued with the same
        // keys and would be refused the same way, one slow round trip each.
        // Failed now, with one popup for the lot - the fix is in Settings,
        // and they can be queued again afterwards.
        if (result.outcome == QUEUE_OUTCOME_KEYS_REJECTED)
        {
            for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
            {
                if (g_jobs[i].used && g_jobs[i].state == QUEUE_WAITING &&
                    strcmp(g_jobs[i].authHeader, work.authHeader) == 0)
                    FinishJob(g_jobs[i], result, false);
            }
        }

        LeaveCriticalSection(&g_lock);
    }

    return 0;
}

// ---------------------------------------------------------------------------
// Public API - called from the UI thread
// ---------------------------------------------------------------------------

bool StartDownloadQueue(const char *contentBasePath)
{
    if (g_running)
        return true;

    InitializeCriticalSection(&g_lock);
    memset(g_jobs, 0, sizeof(g_jobs));
    CopyText(g_contentBasePath, sizeof(g_contentBasePath), contentBasePath);
    CopyText(g_settingsContentPath, sizeof(g_settingsContentPath), contentBasePath);

    g_wake = CreateEvent(NULL, FALSE, FALSE, NULL); // auto-reset
    if (g_wake == NULL)
    {
        dprintf("[queue] CreateEvent failed (%lu)\n", GetLastError());
        return false;
    }

    // 256KB of stack. The HTTP and TLS layers keep several KB of buffers on
    // the stack per request (DumpResponse's request text alone is 5KB), and
    // BearSSL's handshake needs its own; the default would be cutting it
    // close for no saving worth having.
    g_thread = CreateThread(NULL, 256 * 1024, WorkerEntry, NULL, CREATE_SUSPENDED, NULL);
    if (g_thread == NULL)
    {
        dprintf("[queue] CreateThread failed (%lu)\n", GetLastError());
        CloseHandle(g_wake);
        g_wake = NULL;
        return false;
    }

#ifdef _XBOX
    // Off the UI thread's core, so drawing a frame never holds up a socket
    // read. Hardware thread 4 is core 2's first; the disc install's
    // read-ahead uses 2, so the two never share a core either.
    XSetThreadProcessor(g_thread, 4);
#endif

    g_running = true;
    ResumeThread(g_thread);

    dprintf("[queue] download worker started\n");
    return true;
}

void SetDownloadQueueContentPath(const char *contentBasePath)
{
    if (g_running)
        EnterCriticalSection(&g_lock);
    CopyText(g_settingsContentPath, sizeof(g_settingsContentPath),
             contentBasePath != NULL ? contentBasePath : "");
    if (!g_running)
        CopyText(g_contentBasePath, sizeof(g_contentBasePath), g_settingsContentPath);
    if (g_running)
        LeaveCriticalSection(&g_lock);
}

bool StopDownloadQueue(DWORD timeoutMs)
{
    if (!g_running)
        return true;

    EnterCriticalSection(&g_lock);
    g_shutdown = true;
    for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
    {
        if (g_jobs[i].used && g_jobs[i].state != QUEUE_FINISHED)
            g_jobs[i].cancelRequested = true;
    }
    LeaveCriticalSection(&g_lock);

    SetEvent(g_wake);

    bool stopped = (WaitForSingleObject(g_thread, timeoutMs) == WAIT_OBJECT_0);
    if (stopped)
    {
        CloseHandle(g_thread);
        g_thread = NULL;
        g_running = false;
        dprintf("[queue] download worker stopped\n");
    }
    else
    {
        // Left running rather than killed: it's blocked on archive.org, and
        // the app is about to end anyway, which takes the thread with it.
        dprintf("[queue] download worker still busy after %lums - leaving anyway\n", timeoutMs);
    }

    return stopped;
}

// Under the lock. True if the same file is already waiting or downloading.
static bool AlreadyQueued(QueueJobKind kind, const char *filename)
{
    for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
    {
        const QueueJob &job = g_jobs[i];
        if (job.used && job.kind == kind && job.state != QUEUE_FINISHED &&
            strcmp(job.view.title, filename) == 0)
            return true;
    }
    return false;
}

// Under the lock. A free slot - or, when every slot is taken, the oldest
// finished job's, since a finished job is only there to be read.
static int FreeSlot()
{
    int oldestFinished = -1;

    for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
    {
        if (!g_jobs[i].used)
            return i;

        if (g_jobs[i].state == QUEUE_FINISHED && g_jobs[i].handedOver &&
            (oldestFinished < 0 || g_jobs[i].finishedSeq < g_jobs[oldestFinished].finishedSeq))
            oldestFinished = i;
    }

    return oldestFinished;
}

// paused is for jobs coming back from a previous run that were set aside
// then: everything else is queued ready to run.
static EnqueueResult Enqueue(QueueJobKind kind, const DlcRarMatch *pack, const TitleUpdateMatch *update,
                             const char *gameName, unsigned long titleId, const char *authHeader,
                             const HomebrewJobSpec *homebrew = NULL, bool paused = false,
                             const char *contentBase = NULL)
{
    if (!g_running)
        return ENQUEUE_UNAVAILABLE;

    // What the row is called, and what's checked for being queued already:
    // the pack's file - or for one file of a pack, its own name (gameName),
    // so it doesn't stand in for the whole pack - or the homebrew's title.
    const char *filename = (kind == QUEUE_JOB_HOMEBREW) ? homebrew->title
                           : (kind == QUEUE_JOB_DLC_PACK) ? (pack->only[0] != '\0' ? gameName : pack->filename)
                                                          : update->filename;

    EnterCriticalSection(&g_lock);

    if (AlreadyQueued(kind, filename))
    {
        LeaveCriticalSection(&g_lock);
        return ENQUEUE_ALREADY_QUEUED;
    }

    int slot = FreeSlot();
    if (slot < 0)
    {
        LeaveCriticalSection(&g_lock);
        return ENQUEUE_FULL;
    }

    QueueJob &job = g_jobs[slot];
    memset(&job, 0, sizeof(job));

    job.used = true;
    job.id = g_nextId++;
    job.sequence = g_nextSequence++;
    job.kind = kind;
    job.state = paused ? QUEUE_PAUSED : QUEUE_WAITING;
    job.pauseRequested = paused;
    job.outcome = QUEUE_OUTCOME_NONE;

    if (pack != NULL)
        job.pack = *pack;
    if (update != NULL)
        job.update = *update;
    if (homebrew != NULL)
        job.homebrew = *homebrew;
    CopyText(job.authHeader, sizeof(job.authHeader), authHeader);
    CopyText(job.contentBase, sizeof(job.contentBase), contentBase);

    job.view.titleId = titleId;
    CopyText(job.view.gameName, sizeof(job.view.gameName), gameName);
    CopyText(job.view.title, sizeof(job.view.title), filename);
    job.view.fraction = -1.0f;
    SyncView(job);
    SaveQueueStateLocked();

    LeaveCriticalSection(&g_lock);

    // Ask the PC to fetch this one ahead of the console reaching it, so it
    // goes on after the console is switched off and the console reads the
    // finished copy when it returns (issue #40). This also covers a job
    // restored from last time: the PC's copy may have been cleared, and
    // asking again costs one request. Only a whole archive routes through the
    // helper - a single member of a pack is read from its own URL, which
    // isn't the item/file shape the helper serves - and a paused job is left
    // until the user resumes it. Outside the lock: it starts a thread and may
    // touch the network.
    if (!paused && kind == QUEUE_JOB_DLC_PACK && pack->only[0] == '\0')
        PcHelperPrefetch(pack->item[0] != '\0' ? pack->item : AO_DLC_ITEM, pack->filename, authHeader);
    else if (!paused && kind == QUEUE_JOB_TITLE_UPDATE)
        PcHelperPrefetch(AO_TITLE_UPDATE_ITEM, update->filename, authHeader);

    SetEvent(g_wake);
    return ENQUEUE_ADDED;
}

EnqueueResult EnqueueDlcPack(const DlcRarMatch &pack, const char *gameName, unsigned long titleId,
                             const char *authHeader, const char *contentBase)
{
    return Enqueue(QUEUE_JOB_DLC_PACK, &pack, NULL, gameName, titleId, authHeader, NULL, false, contentBase);
}

EnqueueResult EnqueueTitleUpdate(const TitleUpdateMatch &update, const char *gameName, unsigned long titleId,
                                 const char *authHeader, const char *contentBase)
{
    return Enqueue(QUEUE_JOB_TITLE_UPDATE, NULL, &update, gameName, titleId, authHeader, NULL, false, contentBase);
}

EnqueueResult EnqueueLocalTransfer(const LocalTransferRequest &req)
{
    if (!g_running)
        return ENQUEUE_UNAVAILABLE;

    EnterCriticalSection(&g_lock);

    for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
    {
        if (g_jobs[i].used && g_jobs[i].state != QUEUE_FINISHED &&
            g_jobs[i].kind == QUEUE_JOB_LOCAL_TRANSFER &&
            strcmp(g_jobs[i].local.id, req.id) == 0)
        {
            LeaveCriticalSection(&g_lock);
            return ENQUEUE_ALREADY_QUEUED;
        }
    }

    // Sent again, or carried on with after the PC went away: the row of the
    // last try makes way for this one.
    for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
        if (g_jobs[i].used && g_jobs[i].state == QUEUE_FINISHED && g_jobs[i].handedOver &&
            g_jobs[i].kind == QUEUE_JOB_LOCAL_TRANSFER && strcmp(g_jobs[i].local.id, req.id) == 0)
            g_jobs[i].used = false;

    int slot = FreeSlot();
    if (slot < 0)
    {
        LeaveCriticalSection(&g_lock);
        return ENQUEUE_FULL;
    }

    QueueJob &job = g_jobs[slot];
    memset(&job, 0, sizeof(job));

    job.used = true;
    job.id = g_nextId++;
    job.sequence = g_nextSequence++;
    job.kind = QUEUE_JOB_LOCAL_TRANSFER;
    job.state = QUEUE_WAITING;
    job.outcome = QUEUE_OUTCOME_NONE;
    job.local = req;

    job.view.titleId = req.titleId[0] != '\0' ? strtoul(req.titleId, NULL, 16) : 0UL;
    CopyText(job.view.gameName, sizeof(job.view.gameName), req.name);
    CopyText(job.view.title, sizeof(job.view.title), req.name);
    job.view.bytesTotal = req.size;
    job.view.fraction = -1.0f;
    SyncView(job);

    LeaveCriticalSection(&g_lock);
    SetEvent(g_wake);
    return ENQUEUE_ADDED;
}

static EnqueueResult EnqueueHomebrewSpec(const HomebrewJobSpec &spec, bool paused, const char *authHeader)
{
    // The row's second line: where it's going.
    char where[600];
    _snprintf(where, sizeof(where), "%s\\%s", spec.kindFolder, spec.folder);
    where[sizeof(where) - 1] = '\0';
    // The keys only go with a port's game, to archive.org.
    const char *auth = spec.gameCount > 0 && authHeader != NULL ? authHeader : "";
    return Enqueue(QUEUE_JOB_HOMEBREW, NULL, NULL, where, 0, auth, &spec, paused);
}

EnqueueResult EnqueueHomebrew(const HomebrewJobSpec &spec, const char *authHeader)
{
    return EnqueueHomebrewSpec(spec, false, authHeader);
}

// ---------------------------------------------------------------------------
// Picking the queue back up
// ---------------------------------------------------------------------------

// One block's worth of what the file said, filled in a field at a time:
// either a job still to do, or - with finished set - a record of one that is
// already over, which goes back as a row and is never run.
struct RestoredJob
{
    int kind; // -1 until a "job=" or "done=" line says
    bool finished;
    DlcRarMatch pack;
    TitleUpdateMatch update;
    HomebrewJobSpec homebrew;
    char gameName[128];
    unsigned long titleId;
    char contentBase[512];
    bool paused;
    float progress; // how far it had got, 0..1; negative if the file didn't say

    // A record's own fields. A job builds its title from the pack or update
    // it names; a record has only what it was called at the time.
    char title[256];
    int outcome;
    char resultText[64];
    char resultDetail[160];
    bool told;
};

static void StartRestored(RestoredJob &job, int kind, bool finished)
{
    memset(&job, 0, sizeof(job));
    job.kind = kind;
    job.finished = finished;
    job.progress = -1.0f;
}

// What a "job=" or "done=" line names, or -1 for a kind this build doesn't
// know - a file written by a newer one.
static int RestoredKind(const char *value)
{
    if (strcmp(value, "dlc") == 0)
        return (int)QUEUE_JOB_DLC_PACK;
    if (strcmp(value, "update") == 0)
        return (int)QUEUE_JOB_TITLE_UPDATE;
    if (strcmp(value, "homebrew") == 0)
        return (int)QUEUE_JOB_HOMEBREW;
    return -1;
}

// A record of something that finished last time, put back as a row and
// nothing else.
//
// handedOver is the trap. A finished job that hasn't been handed over is one
// TakeFinishedQueueJob will give main.cpp, which raises its popup, clears
// haveAuth on refused keys and sets a library rescan going. Restoring last
// night's results without it would re-announce every one of them over the
// startup screen and rescan for each. These have been seen already.
static void RestoreFinishedRecord(const RestoredJob &rec)
{
    EnterCriticalSection(&g_lock);

    // The jobs still to do have first claim on the slots: they were restored
    // before this, and a record is only there to be read.
    const int slot = FreeSlot();
    if (slot < 0)
    {
        LeaveCriticalSection(&g_lock);
        return;
    }

    QueueJob &job = g_jobs[slot];
    memset(&job, 0, sizeof(job));

    job.used = true;
    job.id = g_nextId++;
    job.sequence = g_nextSequence++;
    job.finishedSeq = g_nextFinishedSeq++;
    job.kind = (QueueJobKind)rec.kind;
    job.state = QUEUE_FINISHED;
    job.outcome = (QueueOutcome)rec.outcome;
    job.handedOver = true;

    // Counted by this launch if it hasn't been counted by one before, and
    // either way it has been now. The save at the end of the restore is what
    // puts that in the file.
    job.told = true;

    job.view.titleId = rec.titleId;
    CopyText(job.view.gameName, sizeof(job.view.gameName), rec.gameName);
    CopyText(job.view.title, sizeof(job.view.title), rec.title);
    CopyText(job.view.resultText, sizeof(job.view.resultText), rec.resultText);
    CopyText(job.view.resultDetail, sizeof(job.view.resultDetail), rec.resultDetail);
    job.view.fraction = -1.0f;
    job.view.notify = false;
    SyncView(job);

    LeaveCriticalSection(&g_lock);

    if (!rec.told)
        NoteRestoredRecord(rec.outcome != QUEUE_OUTCOME_INSTALLED &&
                           rec.outcome != QUEUE_OUTCOME_ALREADY_INSTALLED);
}

// Queues what one block of the file described. The jobs go back in the order
// they were written, which is the order they were waiting in.
static void QueueRestored(const RestoredJob &job, const char *authHeader, int *queued)
{
    if (job.kind < 0)
        return;

    if (job.finished)
    {
        RestoreFinishedRecord(job);
        return;
    }

    EnqueueResult result = ENQUEUE_UNAVAILABLE;

    if (job.kind == QUEUE_JOB_DLC_PACK && job.pack.filename[0] != '\0')
        result = Enqueue(QUEUE_JOB_DLC_PACK, &job.pack, NULL, job.gameName, job.titleId, authHeader, NULL, job.paused,
                         job.contentBase);
    else if (job.kind == QUEUE_JOB_TITLE_UPDATE && job.update.filename[0] != '\0')
        result = Enqueue(QUEUE_JOB_TITLE_UPDATE, NULL, &job.update, job.gameName, job.titleId, authHeader, NULL,
                         job.paused, job.contentBase);
    else if (job.kind == QUEUE_JOB_HOMEBREW && job.homebrew.urlCount > 0)
        result = EnqueueHomebrewSpec(job.homebrew, job.paused, authHeader);
    else
        return;

    if (result == ENQUEUE_ADDED)
    {
        (*queued)++;
        // A paused one shows how far it had got, as it did before the app
        // closed. One that's waiting will say for itself once it starts.
        if (job.paused && job.progress >= 0.0f)
        {
            EnterCriticalSection(&g_lock);
            for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
            {
                QueueJob &q = g_jobs[i];
                if (q.used && q.id == g_nextId - 1)
                {
                    q.view.fraction = job.progress > 1.0f ? 1.0f : job.progress;
                    SyncView(q);
                }
            }
            LeaveCriticalSection(&g_lock);
        }
    }
    else
        dprintf("[queue] couldn't put a kept job back (%d)\n", (int)result);
}

void RestoreDownloadQueue(const char *authHeader)
{
    if (!g_running)
        return;

    char *text = ReadQueueStateFile(QUEUE_STATE_FILE);
    if (text == NULL)
        return;

    RestoredJob job;
    StartRestored(job, -1, false);

    int queued = 0;
    char *at = text, *key = NULL, *value = NULL;

    while (NextQueueStateLine(&at, &key, &value))
    {
        // A "job=" or "done=" line ends the block before it and starts the
        // next: one still to do, or a record of one that is over.
        if (strcmp(key, "job") == 0 || strcmp(key, "done") == 0)
        {
            QueueRestored(job, authHeader, &queued);
            StartRestored(job, RestoredKind(value), strcmp(key, "done") == 0);
            continue;
        }

        if (job.kind < 0)
            continue; // the header, or a kind this build doesn't know

        if (strcmp(key, "game") == 0)
            CopyText(job.gameName, sizeof(job.gameName), value);
        else if (strcmp(key, "titleid") == 0)
            job.titleId = strtoul(value, NULL, 16);
        else if (strcmp(key, "paused") == 0)
            job.paused = (atoi(value) != 0);
        else if (strcmp(key, "content") == 0)
            CopyText(job.contentBase, sizeof(job.contentBase), value);
        else if (strcmp(key, "progress") == 0)
            job.progress = atoi(value) / 1000.0f;
        else if (job.finished)
        {
            if (strcmp(key, "title") == 0)
                CopyText(job.title, sizeof(job.title), value);
            else if (strcmp(key, "outcome") == 0)
                job.outcome = atoi(value);
            else if (strcmp(key, "result") == 0)
                CopyText(job.resultText, sizeof(job.resultText), value);
            else if (strcmp(key, "detail") == 0)
                CopyText(job.resultDetail, sizeof(job.resultDetail), value);
            else if (strcmp(key, "told") == 0)
                job.told = (atoi(value) != 0);
        }
        else if (job.kind == QUEUE_JOB_DLC_PACK)
        {
            if (strcmp(key, "item") == 0)
                CopyText(job.pack.item, sizeof(job.pack.item), value);
            else if (strcmp(key, "only") == 0)
                CopyText(job.pack.only, sizeof(job.pack.only), value);
            else if (strcmp(key, "file") == 0)
                CopyText(job.pack.filename, sizeof(job.pack.filename), value);
            else if (strcmp(key, "size") == 0)
                job.pack.size = _strtoui64(value, NULL, 10);
            else if (strcmp(key, "score") == 0)
                job.pack.score = atoi(value);
            else if (strcmp(key, "pickof") == 0)
                job.pack.pickOf = atoi(value);
            else if (strcmp(key, "picks") == 0)
            {
                const char *p = value;
                for (int w = 0; w < MAX_DLC_MEMBERS / 32 && *p != '\0'; ++w)
                {
                    char *end = NULL;
                    job.pack.picks[w] = strtoul(p, &end, 16);
                    p = (end != NULL && *end == ',') ? end + 1 : (end != NULL ? end : p);
                    if (end == NULL || *end == '\0')
                        break;
                }
            }
        }
        else if (job.kind == QUEUE_JOB_TITLE_UPDATE)
        {
            if (strcmp(key, "file") == 0)
                CopyText(job.update.filename, sizeof(job.update.filename), value);
            else if (strcmp(key, "size") == 0)
                job.update.size = _strtoui64(value, NULL, 10);
            else if (strcmp(key, "score") == 0)
                job.update.score = atoi(value);
            else if (strcmp(key, "ver") == 0)
                job.update.version = atoi(value);
            else if (strcmp(key, "region") == 0)
                CopyText(job.update.region, sizeof(job.update.region), value);
        }
        else if (job.kind == QUEUE_JOB_HOMEBREW)
        {
            if (strcmp(key, "title") == 0)
                CopyText(job.homebrew.title, sizeof(job.homebrew.title), value);
            else if (strcmp(key, "kind") == 0)
                CopyText(job.homebrew.kindFolder, sizeof(job.homebrew.kindFolder), value);
            else if (strcmp(key, "folder") == 0)
                CopyText(job.homebrew.folder, sizeof(job.homebrew.folder), value);
            else if (strcmp(key, "mirror") == 0)
                CopyText(job.homebrew.mirror, sizeof(job.homebrew.mirror), value);
            else if (strcmp(key, "url") == 0 && job.homebrew.urlCount < HOMEBREW_MAX_URLS)
                CopyText(job.homebrew.urls[job.homebrew.urlCount++], sizeof(job.homebrew.urls[0]), value);
            else if (strcmp(key, "size") == 0)
                job.homebrew.size = _strtoui64(value, NULL, 10);
            else if (strcmp(key, "url-size") == 0 && job.homebrew.urlCount > 0)
                job.homebrew.sizes[job.homebrew.urlCount - 1] = _strtoui64(value, NULL, 10); // the url before it
            else if (strcmp(key, "port-unpack") == 0)
                CopyText(job.homebrew.unpack, sizeof(job.homebrew.unpack), value);
            else if (strcmp(key, "port-xex") == 0)
                CopyText(job.homebrew.xex, sizeof(job.homebrew.xex), value);
            else if (strcmp(key, "port-url") == 0 && job.homebrew.gameCount < PORT_GAME_FILES_MAX)
                CopyText(job.homebrew.games[job.homebrew.gameCount++].url, sizeof(job.homebrew.games[0].url), value);
            else if (job.homebrew.gameCount > 0 && strncmp(key, "port-", 5) == 0)
            {
                // The rest of the file whose port-url came last.
                PortGameFile &game = job.homebrew.games[job.homebrew.gameCount - 1];
                if (strcmp(key, "port-take") == 0)
                    CopyText(game.types, sizeof(game.types), value);
                else if (strcmp(key, "port-as") == 0)
                    CopyText(game.saveAs, sizeof(game.saveAs), value);
                else if (strcmp(key, "port-size") == 0)
                    game.size = strtoul(value, NULL, 10);
                else if (strcmp(key, "port-crc") == 0)
                    game.crc = strtoul(value, NULL, 16);
                else if (strcmp(key, "port-zip") == 0)
                    game.zipSize = _strtoui64(value, NULL, 10);
            }
        }
    }

    QueueRestored(job, authHeader, &queued); // the last block has no "job=" after it
    free(text);

    // What is in memory now is what the file should say. Adding a job writes
    // it, but putting a record back doesn't - and the records come after the
    // jobs, so the last write of the restore would otherwise have left them
    // all out.
    EnterCriticalSection(&g_lock);
    SaveQueueStateLocked();
    LeaveCriticalSection(&g_lock);

    if (queued > 0)
        dprintf("[queue] picked %d job%s back up from last time\n", queued, queued == 1 ? "" : "s");
}

// Display order: active, then waiting by sequence, then finished newest first.
static int DisplayRank(const QueueJob &job)
{
    switch (job.state)
    {
    case QUEUE_ACTIVE:  return 0;
    case QUEUE_WAITING: return 1;
    case QUEUE_PAUSED:  return 2; // still the queue's, just not moving
    default:            return 3; // finished
    }
}

static bool ListsBefore(const QueueJob &a, const QueueJob &b)
{
    int ra = DisplayRank(a), rb = DisplayRank(b);
    if (ra != rb)
        return ra < rb;
    if (ra == 3)
        return a.finishedSeq > b.finishedSeq;
    return a.sequence < b.sequence;
}

int SnapshotDownloadQueue(QueueJobSnapshot *out, int maxJobs)
{
    if (!g_running || out == NULL || maxJobs <= 0)
        return 0;

    int order[MAX_QUEUE_JOBS];
    int count = 0;

    EnterCriticalSection(&g_lock);

    for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
    {
        if (!g_jobs[i].used)
            continue;

        // Insertion sort - there are at most 32.
        int at = count;
        while (at > 0 && ListsBefore(g_jobs[i], g_jobs[order[at - 1]]))
        {
            order[at] = order[at - 1];
            at--;
        }
        order[at] = i;
        count++;
    }

    if (count > maxJobs)
        count = maxJobs;

    for (int i = 0; i < count; ++i)
    {
        QueueJob &job = g_jobs[order[i]];
        out[i] = job.view;
        out[i].bytesPerSec = out[i].secondsLeft = 0;
        if (job.state == QUEUE_ACTIVE && (job.view.bytesDone > 0 || job.view.bytesTotal > 0))
            MeterRead(job.meter, GetTickCount(),
                      job.view.bytesTotal > job.view.bytesDone ? job.view.bytesTotal - job.view.bytesDone : 0,
                      &out[i].bytesPerSec, &out[i].secondsLeft);
        // The PC helper: an Arcade game, whole DLC pack or port's game coming
        // through it now, or fetched ahead while it waits. (One job runs at a
        // time, so a routed transfer going is this one's.) A game sent from
        // the PC's page comes no other way.
        out[i].viaPc = job.state == QUEUE_ACTIVE &&
                       (job.kind == QUEUE_JOB_LOCAL_TRANSFER ||
                        ((job.kind == QUEUE_JOB_DLC_PACK ||
                          (job.kind == QUEUE_JOB_HOMEBREW && job.homebrew.gameCount > 0)) &&
                         PcHelperTransferActive()));
        out[i].pcKnown = false;
        if ((job.state == QUEUE_WAITING || job.state == QUEUE_PAUSED) && job.kind == QUEUE_JOB_DLC_PACK &&
            job.pack.only[0] == '\0')
            out[i].pcKnown = PcHelperAheadPercent(job.pack.item[0] != '\0' ? job.pack.item : "msx360gcdlc",
                                                  job.pack.filename, &out[i].pcPercent);
    }

    LeaveCriticalSection(&g_lock);

    return count;
}

int PendingDownloadCount()
{
    if (!g_running)
        return 0;

    int pending = 0;

    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
    {
        if (g_jobs[i].used && g_jobs[i].state != QUEUE_FINISHED)
            pending++;
    }
    LeaveCriticalSection(&g_lock);

    return pending;
}

int RunnableDownloadCount()
{
    if (!g_running)
        return 0;

    int running = 0;

    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
    {
        // An active job being paused is still counted: the transfer hasn't
        // stopped yet, and it drops out of this the moment it has.
        if (g_jobs[i].used && (g_jobs[i].state == QUEUE_WAITING || g_jobs[i].state == QUEUE_ACTIVE))
            running++;
    }
    LeaveCriticalSection(&g_lock);

    return running;
}

// What a pack that was paused had downloaded, now that it's cancelled: a solid
// one's is gigabytes. One that's running deletes its own, in RunDlcPack.
struct ForgottenPack
{
    DlcRarMatch pack;
    char contentBase[512];
};

static void ForgetPackBehind(void *with)
{
    ForgottenPack *f = (ForgottenPack *)with;
    ForgetDlcDownload(f->pack, NULL, f->contentBase);
    free(f);
}

void CancelQueueJob(int id)
{
    if (!g_running)
        return;

    ForgottenPack *forget = NULL;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
    {
        QueueJob &job = g_jobs[i];
        if (!job.used || job.id != id)
            continue;

        // Set first, and in every case: it is what tells FinishJob this is a
        // cancel rather than a pause, for a job that was paused already.
        job.cancelRequested = true;

        if (job.state == QUEUE_WAITING || job.state == QUEUE_PAUSED)
        {
            if (job.kind == QUEUE_JOB_LOCAL_TRANSFER)
                LocalTransferStopped(job.local.id); // behind this, on a thread of its own
            if (job.kind == QUEUE_JOB_DLC_PACK && job.pack.only[0] == '\0')
                PcHelperForget(job.pack.item[0] != '\0' ? job.pack.item : "msx360gcdlc", job.pack.filename);
            if (job.kind == QUEUE_JOB_HOMEBREW && IsPhoneFile(job.homebrew.urls[0]))
            {
                // Nothing else would ever pick up a file sent for this one.
                char sent[600];
                PhoneFilePath(job.homebrew.kindFolder, job.homebrew.urls[0], sent, sizeof(sent));
                remove(sent);
            }
            if (job.kind == QUEUE_JOB_DLC_PACK && (forget = (ForgottenPack *)malloc(sizeof(*forget))) != NULL)
            {
                forget->pack = job.pack;
                CopyText(forget->contentBase, sizeof(forget->contentBase),
                         job.contentBase[0] != '\0' ? job.contentBase : g_settingsContentPath);
            }

            // Never started, or not running now, so it can finish right here.
            JobResult result;
            SetResult(result, QUEUE_OUTCOME_CANCELLED, Tr(STR_CANCELLED), Tr(STR_NOTHING_WAS_INSTALLED));
            FinishJob(job, result, false);
        }
        break; // an active job's worker finishes it
    }
    LeaveCriticalSection(&g_lock);
    if (forget != NULL)
        RunBehind(ForgetPackBehind, forget);
}

void PauseQueueJob(int id)
{
    if (!g_running)
        return;

    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
    {
        QueueJob &job = g_jobs[i];
        if (!job.used || job.id != id || job.state == QUEUE_FINISHED || job.state == QUEUE_PAUSED)
            continue;

        job.pauseRequested = true;

        if (job.state == QUEUE_WAITING)
        {
            // Nothing is in flight, so it is paused as of now - keeping
            // whatever it had got to before, if it had.
            job.state = QUEUE_PAUSED;
            SyncView(job);
            SaveQueueStateLocked();
        }
        else
        {
            // The transfer stops at its next progress report; until then it
            // is still downloading, and the row says so rather than claiming
            // a pause that hasn't happened yet. FinishJob sets the state.
            CopyText(job.view.phase, sizeof(job.view.phase), Tr(STR_PAUSING));
            SaveQueueStateLocked(); // saved as paused in case the app closes meanwhile
        }
        break;
    }
    LeaveCriticalSection(&g_lock);
}

void ResumeQueueJob(int id)
{
    if (!g_running)
        return;

    bool woken = false;
    // Copied under the lock, asked for after it (issue #40): resuming is
    // queueing again, so the PC fetches ahead as it would for a fresh job.
    char fetchItem[64] = "";
    char fetchFile[DLC_RAR_FILENAME_LEN] = "";
    char fetchAuth[IAS3_AUTH_HEADER_MAX] = "";

    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
    {
        QueueJob &job = g_jobs[i];
        if (!job.used || job.id != id)
            continue;

        if (job.state == QUEUE_PAUSED)
        {
            job.pauseRequested = false;
            job.state = QUEUE_WAITING;

            // Back of the queue, not its old place: the jobs that waited
            // their turn all along shouldn't be overtaken by one that was
            // set aside.
            job.sequence = g_nextSequence++;
            SyncView(job);
            SaveQueueStateLocked();
            woken = true;
            if (job.kind == QUEUE_JOB_DLC_PACK && job.pack.only[0] == '\0')
            {
                CopyText(fetchItem, sizeof(fetchItem), job.pack.item[0] != '\0' ? job.pack.item : AO_DLC_ITEM);
                CopyText(fetchFile, sizeof(fetchFile), job.pack.filename);
                CopyText(fetchAuth, sizeof(fetchAuth), job.authHeader);
            }
            else if (job.kind == QUEUE_JOB_TITLE_UPDATE)
            {
                CopyText(fetchItem, sizeof(fetchItem), AO_TITLE_UPDATE_ITEM);
                CopyText(fetchFile, sizeof(fetchFile), job.update.filename);
                CopyText(fetchAuth, sizeof(fetchAuth), job.authHeader);
            }
        }
        else if (job.state == QUEUE_ACTIVE && job.pauseRequested)
        {
            // Changed their mind before the transfer noticed - it never
            // stopped, so there is nothing to start again.
            job.pauseRequested = false;
            job.view.phase[0] = '\0';
            SaveQueueStateLocked();
        }
        break;
    }
    LeaveCriticalSection(&g_lock);

    if (fetchFile[0] != '\0')
        PcHelperPrefetch(fetchItem, fetchFile, fetchAuth);
    if (woken)
        SetEvent(g_wake);
}

void RemoveQueueJob(int id)
{
    if (!g_running)
        return;

    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
    {
        QueueJob &job = g_jobs[i];
        // Only once it's been handed over, so its popup and the refresh it
        // triggers can't be lost. main.cpp takes finished jobs at the top of
        // every frame, before it reads the controller, so in practice that is
        // always true by the time anyone can press the button.
        if (job.used && job.id == id && job.state == QUEUE_FINISHED && job.handedOver)
        {
            job.used = false;

            // Now that a finished job is kept, clearing its row is a change
            // to what the file holds. It wasn't before, which is why this
            // didn't write it.
            SaveQueueStateLocked();
            break;
        }
    }
    LeaveCriticalSection(&g_lock);
}

bool TakeFinishedQueueJob(QueueJobSnapshot *out)
{
    if (!g_running || out == NULL)
        return false;

    int found = -1;

    EnterCriticalSection(&g_lock);

    // Oldest first - the quiet ones included. They get no popup, but their
    // files may still have changed what's on disk.
    for (int i = 0; i < MAX_QUEUE_JOBS; ++i)
    {
        const QueueJob &job = g_jobs[i];
        if (job.used && job.state == QUEUE_FINISHED && !job.handedOver &&
            (found < 0 || job.finishedSeq < g_jobs[found].finishedSeq))
            found = i;
    }

    if (found >= 0)
    {
        *out = g_jobs[found].view;
        g_jobs[found].handedOver = true;
    }

    LeaveCriticalSection(&g_lock);

    return found >= 0;
}

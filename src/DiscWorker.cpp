/*
FILE : DiscWorker.cpp
PROJECT : Omni360
DESCRIPTION : Watches the disc drive and installs discs as Games on Demand, on
              a worker thread. See DiscWorker.h.
*/

#include "DiscWorker.h"
#include "Strings.h" // Tr() - every string the UI shows
#include "DiscSource.h"
#include "ImageSource.h"
#include "GodConvert.h"
#include "ReadAhead.h"
#include "ArchiveOrgDLC.h" // DriveFreeSpace
#include "downloadFile.h"  // FormatBytes
#include "TransferMeter.h" // the speed and time left on the Queue
#include "StoreArt.h"      // FetchTitleIcon
#include "QueueState.h"
#include "GameInstaller.h" // folder games
#include "OutputConsole.h"

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The system controller, through the kernel. Command 0x0A asks for the disc
// tray's state, answered in the second byte of the reply. The XDK's
// xboxkrnl.lib exports it, though no header declares it.
extern "C" VOID HalSendSMCMessage(LPVOID input, LPVOID output);

// XAM's drive speed control, exported by the XDK's xapilib.lib but declared
// in no header; one DWORD, by community headers. What the values do isn't
// documented anywhere reliable, so it was measured on hardware - 48MB read
// from the inner edge of a game partition after each:
//
//   nothing set, 0, 1   about 1.6 MB/s - the drive's quiet range
//   2                   2.99 MB/s
//   3                   4.89 MB/s
//   4                   6.59 MB/s - the XDK's figure for the inner edge at
//                       full speed is 6.8 MB/s, so this is the top
//
// Left alone, a raw read of a game disc runs in that quiet range, which is
// why installs averaged 2.3 MB/s - slower than the XDK's 2.4x minimum for a
// game disc, and a third of Aurora's Disc to GOD.
extern "C" DWORD XamSetDvdSpindleSpeed(DWORD speed);

// The quiet speed an install and a disc going in put the drive back to.
// Not 0: the drive refuses it, 0xC000000D (STATUS_INVALID_PARAMETER), so
// every reset to 0 went nowhere and the drive stayed at full speed after an
// install, or after a disc went in. 0 had measured the same as never setting
// a speed - because it never was set. 1 measured that quiet range too.
#define SPINDLE_SPEED_NORMAL   DISC_SPEED_SLOWEST

// The speed for installs, from Settings - full unless lowered for a disc that
// won't read at it.
static volatile LONG g_spindleSpeed = DISC_SPEED_FULL;

void SetDiscReadSpeed(int speed)
{
    if (speed < DISC_SPEED_SLOWEST) speed = DISC_SPEED_SLOWEST;
    if (speed > DISC_SPEED_FULL) speed = DISC_SPEED_FULL;
    InterlockedExchange(&g_spindleSpeed, speed);
}
#define SPINDLE_SETTLE_MS      3000

// Back to the drive's quiet range. Only ever called with the drive open; see
// where the install puts it back. when says what for, in the log. settle
// waits for the drive to actually change speed, which the install does
// before closing the drive out from under the command - a probe about to
// read the disc has no need to wait, and three seconds on every disc going
// in would be felt.
static void ResetSpindleSpeed(const char *when, bool settle)
{
    const DWORD result = XamSetDvdSpindleSpeed(SPINDLE_SPEED_NORMAL);
    dprintf("[disc] spindle back to %d %s -> 0x%08lX\n", SPINDLE_SPEED_NORMAL, when, (unsigned long)result);
    if (settle)
        Sleep(SPINDLE_SETTLE_MS);
}

// The file manager copying off the disc (FileJobs.cpp): the install's speed
// for the copy, and the quiet one after - unless an install is still reading
// the disc, which put it up itself and puts it back when it's done.
void SpinDiscForCopy()
{
    const DWORD speed = (DWORD)g_spindleSpeed;
    const DWORD result = XamSetDvdSpindleSpeed(speed);
    dprintf("[disc] spindle to speed %lu for a file copy -> 0x%08lX\n", (unsigned long)speed, (unsigned long)result);
    Sleep(SPINDLE_SETTLE_MS);
}

void QuietDiscAfterCopy()
{
    DiscInfo info;
    GetDiscInfo(&info);
    if (info.installing)
        return;
    ResetSpindleSpeed("after a file copy", false);
}

#define TRAY_POLL_MS        500
#define SETTLE_MS           2500   // after the tray moves, before reading the disc
// How long after the tray moves a disc that won't read yet keeps being tried.
// A disc that has just gone in can read at its start while its game partition
// still can't be - the console is still checking the disc - so a failure in
// that time means "not yet", not "can't".
#define SPIN_UP_TIMEOUT_MS  30000
#define PROBE_RETRY_MS      2000

// Room for the package beyond its own size, as the install used to check.
#define INSTALL_SPACE_MARGIN (4ULL * 1024 * 1024)

struct DiscJob
{
    bool used;       // the slot holds a job
    QueueJobSnapshot snap;
    TransferMeter meter; // snap's speed and time left, read off as it's copied out
    bool cancel;
    bool handedOver; // finished, and given to TakeFinishedDiscJob already
    bool told;       // a record, and already counted in a startup summary
    unsigned long mediaId;
    // The disc's own title ID, which RunInstall checks the drive against.
    // snap.titleId is the game's: on an add-on disc, its packages' - not the
    // installer's FFED2000 - so the Queue shows the game's name and cover.
    unsigned long discTitleId;
    // The games folder picked for it (Ask each time, issue #50); empty for
    // the games path.
    char gamesPath[256];
    // An ISO's own path, when that's what's being installed; empty for the
    // disc in the drive.
    char imagePath[512];
};

static CRITICAL_SECTION g_lock;
static HANDLE g_wake = NULL;
static HANDLE g_thread = NULL;
static bool g_running = false;
static bool g_shutdown = false;

static char g_gamesPath[512] = "";
static DiscInfo g_disc;

// Slots, not a list: a job stays where it is for its whole life, since the
// worker holds a pointer to the one it's running.
static DiscJob g_jobs[MAX_DISC_JOBS];
static int g_nextJobId = DISC_JOB_ID_BASE;

// ---------------------------------------------------------------------------
// The install marker
// ---------------------------------------------------------------------------
//
// Written before the first byte is copied and removed once the install has
// either finished or cleaned up after itself. Anything that ends the app
// mid-copy without either - the Guide button to the dashboard, the power, a
// crash - leaves it behind, and the next launch removes the partial package:
// half a game is never worth keeping, since an install can't be resumed.

void WriteInstallMarker(const char *gamesPath, const GodImageInfo &info, const char *name)
{
    FILE *f = fopen(INSTALL_MARKER_FILE, "w");
    if (f == NULL)
    {
        dprintf("[disc] couldn't write %s - an interrupted install won't be cleaned up automatically\n",
                INSTALL_MARKER_FILE);
        return;
    }
    fprintf(f, "%s\n%08lX\n%08lX\n%I64u\n%s\n", gamesPath, info.title.titleId, info.title.mediaId,
            info.outputSize, name);
    fclose(f);
}

void ClearInstallMarker()
{
    remove(INSTALL_MARKER_FILE);
}

bool IsDiscInstalled(const char *gamesPath, unsigned long titleId, unsigned long mediaId)
{
    // An Original Xbox package is named for its title ID, in 00005000 (see
    // GodConvert.h); a 360 disc's for its media ID, in 00007000.
    char headerPath[600];
    _snprintf(headerPath, sizeof(headerPath), "%s\\%08lX\\%s\\%08lX", gamesPath, titleId,
              mediaId == titleId ? "00005000" : "00007000", mediaId);
    headerPath[sizeof(headerPath) - 1] = '\0';

    FILE *f = fopen(headerPath, "rb");
    if (f == NULL)
        return false;
    fclose(f);
    return true;
}

// ---------------------------------------------------------------------------
// Watching the drive
// ---------------------------------------------------------------------------

// Opening the tray: the SMC message libxenon's xenon_smc_open_tray sends,
// on the same call as the tray state below and NightMode's power-off.
#define SMC_TRAY       0x8B
#define SMC_TRAY_OPEN  0x60
#define SMC_TRAY_CLOSE 0x62

// What the SMC's tray state reads (seen on a console, 2026-12-03): 0x62
// shut, 0x63 coming out, 0x60 out. As the worker last read it.
#define TRAY_STATE_OUT     0x60
#define TRAY_STATE_OPENING 0x63
static volatile LONG g_trayState = 0;
// Home's Y on the disc widget: 1 out, 2 in - sent by the worker, as the
// install's eject is. Sent from the UI thread the SMC dropped it
// (2026-12-03): the worker's tray polls share the channel.
static volatile LONG g_trayRequest = 0;

static volatile LONG g_ejectAfterInstall = 0;

void SetEjectAfterInstall(bool eject)
{
    InterlockedExchange(&g_ejectAfterInstall, eject ? 1 : 0);
}

static void OpenTray()
{
    unsigned char request[16];
    unsigned char reply[16];
    memset(request, 0, sizeof(request));
    memset(reply, 0, sizeof(reply));
    request[0] = SMC_TRAY;
    request[1] = SMC_TRAY_OPEN;
    dprintf("[disc] opening the tray - the install is done\n");
    // No reply buffer: the tray command has no answer, and asked for one the
    // call never returned - the tray came out, but this worker stopped there
    // for good (2026-12-03). The SMC's queries (the tray state) do answer.
    HalSendSMCMessage(request, NULL);
    (void)reply;
}

static int ReadTrayState()
{
    unsigned char request[16];
    unsigned char reply[16];
    memset(request, 0, sizeof(request));
    memset(reply, 0, sizeof(reply));
    request[0] = 0x0A;
    HalSendSMCMessage(request, reply);
    InterlockedExchange(&g_trayState, reply[1]);
    return reply[1];
}

bool DiscTrayOpen()
{
    const LONG state = g_trayState;
    return state == TRAY_STATE_OUT || state == TRAY_STATE_OPENING;
}

// Asks the worker; it sends it on its next turn. (xboxkrnl's export 36,
// HalOpenCloseODDTray, froze the console outright when called from Home -
// 2026-12-03 - so never that.)
void ToggleDiscTray()
{
    const bool open = DiscTrayOpen();
    dprintf("[disc] %s the tray, asked on Home (state 0x%02X)\n", open ? "closing" : "opening", (int)g_trayState);
    InterlockedExchange(&g_trayRequest, open ? 2 : 1);
    // Taken as done until the worker reads it again, so a second press
    // goes the other way rather than asking the same thing twice.
    InterlockedExchange(&g_trayState, open ? SMC_TRAY_CLOSE : TRAY_STATE_OUT);
    if (g_wake != NULL)
        SetEvent(g_wake);
}

// On the worker: the tray out or in, as Home asked.
static void SendTrayRequest(bool out)
{
    unsigned char request[16];
    unsigned char reply[16];
    memset(request, 0, sizeof(request));
    memset(reply, 0, sizeof(reply));
    request[0] = SMC_TRAY;
    request[1] = out ? SMC_TRAY_OPEN : SMC_TRAY_CLOSE;
    HalSendSMCMessage(request, NULL); // no answer to wait for - see OpenTray
    (void)reply;
    dprintf("[disc] tray %s sent\n", out ? "out" : "in");
}

// Under the lock.
static void SetDiscState(DiscState state)
{
    if (g_disc.state != state)
        g_disc.changeCount++;
    g_disc.state = state;
}

// What GodInspect found, in DiscInfo's terms - all but its state.
static void FillDiscInfo(GodResult result, const GodImageInfo &info, DiscInfo &disc)
{
    if (result == GOD_OK)
    {
        disc.titleId = info.title.titleId;
        disc.mediaId = info.title.mediaId;
        disc.discNumber = info.title.discNumber;
        disc.discCount = info.title.discCount;
        disc.regions = info.title.regions;
        disc.outputSize = info.outputSize;
        disc.contentDisc = !IsCompilationDisc(info.title.titleId) && GodIsContentDisc(info);
        disc.contentBytes = info.contentBytes;
        disc.contentTitleId = info.contentTitleId;
        memcpy(disc.name, info.title.name, sizeof(disc.name));
        disc.name[sizeof(disc.name) - 1] = '\0';
        disc.original = (info.title.contentType == GOD_CONTENT_XBOX_ORIGINAL);
        disc.reason[0] = '\0';
        return;
    }
    disc.titleId = 0;
    disc.contentDisc = false;
    disc.mediaId = 0;
    disc.name[0] = '\0';
    _snprintf(disc.reason, sizeof(disc.reason), "%s",
              result == GOD_NOT_A_DISC_IMAGE ? Tr(STR_NOT_A_360_GAME_DISC) : GodResultText(result));
    disc.reason[sizeof(disc.reason) - 1] = '\0';
}

void InspectImage(const char *path, DiscInfo *out)
{
    memset(out, 0, sizeof(*out));
    ImageSource image;
    GodImageInfo info;
    memset(&info, 0, sizeof(info));
    GodResult result = GOD_READ_FAILED;
    const DWORD started = GetTickCount();
    if (image.Open(path))
        result = GodInspect(&image, &info);
    FillDiscInfo(result, info, *out);
    out->state = result == GOD_OK ? DISC_READY : DISC_UNREADABLE;
    if (result == GOD_NOT_A_DISC_IMAGE)
    {
        _snprintf(out->reason, sizeof(out->reason), "%s", Tr(STR_ISO_NOT_A_GAME));
        out->reason[sizeof(out->reason) - 1] = '\0';
    }
    dprintf("[iso] read in %lu ms: %s, title %08lX, media %08lX, disc %u of %u\n", GetTickCount() - started,
            GodResultText(result), out->titleId, out->mediaId, out->discNumber, out->discCount);
}

// Reads the disc now in the drive. True once there's an answer: a game disc,
// or - on the last chance - one that can't be installed. False to try again:
// nothing would open (no disc, or still spinning up), or the game partition
// couldn't be read yet.
static bool ProbeDisc(bool lastChance)
{
    // Quietly: an empty drive fails every read, and its sector-by-sector
    // details only ever said "no disc". One line says it on the last try.
    DiscSource disc;
    if (!disc.Open(NULL))
    {
        if (lastChance)
            dprintf("[disc] nothing readable in the drive\n");
        return false;
    }

    // Nothing is installing here - the worker runs one thing at a time - so
    // whatever speed the drive is at isn't wanted. An install that ended
    // without putting it back leaves it raised until something opens the
    // drive again, which is here.
    ResetSpindleSpeed("for a disc going in", false);

    EnterCriticalSection(&g_lock);
    SetDiscState(DISC_READING);
    LeaveCriticalSection(&g_lock);

    GodImageInfo info;
    GodResult result = GodInspect(&disc, &info);

    // And again now it's been read, before the close - the drive only takes
    // a speed while it's open. A disc going in spun the drive right up and
    // left it there with Omni360 open (2026-11-14), the reset above
    // notwithstanding: the console checking the disc, or these reads, may
    // raise it after. (Those resets were to 0, which the drive refuses -
    // see SPINDLE_SPEED_NORMAL.)
    ResetSpindleSpeed("after reading the disc", true);
    disc.Close();

    if (result != GOD_OK && !lastChance)
    {
        dprintf("[disc] not readable yet (%s); trying again\n", GodResultText(result));
        return false; // still DISC_READING
    }

    EnterCriticalSection(&g_lock);
    FillDiscInfo(result, info, g_disc);
    if (result == GOD_OK)
    {
        SetDiscState(DISC_READY);
        g_disc.changeCount++; // a different game is a change even from READY to READY
    }
    else
        SetDiscState(DISC_UNREADABLE);
    LeaveCriticalSection(&g_lock);

    if (result == GOD_OK)
        dprintf("[disc] in the drive: %s, title %08lX, media %08lX, disc %u of %u, %I64u bytes to install\n",
                info.imageType, info.title.titleId, info.title.mediaId, info.title.discNumber,
                info.title.discCount, info.outputSize);
    else
        dprintf("[disc] in the drive, but not installable: %s\n", GodResultText(result));

    return true;
}

// ---------------------------------------------------------------------------
// Installing
// ---------------------------------------------------------------------------

// The tray, as the worker last acted on it. An ISO's install doesn't need
// the drive, so a disc can come and go during one: the tray is still watched,
// from the progress callback, and what went in is read once the install ends.
static int g_lastTray = 0;
static bool g_trayMoved = false;

// Whatever was in the drive may not be any more.
static void ForgetDisc()
{
    EnterCriticalSection(&g_lock);
    SetDiscState(DISC_NONE);
    g_disc.titleId = 0;
    g_disc.contentDisc = false;
    g_disc.mediaId = 0;
    LeaveCriticalSection(&g_lock);
}

static void WatchTrayDuringImage()
{
    static DWORD lastLook = 0;
    const DWORD now = GetTickCount();
    if (now - lastLook < TRAY_POLL_MS)
        return;
    lastLook = now;
    const LONG ask = InterlockedExchange(&g_trayRequest, 0);
    if (ask != 0)
        SendTrayRequest(ask == 1);
    const int tray = ReadTrayState();
    if (tray == g_lastTray)
        return;
    dprintf("[disc] tray state 0x%02X -> 0x%02X, during an ISO's install\n", g_lastTray, tray);
    g_lastTray = tray;
    g_trayMoved = true;
    ForgetDisc();
}

struct InstallProgress
{
    DiscJob *job;
    DWORD startTick;
    // A play disc's add-ons carry on from where its package left off, out
    // of both together, so the bar doesn't jump back. 0 total: the step's own.
    unsigned long long base, total;
    InstallProgress() : job(NULL), startTick(0), base(0), total(0) {}
};

// Called by GodConvert after every 816KB: the numbers for the Queue page, and
// whether to carry on.
static bool InstallProgressCallback(unsigned long long done, unsigned long long total, void *context)
{
    InstallProgress *p = (InstallProgress *)context;
    if (p->job->imagePath[0] != '\0')
        WatchTrayDuringImage();

    DWORD elapsedMs = GetTickCount() - p->startTick;
    done += p->base;
    if (p->total != 0)
        total = p->total;

    EnterCriticalSection(&g_lock);
    QueueJobSnapshot &s = p->job->snap;
    s.bytesDone = done;
    s.bytesTotal = total;
    s.fraction = (total > 0) ? (float)((double)done / (double)total) : -1.0f;

    // The first seconds' rate is mostly the drive spinning up.
    if (elapsedMs > 3000)
        MeterNote(p->job->meter, GetTickCount(), 1, done, total);

    bool carryOn = !p->job->cancel && !g_shutdown;
    LeaveCriticalSection(&g_lock);
    return carryOn;
}

// ---------------------------------------------------------------------------
// What finished, kept between runs - see QueueState.h
// ---------------------------------------------------------------------------
//
// Only what finished. A disc install can't be picked back up the way a
// download can: the disc may not be in the drive next time, and what
// GodConvert had copied is removed when an install stops. So unlike the other
// two queues this file holds records and nothing else - the row saying an
// install worked, or why it didn't, which would otherwise be gone the moment
// the console is switched off.
//
// See the note on records in DownloadQueue.cpp for why they are records
// rather than jobs, and why they come back already handed over.

#define DISC_STATE_FILE "game:\\FinishedDiscInstalls.txt"
#define DISC_STATE_MAX  (8 * 1024)
#define MAX_FINISHED_KEPT 4

// Under the lock. Cancelled ones are left out: the user did that and knows.
static void SaveDiscStateLocked()
{
    if (!g_running || g_shutdown)
        return;

    int order[MAX_DISC_JOBS];
    int records = 0;

    for (int i = 0; i < MAX_DISC_JOBS; ++i)
    {
        const DiscJob &job = g_jobs[i];
        if (!job.used || job.snap.state != QUEUE_FINISHED || job.snap.outcome == QUEUE_OUTCOME_CANCELLED)
            continue;

        // By id, which is the order they finished in. Eight slots at the
        // most, so an insertion sort is the whole of it.
        int pos = records;
        while (pos > 0 && g_jobs[order[pos - 1]].snap.id > job.snap.id)
        {
            order[pos] = order[pos - 1];
            pos--;
        }
        order[pos] = i;
        records++;
    }

    if (records == 0)
    {
        DeleteQueueStateFile(DISC_STATE_FILE);
        return;
    }

    char text[DISC_STATE_MAX];
    size_t at = 0;
    text[0] = '\0';
    AppendQueueStateText(text, sizeof(text), &at, "# Omni360 - the disc installs that finished\nformat=1\n");

    int first = records - MAX_FINISHED_KEPT;
    if (first < 0)
        first = 0;

    // Oldest first, so reading them back in order gives them their order.
    for (int i = first; i < records; ++i)
    {
        const DiscJob &job = g_jobs[order[i]];
        AppendQueueStateText(text, sizeof(text), &at,
                             "done=disc\nname=%s\ntitleid=%08lX\nmediaid=%08lX\ntitle=%s\noutcome=%d\n"
                             "result=%s\ndetail=%s\n",
                             job.snap.gameName, job.snap.titleId, job.mediaId, job.snap.title,
                             (int)job.snap.outcome, job.snap.resultText, job.snap.resultDetail);

        if (job.told)
            AppendQueueStateText(text, sizeof(text), &at, "told=1\n");
    }

    WriteQueueStateFile(DISC_STATE_FILE, text);
}

// Under the lock.
static void FinishJob(DiscJob *job, QueueOutcome outcome, const char *text, const char *detail, bool notify)
{
    QueueJobSnapshot &s = job->snap;
    s.state = QUEUE_FINISHED;
    s.outcome = outcome;
    s.notify = notify;
    _snprintf(s.resultText, sizeof(s.resultText), "%s", text);
    s.resultText[sizeof(s.resultText) - 1] = '\0';
    _snprintf(s.resultDetail, sizeof(s.resultDetail), "%s", detail != NULL ? detail : "");
    s.resultDetail[sizeof(s.resultDetail) - 1] = '\0';
    if (job->imagePath[0] == '\0')
        g_disc.installing = false;

    SaveDiscStateLocked();
}

static void RunInstall(DiscJob *job, const char *gamesPath)
{
    DiscSource disc;
    ImageSource image;
    const bool isImage = job->imagePath[0] != '\0';
    GodSource *from = isImage ? (GodSource *)&image : (GodSource *)&disc;
    GodImageInfo info;
    GodResult result = GOD_READ_FAILED;

    bool opened = isImage ? image.Open(job->imagePath) : disc.Open(dprintf);
    if (opened)
        result = GodInspect(from, &info);

    if (!opened || result != GOD_OK || info.title.titleId != job->discTitleId || info.title.mediaId != job->mediaId)
    {
        if (opened)
            disc.Close();
        EnterCriticalSection(&g_lock);
        FinishJob(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL),
                  Tr(isImage ? STR_ISO_GONE : STR_THE_DISC_IN_THE_DRIVE_2), true);
        LeaveCriticalSection(&g_lock);
        return;
    }

    // A folder game, by the setting or because it's an XBLA compilation disc
    // - see GameInstaller.h. Its files take about what the disc's used part does.
    // A content disc - an install or DLC disc - puts its packages in the
    // Content folder rather than installing itself (see GodIsContentDisc).
    const bool contentDisc = !IsCompilationDisc(info.title.titleId) && GodIsContentDisc(info);
    const bool asFolder = !contentDisc && InstallDiscAsFolderGame(info.title);
    // A play disc's package has the add-ons it carries for its own game
    // beside it (see below): room for both.
    const unsigned long long installSize = contentDisc ? info.contentBytes
                                           : asFolder  ? info.usedSize
                                                       : info.outputSize + info.contentBytes;
    dprintf("[disc] files %I64u bytes, %I64u of them under content\n", info.fileBytes, info.contentBytes);
    if (contentDisc)
        dprintf("[disc] a content disc - installing its packages\n");
    if (asFolder)
        dprintf("[disc] installing as a folder game%s\n",
                IsCompilationDisc(info.title.titleId) ? " - a compilation disc" : "");

    unsigned long long freeSpace = 0;
    if (DriveFreeSpace(gamesPath, &freeSpace) && freeSpace < installSize + INSTALL_SPACE_MARGIN)
    {
        disc.Close();

        char needText[64] = "", freeText[64] = "", detail[160];
        FormatBytes(installSize, needText, sizeof(needText));
        FormatBytes(freeSpace, freeText, sizeof(freeText));
        TrFormat(detail, sizeof(detail), STR_NEEDS_AND_FREE, needText, freeText);
        detail[sizeof(detail) - 1] = '\0';

        EnterCriticalSection(&g_lock);
        FinishJob(job, QUEUE_OUTCOME_NO_SPACE, Tr(STR_NOT_ENOUGH_SPACE), detail, true);
        LeaveCriticalSection(&g_lock);
        return;
    }

    // Full speed for the copy - about four times what the drive does left
    // alone - unless Settings lowered it for a disc that won't read at that,
    // and back to normal afterwards, so a film or a game played next isn't
    // any louder for it.
    if (!isImage)
    {
        const DWORD speed = (DWORD)g_spindleSpeed;
        DWORD spindleResult = XamSetDvdSpindleSpeed(speed);
        dprintf("[disc] spindle to speed %lu of %d -> 0x%08lX\n", (unsigned long)speed, DISC_SPEED_FULL,
                (unsigned long)spindleResult);
        Sleep(SPINDLE_SETTLE_MS);
    }

    EnterCriticalSection(&g_lock);
    job->snap.bytesTotal = contentDisc ? info.contentBytes : info.usedSize;
    _snprintf(job->snap.phase, sizeof(job->snap.phase), "%s", Tr(isImage ? STR_COPYING_FROM_THE_ISO : STR_COPYING_FROM_THE_DISC));
    LeaveCriticalSection(&g_lock);

    InstallProgress progress;
    progress.job = job;
    progress.startTick = GetTickCount();

    // From here until GodConvert returns, the marker is what cleans up if the
    // app is ended mid-copy. GodConvert removes its own output on every
    // failure it sees, so once it returns there is nothing left to clean.
    // The game's icon for the package, from Xbox Live - none if it can't be
    // had, offline say, and the dashboard shows its placeholder.
    static unsigned char icon[GOD_ICON_MAX];
    unsigned long iconSize = 0;
    if (!asFolder && !contentDisc && !FetchTitleIcon(info.title.titleId, icon, sizeof(icon), &iconSize))
        iconSize = 0;

    char packagePath[600] = "";
    GodTimings timings;
    memset(&timings, 0, sizeof(timings));
    int compilationPackages = 0;
    int contentPackages = 0;
    if (contentDisc)
    {
        // Only the content folder copied off the disc, then each package to
        // where the console looks for it.
        char extractDir[340];
        DiscExtractDir(gamesPath, extractDir, sizeof(extractDir));
        RemoveFolderTree(extractDir); // what a stopped one left
        if (!CreateDirectoryA(extractDir, NULL))
            result = GOD_WRITE_FAILED;
        else
        {
            ReadAheadSource ahead(from, 1024 * 1024, 8);
            result = GodExtract(&ahead, info, extractDir, InstallProgressCallback, &progress, &timings, "content");
        }
        if (result == GOD_OK)
        {
            contentPackages = InstallContentDiscPackages(
                extractDir, gamesPath, info.contentTitleId != 0 ? info.contentTitleId : info.title.titleId,
                packagePath, sizeof(packagePath));
            if (contentPackages < 0)
                result = GOD_WRITE_FAILED;
        }
        RemoveFolderTree(extractDir);
    }
    else if (asFolder)
    {
        // Copied into the staging folder, then moved into Games whole, so a
        // half-copied game never shows in the library.
        char extractDir[340];
        DiscExtractDir(gamesPath, extractDir, sizeof(extractDir));
        RemoveFolderTree(extractDir); // what a stopped one left
        if (!CreateDirectoryA(extractDir, NULL))
            result = GOD_WRITE_FAILED;
        else
        {
            ReadAheadSource ahead(from, 1024 * 1024, 8);
            result = GodExtract(&ahead, info, extractDir, InstallProgressCallback, &progress, &timings);
        }
        // A compilation disc: each Arcade game on it as a package of its own
        // - its menu can't launch them from the hard drive - and the rest of
        // what was copied goes. One with no packages is a folder game.
        if (result == GOD_OK && IsCompilationDisc(info.title.titleId))
        {
            compilationPackages = InstallCompilationPackages(extractDir, gamesPath);
            if (compilationPackages < 0)
                result = GOD_WRITE_FAILED;
            else if (compilationPackages > 0)
                RemoveFolderTree(extractDir);
        }
        if (result == GOD_OK && compilationPackages == 0 &&
            !MoveDiscIntoFolderGames(gamesPath, job->snap.gameName, info.title.discNumber, info.title.discCount,
                                     extractDir, packagePath, sizeof(packagePath)))
            result = GOD_WRITE_FAILED;
        if (result != GOD_OK)
            RemoveFolderTree(extractDir);
    }
    else
    {
        WriteInstallMarker(gamesPath, info, job->snap.gameName);
        // The drive keeps reading while each group is hashed and written -
        // see ReadAhead.h. 8MB ahead, in 1MB reads. Scoped so its thread has
        // finished with the drive before the drive is closed.
        //
        // An Original Xbox disc is read through its filesystem - only the
        // sectors its files are in - as the drive refuses its security
        // ranges; see UsedSectorsSource.
        UsedSectorsSource used(from, info.rootOffset);
        GodSource *source = from;
        if (info.title.contentType == GOD_CONTENT_XBOX_ORIGINAL)
        {
            const GodResult built = used.Build();
            if (built == GOD_OK)
            {
                source = &used;
                dprintf("[disc] Original Xbox disc: reading only its files - %I64u MB in %lu ranges\n",
                        used.UsedBytes() / (1024 * 1024), used.Extents());
            }
            else
            {
                dprintf("[disc] Original Xbox disc: couldn't map its files (%s) - reading it all\n",
                        GodResultText(built));
            }
        }
        // Its add-ons, below, on the same bar - known before it starts.
        if (info.contentBytes > 0 && info.title.contentType != GOD_CONTENT_XBOX_ORIGINAL)
            progress.total = info.usedSize + info.contentBytes;
        ReadAheadSource ahead(source, 1024 * 1024, 8);
        result = GodConvert(&ahead, info, gamesPath, job->snap.gameName, iconSize > 0 ? icon : NULL, iconSize,
                            InstallProgressCallback, &progress, packagePath, sizeof(packagePath), &timings);
        ClearInstallMarker();
    }

    // Some games install add-ons from their own disc: Need for Speed: Rivals'
    // 1.6 GB of HD content (#158). Played as Games on Demand there's no disc
    // to install them from, and the game hangs asking, so they go in now -
    // the ones for this game only. After the block above, so its read-ahead
    // has let go of the drive. The game is installed either way: a failure
    // here is only logged.
    if (result == GOD_OK && !contentDisc && !asFolder && info.contentBytes > 0 &&
        info.title.contentType != GOD_CONTENT_XBOX_ORIGINAL)
    {
        EnterCriticalSection(&g_lock);
        _snprintf(job->snap.phase, sizeof(job->snap.phase), "%s", Tr(STR_INSTALLING_ADD_ONS));
        LeaveCriticalSection(&g_lock);
        InstallProgress addOnProgress;
        addOnProgress.job = job;
        addOnProgress.startTick = GetTickCount();
        addOnProgress.base = info.usedSize; // after the package, on the same bar
        addOnProgress.total = info.usedSize + info.contentBytes;
        char extractDir[340];
        DiscExtractDir(gamesPath, extractDir, sizeof(extractDir));
        RemoveFolderTree(extractDir); // what a stopped one left
        if (CreateDirectoryA(extractDir, NULL))
        {
            GodResult extracted;
            {
                ReadAheadSource ahead(from, 1024 * 1024, 8);
                extracted = GodExtract(&ahead, info, extractDir, InstallProgressCallback, &addOnProgress, NULL,
                                       "content");
            }
            dprintf("[disc] the disc's own add-ons: %I64u MB copied out, %s\n", info.contentBytes / (1024 * 1024),
                    GodResultText(extracted));
            if (extracted == GOD_OK)
                InstallPlayDiscPackages(extractDir, gamesPath, info.title.titleId);
            RemoveFolderTree(extractDir);
        }
        else
            dprintf("[disc] the disc's own add-ons: couldn't make %s\n", extractDir);
    }

    // Back to the quiet speed BEFORE the drive is closed. The drive only
    // takes a spindle speed while it is open - raising it above works
    // because disc.Open() has already happened - and a speed set after the
    // close is dropped, which left the drive howling at full speed until
    // something else opened it. It needs the same moment to settle as
    // raising it did, or the close can overtake it.
    if (!isImage)
        ResetSpindleSpeed("after the install", true);
    disc.Close();
    image.Close();

    DWORD seconds = (GetTickCount() - progress.startTick) / 1000;
    dprintf("[disc] install %s after %lu:%02lu: %s\n", GodResultText(result),
            (unsigned long)(seconds / 60), (unsigned long)(seconds % 60), packagePath);
    // What was actually copied - all of it for a finished install, but only
    // as far as it got for a stopped or failed one.
    EnterCriticalSection(&g_lock);
    const unsigned long long copied = job->snap.bytesDone;
    LeaveCriticalSection(&g_lock);

    if (seconds > 0)
        dprintf("[disc] %I64u of %I64u MB at %.2f MB/s - waiting for the source %.0fs, hashing %.0fs, writing %.0fs\n",
                copied / (1024 * 1024), info.usedSize / (1024 * 1024),
                (double)copied / (1024.0 * 1024.0) / (double)seconds,
                timings.readMs / 1000.0, timings.hashMs / 1000.0, timings.writeMs / 1000.0);

    char detail[160];
    EnterCriticalSection(&g_lock);
    switch (result)
    {
    case GOD_OK:
    {
        char n1[16], n2[16], n3[16];
        _snprintf(n1, sizeof(n1), "%u", compilationPackages > 0 ? (unsigned)compilationPackages
                                                                : (unsigned)info.title.discNumber);
        n1[sizeof(n1) - 1] = '\0';
        _snprintf(n2, sizeof(n2), "%u", (unsigned)info.title.discCount);
        n2[sizeof(n2) - 1] = '\0';
        _snprintf(n3, sizeof(n3), "%u", (unsigned)info.title.discNumber + 1);
        n3[sizeof(n3) - 1] = '\0';
        if (contentDisc)
        {
            char count[16];
            _snprintf(count, sizeof(count), "%d", contentPackages);
            count[sizeof(count) - 1] = '\0';
            if (contentPackages <= 0)
                _snprintf(detail, sizeof(detail), "%s", Tr(STR_NO_ADD_ONS_ON_DISC));
            else
                TrFormat(detail, sizeof(detail),
                         contentPackages == 1 ? STR_ADD_ONS_INSTALLED_ONE : STR_ADD_ONS_INSTALLED, count);
        }
        else if (compilationPackages > 0)
            TrFormat(detail, sizeof(detail),
                     compilationPackages == 1 ? STR_ARCADE_GAMES_SEPARATE_ONE : STR_ARCADE_GAMES_SEPARATE, n1);
        else if (info.title.discCount > 1 && info.title.discNumber < info.title.discCount)
            TrFormat(detail, sizeof(detail), isImage ? STR_INSTALL_NEXT_ISO : STR_PUT_IN_NEXT_DISC, n1, n2, n3);
        else if (isImage)
            _snprintf(detail, sizeof(detail), "%s", Tr(STR_ISO_NOT_NEEDED));
        else
            TrFormat(detail, sizeof(detail), asFolder ? STR_DISC_NOT_NEEDED_FOLDER : STR_DISC_NOT_NEEDED);
    }
        detail[sizeof(detail) - 1] = '\0';
        FinishJob(job, QUEUE_OUTCOME_INSTALLED, Tr(STR_INSTALLED), detail, true);
        break;

    case GOD_CANCELLED:
        // The user did it, so no popup.
        FinishJob(job, QUEUE_OUTCOME_CANCELLED, Tr(STR_STOPPED), Tr(STR_NOTHING_WAS_INSTALLED), false);
        break;

    case GOD_READ_FAILED:
        FinishJob(job, QUEUE_OUTCOME_FAILED, Tr(isImage ? STR_COULDNT_READ_THE_ISO : STR_COULDNT_READ_THE_DISC),
                  Tr(isImage ? STR_ISO_GONE : STR_IT_MAY_BE_DIRTY_OR), true);
        break;

    case GOD_WRITE_FAILED:
        FinishJob(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_WRITE_THE_GAME),
                  Tr(STR_CHECK_THE_DRIVE_THE_GAMES), true);
        break;

    default:
        FinishJob(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL), GodResultText(result), true);
        break;
    }
    LeaveCriticalSection(&g_lock);

    // Out it comes, if Settings says so - only a finished one, so a disc that
    // failed stays in to try again. Last, once the job is settled: opened
    // before it, the tray came out but the job sat at 100% and never
    // finished (2026-11-14).
    if (result == GOD_OK && !isImage && g_ejectAfterInstall != 0)
        OpenTray();
}

// ---------------------------------------------------------------------------
// The worker
// ---------------------------------------------------------------------------

static DWORD WINAPI DiscEntry(LPVOID)
{
    g_lastTray = ReadTrayState();
    dprintf("[disc] tray state 0x%02X at start\n", g_lastTray);

    // Read whatever is in the drive at launch, as if it had just gone in.
    DWORD changedAt = GetTickCount() - SETTLE_MS;
    bool probing = true;
    DWORD lastAttempt = 0;
    bool attempted = false;

    for (;;)
    {
        WaitForSingleObject(g_wake, TRAY_POLL_MS);

        char gamesPath[512];
        DiscJob *install = NULL;

        EnterCriticalSection(&g_lock);
        if (g_shutdown)
        {
            LeaveCriticalSection(&g_lock);
            break;
        }
        // The one that's waited longest: ids go up.
        for (int i = 0; i < MAX_DISC_JOBS; ++i)
            if (g_jobs[i].used && g_jobs[i].snap.state == QUEUE_WAITING &&
                (install == NULL || g_jobs[i].snap.id < install->snap.id))
                install = &g_jobs[i];
        if (install != NULL)
        {
            install->snap.state = QUEUE_ACTIVE;
            MeterReset(install->meter);
        }
        memcpy(gamesPath, g_gamesPath, sizeof(gamesPath));
        if (install != NULL && install->gamesPath[0] != '\0')
        {
            _snprintf(gamesPath, sizeof(gamesPath), "%s", install->gamesPath);
            gamesPath[sizeof(gamesPath) - 1] = '\0';
        }
        LeaveCriticalSection(&g_lock);

        // Home's Y on the disc widget, before anything else this turn.
        const LONG trayAsk = InterlockedExchange(&g_trayRequest, 0);
        if (trayAsk != 0)
            SendTrayRequest(trayAsk == 1);

        if (install != NULL)
        {
            const bool fromImage = install->imagePath[0] != '\0';
            if (install->cancel)
            {
                EnterCriticalSection(&g_lock);
                FinishJob(install, QUEUE_OUTCOME_CANCELLED, Tr(STR_STOPPED), Tr(STR_NOTHING_WAS_INSTALLED), false);
                LeaveCriticalSection(&g_lock);
            }
            else
            {
                RunInstall(install, gamesPath);
            }

            // The tray may have moved during a long install; look again.
            if (!fromImage)
                g_lastTray = ReadTrayState();
            else if (g_trayMoved)
            {
                changedAt = GetTickCount();
                probing = true;
                attempted = false;
            }
            g_trayMoved = false;
            SetEvent(g_wake); // another may be waiting
            continue;
        }

        int tray = ReadTrayState();
        if (tray != g_lastTray)
        {
            dprintf("[disc] tray state 0x%02X -> 0x%02X\n", g_lastTray, tray);
            g_lastTray = tray;
            ForgetDisc();

            changedAt = GetTickCount();
            probing = true;
            attempted = false;
        }

        if (!probing)
            continue;

        DWORD now = GetTickCount();
        if (now - changedAt < SETTLE_MS)
            continue;
        if (attempted && now - lastAttempt < PROBE_RETRY_MS)
            continue;

        bool lastChance = (now - changedAt >= SPIN_UP_TIMEOUT_MS);
        lastAttempt = now;
        attempted = true;

        if (ProbeDisc(lastChance))
        {
            probing = false;
        }
        else if (lastChance)
        {
            // Nothing to read - an empty drive, or the tray left open.
            probing = false;
            EnterCriticalSection(&g_lock);
            SetDiscState(DISC_NONE);
            LeaveCriticalSection(&g_lock);
        }
    }

    return 0;
}

bool StartDiscWorker(const char *gamesPath)
{
    if (g_running)
        return true;

    InitializeCriticalSection(&g_lock);
    memset(&g_disc, 0, sizeof(g_disc));
    SetDiscWorkerGamesPath(gamesPath);

    g_wake = CreateEvent(NULL, FALSE, FALSE, NULL); // auto-reset
    if (g_wake == NULL)
    {
        dprintf("[disc] CreateEvent failed (%lu)\n", GetLastError());
        return false;
    }

    // GodConvert's hashing and the read-ahead's buffers want more than the
    // default; the same stack as the other workers.
    g_thread = CreateThread(NULL, 256 * 1024, DiscEntry, NULL, CREATE_SUSPENDED, NULL);
    if (g_thread == NULL)
    {
        dprintf("[disc] CreateThread failed (%lu)\n", GetLastError());
        CloseHandle(g_wake);
        g_wake = NULL;
        return false;
    }

#ifdef _XBOX
    // Hardware thread 1, core 0's second. The UI on thread 0 draws a frame
    // and sleeps; an install's work is hashing what the read-ahead on thread
    // 2 brings in from the drive.
    XSetThreadProcessor(g_thread, 1);
#endif

    g_running = true;
    ResumeThread(g_thread);

    dprintf("[disc] disc worker started\n");
    return true;
}

bool StopDiscWorker(DWORD timeoutMs)
{
    if (!g_running)
        return true;

    EnterCriticalSection(&g_lock);
    g_shutdown = true;
    for (int i = 0; i < MAX_DISC_JOBS; ++i)
        g_jobs[i].cancel = true;
    LeaveCriticalSection(&g_lock);
    SetEvent(g_wake);

    bool stopped = (WaitForSingleObject(g_thread, timeoutMs) == WAIT_OBJECT_0);
    if (!stopped)
    {
        dprintf("[disc] still running after %lums - leaving anyway\n", timeoutMs);
        return false;
    }

    CloseHandle(g_thread);
    g_thread = NULL;
    g_running = false;
    return true;
}

void SetDiscWorkerGamesPath(const char *gamesPath)
{
    if (g_running)
        EnterCriticalSection(&g_lock);
    strncpy(g_gamesPath, gamesPath != NULL ? gamesPath : "", sizeof(g_gamesPath) - 1);
    g_gamesPath[sizeof(g_gamesPath) - 1] = '\0';
    if (g_running)
        LeaveCriticalSection(&g_lock);
}

void GetDiscInfo(DiscInfo *out)
{
    if (!g_running)
    {
        memset(out, 0, sizeof(*out));
        out->state = DISC_NONE;
        return;
    }

    EnterCriticalSection(&g_lock);
    *out = g_disc;
    LeaveCriticalSection(&g_lock);
}

// A free slot for a new job, or -1. Under the lock. Full of finished jobs,
// the oldest one already handed over makes room. A job never moves once it
// has a slot - the worker holds a pointer to the one it's running.
static int FreeJobSlot()
{
    int oldest = -1;
    for (int i = 0; i < MAX_DISC_JOBS; ++i)
    {
        if (!g_jobs[i].used)
            return i;
        if (g_jobs[i].snap.state == QUEUE_FINISHED && g_jobs[i].handedOver &&
            (oldest < 0 || g_jobs[i].snap.id < g_jobs[oldest].snap.id))
            oldest = i;
    }
    if (oldest >= 0)
        g_jobs[oldest].used = false;
    return oldest;
}

// Under the lock. Already handed over, which is the trap: a finished job that
// hasn't been would be given to main.cpp, which raises its popup and sets a
// library rescan going - so restoring last night's results without it would
// re-announce every one of them over the startup screen.
static void RestoreFinishedDiscLocked(const char *name, unsigned long titleId, unsigned long mediaId,
                                      const char *title, int outcome, const char *resultText,
                                      const char *resultDetail, bool told)
{
    const int slot = FreeJobSlot();
    if (slot < 0)
        return;

    DiscJob &job = g_jobs[slot];
    memset(&job, 0, sizeof(job));

    job.used = true;
    job.handedOver = true;
    job.told = true; // counted below if it wasn't already, and now it has been
    job.mediaId = mediaId;
    job.snap.id = g_nextJobId++;
    job.snap.kind = QUEUE_JOB_DISC_INSTALL;
    job.snap.state = QUEUE_FINISHED;
    job.snap.outcome = (QueueOutcome)outcome;
    job.snap.titleId = titleId;
    job.snap.fraction = -1.0f;
    job.snap.notify = false;
    _snprintf(job.snap.gameName, sizeof(job.snap.gameName), "%s", name);
    job.snap.gameName[sizeof(job.snap.gameName) - 1] = '\0';
    _snprintf(job.snap.title, sizeof(job.snap.title), "%s", title);
    job.snap.title[sizeof(job.snap.title) - 1] = '\0';
    _snprintf(job.snap.resultText, sizeof(job.snap.resultText), "%s", resultText);
    job.snap.resultText[sizeof(job.snap.resultText) - 1] = '\0';
    _snprintf(job.snap.resultDetail, sizeof(job.snap.resultDetail), "%s", resultDetail);
    job.snap.resultDetail[sizeof(job.snap.resultDetail) - 1] = '\0';

    if (!told)
        NoteRestoredRecord(outcome != QUEUE_OUTCOME_INSTALLED && outcome != QUEUE_OUTCOME_ALREADY_INSTALLED);
}

void RestoreDiscRecords()
{
    if (!g_running)
        return;

    char *text = ReadQueueStateFile(DISC_STATE_FILE);
    if (text == NULL)
        return;

    char name[128] = "", title[256] = "", resultText[64] = "", resultDetail[160] = "";
    unsigned long titleId = 0, mediaId = 0;
    int outcome = 0;
    bool inDone = false;
    bool told = false;

    EnterCriticalSection(&g_lock);

    char *at = text, *key = NULL, *value = NULL;
    while (NextQueueStateLine(&at, &key, &value))
    {
        // A "done=" line ends the record before it and starts the next.
        if (strcmp(key, "done") == 0)
        {
            if (inDone)
                RestoreFinishedDiscLocked(name, titleId, mediaId, title, outcome, resultText, resultDetail, told);

            name[0] = title[0] = resultText[0] = resultDetail[0] = '\0';
            titleId = mediaId = 0;
            outcome = 0;
            told = false;
            inDone = (strcmp(value, "disc") == 0);
            continue;
        }

        if (!inDone)
            continue;

        if (strcmp(key, "name") == 0)
            _snprintf(name, sizeof(name), "%s", value);
        else if (strcmp(key, "titleid") == 0)
            titleId = strtoul(value, NULL, 16);
        else if (strcmp(key, "mediaid") == 0)
            mediaId = strtoul(value, NULL, 16);
        else if (strcmp(key, "title") == 0)
            _snprintf(title, sizeof(title), "%s", value);
        else if (strcmp(key, "outcome") == 0)
            outcome = atoi(value);
        else if (strcmp(key, "result") == 0)
            _snprintf(resultText, sizeof(resultText), "%s", value);
        else if (strcmp(key, "detail") == 0)
            _snprintf(resultDetail, sizeof(resultDetail), "%s", value);
        else if (strcmp(key, "told") == 0)
            told = (atoi(value) != 0);

        name[sizeof(name) - 1] = '\0';
        title[sizeof(title) - 1] = '\0';
        resultText[sizeof(resultText) - 1] = '\0';
        resultDetail[sizeof(resultDetail) - 1] = '\0';
    }

    if (inDone) // the last record has no "done=" after it
        RestoreFinishedDiscLocked(name, titleId, mediaId, title, outcome, resultText, resultDetail, told);

    // The records are all marked told now, and nothing else here writes the
    // file - a disc install has to happen for FinishJob to save it - so
    // without this they would be counted again on every launch.
    SaveDiscStateLocked();

    LeaveCriticalSection(&g_lock);
    free(text);
}

// Under the lock. A new job in its slot, for the disc or ISO info describes;
// imagePath is the ISO's, NULL for the disc.
static void FillJob(DiscJob &job, const DiscInfo &info, const char *name, const char *gamesPath,
                    const char *imagePath)
{
    memset(&job, 0, sizeof(job));
    job.used = true;
    job.snap.id = g_nextJobId++;
    job.snap.kind = QUEUE_JOB_DISC_INSTALL;
    job.snap.state = QUEUE_WAITING;
    job.snap.outcome = QUEUE_OUTCOME_NONE;
    job.discTitleId = info.titleId;
    job.mediaId = info.mediaId;
    job.snap.titleId = info.contentDisc && info.contentTitleId != 0 ? info.contentTitleId : info.titleId;
    job.snap.fraction = -1.0f;
    // One short of each size: the memset above ended them.
    _snprintf(job.snap.gameName, sizeof(job.snap.gameName) - 1, "%s", name != NULL ? name : "");
    if (info.discCount > 1)
    {
        char n1[16], n2[16];
        _snprintf(n1, sizeof(n1), "%u", info.discNumber);
        n1[sizeof(n1) - 1] = '\0';
        _snprintf(n2, sizeof(n2), "%u", info.discCount);
        n2[sizeof(n2) - 1] = '\0';
        TrFormat(job.snap.title, sizeof(job.snap.title), STR_INSTALLING_DISC_OF, n1, n2);
    }
    else
        TrFormat(job.snap.title, sizeof(job.snap.title),
                 imagePath != NULL ? STR_INSTALLING_FROM_AN_ISO : STR_INSTALLING_FROM_THE_DISC);
    job.snap.title[sizeof(job.snap.title) - 1] = '\0';
    _snprintf(job.gamesPath, sizeof(job.gamesPath) - 1, "%s", gamesPath != NULL ? gamesPath : "");
    _snprintf(job.imagePath, sizeof(job.imagePath) - 1, "%s", imagePath != NULL ? imagePath : "");
}

ImageInstallResult QueueImageInstall(const char *path, const DiscInfo &info, const char *name, const char *gamesPath)
{
    if (!g_running)
        return IMAGE_INSTALL_UNAVAILABLE;
    ImageInstallResult result = IMAGE_INSTALL_QUEUED;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_DISC_JOBS; ++i)
        if (g_jobs[i].used && g_jobs[i].snap.state != QUEUE_FINISHED && _stricmp(g_jobs[i].imagePath, path) == 0)
            result = IMAGE_INSTALL_ALREADY;
    if (result == IMAGE_INSTALL_QUEUED)
    {
        const int slot = FreeJobSlot();
        if (slot < 0)
            result = IMAGE_INSTALL_FULL;
        else
            FillJob(g_jobs[slot], info, name, gamesPath, path);
    }
    LeaveCriticalSection(&g_lock);
    if (result == IMAGE_INSTALL_QUEUED)
        SetEvent(g_wake);
    return result;
}

DiscInstallResult QueueDiscInstall(unsigned long titleId, unsigned long mediaId, const char *name,
                                   const char *gamesPath)
{
    if (!g_running)
        return DISC_INSTALL_UNAVAILABLE;

    DiscInstallResult result = DISC_INSTALL_QUEUED;
    int slot = -1;

    EnterCriticalSection(&g_lock);

    if (g_disc.installing)
        result = DISC_INSTALL_BUSY;
    else if (g_disc.state != DISC_READY || g_disc.titleId != titleId || g_disc.mediaId != mediaId)
        result = DISC_INSTALL_NO_DISC;
    else if ((slot = FreeJobSlot()) < 0)
        result = DISC_INSTALL_BUSY;

    if (result == DISC_INSTALL_QUEUED)
    {
        FillJob(g_jobs[slot], g_disc, name, gamesPath, NULL);
        g_disc.installing = true;
    }

    LeaveCriticalSection(&g_lock);

    if (result == DISC_INSTALL_QUEUED)
        SetEvent(g_wake);
    return result;
}

int SnapshotDiscJobs(QueueJobSnapshot *out, int maxJobs)
{
    if (!g_running)
        return 0;

    int n = 0;
    EnterCriticalSection(&g_lock);

    // Not finished first, then finished, newest
    // first - by id, since slots aren't in any order.
    for (int i = 0; i < MAX_DISC_JOBS && n < maxJobs; ++i)
    {
        if (g_jobs[i].used && g_jobs[i].snap.state != QUEUE_FINISHED)
        {
            QueueJobSnapshot &s = out[n++];
            s = g_jobs[i].snap;
            s.bytesPerSec = s.secondsLeft = 0;
            if (s.state == QUEUE_ACTIVE)
                MeterRead(g_jobs[i].meter, GetTickCount(), s.bytesTotal > s.bytesDone ? s.bytesTotal - s.bytesDone : 0,
                          &s.bytesPerSec, &s.secondsLeft);
        }
    }

    int lastId = 0x7FFFFFFF;
    for (;;)
    {
        int pick = -1;
        for (int i = 0; i < MAX_DISC_JOBS; ++i)
        {
            if (g_jobs[i].used && g_jobs[i].snap.state == QUEUE_FINISHED && g_jobs[i].snap.id < lastId &&
                (pick < 0 || g_jobs[i].snap.id > g_jobs[pick].snap.id))
                pick = i;
        }
        if (pick < 0 || n >= maxJobs)
            break;
        out[n++] = g_jobs[pick].snap;
        lastId = g_jobs[pick].snap.id;
    }

    LeaveCriticalSection(&g_lock);
    return n;
}

int PendingDiscJobCount()
{
    if (!g_running)
        return 0;

    int n = 0;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_DISC_JOBS; ++i)
    {
        if (g_jobs[i].used && g_jobs[i].snap.state != QUEUE_FINISHED)
            n++;
    }
    LeaveCriticalSection(&g_lock);
    return n;
}

void CancelDiscJob(int id)
{
    if (!g_running)
        return;

    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_DISC_JOBS; ++i)
    {
        if (g_jobs[i].used && g_jobs[i].snap.id == id && g_jobs[i].snap.state != QUEUE_FINISHED)
            g_jobs[i].cancel = true;
    }
    LeaveCriticalSection(&g_lock);
    SetEvent(g_wake);
}

void RemoveDiscJob(int id)
{
    if (!g_running)
        return;

    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_DISC_JOBS; ++i)
    {
        // Only once main.cpp has seen it finish, so no popup goes missing.
        if (g_jobs[i].used && g_jobs[i].snap.id == id && g_jobs[i].snap.state == QUEUE_FINISHED &&
            g_jobs[i].handedOver)
        {
            g_jobs[i].used = false;

            // Now that a finished install is kept, clearing its row is a
            // change to what the file holds.
            SaveDiscStateLocked();
        }
    }
    LeaveCriticalSection(&g_lock);
}

bool TakeFinishedDiscJob(QueueJobSnapshot *out)
{
    if (!g_running)
        return false;

    bool found = false;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_DISC_JOBS; ++i)
    {
        if (g_jobs[i].used && g_jobs[i].snap.state == QUEUE_FINISHED && !g_jobs[i].handedOver)
        {
            g_jobs[i].handedOver = true;
            *out = g_jobs[i].snap;
            found = true;
            break;
        }
    }
    LeaveCriticalSection(&g_lock);
    return found;
}

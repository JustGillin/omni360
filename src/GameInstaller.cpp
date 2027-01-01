/*
FILE : GameInstaller.cpp
PROJECT : Omni360
DESCRIPTION : Downloads a Redump game's zip from archive.org and installs it as
              Games on Demand, on a worker thread. See GameInstaller.h.
*/

#include "GameInstaller.h"
#include "Strings.h" // Tr() - every string the UI shows
#include "InflateSource.h"
#include "GodConvert.h"
#include "ReadAhead.h"
#include "DiscWorker.h"    // WriteInstallMarker, ClearInstallMarker
#include "ArchiveOrgDLC.h" // DriveFreeSpace
#include "downloadFile.h"
#include "HttpPlain.h"     // the PC helper is plain HTTP on the LAN
#include "PcHelper.h"
#include "XboxTLS.h"       // XboxTLS_SetThreadIoTimeout
#include "StoreArt.h"      // FetchTitleIcon
#include "StoreCatalog.h"  // StoreUnpackedSize
#include "ServiceCheck.h"  // ReportDownloadRate: whose fault a slow one is
#include "TransferMeter.h" // the speed and time left on the Queue
#include "ConsoleModel.h"  // OnWifiNow: a longer stall timeout there
#include "parsing.h"       // UrlEncodeFormValue
#include "OutputConsole.h"
#include "RarHeaders.h"     // a game kept in a RAR
#include "RarUnpack.h"      // ...and unpacked here, if compressed
#include "QueueState.h"     // the jobs, kept between runs
#include "StfsParser.h"     // a compilation disc's packages
#include "cJSON.h"          // the PC queue's JSON list
#include "zlib/zlib.h"      // crc32, for checking one

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <memory>
#include <string>

#define PIECE_SIZE        (32ULL * 1024 * 1024)
// Straight from archive.org: eight, each with a receive buffer sized for the
// distance (ArchiveWindowKB, downloadFile.h, has the measurements). It was
// two, then three, with the full 255 KB each. Four of those had been slower
// than two, which read as archive.org minding the extra connections; it was
// the 255 KB, more on its way in all than the line to the console could hold.
#define CONNECTIONS       ARCHIVE_CONNECTIONS
// What waits in memory for the drive, for each of them. With the file's own
// 4 MB buffer, eight take about what three did at 8 MB.
#define DRIVE_QUEUE_MB    3
// Through the PC helper: plain HTTP on the LAN, no decryption, and the
// helper's own connections to archive.org feeding it. A third gets closer
// to the 100 Mbit port's ~11 MB/s than two (~7 typical) - better on
// hardware, 2026-11-15.
#define HELPER_CONNECTIONS 3
#define HELPER_DRIVE_QUEUE_MB 8
#define MAX_CONNECTIONS   CONNECTIONS // the larger of the two: what the per-connection arrays hold
#define CONNECTION_STAGGER_MS 150
// Tries in a row that gain no ground before a piece is given up on. A try
// that brought bytes - cut off, or dropped as slow - costs nothing: it is
// progress, not a failure, and counting it meant a slow line ran out of
// tries part way into a 32 MB piece and failed the whole download (issue
// #3). PIECE_TRIES caps the total, so a piece that crawls still ends.
#define PIECE_ATTEMPTS    6
#define PIECE_TRIES       200
// When the tries ran out because no server answered at all - not a refusal,
// not an HTTP error, just no connection - the network is down rather than
// the servers, and PIECE_ATTEMPTS' backoff is only half a minute. A Wi-Fi
// drop of two minutes ended a download that way (issue #25). The piece keeps
// trying every OFFLINE_RETRY_MS until the network is back, for so long.
#define OFFLINE_WAIT_MS   (10 * 60 * 1000)
#define OFFLINE_RETRY_MS  10000
#define STAGING_FOLDER    "Omni360Staging"
#define READ_CHUNK        (4UL * 1024 * 1024) // of a piece, read back to unpack it
#define SPACE_MARGIN      (64ULL * 1024 * 1024)
#define AUTH_MAX          256

struct GameJob
{
    bool used; // the slot holds a job
    volatile bool viaPc; // its download is coming through the PC helper now
    QueueJobSnapshot snap;
    GameRequest request;
    char auth[AUTH_MAX];
    bool cancel;
    bool pause; // stop like a cancel, but keep the job and its pieces
    bool handedOver;
    bool told;  // a record, and already counted in a startup summary

    // Its speed and time left, which SnapFor reads off for the Queue.
    TransferMeter meter;
    unsigned long long meterLeft; // bytes still to come
    bool live;                    // downloading: SnapFor asks the download itself how far it is
    struct Download *download;    // that one; NULL with none
    bool streaming;               // its package is written as it comes in (StreamedPackage)
    int notBeside;                // the job there wasn't room to download this one beside; 0 for none
};

static CRITICAL_SECTION g_lock;
static HANDLE g_wake = NULL;
static HANDLE g_thread = NULL;
static HANDLE g_aheadWake = NULL; // the next game's download may be able to start
static HANDLE g_aheadThread = NULL;
static bool g_running = false;
static bool g_shutdown = false;
static char g_gamesPath[512] = "";

// Slots, not a list: a job stays where it is for its whole life, since the
// worker holds a pointer to the one it's running.
static GameJob g_jobs[MAX_GAME_JOBS];
static int g_nextId = GAME_JOB_ID_BASE;

// Where a job installs: the folder picked for it, or the games path.
static const char *JobGamesPath(const GameJob &job)
{
    return job.request.installTo[0] != '\0' ? job.request.installTo : g_gamesPath;
}

static void CopyGamesPath(const GameJob *job, char *out, size_t outSize)
{
    _snprintf(out, outSize, "%s", job != NULL ? JobGamesPath(*job) : g_gamesPath);
    out[outSize - 1] = '\0';
}

// ---------------------------------------------------------------------------
// What's been installed, by zip - see IsGameZipInstalled
// ---------------------------------------------------------------------------
//
// A line a zip, "TITLEID MEDIAID zip name", added to as each install
// finishes. A title ID alone can't say which disc of a multi-disc game is
// installed; the media ID can, as each disc's package is named by it. A
// folder game's line is "@TITLEID MEDIAID folder<tab>zip name" - the '@'
// keeps a build from before them reading it as a package's. A content disc's
// (GodIsContentDisc) is "+TITLEID MEDIAID package<tab>zip name": it installs
// no game, only packages into the Content folder, and the first of them
// stands for the rest. A package installed to a games folder that was picked
// for it rather than the games path is "=TITLEID MEDIAID folder<tab>zip
// name", the folder being that games folder; a build from before them skips
// the line.

#define INSTALLED_LIST     "game:\\Store\\Installed.txt"
#define MAX_INSTALLED_ZIPS 256

struct InstalledZip
{
    unsigned long titleId;
    unsigned long mediaId;
    char zip[256];
    char folder[160]; // a folder game's folder, or a content disc's first package; empty for a package
    bool content;     // a content disc's: folder is a package, not a game to start or replace
    char root[160];   // a package's games folder, when it isn't the games path; empty when it is
};

static InstalledZip g_installed[MAX_INSTALLED_ZIPS];
static int g_installedCount = 0;

static bool PathExists(const char *path);

// The package's header, where a disc of this title and media ID installs.
// An Original Xbox package is named for its title ID (see IsDiscInstalled).
static void PackagePathOf(const char *gamesPath, unsigned long titleId, unsigned long mediaId, char *out,
                          size_t outSize)
{
    _snprintf(out, outSize, "%s\\%08lX\\%s\\%08lX", gamesPath, titleId,
              mediaId == titleId ? "00005000" : "00007000", mediaId);
    out[outSize - 1] = '\0';
}

// The games folder a note's package is in: its own, or the games path.
static const char *NoteRoot(const InstalledZip &z, const char *gamesPath)
{
    return z.root[0] != '\0' ? z.root : gamesPath;
}

// Whether what a note says was installed is still there.
static bool NoteStillThere(const InstalledZip &z, const char *gamesPath)
{
    gamesPath = NoteRoot(z, gamesPath);
    if (z.content)
        return PathExists(z.folder);
    if (z.folder[0] != '\0')
    {
        // One that brought every disc is noted as the folder they're all in.
        char xex[200];
        _snprintf(xex, sizeof(xex), "%s\\default.xex", z.folder);
        xex[sizeof(xex) - 1] = '\0';
        if (PathExists(xex))
            return true;
        _snprintf(xex, sizeof(xex), "%s\\Disc1\\default.xex", z.folder);
        xex[sizeof(xex) - 1] = '\0';
        return PathExists(xex);
    }
    return IsDiscInstalled(gamesPath, z.titleId, z.mediaId);
}

// Under the lock, once the installer is running. A later line for the same
// zip replaces an earlier one.
static void NoteInstalledZip(const char *zip, unsigned long titleId, unsigned long mediaId, const char *folder,
                             bool content, const char *root)
{
    int slot = 0;
    while (slot < g_installedCount && strcmp(g_installed[slot].zip, zip) != 0)
        slot++;
    if (slot == g_installedCount)
    {
        if (g_installedCount >= MAX_INSTALLED_ZIPS)
            return;
        g_installedCount++;
    }
    g_installed[slot].titleId = titleId;
    g_installed[slot].mediaId = mediaId;
    strncpy(g_installed[slot].zip, zip, sizeof(g_installed[slot].zip) - 1);
    g_installed[slot].zip[sizeof(g_installed[slot].zip) - 1] = '\0';
    strncpy(g_installed[slot].folder, folder != NULL ? folder : "", sizeof(g_installed[slot].folder) - 1);
    g_installed[slot].folder[sizeof(g_installed[slot].folder) - 1] = '\0';
    g_installed[slot].content = content;
    strncpy(g_installed[slot].root, root != NULL ? root : "", sizeof(g_installed[slot].root) - 1);
    g_installed[slot].root[sizeof(g_installed[slot].root) - 1] = '\0';
}

// The notes whose games are still there.
static void LoadInstalledZips(const char *gamesPath)
{
    g_installedCount = 0;
    FILE *f = fopen(INSTALLED_LIST, "rb");
    if (f == NULL)
        return;

    char line[460];
    while (fgets(line, sizeof(line), f) != NULL)
    {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
            line[--len] = '\0';

        const bool contentDisc = (line[0] == '+');
        const bool pickedRoot = (line[0] == '='); // a package in a games folder of its own
        const bool folderGame = (line[0] == '@') || contentDisc || pickedRoot; // all carry a path before the zip
        const char *from = folderGame ? line + 1 : line;
        // "TITLEID MEDIAID name", read without sscanf's %n: the console's
        // runtime doesn't fill it in, so every note was dropped here at
        // startup (2026-12-05) - a multi-disc game then read as not installed.
        char *end = NULL;
        const unsigned long titleId = strtoul(from, &end, 16);
        if (end == from || *end != ' ')
            continue;
        const char *mediaAt = end + 1;
        const unsigned long mediaId = strtoul(mediaAt, &end, 16);
        if (end == mediaAt || *end != ' ')
            continue;
        while (*end == ' ')
            ++end;
        if (*end == '\0')
            continue;
        const int nameAt = (int)(end - from);

        InstalledZip z;
        memset(&z, 0, sizeof(z));
        z.titleId = titleId;
        z.mediaId = mediaId;
        z.content = contentDisc;
        const char *zip = from + nameAt;
        if (folderGame)
        {
            const char *tab = strchr(zip, '\t');
            if (tab == NULL || (size_t)(tab - zip) >= sizeof(z.folder))
                continue;
            memcpy(z.folder, zip, tab - zip);
            z.folder[tab - zip] = '\0';
            zip = tab + 1;
            if (pickedRoot)
            {
                memcpy(z.root, z.folder, sizeof(z.root));
                z.folder[0] = '\0';
            }
        }
        if (NoteStillThere(z, gamesPath))
            NoteInstalledZip(zip, titleId, mediaId, z.folder, z.content, z.root);
        else
        {
            char shown[600];
            LogEscapePercent(zip, shown, sizeof(shown));
            dprintf("[game] install note dropped - %08lX %08lX isn't in %s: %s\n", titleId, mediaId, gamesPath,
                    shown);
        }
    }
    fclose(f);
    dprintf("[game] %d install note(s) kept, against %s\n", g_installedCount, gamesPath);
}

static void WriteInstalledLine(FILE *f, const InstalledZip &z)
{
    if (z.folder[0] != '\0')
        fprintf(f, "%c%08lX %08lX %s\t%s\r\n", z.content ? '+' : '@', z.titleId, z.mediaId, z.folder, z.zip);
    else if (z.root[0] != '\0')
        fprintf(f, "=%08lX %08lX %s\t%s\r\n", z.titleId, z.mediaId, z.root, z.zip);
    else
        fprintf(f, "%08lX %08lX %s\r\n", z.titleId, z.mediaId, z.zip);
}

// After an install: noted for this session, and in the file for the next.
// folder is a folder game's, or NULL for a package - or, with content, a
// content disc's first package. root is a package's games folder when it
// was picked for it, else NULL.
static void RecordInstalledZip(const char *zip, unsigned long titleId, unsigned long mediaId, const char *folder,
                               bool content = false, const char *root = NULL)
{
    InstalledZip z;
    memset(&z, 0, sizeof(z));
    z.titleId = titleId;
    z.mediaId = mediaId;
    z.content = content;
    strncpy(z.zip, zip, sizeof(z.zip) - 1);
    strncpy(z.folder, folder != NULL ? folder : "", sizeof(z.folder) - 1);
    strncpy(z.root, root != NULL ? root : "", sizeof(z.root) - 1);

    EnterCriticalSection(&g_lock);
    NoteInstalledZip(z.zip, titleId, mediaId, z.folder, content, z.root);
    LeaveCriticalSection(&g_lock);

    CreateDirectoryA("game:\\Store", NULL); // fails harmlessly once it exists
    FILE *f = fopen(INSTALLED_LIST, "ab");
    if (f == NULL)
    {
        dprintf("[game] couldn't note the install in %s\n", INSTALLED_LIST);
        return;
    }
    WriteInstalledLine(f, z);
    fclose(f);
}

bool GameZipInstalledAs(const char *zipName, unsigned long *outTitleId, unsigned long *outMediaId)
{
    if (!g_running || zipName == NULL)
        return false;

    bool found = false;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < g_installedCount && !found; ++i)
    {
        if (strcmp(g_installed[i].zip, zipName) == 0)
        {
            found = true;
            if (outTitleId != NULL)
                *outTitleId = g_installed[i].titleId;
            if (outMediaId != NULL)
                *outMediaId = g_installed[i].mediaId;
        }
    }
    LeaveCriticalSection(&g_lock);
    return found;
}

bool IsGameZipInstalled(const char *zipName)
{
    return GameZipInstalledAs(zipName, NULL, NULL);
}

bool GameZipInstalledPath(const char *zipName, char *out, size_t outSize)
{
    if (!g_running || zipName == NULL || outSize == 0)
        return false;

    bool found = false;
    out[0] = '\0';
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < g_installedCount && !found; ++i)
    {
        const InstalledZip &z = g_installed[i];
        if (strcmp(z.zip, zipName) != 0)
            continue;
        // A content disc's packages are add-ons for the game: no game to
        // start, and nothing a new version of it should take away.
        if (z.content)
            break;
        found = true;
        if (z.folder[0] != '\0')
        {
            _snprintf(out, outSize, "%s", z.folder);
            out[outSize - 1] = '\0';
        }
        else
            PackagePathOf(NoteRoot(z, g_gamesPath), z.titleId, z.mediaId, out, outSize);
    }
    LeaveCriticalSection(&g_lock);
    return found && out[0] != '\0';
}

// The file written afresh from the notes kept - it's a few lines, and this
// keeps it from growing with every reinstall.
static void RewriteInstalledList()
{
    static InstalledZip kept[MAX_INSTALLED_ZIPS];
    EnterCriticalSection(&g_lock);
    const int keptCount = g_installedCount;
    memcpy(kept, g_installed, keptCount * sizeof(InstalledZip));
    LeaveCriticalSection(&g_lock);

    FILE *f = fopen(INSTALLED_LIST, "wb");
    if (f == NULL)
    {
        dprintf("[game] couldn't rewrite %s\n", INSTALLED_LIST);
        return;
    }
    for (int i = 0; i < keptCount; ++i)
        WriteInstalledLine(f, kept[i]);
    fclose(f);
}

void ForgetInstalledZip(const char *zipName)
{
    if (!g_running || zipName == NULL)
        return;

    EnterCriticalSection(&g_lock);
    int keptCount = 0;
    for (int i = 0; i < g_installedCount; ++i)
    {
        if (strcmp(g_installed[i].zip, zipName) != 0)
            g_installed[keptCount++] = g_installed[i];
    }
    g_installedCount = keptCount;
    LeaveCriticalSection(&g_lock);
    RewriteInstalledList();
}

// Out of the notes: every one whose game is at this path - a package's
// header or a folder game's folder. True if any was.
static bool ForgetInstalledPath(const char *path)
{
    bool forgot = false;
    EnterCriticalSection(&g_lock);
    int keptCount = 0;
    for (int i = 0; i < g_installedCount; ++i)
    {
        const InstalledZip &z = g_installed[i];
        char at[600];
        if (z.folder[0] != '\0')
            _snprintf(at, sizeof(at), "%s", z.folder);
        else
            PackagePathOf(NoteRoot(z, g_gamesPath), z.titleId, z.mediaId, at, sizeof(at));
        at[sizeof(at) - 1] = '\0';
        if (_stricmp(at, path) == 0)
            forgot = true;
        else
            g_installed[keptCount++] = g_installed[i];
    }
    g_installedCount = keptCount;
    LeaveCriticalSection(&g_lock);
    return forgot;
}

void RecheckInstalledZips()
{
    if (!g_running)
        return;

    // Looked at outside the lock - the drive can be slow - then the ones
    // gone taken out under it, by zip, in case a note changed meanwhile.
    static InstalledZip notes[MAX_INSTALLED_ZIPS];
    EnterCriticalSection(&g_lock);
    const int count = g_installedCount;
    memcpy(notes, g_installed, count * sizeof(InstalledZip));
    LeaveCriticalSection(&g_lock);

    bool changed = false;
    for (int i = 0; i < count; ++i)
    {
        if (NoteStillThere(notes[i], g_gamesPath))
            continue;
        EnterCriticalSection(&g_lock);
        int keptCount = 0;
        for (int j = 0; j < g_installedCount; ++j)
        {
            if (strcmp(g_installed[j].zip, notes[i].zip) != 0)
                g_installed[keptCount++] = g_installed[j];
        }
        g_installedCount = keptCount;
        LeaveCriticalSection(&g_lock);
        changed = true;
    }
    if (changed)
        RewriteInstalledList();
}

static void RemoveFolder(const char *dir);

// The version this install replaces, now it's in: each of its packages or
// folders, and the notes for them. Never what the install itself wrote -
// keep, its package's header or its folder - nor anything inside that.
// DLC, title updates and saves are the title's, not the version's: kept.
static void RemoveReplacedVersion(const GameRequest &req, const char *keep)
{
    const char *at = req.replaces;
    bool forgot = false;
    while (*at != '\0')
    {
        const char *end = strchr(at, '\n');
        const size_t n = end != NULL ? (size_t)(end - at) : strlen(at);
        char path[600];
        if (n > 0 && n < sizeof(path))
        {
            memcpy(path, at, n);
            path[n] = '\0';
            const size_t keepLen = strlen(keep);
            const bool kept = keep[0] != '\0' &&
                              (_stricmp(path, keep) == 0 ||
                               (_strnicmp(path, keep, n) == 0 && keepLen > n && keep[n] == '\\'));
            if (kept)
                dprintf("[game] not replacing %s - the new version is there\n", path);
            else if (GetFileAttributesA(path) & FILE_ATTRIBUTE_DIRECTORY)
            {
                if (PathExists(path))
                {
                    dprintf("[game] replaced: removing the folder %s\n", path);
                    RemoveFolder(path);
                    // A disc folder's game folder goes with its last disc -
                    // RemoveDirectory takes only an empty one.
                    const char *slash = strrchr(path, '\\');
                    if (slash != NULL && _strnicmp(slash + 1, "Disc", 4) == 0)
                    {
                        char parent[600];
                        _snprintf(parent, sizeof(parent), "%.*s", (int)(slash - path), path);
                        parent[sizeof(parent) - 1] = '\0';
                        RemoveDirectoryA(parent);
                    }
                }
            }
            else
            {
                // A package: its header, and its data beside it.
                dprintf("[game] replaced: removing the package %s\n", path);
                DeleteFileA(path);
                char data[620];
                _snprintf(data, sizeof(data), "%s.data", path);
                data[sizeof(data) - 1] = '\0';
                if (PathExists(data))
                    RemoveFolder(data);
            }
            if (!kept && ForgetInstalledPath(path))
                forgot = true;
        }
        if (end == NULL)
            break;
        at = end + 1;
    }
    if (forgot)
        RewriteInstalledList();
}

// The used slot whose job is in `state`, with the lowest id above `after`
// (or highest below it, with newestFirst) - the order the Queue lists them.
// -1 for none. Under the lock.
static int NextJob(QueueJobState state, int after, bool newestFirst)
{
    int pick = -1;
    for (int i = 0; i < MAX_GAME_JOBS; ++i)
    {
        if (!g_jobs[i].used || g_jobs[i].snap.state != state)
            continue;
        int id = g_jobs[i].snap.id;
        if (newestFirst ? (id >= after) : (id <= after))
            continue;
        if (pick < 0 || (newestFirst ? id > g_jobs[pick].snap.id : id < g_jobs[pick].snap.id))
            pick = i;
    }
    return pick;
}

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

static unsigned short LE16(const unsigned char *p) { return (unsigned short)(p[0] | (p[1] << 8)); }
static unsigned long LE32(const unsigned char *p)
{
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8) | ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}
static unsigned long long LE64(const unsigned char *p)
{
    return (unsigned long long)LE32(p) | ((unsigned long long)LE32(p + 4) << 32);
}

// The HTTP client's own chatter, minus the progress lines: two connections
// over a few hundred pieces would otherwise write thousands of them to the
// log. Failures still get through.
static void QuietPrint(const char *format, ...)
{
    char line[1024];
    va_list args;
    va_start(args, format);
    _vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    line[sizeof(line) - 1] = '\0';

    if (strstr(line, "ERROR") != NULL || strstr(line, "Failed") != NULL || strstr(line, "failed") != NULL)
        dprintf("%s", line);
}

// A GET into a buffer, following redirects. *ioUrl ends up where the last
// redirect led.
static int Get(std::string &ioUrl, const char *auth, const char *range, char *buffer,
               unsigned long long capacity, unsigned long long *outLen)
{
    char headers[1024];
    _snprintf(headers, sizeof(headers), "%s%s", auth != NULL ? auth : "", range != NULL ? range : "");
    headers[sizeof(headers) - 1] = '\0';

    // The PC helper: plain HTTP, no redirects. Callers leave room for the
    // NUL past capacity, and the helper answers a range with every byte of it
    // (0-65535 is 65536 bytes), so don't shave one off here.
    if (_strnicmp(ioUrl.c_str(), "http://", 7) == 0)
    {
        *outLen = 0;
        return HttpGetPlain(ioUrl.c_str(), headers, buffer, capacity, outLen);
    }

    for (int hop = 0; hop < 4; ++hop)
    {
        unsigned long long len = capacity;
        int status = httpRequestHTTPS(ioUrl, HTTP_GET, NULL, headers, "", buffer, &len, false, NULL, 0, QuietPrint);
        if (status == 302 || status == 301)
        {
            char next[2048];
            strncpy(next, buffer, sizeof(next) - 1);
            next[sizeof(next) - 1] = '\0';
            ioUrl = next;
            continue;
        }
        *outLen = len;
        return status;
    }
    *outLen = 0;
    return -1;
}

static void DriveOf(const char *path, char *out, size_t outSize)
{
    const char *colon = strchr(path, ':');
    size_t n = (colon != NULL) ? (size_t)(colon - path) + 1 : 0;
    if (n == 0 || n >= outSize)
        n = 0;
    memcpy(out, path, n);
    out[n] = '\0';
}

// A file's size, or 0.
static unsigned long long FileSize(const char *path)
{
    WIN32_FILE_ATTRIBUTE_DATA attrs;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &attrs))
        return 0;
    return ((unsigned long long)attrs.nFileSizeHigh << 32) | attrs.nFileSizeLow;
}

// Every file in a folder, then the folder.
static void RemoveFolder(const char *dir)
{
    char pattern[600];
    _snprintf(pattern, sizeof(pattern), "%s\\*", dir);
    pattern[sizeof(pattern) - 1] = '\0';

    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
                continue;
            char path[600];
            _snprintf(path, sizeof(path), "%s\\%s", dir, fd.cFileName);
            path[sizeof(path) - 1] = '\0';
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                RemoveFolder(path);
            else
                DeleteFileA(path);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryA(dir);
}

static void StagingRoot(const char *gamesPath, char *out, size_t outSize)
{
    char drive[16];
    DriveOf(gamesPath, drive, sizeof(drive));
    _snprintf(out, outSize, "%s\\" STAGING_FOLDER, drive);
    out[outSize - 1] = '\0';
}

// ---------------------------------------------------------------------------
// The installs still to do, kept between runs - see QueueState.h
// ---------------------------------------------------------------------------

#define INSTALL_STATE_FILE "game:\\QueuedInstalls.txt"
#define INSTALL_STATE_MAX  (24 * 1024) // MAX_GAME_JOBS of jobs and records both

// How many finished rows are kept, the oldest dropped. There are only
// MAX_GAME_JOBS slots and the installs still to do have first claim, so this
// is half of them rather than most.
#define MAX_FINISHED_KEPT 4

// Under the lock. The pieces on the drive are only half of carrying on: this
// is the half that says which game they belong to. Not written while the app
// is closing - closing cancels every job, and the file has to keep them.
//
// What finished is written too, as records - see the note on records in
// DownloadQueue.cpp. An install that failed overnight has to leave something
// behind saying so.
static void SaveInstallStateLocked()
{
    if (!g_running || g_shutdown)
        return;

    char text[INSTALL_STATE_MAX];
    size_t at = 0;
    text[0] = '\0';
    AppendQueueStateText(text, sizeof(text), &at,
                         "# Omni360 - the game installs still to do when this was written\nformat=1\n");

    int jobs = 0;
    for (int i = 0; i < MAX_GAME_JOBS; ++i)
    {
        const GameJob &job = g_jobs[i];
        if (!job.used || job.snap.state == QUEUE_FINISHED)
            continue;

        AppendQueueStateText(text, sizeof(text), &at, "job=game\nitem=%s\nfile=%s\nsize=%I64u\nname=%s\ntitleid=%08lX\n",
                             job.request.item, job.request.zipName, job.request.zipSize, job.request.name,
                             job.request.titleId);
        if (job.request.installTo[0] != '\0')
            AppendQueueStateText(text, sizeof(text), &at, "installto=%s\n", job.request.installTo);
        for (const char *r = job.request.replaces; *r != '\0';)
        {
            const char *end = strchr(r, '\n');
            const int n = end != NULL ? (int)(end - r) : (int)strlen(r);
            AppendQueueStateText(text, sizeof(text), &at, "replaces=%.*s\n", n, r);
            r = end != NULL ? end + 1 : r + n;
        }

        // job.pause counts as paused even before the download has noticed:
        // the app closing in between must not restart it.
        if (job.snap.state == QUEUE_PAUSED || (job.pause && !job.cancel))
            AppendQueueStateText(text, sizeof(text), &at, "paused=1\n");
        if (job.snap.fraction >= 0.0f)
            AppendQueueStateText(text, sizeof(text), &at, "progress=%d\n", (int)(job.snap.fraction * 1000.0f));

        jobs++;
    }

    // Then what finished, newest kept, written oldest first. Cancelled ones
    // are left out: the user did that one and knows.
    //
    // The item and the file are in a record as well as a name, because
    // clearing a failed row is what discards the pieces it left on the drive
    // - and RemoveGameJob needs both to find them.
    int order[MAX_GAME_JOBS];
    int records = 0;

    for (int i = 0; i < MAX_GAME_JOBS; ++i)
    {
        const GameJob &job = g_jobs[i];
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

    int first = records - MAX_FINISHED_KEPT;
    if (first < 0)
        first = 0;

    for (int i = first; i < records; ++i)
    {
        const GameJob &job = g_jobs[order[i]];
        AppendQueueStateText(text, sizeof(text), &at,
                             "done=game\nitem=%s\nfile=%s\nsize=%I64u\nname=%s\ntitleid=%08lX\n"
                             "title=%s\noutcome=%d\nresult=%s\ndetail=%s\n",
                             job.request.item, job.request.zipName, job.request.zipSize, job.request.name,
                             job.request.titleId, job.snap.title, (int)job.snap.outcome, job.snap.resultText,
                             job.snap.resultDetail);

        if (job.told)
            AppendQueueStateText(text, sizeof(text), &at, "told=1\n");
    }

    if (jobs > 0 || records > 0)
        WriteQueueStateFile(INSTALL_STATE_FILE, text);
    else
        DeleteQueueStateFile(INSTALL_STATE_FILE);
}

// A record of an install that finished last time, put back as a row and
// nothing else: never run again, and already handed over so main.cpp doesn't
// re-announce it or rescan the library for it. See RestoreFinishedRecord in
// DownloadQueue.cpp, which this follows.
static void RestoreFinishedInstall(const GameRequest &request, const char *title, int outcome,
                                   const char *resultText, const char *resultDetail, bool told)
{
    EnterCriticalSection(&g_lock);

    // The installs still to do were restored first and have first claim.
    int slot = -1, oldest = -1;
    for (int i = 0; i < MAX_GAME_JOBS; ++i)
    {
        if (!g_jobs[i].used)
        {
            slot = i;
            break;
        }
        if (g_jobs[i].snap.state == QUEUE_FINISHED && g_jobs[i].handedOver &&
            (oldest < 0 || g_jobs[i].snap.id < g_jobs[oldest].snap.id))
            oldest = i;
    }
    if (slot < 0)
        slot = oldest;
    if (slot < 0)
    {
        LeaveCriticalSection(&g_lock);
        return;
    }

    GameJob &job = g_jobs[slot];
    memset(&job, 0, sizeof(job));

    job.used = true;
    job.request = request;
    job.handedOver = true;
    job.told = true; // counted below if it wasn't already, and now it has been
    job.snap.id = g_nextId++;
    job.snap.kind = QUEUE_JOB_GAME_INSTALL;
    job.snap.state = QUEUE_FINISHED;
    job.snap.outcome = (QueueOutcome)outcome;
    job.snap.titleId = request.titleId;
    job.snap.fraction = -1.0f;
    job.snap.notify = false;
    _snprintf(job.snap.gameName, sizeof(job.snap.gameName), "%s", request.name);
    job.snap.gameName[sizeof(job.snap.gameName) - 1] = '\0';
    _snprintf(job.snap.title, sizeof(job.snap.title), "%s", title);
    job.snap.title[sizeof(job.snap.title) - 1] = '\0';
    _snprintf(job.snap.resultText, sizeof(job.snap.resultText), "%s", resultText);
    job.snap.resultText[sizeof(job.snap.resultText) - 1] = '\0';
    _snprintf(job.snap.resultDetail, sizeof(job.snap.resultDetail), "%s", resultDetail);
    job.snap.resultDetail[sizeof(job.snap.resultDetail) - 1] = '\0';

    LeaveCriticalSection(&g_lock);

    if (!told)
        NoteRestoredRecord(outcome != QUEUE_OUTCOME_INSTALLED && outcome != QUEUE_OUTCOME_ALREADY_INSTALLED);
}

// ---------------------------------------------------------------------------
// What a download leaves behind
// ---------------------------------------------------------------------------
//
// The pieces stay on the drive when the app closes part way through, so the
// next run carries on from them instead of fetching 7-9 GB again. That only
// works if a later run can find them and be sure of them, which is what the
// two things here are for.
//
// The folder is named from the download itself - the item and the file in it
// - rather than from the job's id, which starts again at GAME_JOB_ID_BASE
// every run and so named a folder nothing could ever look up again.
//
// Beside the pieces is a note saying which file they came from and how it was
// shaped. A piece is only good for the file it was cut from, and archive.org
// does replace files under the same name, so the pieces are used only when
// the note matches what the server says today, byte for byte; otherwise the
// folder is thrown away and the download starts over. The note is also what
// marks a folder as this scheme's: one without it is from before this and is
// swept at startup.

#define STAGING_NOTE "staged.txt"

// FATX allows 42 characters, which the item and file name together go well
// past, so the folder is named by their checksum.
static unsigned long StagingKey(const char *item, const char *zipName)
{
    unsigned long key = crc32(0L, Z_NULL, 0);
    key = crc32(key, (const Bytef *)item, (uInt)strlen(item) + 1); // the NUL keeps the two apart
    return crc32(key, (const Bytef *)zipName, (uInt)strlen(zipName));
}

static void StagingDirFor(const char *root, const GameRequest &req, char *out, size_t outSize)
{
    _snprintf(out, outSize, "%s\\G%08lX", root, StagingKey(req.item, req.zipName));
    out[outSize - 1] = '\0';
}

static void StagingNotePath(const char *dir, char *out, size_t outSize)
{
    _snprintf(out, outSize, "%s\\" STAGING_NOTE, dir);
    out[outSize - 1] = '\0';
}

// Everything the pieces depend on: the file they were cut from and where the
// image sits inside it. Compared whole, so anything that moves invalidates
// them.
static void StagingNoteText(const GameRequest &req, unsigned long long dataStart, unsigned long long packed,
                            unsigned long crc, char *out, size_t outSize)
{
    _snprintf(out, outSize, "item=%s\nzip=%s\nsize=%I64u\nstart=%I64u\npacked=%I64u\ncrc=%08lX\n",
              req.item, req.zipName, req.zipSize, dataStart, packed, crc);
    out[outSize - 1] = '\0';
}

#define STAGING_NOTE_MAX 768

static bool WriteStagingNote(const char *dir, const char *text)
{
    char path[600];
    StagingNotePath(dir, path, sizeof(path));

    FILE *f = fopen(path, "wb");
    if (f == NULL)
        return false;
    const size_t n = strlen(text);
    const bool written = (fwrite(text, 1, n, f) == n);
    return (fclose(f) == 0) && written;
}

// The note as it is on disk, or "" if there is none.
static void ReadStagingNote(const char *dir, char *out, size_t outSize)
{
    out[0] = '\0';

    char path[600];
    StagingNotePath(dir, path, sizeof(path));

    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return;
    const size_t n = fread(out, 1, outSize - 1, f);
    fclose(f);
    out[n] = '\0';
}

// --- The deflate index, kept beside the pieces ------------------------------
//
// A zip's image can only be read at an offset once the stream has been
// indexed, and indexing means decompressing the whole thing - minutes of
// reading the drive back for a game of several gigabytes. A download that
// arrives whole and then stops before it finishes installing - paused, or the
// app closed - would pay that again on the way back in, so the points are
// written next to the pieces and picked up with them. The file is stamped
// with the staging note, so it dies with the download it belongs to.

#define STAGING_INDEX "index.bin"
#define STAGING_INDEX_MAGIC "OMNIIDX1"

static void StagingIndexPath(const char *dir, char *out, size_t outSize)
{
    _snprintf(out, outSize, "%s\\" STAGING_INDEX, dir);
    out[outSize - 1] = '\0';
}

static void DiscardStagingIndex(const char *dir)
{
    char path[600];
    StagingIndexPath(dir, path, sizeof(path));
    DeleteFileA(path);
}

// Best effort: a download that can't write its index still installs, it just
// won't be as quick to pick up again.
static bool WriteStagingIndex(const char *dir, const char *note, unsigned long long unpacked, unsigned long crc,
                              const InflatePoint *points, int count)
{
    if (points == NULL || count <= 0)
        return false;

    char path[600];
    StagingIndexPath(dir, path, sizeof(path));

    FILE *f = fopen(path, "wb");
    if (f == NULL)
        return false;

    const unsigned long noteLen = (unsigned long)strlen(note);
    bool ok = fwrite(STAGING_INDEX_MAGIC, 1, 8, f) == 8 && fwrite(&noteLen, sizeof(noteLen), 1, f) == 1 &&
              fwrite(note, 1, noteLen, f) == noteLen && fwrite(&unpacked, sizeof(unpacked), 1, f) == 1 &&
              fwrite(&crc, sizeof(crc), 1, f) == 1 && fwrite(&count, sizeof(count), 1, f) == 1;
    for (int i = 0; ok && i < count; ++i)
        ok = fwrite(&points[i], sizeof(InflatePoint), 1, f) == 1;

    if (fclose(f) != 0)
        ok = false;
    if (!ok)
        DeleteFileA(path);
    return ok;
}

// The points from an earlier run, if they're this same download's. The caller
// owns what comes back and frees it the same way it frees the indexer's.
static InflatePoint *ReadStagingIndex(const char *dir, const char *note, unsigned long long unpacked, unsigned long crc,
                                      int *outCount)
{
    *outCount = 0;

    char path[600];
    StagingIndexPath(dir, path, sizeof(path));

    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return NULL;

    char magic[8];
    unsigned long noteLen = 0;
    char theirs[STAGING_NOTE_MAX];
    unsigned long long theirUnpacked = 0;
    unsigned long theirCrc = 0;
    int count = 0;
    InflatePoint *points = NULL;

    bool ok = fread(magic, 1, 8, f) == 8 && memcmp(magic, STAGING_INDEX_MAGIC, 8) == 0 &&
              fread(&noteLen, sizeof(noteLen), 1, f) == 1 && noteLen < sizeof(theirs);
    if (ok)
    {
        ok = fread(theirs, 1, noteLen, f) == noteLen;
        theirs[ok ? noteLen : 0] = '\0';
    }
    ok = ok && strcmp(theirs, note) == 0 && fread(&theirUnpacked, sizeof(theirUnpacked), 1, f) == 1 &&
         theirUnpacked == unpacked && fread(&theirCrc, sizeof(theirCrc), 1, f) == 1 && theirCrc == crc &&
         fread(&count, sizeof(count), 1, f) == 1 && count > 0 && count < 100000;

    if (ok)
    {
        points = (InflatePoint *)malloc((size_t)count * sizeof(InflatePoint));
        ok = points != NULL;
        for (int i = 0; ok && i < count; ++i)
            ok = fread(&points[i], sizeof(InflatePoint), 1, f) == 1;
    }
    fclose(f);

    if (!ok)
    {
        free(points);
        return NULL;
    }
    *outCount = count;
    return points;
}

// Which pieces of the download are already whole. A piece counts only at
// exactly the length it covers: a shorter one was cut off mid-transfer, and
// is fetched again rather than trusted.
static unsigned long long ScanStagedPieces(const ZipPieces &pieces, unsigned long pieceCount,
                                           unsigned long long needed, bool *done, unsigned long *outCount)
{
    unsigned long long bytes = 0;
    unsigned long count = 0;

    for (unsigned long index = 0; index < pieceCount; ++index)
    {
        unsigned long long from = (unsigned long long)index * PIECE_SIZE;
        unsigned long long length = (from + PIECE_SIZE > needed) ? needed - from : PIECE_SIZE;

        char path[320];
        pieces.PiecePath(index, path, sizeof(path));
        if (FileSize(path) != length)
            continue;

        done[index] = true;
        bytes += length;
        count++;
    }

    *outCount = count;
    return bytes;
}

// Throws a staged download away. The note goes first: a piece still held open
// somewhere can refuse to be deleted, and a folder left half-removed must not
// be one a later run carries on from - without its note it is something
// nothing picks up and the next startup sweeps.
static void DiscardStaging(const char *dir)
{
    char path[600];
    StagingNotePath(dir, path, sizeof(path));
    DeleteFileA(path);
    RemoveFolder(dir);
}

// Removes staging folders no download can pick up again: the ones from before
// the pieces were kept, which are named after a job id this run will never
// issue, and any left without a readable note.
static void SweepStaging(const char *root)
{
    char pattern[600];
    _snprintf(pattern, sizeof(pattern), "%s\\*", root);
    pattern[sizeof(pattern) - 1] = '\0';

    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;

    do
    {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            continue;

        char dir[600], note[STAGING_NOTE_MAX];
        _snprintf(dir, sizeof(dir), "%s\\%s", root, fd.cFileName);
        dir[sizeof(dir) - 1] = '\0';

        ReadStagingNote(dir, note, sizeof(note));
        if (note[0] == '\0')
        {
            dprintf("[game] clearing out %s - nothing says what it was downloading\n", dir);
            RemoveFolder(dir);
        }
    } while (FindNextFileA(h, &fd));

    FindClose(h);
}

// ---------------------------------------------------------------------------
// The zip's directory
// ---------------------------------------------------------------------------

struct ZipMember
{
    char name[512];
    unsigned short method;
    unsigned long crc;
    unsigned long long packed;
    unsigned long long unpacked;
    unsigned long long localHeader;
};

// The End of Central Directory record from the zip's last 64KB, its ZIP64
// locator and record when the sizes need 64 bits, and the first central
// directory entry with its ZIP64 extra field. Redump zips hold one member.
static bool ReadZipDirectory(const std::string &url, const char *auth, unsigned long long zipSize, ZipMember *out)
{
    const unsigned long TAIL = 65536;
    unsigned char *tail = (unsigned char *)malloc(TAIL + 4096);
    if (tail == NULL)
        return false;

    unsigned long long start = zipSize > TAIL ? zipSize - TAIL : 0;
    char range[96];
    _snprintf(range, sizeof(range), "Range: bytes=%I64u-%I64u\r\n", start, zipSize - 1);
    range[sizeof(range) - 1] = '\0';

    std::string u = url;
    unsigned long long len = 0;
    int status = Get(u, auth, range, (char *)tail, TAIL + 4095, &len);
    if ((status != 206 && status != 200) || len < 22)
    {
        dprintf("[game] zip directory: HTTP %d, %I64u bytes\n", status, len);
        free(tail);
        return false;
    }

    long eocd = -1;
    for (long i = (long)len - 22; i >= 0; --i)
    {
        if (LE32(tail + i) == 0x06054B50)
        {
            eocd = i;
            break;
        }
    }

    bool ok = false;
    if (eocd >= 0)
    {
        unsigned long long cdOffset = LE32(tail + eocd + 16);
        if (eocd >= 20 && LE32(tail + eocd - 20) == 0x07064B50)
        {
            unsigned long long z64 = LE64(tail + eocd - 20 + 8);
            if (z64 >= start && z64 - start + 56 <= len && LE32(tail + (z64 - start)) == 0x06064B50)
                cdOffset = LE64(tail + (z64 - start) + 48);
        }

        if (cdOffset >= start && cdOffset - start + 46 <= len && LE32(tail + (cdOffset - start)) == 0x02014B50)
        {
            const unsigned char *cd = tail + (cdOffset - start);
            out->method = LE16(cd + 10);
            out->crc = LE32(cd + 16);
            out->packed = LE32(cd + 20);
            out->unpacked = LE32(cd + 24);
            out->localHeader = LE32(cd + 42);
            unsigned short nameLen = LE16(cd + 28), extraLen = LE16(cd + 30);

            unsigned short copy = nameLen < sizeof(out->name) - 1 ? nameLen : (unsigned short)(sizeof(out->name) - 1);
            memcpy(out->name, cd + 46, copy);
            out->name[copy] = '\0';

            const unsigned char *extra = cd + 46 + nameLen, *extraEnd = extra + extraLen;
            while (extra + 4 <= extraEnd)
            {
                unsigned short id = LE16(extra), size = LE16(extra + 2);
                if (id == 0x0001)
                {
                    const unsigned char *f = extra + 4;
                    if (out->unpacked == 0xFFFFFFFFUL) { out->unpacked = LE64(f); f += 8; }
                    if (out->packed == 0xFFFFFFFFUL) { out->packed = LE64(f); f += 8; }
                    if (out->localHeader == 0xFFFFFFFFUL) { out->localHeader = LE64(f); f += 8; }
                }
                extra += 4 + size;
            }
            ok = true;
        }
    }

    if (!ok)
        dprintf("[game] the zip's directory couldn't be read from its last 64KB\n");
    free(tail);
    return ok;
}

// ---------------------------------------------------------------------------
// A game kept in a RAR
// ---------------------------------------------------------------------------
//
// Some games are on archive.org only as RARs (XBOX_360_1). The Store lists
// one only once make_store_titles.py has seen it's stored - no compression,
// "-m0" - so the disc image is in the RAR byte for byte, and is read straight
// out of the download, with no unpacking. A compressed one is unpacked on the
// console as it downloads (DownloadingRar, below). Encrypted or split ones are
// refused.

enum RarMemberResult
{
    RAR_MEMBER_OK,
    RAR_MEMBER_UNREADABLE,  // the headers couldn't be fetched or made sense of
    RAR_MEMBER_ENCRYPTED,
    RAR_MEMBER_SPLIT
};

// Whether a RAR's file is its disc image: an .iso, or anything a gigabyte or
// more. Some RARs hold a 30-byte "DVD1.dvd" layer-break note before it.
static bool IsDiscImage(const RarEntry &entry)
{
    const size_t n = strlen(entry.name);
    return (n > 4 && _stricmp(entry.name + n - 4, ".iso") == 0) || entry.unpSize >= 1000000000ULL;
}

// The archive's disc image: its size, CRC, and where its data starts.
static RarMemberResult ReadRarMember(const std::string &url, const char *auth, RarFormat format,
                                     unsigned long signatureLen, ZipMember *out, unsigned long long *outDataStart,
                                     bool *outHasCrc, bool *outCompressed, bool *outFolder)
{
    *outFolder = false;
    const unsigned long HEAD = 65536;
    unsigned char *head = (unsigned char *)malloc(HEAD + 1);
    if (head == NULL)
        return RAR_MEMBER_UNREADABLE;
    std::string u = url;
    unsigned long long len = 0;
    const int status = Get(u, auth, "Range: bytes=0-65535\r\n", (char *)head, HEAD, &len);
    if (status != 206 && status != 200)
    {
        dprintf("[game] RAR headers: HTTP %d\n", status);
        free(head);
        return RAR_MEMBER_UNREADABLE;
    }

    RarMemberResult result = RAR_MEMBER_UNREADABLE;
    unsigned long long at = signatureLen;
    for (int i = 0; i < 32 && at < len; ++i)
    {
        RarEntry entry;
        unsigned long long next = 0;
        const int r = RarParseHeader(format, head + at, (unsigned long)(len - at), &entry, &next);
        if (r == RAR_HEADER_ENCRYPTED)
        {
            result = RAR_MEMBER_ENCRYPTED;
            break;
        }
        if (r != RAR_HEADER_OK)
            break;
        // A folder game's first file is one of its own - default.xex, or
        // whatever sorts first - rather than an image or the .dvd note
        // that can come before one. Its files are all unpacked; see
        // RarUnpackAll.
        const size_t nameLen = strlen(entry.name);
        if (entry.isFile && !IsDiscImage(entry) &&
            !(nameLen > 4 && _stricmp(entry.name + nameLen - 4, ".dvd") == 0))
        {
            dprintf("[game] RAR%d starts with \"%s\" - a folder game%s%s\n", format == RAR_FORMAT_5 ? 5 : 4,
                    entry.name, entry.encrypted ? ", encrypted" : "", entry.split ? ", split" : "");
            if (entry.encrypted)
                result = RAR_MEMBER_ENCRYPTED;
            else if (entry.split)
                result = RAR_MEMBER_SPLIT;
            else
            {
                *outFolder = true;
                *outCompressed = true;
                out->name[0] = '\0';
                out->method = 0;
                out->crc = 0;
                out->localHeader = 0;
                *outDataStart = 0;
                *outHasCrc = false;
                result = RAR_MEMBER_OK;
            }
            break;
        }
        if (entry.isFile && IsDiscImage(entry))
        {
            dprintf("[game] RAR%d member \"%s\": %I64u packed, %I64u unpacked, %s%s%s\n",
                    format == RAR_FORMAT_5 ? 5 : 4, entry.name, entry.packSize, entry.unpSize,
                    entry.stored ? "stored" : "compressed", entry.encrypted ? ", encrypted" : "",
                    entry.split ? ", split" : "");
            if (entry.encrypted)
                result = RAR_MEMBER_ENCRYPTED;
            else if (entry.split)
                result = RAR_MEMBER_SPLIT;
            else
            {
                *outCompressed = !entry.stored || entry.packSize != entry.unpSize;
                _snprintf(out->name, sizeof(out->name), "%s", entry.name);
                out->name[sizeof(out->name) - 1] = '\0';
                out->method = 0;
                out->crc = entry.crc;
                out->packed = entry.packSize;
                out->unpacked = entry.unpSize;
                out->localHeader = at;
                *outDataStart = at + entry.dataOffset;
                *outHasCrc = entry.hasCrc;
                result = RAR_MEMBER_OK;
            }
            break;
        }
        at += next;
    }
    free(head);
    return result;
}

// The image, straight out of the downloaded pieces from where it starts.
class StoredSource : public GodSource
{
public:
    StoredSource(ZipPieces *pieces_, unsigned long long start_, unsigned long long size_)
        : pieces(pieces_), start(start_), size(size_)
    {
    }
    bool ReadAt(unsigned long long offset, void *buffer, unsigned long len)
    {
        if (offset + len > size)
            return false;
        return pieces->Read(start + offset, buffer, len);
    }
    unsigned long long Size() { return size; }

private:
    ZipPieces *pieces;
    unsigned long long start;
    unsigned long long size;
};

// ---------------------------------------------------------------------------
// Downloading, two pieces at a time
// ---------------------------------------------------------------------------

static std::string HostOf(const std::string &url); // with the server ranking, below

// A connection that does badly over a window is dropped and its piece
// resumed - a server that trickles never trips the HTTP client's timeout,
// which waits for nothing at all to arrive.
//
// "Badly" is judged against the other connections, not against a number.
// Two fixed floors have now failed for the same reason: 512 KB/s was a
// trickle to a line that does 2-4 MB/s but more than a slower line ever
// had, and a floor set from the ranking probe fared no better, because the
// probe's first 4 MB arrives about four times faster than the download that
// follows it - 1.58 MB/s probed, 0.13-0.38 MB/s delivered, so every window
// dropped and no piece finished (issue #3).
//
// The connections share one line, so they are each other's measure: one
// far behind the others is stuck and worth re-opening, while all of them
// equally slow is simply the line, and dropping them helps nothing. Below
// SLOW_TRICKLE nothing is moving whatever the peers say.
#define SLOW_WINDOW_MS     20000
#define SLOW_TRICKLE       (48ULL * 1024)
#define SLOW_PEER_SHARE    4 // dropped under a quarter of the best peer
#define RESUME_LOG_MS      10000 // how often a resumed piece reports itself

// How long a connection may receive nothing at all before it's dropped and
// resumed - the slow check can't see a stall, as nothing arrives to check.
// archive.org's servers pause, all of a download's connections together, and
// carry on by themselves: 2 to 4 seconds each time, from a PC that waited them
// out (2026-12-30). It was 3 seconds, which hung up just before most of them
// ended: 156 times in one 8 GB game that day, each a new connection to a
// server whose first answer took up to 4.3 seconds as well. The 3 was from
// 2026-11-10, when the connections asked for more between them than the line
// could hold (ARCHIVE_CONNECTIONS, downloadFile.h) and a stall lasted until
// they were dropped.
#define STALL_TIMEOUT_MS   6000
// On Wi-Fi, gaps of a few seconds are the line's normal state, not a stall:
// issue #25's log dropped dozens of connections at 3 seconds that resumed at
// the same speed, each one a new TLS handshake over the slow link. The same
// for a cable that turns out no steadier (ArchiveLineUnsteady).
#define WIFI_STALL_TIMEOUT_MS 10000
#define HELPER_STALL_MS    60000 // the PC helper, which may be waiting on archive.org

// Slow drops and failed retries on one server before moving to the next.
// Cut-offs that resume don't count: every server cuts connections now and
// then, and moving for those would only find slower ones.
#define STRIKES_TO_SWITCH  2
#define STRIKE_SAME_MS     2000   // strikes this close together are one: the same few seconds, on several connections

// How long until a faster server that was moved away from is tried again,
// twice as long each time it fails. It was never: one that didn't answer two
// new connections for 3 seconds, while the rest were getting 9.7 MB/s from
// it, left the last 40% of a game to one giving 2 (2026-12-30).
#define SERVER_AWAY_MS     30000
#define SERVER_AWAY_MAX_MS 480000

// Every connection equally slow is the line, or the server: some start
// quickly and then crawl (13 MB/s for five seconds and under 4 after that,
// from a PC, 2026-12-30), and the ranking only sees the start. So with the
// whole download under CRAWL_RATE, one connection tries another server, on
// the piece it has: what comes is kept. If it does LOOK_WORTH times as well as
// the average of the rest, they all go there; if the line is what's slow, it
// won't. The first LOOK_SETTLE_MS are left out, being the quick start.
#define CRAWL_RATE         (5ULL * 1024 * 1024)
#define LOOK_SETTLE_MS     6000
#define LOOK_MS            15000 // and then it has this long
#define LOOK_WORTH         2
#define LOOK_AGAIN_MS      60000 // from one to the next, twice as long each time
#define LOOK_AGAIN_MAX_MS  480000
#define MAX_SERVERS        5

struct Download
{
    std::string servers[MAX_SERVERS]; // fastest first, redirects already followed
    DWORD roundTrip[MAX_SERVERS];     // ms to each, the shortest seen; 0 for not known
    int serverCount;
    int serverAt;                     // the one in use
    int strikes;                      // against it, since it last brought a whole piece
    DWORD strikeAt;                   // the last of them
    DWORD leftServerAt;               // when it was last moved on from one
    DWORD serverAway;                 // and how long to leave the fastest alone after that
    int fastest;                      // the best of archive.org's own, as far as is known
    int lookSlot;                     // the connection trying another server (CRAWL_RATE), or -1
    int lookServer;                   // that server, and after it's done the last one tried
    DWORD lookAt;                     // when it began, or when the last one ended
    DWORD lookWait;                   // how long until the next
    DWORD lookFrom;                   // when its first seconds were over and the counts below began, or 0
    unsigned long long lookBytes;     // what it has had since then
    unsigned long long lookMoved;     // movedBytes then
    bool moveOver[MAX_CONNECTIONS];   // a much faster server was found: drop and resume there
    int helperServer;                 // the PC helper's place in servers, or -1
    DWORD leftHelperAt;               // when a failing helper was moved away from
    const char *auth;
    ZipPieces *pieces;
    unsigned long long total; // bytes of the zip that are needed
    unsigned long pieceCount;
    unsigned long nextPiece;
    int active;                                    // connections with a piece in hand
    int opened;                                    // connections made to archive.org, over them all, for the log
    unsigned long handedBack[MAX_CONNECTIONS];     // pieces begun by one that then stood down (ArchiveConnectionsNow)
    unsigned long long handedBytes[MAX_CONNECTIONS]; // and how much of each is on the drive
    int handedCount;                               // never more than the connections: they're taken before new ones
    bool *done;
    unsigned long long doneBytes;
    unsigned long long movedBytes;  // everything received, finished pieces or not
    DWORD rateStart;                // and since when, from how much of it, for the service check
    unsigned long long rateFrom;
    unsigned long long lastRate;    // bytes a second over the last full stretch of that, or 0
    unsigned long long inFlight[MAX_CONNECTIONS];
    unsigned long long resumedAt[MAX_CONNECTIONS]; // what a resumed piece already had
    DWORD threadIds[MAX_CONNECTIONS];

    // Each connection's request in hand, for the slow check and the log.
    unsigned long piece[MAX_CONNECTIONS];
    DWORD windowStart[MAX_CONNECTIONS];             // when the current window began
    unsigned long long windowFrom[MAX_CONNECTIONS]; // the request's bytes then
    DWORD lastLog[MAX_CONNECTIONS];
    unsigned long long windowRate[MAX_CONNECTIONS]; // bytes a second over the last full window, 0 if none yet
    bool tooSlow[MAX_CONNECTIONS];                  // dropped by the slow check
    bool trickled[MAX_CONNECTIONS];                 // and it was the server, not the connection
    bool failed;
    int failStatus;
    const bool *cancel;
    const bool *pause;        // the other way a job stops - see Stopping
    HANDLE pieceReady;        // auto-reset: a piece finished, or the download stopped
    volatile LONG running;    // connections still going
    bool interrupted;         // they left for a pause that was then taken back: see ConnectionDone
    DWORD startedAt, endedAt; // endedAt: when the last of them was done
    bool fromArchive;         // counted among the transfers sharing the line
};

// The one whose connections are running, for PieceProgress. Never two at once:
// the next game's only starts when this one's are done (DownloadAhead).
static Download *g_download = NULL;

// How much of it is here, finished pieces or not. Under the lock.
static unsigned long long BytesHere(const Download &d, unsigned long long needed)
{
    unsigned long long bytes = d.doneBytes;
    for (int i = 0; i < MAX_CONNECTIONS; ++i)
        bytes += d.inFlight[i];
    for (int i = 0; i < d.handedCount; ++i)
        bytes += d.handedBytes[i];
    return bytes > needed ? needed : bytes;
}

// The connections and the indexer ask this between every read, and nothing
// else: a pause that isn't here is one that changes the words on screen and
// leaves the download running.
static bool Stopping(const Download *d)
{
    return d->failed || *d->cancel || *d->pause || g_shutdown;
}

// One connection fewer. The last one out gives back this download's share of
// the line, however long the unpacking still takes, and lets the next game's
// download start (DownloadAhead).
static void ConnectionDone(Download *d)
{
    if (InterlockedDecrement(&d->running) != 0)
        return;
    d->endedAt = GetTickCount();

    // Pause and Resume pressed in quick succession: the connections saw the
    // pause and the job didn't, and it would wait for the rest for good. It
    // goes back in line instead (InstallDownload).
    EnterCriticalSection(&g_lock);
    if (d->doneBytes < d->total && !Stopping(d))
        d->failed = d->interrupted = true;
    LeaveCriticalSection(&g_lock);
    SetEvent(d->pieceReady);
    if (d->fromArchive)
        ArchiveTransferEnd();
    LeaveLine(LANE_GAMES);
    SetEvent(g_aheadWake);
}

// The first of archive.org's own in the ranking, or a better one found since.
static int FastestServer(const Download *d)
{
    return d->fastest;
}

// One connection to try another server, with the download crawling. The one
// that gets true drops its request, and its next goes there. Under the lock.
static bool LookElsewhere(Download *d, int slot, unsigned long long wholeRate)
{
    if (wholeRate >= CRAWL_RATE || d->lookSlot >= 0 || d->active < 2 || d->nextPiece >= d->pieceCount ||
        d->serverAt != FastestServer(d) || GetTickCount() - d->lookAt < d->lookWait)
        return false;
    // Each in turn, from the last one tried.
    int server = d->lookServer;
    for (int i = 0; i < d->serverCount; ++i)
    {
        server = (server + 1) % d->serverCount;
        if (server != d->serverAt && server != d->helperServer)
        {
            d->lookSlot = slot;
            d->lookServer = server;
            d->lookAt = GetTickCount();
            d->lookFrom = 0;
            return true;
        }
    }
    return false;
}

// The look is over, whichever way it went. Under the lock.
static void EndLook(Download *d)
{
    d->lookSlot = -1;
    d->lookAt = GetTickCount();
    d->lookWait = d->lookWait == 0 ? LOOK_AGAIN_MS
                  : d->lookWait * 2 < LOOK_AGAIN_MAX_MS ? d->lookWait * 2 : LOOK_AGAIN_MAX_MS;
}

enum LookResult { LOOK_GOING, LOOK_NO_BETTER, LOOK_SLOWER, LOOK_MOVED };

// How the look is going, from its own connection, which has just had some
// more. mine and others are bytes a second, once it's over. Under the lock.
static LookResult JudgeLook(Download *d, unsigned long long more, unsigned long long *mine, unsigned long long *others)
{
    const DWORD now = GetTickCount();
    if (d->lookFrom == 0)
    {
        if (now - d->lookAt >= LOOK_SETTLE_MS)
        {
            d->lookFrom = now != 0 ? now : 1;
            d->lookBytes = 0;
            d->lookMoved = d->movedBytes;
        }
        return LOOK_GOING;
    }
    d->lookBytes += more;
    const DWORD counted = now - d->lookFrom; // the same seconds for both sides
    if (counted < LOOK_MS)
        return LOOK_GOING;

    const int rest = d->active > 1 ? d->active - 1 : 1;
    *mine = d->lookBytes * 1000 / counted;
    *others = (d->movedBytes - d->lookMoved - d->lookBytes) * 1000 / counted / rest;
    const bool stillThere = d->serverAt == FastestServer(d);
    EndLook(d);
    if (!stillThere || *mine < SLOW_TRICKLE || *mine < *others * LOOK_WORTH)
        return *mine < *others ? LOOK_SLOWER : LOOK_NO_BETTER;
    d->fastest = d->serverAt = d->lookServer;
    d->strikes = 0;
    d->serverAway = 0;
    return LOOK_MOVED;
}

// Time to try the fastest server again, after it was moved away from. The
// connection that gets true goes to it; if it does well, the slow check sends
// the others after it. Under the lock.
static bool BackToFastest(Download *d)
{
    if (d->serverAt == d->helperServer || d->serverAt == FastestServer(d) ||
        GetTickCount() - d->leftServerAt < d->serverAway)
        return false;
    d->serverAt = FastestServer(d);
    d->strikes = 0;
    return true;
}

// The HTTP client's progress, for whichever connection is calling: the bytes
// for the Queue page, and the slow check - false drops the request.
static bool PieceProgress(unsigned long long done, unsigned long long, unsigned long long, unsigned long long)
{
    Download *d = g_download;
    if (d == NULL)
        return false;

    const DWORD now = GetTickCount();
    bool report = false, slow = false, back = false, look = false;
    LookResult looked = LOOK_GOING;
    unsigned long long lookRate = 0, othersRate = 0;
    std::string lookHost;
    int slot = -1;
    unsigned long piece = 0;
    unsigned long long total = 0;
    double rate = 0.0, peerRate = 0.0;
    unsigned long long wholeRate = 0; // bytes a second, every connection together
    bool wholeClosed = false;
    std::string host;

    EnterCriticalSection(&g_lock);
    DWORD me = GetCurrentThreadId();
    for (int i = 0; i < MAX_CONNECTIONS; ++i)
    {
        if (d->threadIds[i] == me)
            slot = i;
    }
    bool keepGoing = !Stopping(d);
    if (slot >= 0)
    {
        const unsigned long long had = d->inFlight[slot];
        d->inFlight[slot] = d->resumedAt[slot] + done;
        const unsigned long long more = d->inFlight[slot] > had ? d->inFlight[slot] - had : 0;
        d->movedBytes += more;
        piece = d->piece[slot];
        total = d->inFlight[slot];

        // The PC helper is left out of the slow check: when it's slow, the
        // PC is waiting on archive.org just as the console would be, and its
        // 8 MB chunks arrive in bursts with quiet between. Dropping it for
        // that sent the download to archive.org and back over and over. A
        // helper that's really gone fails to connect, or goes past
        // HELPER_STALL_MS.
        const bool fromHelper = d->helperServer >= 0 && d->serverAt == d->helperServer;
        if (fromHelper || now - d->rateStart >= SLOW_WINDOW_MS)
        {
            wholeClosed = !fromHelper;
            wholeRate = (d->movedBytes - d->rateFrom) * 1000 / (now - d->rateStart + 1);
            d->rateStart = now;
            d->rateFrom = d->movedBytes;
            if (!fromHelper)
            {
                d->lastRate = wholeRate;
                look = keepGoing && LookElsewhere(d, slot, wholeRate);
            }
        }
        if (look)
        {
            d->tooSlow[slot] = true;
            keepGoing = false;
            lookHost = HostOf(d->servers[d->lookServer]);
        }
        else if (slot == d->lookSlot)
        {
            const int from = d->serverAt;
            looked = JudgeLook(d, more, &lookRate, &othersRate);
            if (looked != LOOK_GOING)
                lookHost = HostOf(d->servers[d->lookServer]);
            if (looked == LOOK_MOVED)
            {
                host = HostOf(d->servers[from]);
                for (int i = 0; i < MAX_CONNECTIONS; ++i)
                    d->moveOver[i] = (i != slot);
            }
            else if (looked == LOOK_SLOWER && keepGoing)
            {
                d->tooSlow[slot] = true; // back to the one the rest are on
                keepGoing = false;
            }
        }
        else if (d->moveOver[slot] && keepGoing)
        {
            d->tooSlow[slot] = true;
            keepGoing = false;
        }
        d->moveOver[slot] = d->moveOver[slot] && keepGoing;
        const DWORD elapsed = now - d->windowStart[slot];
        if (elapsed >= SLOW_WINDOW_MS && fromHelper)
        {
            d->windowStart[slot] = now;
            d->windowFrom[slot] = done;
        }
        else if (elapsed >= SLOW_WINDOW_MS && keepGoing && slot != d->lookSlot)
        {
            const unsigned long long got = done - d->windowFrom[slot];
            const unsigned long long mine = got * 1000 / elapsed;
            rate = got / 1048576.0 / (elapsed / 1000.0);
            d->windowRate[slot] = mine;

            // The best any other connection managed over its last full
            // window. Nothing to compare against until one has finished.
            unsigned long long peak = 0;
            for (int i = 0; i < MAX_CONNECTIONS; ++i)
            {
                if (i != slot && d->windowRate[i] > peak)
                    peak = d->windowRate[i];
            }
            const bool trickle = mine < SLOW_TRICKLE;
            if (trickle || (peak > 0 && mine < peak / SLOW_PEER_SHARE))
            {
                d->tooSlow[slot] = true;
                d->trickled[slot] = trickle;
                keepGoing = false;
                slow = true;
                peerRate = peak / 1048576.0;
            }
            d->windowStart[slot] = now;
            d->windowFrom[slot] = done;
        }
        // Not once it's done with its piece: that can be five minutes, on a
        // server as slow as some are.
        if (keepGoing && slot != d->lookSlot && BackToFastest(d))
        {
            d->tooSlow[slot] = true;
            keepGoing = false;
            back = true;
        }
        if (!slow && keepGoing && d->resumedAt[slot] > 0 && now - d->lastLog[slot] >= RESUME_LOG_MS)
        {
            // Over the window so far, or the one just finished.
            d->lastLog[slot] = now;
            report = true;
            const DWORD since = now - d->windowStart[slot];
            if (rate == 0.0 && since > 0)
                rate = (done - d->windowFrom[slot]) / 1048576.0 / (since / 1000.0);
        }
        if (report || slow || back)
            host = HostOf(d->servers[slot == d->lookSlot ? d->lookServer : d->serverAt]);
    }
    LeaveCriticalSection(&g_lock);

    // For the check that works out whether a slow download is archive.org or
    // this line.
    if (wholeClosed)
        ReportDownloadRate(wholeRate);

    if (look)
        dprintf("[game] only %.2f MB/s in all - connection %d is trying %s\n", wholeRate / 1048576.0, slot + 1,
                lookHost.c_str());
    else if (looked == LOOK_MOVED)
        dprintf("[game] %s: %.2f MB/s on one connection, against %.2f on each of the rest - all moving there\n",
                lookHost.c_str(), lookRate / 1048576.0, othersRate / 1048576.0);
    else if (looked != LOOK_GOING)
        dprintf("[game] %s: %.2f MB/s on one connection, against %.2f on each of the rest - staying\n",
                lookHost.c_str(), lookRate / 1048576.0, othersRate / 1048576.0);

    if (back)
        dprintf("[game] piece %lu on connection %d: trying %s again\n", piece, slot + 1, host.c_str());
    else if (slow && peerRate > 0.0)
        dprintf("[game] piece %lu on connection %d: %.2f MB/s from %s for %ds, against %.2f on the best other "
                "connection - dropping it to resume\n",
                piece, slot + 1, rate, host.c_str(), SLOW_WINDOW_MS / 1000, peerRate);
    else if (slow)
        dprintf("[game] piece %lu on connection %d: %.2f MB/s from %s for %ds - nothing is coming, dropping it to "
                "resume\n",
                piece, slot + 1, rate, host.c_str(), SLOW_WINDOW_MS / 1000);
    else if (report)
        dprintf("[game] piece %lu on connection %d (resumed, %s): %.1f MB in, %.2f MB/s\n", piece, slot + 1,
                host.c_str(), total / 1048576.0, rate);
    return keepGoing;
}

// A slow drop or a failed retry against the server in use - server, the one
// the request went to. Enough of them, and every connection moves to the next
// server in the ranking, back round to the first after the last. A strike
// against a server already left behind doesn't count.
static void StrikeServer(Download *d, int server, const char *why)
{
    std::string from, to;
    EnterCriticalSection(&g_lock);
    const DWORD now = GetTickCount();
    if (server == d->serverAt && (d->strikes == 0 || now - d->strikeAt >= STRIKE_SAME_MS))
    {
        d->strikes++;
        d->strikeAt = now;
    }
    if (server == d->serverAt && d->strikes >= STRIKES_TO_SWITCH && d->serverCount > 1)
    {
        from = HostOf(d->servers[d->serverAt]);
        if (d->serverAt == d->helperServer)
            d->leftHelperAt = now;
        else if (d->serverAt == FastestServer(d))
            d->serverAway = d->serverAway == 0 ? SERVER_AWAY_MS
                            : d->serverAway * 2 < SERVER_AWAY_MAX_MS ? d->serverAway * 2 : SERVER_AWAY_MAX_MS;
        d->leftServerAt = now;
        d->serverAt = (d->serverAt + 1) % d->serverCount;
        d->strikes = 0;
        to = HostOf(d->servers[d->serverAt]);
    }
    LeaveCriticalSection(&g_lock);

    if (!to.empty())
        dprintf("[game] %s on %s again - moving to %s\n", why, from.c_str(), to.c_str());
}

// Adds one file's bytes to the end of another.
static bool AppendFile(const char *path, const char *more)
{
    FILE *in = fopen(more, "rb");
    if (in == NULL)
        return false;
    FILE *out = fopen(path, "ab");
    if (out == NULL)
    {
        fclose(in);
        return false;
    }

    static const size_t CHUNK = 256 * 1024;
    char *buffer = (char *)malloc(CHUNK);
    bool ok = (buffer != NULL);
    while (ok)
    {
        size_t n = fread(buffer, 1, CHUNK, in);
        if (n == 0)
            break;
        ok = (fwrite(buffer, 1, n, out) == n);
    }
    ok = ok && !ferror(in);
    free(buffer);
    fclose(in);
    if (fclose(out) != 0)
        ok = false;
    return ok;
}

struct ConnectionArgs
{
    Download *d;
    int slot;
};

static DWORD WINAPI ConnectionEntry(LPVOID param)
{
    ConnectionArgs *args = (ConnectionArgs *)param;
    Download *d = args->d;
    const int slot = args->slot;

    const bool wifi = OnWifiNow();
    if (slot == 0)
        dprintf("[game] on %s: a connection is dropped after %d s with nothing arriving\n", wifi ? "Wi-Fi" : "a cable",
                (wifi ? WIFI_STALL_TIMEOUT_MS : STALL_TIMEOUT_MS) / 1000);
    PcHelperSetThreadBypass(true); // this installer picks the helper itself

    // Kept open from one piece to the next.
    HttpsSession *session = HttpsSessionOpen(QuietPrint);

    for (;;)
    {
        const int allowed = ArchiveConnectionsNow();
        EnterCriticalSection(&g_lock);
        // Pieces an earlier run already finished are on the drive - step over
        // them rather than fetching them again.
        while (d->nextPiece < d->pieceCount && d->done[d->nextPiece])
            d->nextPiece++;
        if (Stopping(d) || (d->nextPiece >= d->pieceCount && d->handedCount == 0))
        {
            LeaveCriticalSection(&g_lock);
            break;
        }
        // The PC helper needs only the first few, and a line that keeps going
        // quiet can't take them all. The rest wait: either may change part
        // way through.
        const bool viaHelper = d->helperServer >= 0 && d->serverAt == d->helperServer;
        if (viaHelper ? slot >= HELPER_CONNECTIONS : d->active >= allowed)
        {
            LeaveCriticalSection(&g_lock);
            Sleep(500);
            continue;
        }
        unsigned long index;
        unsigned long long have = 0; // bytes of the piece already in tempPath
        if (d->handedCount > 0)
        {
            // The earliest: it's the one the unpacking gets to first.
            int first = 0;
            for (int i = 1; i < d->handedCount; ++i)
                if (d->handedBack[i] < d->handedBack[first])
                    first = i;
            index = d->handedBack[first];
            have = d->handedBytes[first];
            d->handedCount--;
            d->handedBack[first] = d->handedBack[d->handedCount];
            d->handedBytes[first] = d->handedBytes[d->handedCount];
            d->inFlight[slot] = d->resumedAt[slot] = have;
        }
        else
            index = d->nextPiece++;
        d->active++;
        LeaveCriticalSection(&g_lock);

        unsigned long long from = (unsigned long long)index * PIECE_SIZE;
        unsigned long long to = from + PIECE_SIZE;
        if (to > d->total)
            to = d->total;
        unsigned long long length = to - from;

        char finalPath[320], tempPath[330], restPath[330];
        d->pieces->PiecePath(index, finalPath, sizeof(finalPath));
        _snprintf(tempPath, sizeof(tempPath), "%s.tmp", finalPath);
        tempPath[sizeof(tempPath) - 1] = '\0';
        _snprintf(restPath, sizeof(restPath), "%s.rst", finalPath);
        restPath[sizeof(restPath) - 1] = '\0';

        // A cut-off piece resumes where it stopped: the rest goes to a second
        // file, appended to the first - the HTTP client only writes files
        // from the start. One that stalls, often well into a piece, is cut
        // off after STALL_TIMEOUT_MS.
        if (have > 0)
        {
            if (FileSize(tempPath) != have)
                have = 0;
            dprintf("[game] piece %lu: taken up on connection %d with %I64u of %I64u bytes in\n", index, slot + 1,
                    have, length);
        }
        bool got = false;
        bool handBack = false; // for another connection to finish
        int status = 0;
        int fruitless = 0;           // tries in a row that brought nothing
        int tries = 0;
        bool noAnswer = false;  // the last try reached no server at all
        DWORD offlineSince = 0; // when the tries ran out to no answers; 0 while they haven't
        DWORD started = GetTickCount();
        while (!got && !Stopping(d))
        {
            // The line has turned out not to take this many: a try that has
            // just ended is the time to be one fewer.
            const bool unsteady = ArchiveLineUnsteady();
            if (tries > 0 && unsteady)
            {
                const int most = ArchiveConnectionsNow();
                EnterCriticalSection(&g_lock);
                handBack = d->active > most && !(d->helperServer >= 0 && d->serverAt == d->helperServer);
                LeaveCriticalSection(&g_lock);
                if (handBack)
                    break;
            }

            if (fruitless >= PIECE_ATTEMPTS)
            {
                // Out of tries. Only a network that's gone earns more.
                if (!noAnswer)
                    break;
                if (offlineSince == 0)
                {
                    offlineSince = GetTickCount();
                    dprintf("[game] piece %lu: no server is answering - waiting for the network to come back\n",
                            index);
                }
                else if (GetTickCount() - offlineSince > OFFLINE_WAIT_MS)
                {
                    dprintf("[game] piece %lu: the network didn't come back in %d minutes - stopping\n", index,
                            OFFLINE_WAIT_MS / 60000);
                    break;
                }
            }
            else if (tries >= PIECE_TRIES)
            {
                break;
            }

            if (offlineSince != 0)
            {
                // A short sleep at a time, so a pause or cancel still lands.
                for (DWORD waited = 0; waited < OFFLINE_RETRY_MS && !Stopping(d); waited += 500)
                    Sleep(500);
                if (Stopping(d))
                    break;
                dprintf("[game] piece %lu: trying again after %lu s without a network\n", index,
                        (GetTickCount() - offlineSince) / 1000);
                HttpsSessionClose(session); // the network stack from its start, too
                session = HttpsSessionOpen(QuietPrint);
                started = GetTickCount();
            }
            else if (tries++ > 0)
            {
                if (fruitless == 0)
                    dprintf("[game] piece %lu: %I64u of %I64u bytes in, resuming (try %d of %d)\n", index, have,
                            length, tries, PIECE_TRIES);
                else if (have > 0)
                    dprintf("[game] piece %lu: cut off after %I64u of %I64u bytes, resuming (%d of %d)\n",
                            index, have, length, fruitless + 1, PIECE_ATTEMPTS);
                else
                    dprintf("[game] piece %lu: HTTP %d, trying again (%d of %d)\n", index, status, fruitless + 1,
                            PIECE_ATTEMPTS);
                if (fruitless > 0)
                    Sleep(2000 * fruitless); // only back off when nothing is coming
                started = GetTickCount();
            }

            const unsigned long long resumeFrom = have;
            char headers[AUTH_MAX + 96];
            _snprintf(headers, sizeof(headers), "%sRange: bytes=%I64u-%I64u\r\n", d->auth, from + resumeFrom, to - 1);
            headers[sizeof(headers) - 1] = '\0';

            // The server in use now - it may have changed since the last try.
            std::string url;
            int server = 0;

            // The PC helper back after it went away: the next try goes to it
            // again. Not straight after it failed - a helper that's announcing
            // but not answering would otherwise be tried on every try.
            bool helperBack = false;
            if (d->helperServer >= 0 && PcHelperUrl(NULL, 0, NULL, 0, NULL, 0))
            {
                EnterCriticalSection(&g_lock);
                if (d->serverAt != d->helperServer && GetTickCount() - d->leftHelperAt > 30000)
                {
                    d->serverAt = d->helperServer;
                    d->strikes = 0;
                    helperBack = true;
                }
                LeaveCriticalSection(&g_lock);
                if (helperBack)
                    dprintf("[game] the PC helper is back - downloading through it again\n");
            }

            // The same for a faster server than the one in use.
            std::string backTo;
            EnterCriticalSection(&g_lock);
            if (BackToFastest(d))
                backTo = HostOf(d->servers[d->serverAt]);
            LeaveCriticalSection(&g_lock);
            if (!backTo.empty())
                dprintf("[game] trying %s again\n", backTo.c_str());

            EnterCriticalSection(&g_lock);
            server = slot == d->lookSlot ? d->lookServer : d->serverAt;
            url = d->servers[server];
            d->moveOver[slot] = false; // this one goes there anyway
            const DWORD roundTrip = d->roundTrip[server];
            d->resumedAt[slot] = resumeFrom;
            d->inFlight[slot] = resumeFrom;
            d->piece[slot] = index;
            d->windowStart[slot] = GetTickCount();
            d->windowFrom[slot] = 0;
            d->lastLog[slot] = d->windowStart[slot];
            d->windowRate[slot] = 0; // a new connection has nothing to show the others yet
            d->tooSlow[slot] = false;
            d->trickled[slot] = false;
            LeaveCriticalSection(&g_lock);

            const char *target = (resumeFrom > 0) ? restPath : tempPath;
            unsigned long long size = 0;
            if (_strnicmp(url.c_str(), "http://", 7) == 0)
            {
                // The PC helper. It may wait on archive.org for a chunk, so
                // a longer stall than archive.org's own is fine.
                HttpSetThreadDriveQueue(HELPER_DRIVE_QUEUE_MB);
                status = HttpGetToFilePlain(url.c_str(), headers, target, length - resumeFrom, HELPER_STALL_MS,
                                            PieceProgress);
            }
            else
            {
                HttpSetThreadDriveQueue(DRIVE_QUEUE_MB);
                XboxTLS_SetThreadIoTimeout(wifi || unsteady ? WIFI_STALL_TIMEOUT_MS : STALL_TIMEOUT_MS);
                XboxTLS_SetThreadReceiveWindow(ArchiveWindowKB(roundTrip, wifi));
                const int before = HttpsSessionConnections(session);
                if (session != NULL)
                    status = HttpsSessionGetFile(session, url, headers, target, length - resumeFrom, PieceProgress);
                else
                    status = httpRequestHTTPS(url, HTTP_GET, NULL, headers, target, NULL, &size, true, NULL, 0,
                                              QuietPrint, length - resumeFrom, PieceProgress);

                // How far the server is, for the next one's buffer: the
                // shortest, as a busy line makes the others look further.
                const DWORD took = XboxTLS_LastConnectMs();
                // Part way through, not before its first byte: that may be
                // the server.
                const bool quiet = XboxTLS_TimedOut() && FileSize(target) > 0;
                EnterCriticalSection(&g_lock);
                d->opened += HttpsSessionConnections(session) - before;
                if (took > 0 && (d->roundTrip[server] == 0 || took < d->roundTrip[server]))
                    d->roundTrip[server] = took;
                // The better of the last stretch and this one, which may be
                // mostly the silence.
                const DWORD since = GetTickCount() - d->rateStart;
                unsigned long long rate = (d->movedBytes - d->rateFrom) * 1000 / (since + 1);
                if (since < 5000 || rate < d->lastRate)
                    rate = d->lastRate;
                LeaveCriticalSection(&g_lock);
                if (quiet)
                    ArchiveWentQuiet(rate);
            }

            // The server being tried isn't worth more than one go.
            EnterCriticalSection(&g_lock);
            const bool gaveUp = slot == d->lookSlot && server == d->lookServer && server != d->serverAt &&
                                !d->tooSlow[slot] && !Stopping(d) &&
                                (status != 206 || FileSize(target) < length - resumeFrom);
            if (gaveUp)
                EndLook(d);
            LeaveCriticalSection(&g_lock);
            if (gaveUp)
                dprintf("[game] %s didn't keep going - staying\n", HostOf(url).c_str());

            // Dropped by the slow check: what came is good, as if cut off.
            EnterCriticalSection(&g_lock);
            const bool dropped = d->tooSlow[slot] && !Stopping(d);
            const bool trickled = d->trickled[slot];
            d->tooSlow[slot] = false;
            d->trickled[slot] = false;
            LeaveCriticalSection(&g_lock);
            if (dropped && status == HTTP_STATUS_CANCELLED)
            {
                status = 206;
                // Only a server giving nothing to anyone is the server's
                // fault. One connection behind its peers is that
                // connection's, and re-opening it is the whole remedy -
                // moving everything to another server would be a worse one.
                if (trickled)
                    StrikeServer(d, server, "Too slow");
            }

            // Whatever came of the rest, as long as it's the range asked for.
            bool spoilt = false;
            if (resumeFrom > 0)
            {
                if (status == 206 && !AppendFile(tempPath, restPath))
                    spoilt = true;
                DeleteFileA(restPath);
            }
            unsigned long long onDisk = FileSize(tempPath);

            if (status == 206 && onDisk == length && MoveFileExA(tempPath, finalPath, MOVEFILE_REPLACE_EXISTING))
            {
                got = true;
                EnterCriticalSection(&g_lock);
                if (server == d->serverAt)
                    d->strikes = 0;
                if (server == FastestServer(d) && server == d->serverAt)
                    d->serverAway = 0; // well again
                LeaveCriticalSection(&g_lock);
                DWORD ms = GetTickCount() - started;
                double mb = (length - resumeFrom) / 1048576.0;
                dprintf("[game] piece %lu on connection %d: %.1f MB in %.1fs, %.2f MB/s (%s)\n", index, slot + 1,
                        mb, ms / 1000.0, ms > 0 ? mb / (ms / 1000.0) : 0.0, HostOf(url).c_str());
            }
            else if (!spoilt && status == 206 && onDisk > 0 && onDisk < length)
            {
                have = onDisk;
            }
            else if (!spoilt && resumeFrom > 0 && status != 401 && status != 403 && onDisk == resumeFrom)
            {
                // The rest didn't come at all; what was there still is.
                if (!Stopping(d))
                    StrikeServer(d, server, "A retry failed");
            }
            else
            {
                have = 0;
                DeleteFileA(tempPath);
                if (status == 401 || status == 403)
                    break; // the keys - trying again won't help
                if (!Stopping(d))
                    StrikeServer(d, server, "A retry failed");
            }

            // A try that brought bytes is progress, however slow: the piece
            // keeps them and carries on. Only one that gained nothing - a
            // dead connection, a refused range - spends an attempt.
            if (have > resumeFrom)
                fruitless = 0;
            else
                ++fruitless;

            // No HTTP status at all: the connection or the request itself
            // failed. A server that answers - even with an error - is there.
            noAnswer = !got && have == resumeFrom && status <= 0 && status != HTTP_STATUS_CANCELLED;
            if (!noAnswer && offlineSince != 0)
            {
                dprintf("[game] piece %lu: the network is back after %lu s\n", index,
                        (GetTickCount() - offlineSince) / 1000);
                // A fresh set of tries: the ones before were spent on a
                // network that wasn't there.
                offlineSince = 0;
                fruitless = 0;
            }
        }
        if (!got && !handBack)
            DeleteFileA(tempPath);

        EnterCriticalSection(&g_lock);
        d->resumedAt[slot] = 0;
        d->inFlight[slot] = 0;
        d->active--;
        if (slot == d->lookSlot && (handBack || d->nextPiece >= d->pieceCount))
            EndLook(d); // it has no next piece to go on with
        if (handBack)
        {
            d->handedBack[d->handedCount] = index;
            d->handedBytes[d->handedCount++] = have;
        }
        else if (got)
        {
            d->done[index] = true;
            d->doneBytes += length;
        }
        else if (!Stopping(d))
        {
            d->failed = true;
            d->failStatus = status;
        }
        LeaveCriticalSection(&g_lock);
        SetEvent(d->pieceReady);
    }

    HttpsSessionClose(session);
    SetEvent(d->pieceReady);
    ConnectionDone(d);
    return 0;
}

// ---------------------------------------------------------------------------
// One job
// ---------------------------------------------------------------------------

// Under the lock.
static void Finish(GameJob *job, QueueOutcome outcome, const char *text, const char *detail, bool notify)
{
    QueueJobSnapshot &s = job->snap;

    // A pause stopped the download the same way a cancel would, but the
    // install isn't over: it goes back to the queue to wait for the word.
    // Decided here, under the lock, so no frame of the UI ever sees it
    // finished - one that did would raise a popup for an install that is only
    // resting, and TakeFinishedGameJob would hand it over as done.
    if (outcome == QUEUE_OUTCOME_CANCELLED && job->pause && !job->cancel && !g_shutdown)
    {
        s.state = QUEUE_PAUSED;
        s.phase[0] = '\0';
        // How far it got stays on the row and in the file - the pieces stay
        // on the drive, and an emptied bar looks like losing them.
        SaveInstallStateLocked();
        return;
    }

    s.state = QUEUE_FINISHED;
    s.outcome = outcome;
    s.notify = notify;
    _snprintf(s.resultText, sizeof(s.resultText), "%s", text);
    s.resultText[sizeof(s.resultText) - 1] = '\0';
    _snprintf(s.resultDetail, sizeof(s.resultDetail), "%s", detail != NULL ? detail : "");
    s.resultDetail[sizeof(s.resultDetail) - 1] = '\0';

    // One fewer install for the next run to pick up - unless this is the app
    // closing, which SaveInstallStateLocked sits out.
    SaveInstallStateLocked();

    // A game picked from the PC page is on the console now: the helper drops
    // it from the page and deletes its copy (issue #157). No-op for others.
    if (outcome == QUEUE_OUTCOME_INSTALLED || outcome == QUEUE_OUTCOME_ALREADY_INSTALLED)
        PcHelperGameDone(job->request.item, job->request.zipName);
}

// A game's three steps, and each one's share of the whole job's percentage -
// the same as its segment's share of the Queue's bar (SnapshotQueue's
// kGameWidths), so the number always agrees with how much bar is filled.
// Installing - unpacking the image and writing the package - can take as long
// as the download on a fast line, so it gets most of the rest.
enum GameStep
{
    GAME_STEP_FINDING,
    GAME_STEP_DOWNLOADING,
    GAME_STEP_INSTALLING,
    GAME_STEP_COUNT
};
static const float kGameStepShares[GAME_STEP_COUNT] = { 0.05f, 0.55f, 0.40f };
// One that installs as it downloads (StreamedPackage): what's left after is
// the last pieces to come in, and moving the package into place.
static const float kStreamedStepShares[GAME_STEP_COUNT] = { 0.05f, 0.87f, 0.08f };

// What the speed beside a phase is the speed of.
enum MeterOf
{
    METER_NOTHING, // no speed to show
    METER_NETWORK, // what's coming in
    METER_DRIVE    // what's being unpacked or installed
};

// done of total is what's shown. The speed and the time left are worked out
// from moved and left instead, which needn't be the same bytes: a download
// picked back up shows how far it has checked, beside how fast the rest is
// coming in.
static void SetPhase(GameJob *job, GameStep step, const char *phase, unsigned long long done,
                     unsigned long long total, MeterOf meterOf = METER_NOTHING, unsigned long long moved = 0,
                     unsigned long long left = 0)
{
    EnterCriticalSection(&g_lock);
    QueueJobSnapshot &s = job->snap;

    // Asked to pause, and the connections haven't come back round to
    // noticing yet - one stalled can take STALL_TIMEOUT_MS. Say so, rather
    // than go on reporting a download the user has already stopped.
    _snprintf(s.phase, sizeof(s.phase), "%s", (job->pause && !job->cancel) ? Tr(STR_PAUSING) : phase);
    s.phase[sizeof(s.phase) - 1] = '\0';
    s.bytesDone = done;
    s.bytesTotal = total;
    s.downloadedAhead = false;
    job->live = false;
    if (meterOf == METER_NOTHING)
        MeterReset(job->meter);
    else
        MeterNote(job->meter, GetTickCount(), meterOf, moved, total);
    job->meterLeft = left;
    s.step = step;
    s.stepCount = GAME_STEP_COUNT;
    s.stepFraction = (total > 0) ? (float)((double)done / (double)total) : -1.0f;
    s.fraction = JobFraction(s.installsAsItComes ? kStreamedStepShares : kGameStepShares, step, s.stepFraction);
    LeaveCriticalSection(&g_lock);
}

// How far a zip has got, for the Queue: the pieces are unpacked in order, up to
// unpackedTo, while the rest come in. staged: the one being unpacked was here
// before this run. False once it's to stop.
static bool ReportPieces(GameJob *job, const Download &d, unsigned long long unpackedTo, bool staged, bool viaHelper,
                         unsigned long long *behindAt)
{
    const unsigned long long needed = d.total;
    if (unpackedTo > needed)
        unpackedTo = needed;

    EnterCriticalSection(&g_lock);
    const bool stop = Stopping(&d);
    const bool allHere = d.doneBytes >= needed;
    const bool installs = job->streaming;
    const unsigned long long bytes = BytesHere(d, needed), moved = d.movedBytes;
    job->viaPc = viaHelper && d.serverAt == 0 && !allHere;

    // A download picked up from an earlier run reads its way back through
    // what's already here before the first new byte arrives - the deflate
    // stream can only be indexed from its start. That reads the drive rather
    // than the network, so it says so, and it counts how far the reading has
    // got rather than how many bytes are on the drive: those are all here from
    // the first moment, and a bar sitting at 100% for several minutes looks
    // like a hang. The speed is always what this run has fetched: new pieces
    // come in while the old ones are read back, and the drive's reading speed
    // beside a download read as one - 11 MB/s on a line getting 2.5
    // (2026-12-29).
    if (staged)
        SetPhase(job, GAME_STEP_DOWNLOADING, Tr(STR_CHECKING_WHATS_ALREADY_DOWNLOADED), unpackedTo, needed,
                 METER_NETWORK, moved, needed - bytes);
    else if (allHere && installs)
    {
        // Down, and the last of it still to be installed.
        if (*behindAt == 0)
            *behindAt = unpackedTo;
        SetPhase(job, GAME_STEP_INSTALLING, Tr(STR_INSTALLING), unpackedTo - *behindAt, needed - *behindAt, METER_DRIVE,
                 unpackedTo, needed - unpackedTo);
    }
    else if (allHere)
        // Down, and the last of it still to be checked, before the install.
        SetPhase(job, GAME_STEP_DOWNLOADING, Tr(STR_CHECKING_WHATS_ALREADY_DOWNLOADED), needed, needed, METER_DRIVE,
                 unpackedTo, needed - unpackedTo);
    else
    {
        SetPhase(job, GAME_STEP_DOWNLOADING,
                 job->viaPc ? Tr(STR_DOWNLOADING_THROUGH_YOUR_PC)
                 : installs ? Tr(STR_DOWNLOADING_AND_INSTALLING)
                            : Tr(STR_LIB_DOWNLOADING),
                 bytes, needed, METER_NETWORK, moved, needed - bytes);
        job->live = true;
    }
    LeaveCriticalSection(&g_lock);
    return !stop;
}

struct ConvertProgress
{
    GameJob *job;
    DWORD started;
    // Where this step sits on the install's bar: a play disc's add-ons
    // (InstallOwnAddOns) carry on from where its package left off, out of
    // both together, so the bar doesn't jump back. 0 total: the step's own.
    unsigned long long base, total;
    const char *phase; // NULL: "Installing"
    ConvertProgress() : job(NULL), started(0), base(0), total(0), phase(NULL) {}
};

static bool ConvertProgressFn(unsigned long long done, unsigned long long total, void *context)
{
    ConvertProgress *p = (ConvertProgress *)context;
    const unsigned long long at = p->base + done, whole = p->total != 0 ? p->total : total;
    SetPhase(p->job, GAME_STEP_INSTALLING, p->phase != NULL ? p->phase : Tr(STR_INSTALLING), at, whole, METER_DRIVE, at,
             whole > at ? whole - at : 0);

    EnterCriticalSection(&g_lock);
    bool keepGoing = !p->job->cancel && !p->job->pause && !g_shutdown;
    LeaveCriticalSection(&g_lock);
    return keepGoing;
}

static void FinishLocked(GameJob *job, QueueOutcome outcome, const char *text, const char *detail, bool notify)
{
    EnterCriticalSection(&g_lock);
    Finish(job, outcome, text, detail, notify);
    LeaveCriticalSection(&g_lock);
}

// True once the install in hand should stop, whether for good or for now: a
// pause stops the download exactly as a cancel does, and Finish is where the
// two part company.
static bool Cancelled(GameJob *job)
{
    EnterCriticalSection(&g_lock);
    bool c = job->cancel || job->pause || g_shutdown;
    LeaveCriticalSection(&g_lock);
    return c;
}

// Set aside by the user, rather than given up on. Like the app closing, it
// keeps what has been downloaded - see EndStaging.
static bool Paused(GameJob *job)
{
    EnterCriticalSection(&g_lock);
    const bool paused = job->pause && !job->cancel;
    LeaveCriticalSection(&g_lock);
    return paused;
}

// The app closing, rather than this job being stopped. The two arrive the
// same way - StopGameInstaller cancels every job - but they mean opposite
// things for what's been downloaded: closing keeps it, stopping throws it
// away. See EndStaging.
static bool ClosingDown()
{
    EnterCriticalSection(&g_lock);
    const bool closing = g_shutdown;
    LeaveCriticalSection(&g_lock);
    return closing;
}

// What becomes of the pieces when a job ends. Keeping them is what lets the
// next run carry on, so they're kept whenever the download might still be
// wanted: the app closed, archive.org gave up, the drive filled. They go when
// there's nothing to carry on to - the game installed - or when carrying on
// would be wrong: the user stopped it, or what came down turned out to be no
// good.
static void EndStaging(const char *dir, bool keep)
{
    if (!keep)
    {
        DiscardStaging(dir);
        return;
    }

    dprintf("[game] keeping what's downloaded in %s - the next run carries on from it\n", dir);
}

// The host part of an https:// URL.
static std::string HostOf(const std::string &url)
{
    size_t start = url.find("://");
    start = (start == std::string::npos) ? 0 : start + 3;
    size_t end = url.find('/', start);
    return url.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

// A server's probe, as it comes in: stopped by Stop or Pause, and cut short
// on a server too slow to be worth the wait. It was one request of 4 MB a
// server, with Stop heard only between them - and a server giving 0.07 MB/s
// held both up for most of a minute (2026-12-29). The installer has the one
// thread, so these are its alone.
#define PROBE_MAX_MS 6000
static GameJob *g_probeJob;
static DWORD g_probeStarted;
static unsigned long long g_probeBytes;
static bool g_probeStopped; // Stop or Pause, not the time

static bool ProbeProgress(unsigned long long bytesDone, unsigned long long, unsigned long long, unsigned long long)
{
    g_probeBytes = bytesDone;
    if (Cancelled(g_probeJob))
    {
        g_probeStopped = true;
        return false;
    }
    return GetTickCount() - g_probeStarted < PROBE_MAX_MS;
}

// archive.org's redirect picks a server, and not always a fast one - a run
// sent to a European copy got half what its US server gives. So: a few MB
// from each server that holds the item and from the one the redirect chose,
// fastest first, into out - the download starts on the first and moves down
// the list if a server goes bad. At least the redirect's. Returns how many.
// The probe ranks the servers against each other, which it is good for.
// It is not a measure of the download to come: its first 4 MB arrives
// several times faster than the rest, so nothing downstream should take it
// for a speed the line can hold.
// roundTrips gets how far each is, in ms, as far as it's known.
static int RankServers(GameJob *job, const std::string &redirected, const char *auth, unsigned long long zipSize,
                       std::string *out, DWORD *roundTrips, int maxOut)
{
    // The caller has just had an answer from it, on this thread.
    roundTrips[0] = XboxTLS_LastConnectMs();
    const unsigned long long PROBE = 4ULL * 1024 * 1024;
    out[0] = redirected;
    if (zipSize < PROBE * 2)
        return 1;

    // Copies kept elsewhere too. Until 2026-12-30 only the item's own pair
    // were asked for, and a game was slow or fast by where the redirect went:
    // 0.3 and 0.5 MB/s from the pair for one that day, 8.8 from the copy.
    std::string candidates[MAX_SERVERS];
    const int count = ArchiveServersFor(redirected, candidates, MAX_SERVERS);
    if (count == 1)
    {
        dprintf("[game] no server list from archive.org; using %s\n", HostOf(redirected).c_str());
        return 1;
    }

    char *buffer = (char *)malloc((size_t)PROBE + 4096);
    if (buffer == NULL)
        return 1;

    // Past the zip's first piece, so a server's cache of the start doesn't
    // flatter it.
    char range[96];
    _snprintf(range, sizeof(range), "Range: bytes=%I64u-%I64u\r\n", PROBE, PROBE * 2 - 1);
    range[sizeof(range) - 1] = '\0';

    char headers[1024];
    _snprintf(headers, sizeof(headers), "%s%s", auth != NULL ? auth : "", range);
    headers[sizeof(headers) - 1] = '\0';

    double rates[5];
    DWORD trips[5];
    int ranked = 0;
    for (int i = 0; i < count && !Cancelled(job); ++i)
    {
        // Each candidate is a storage server's own URL, so no redirects to
        // follow - straight to the request, which can be stopped part way.
        std::string u = candidates[i];
        unsigned long long len = PROBE + 4095;
        g_probeJob = job;
        g_probeStarted = GetTickCount();
        g_probeBytes = 0;
        g_probeStopped = false;
        int status = httpRequestHTTPS(u, HTTP_GET, NULL, headers, "", buffer, &len, false, NULL, 0, QuietPrint, PROBE,
                                      ProbeProgress);
        DWORD ms = GetTickCount() - g_probeStarted;
        if (g_probeStopped)
            break;

        // Cut short for time: what came in that long is its speed.
        unsigned long long got = len;
        if (status == HTTP_STATUS_CANCELLED && g_probeBytes > 0)
        {
            status = 206;
            got = g_probeBytes;
        }
        else if (status == 206 && len != PROBE)
            status = 0;
        if (status != 206 || got == 0)
        {
            dprintf("[game] server %s: HTTP %d, %I64u bytes - skipped\n", HostOf(candidates[i]).c_str(), status, len);
            continue;
        }
        double rate = got / 1048576.0 / ((ms > 0 ? ms : 1) / 1000.0);
        const DWORD trip = XboxTLS_LastConnectMs();
        dprintf("[game] server %s: %.2f MB/s%s, %lu ms away\n", HostOf(u).c_str(), rate,
                got < PROBE ? " (cut short)" : "", trip);

        // Into place by speed; u is where it redirected to, if anywhere.
        int at = ranked;
        while (at > 0 && rates[at - 1] < rate)
        {
            rates[at] = rates[at - 1];
            trips[at] = trips[at - 1];
            candidates[at] = candidates[at - 1];
            at--;
        }
        rates[at] = rate;
        trips[at] = trip;
        candidates[at] = u;
        ranked++;
    }
    free(buffer);

    if (ranked == 0)
        return 1;
    int n = 0;
    for (; n < ranked && n < maxOut; ++n)
    {
        out[n] = candidates[n];
        roundTrips[n] = trips[n];
    }
    dprintf("[game] downloading from %s\n", HostOf(out[0]).c_str());
    return n;
}

// ---------------------------------------------------------------------------
// A compressed RAR: unpacked as it downloads
// ---------------------------------------------------------------------------
//
// dmc_unrar (RarUnpack.h) reads the RAR straight out of the pieces, waiting
// for each to land, on this thread - in place of the zip indexer, so the
// connections keep their cores. A disc image goes to its package as it comes
// (StreamedPackage), and to pieces of its own for as long as those might be
// needed (ImagePieceWriter); a folder game's files go to their folder. The
// Queue shows it as it does a zip's: the download, then what's left to unpack
// once that's in.
//
// The unpacking can't be picked up part way through: after a pause or a power
// cut it starts over. So the pieces are kept until the game is in, and only
// the unpacking is done again. When the drive hasn't the room for that, a
// piece is deleted once the unpacking is past it (LetGo), and then the drive
// holds what's unpacked and whatever download is still waiting, never both
// whole.
//
// The decoding does 15 to 19 MB of RAR a second on a console (2026-12-30, on
// files from Halo 3 and The Lord of the Rings: Conquest), so it's the
// download or the drive that sets the pace. Before dmc_unrar/rar30_fast.h it
// was 2.6. So the drive gets threads of its own: the next of the download is
// read while the last of it is unpacked (NextChunk), and what's unpacked is
// written behind it (GodStreamWriter, or RarUnpack.cpp's FileWriter). DiRT 2,
// 5.2 GB, was downloaded in 9:03 and unpacked by 10:27, where it had taken 50
// minutes; PocketBike Racer, 0.7 GB in 43 files, was unpacked by 1:28, not 7:10.
//
// A solid RAR of a folder game is the exception. It's read twice: from end to
// end for its headers, then to unpack it. Its pieces are always kept until
// the second reading passes them (Behind), and its bar is the download and the
// unpacking together - the unpacking's size a guess until the headers give it.

// Reads one chunk of the download, on a thread of its own. The pieces are that
// thread's from Start until Finish.
class NextChunk
{
public:
    explicit NextChunk(ZipPieces *pieces_)
        : pieces(pieces_), buffer(NULL), from(0), len(0), busy(false), ok(false), quit(false),
          work(CreateEvent(NULL, FALSE, FALSE, NULL)), done(CreateEvent(NULL, FALSE, FALSE, NULL)), thread(NULL)
    {
        buffer = (unsigned char *)VirtualAlloc(NULL, READ_CHUNK, MEM_COMMIT, PAGE_READWRITE);
        if (buffer == NULL || work == NULL || done == NULL)
            return;
        thread = CreateThread(NULL, 64 * 1024, Entry, this, CREATE_SUSPENDED, NULL);
        if (thread == NULL)
            return;
        XSetThreadProcessor(thread, 2); // as the read-ahead is for an install after the download
        ResumeThread(thread);
    }

    ~NextChunk()
    {
        Finish();
        if (thread != NULL)
        {
            quit = true;
            SetEvent(work);
            WaitForSingleObject(thread, INFINITE);
            CloseHandle(thread);
        }
        if (work != NULL)
            CloseHandle(work);
        if (done != NULL)
            CloseHandle(done);
        if (buffer != NULL)
            VirtualFree(buffer, 0, MEM_RELEASE);
    }

    void Start(unsigned long long from_, unsigned long len_)
    {
        if (thread == NULL)
            return;
        from = from_;
        len = len_;
        busy = true;
        SetEvent(work);
    }

    // Waits for it, if one's being read. Whether it's the one at `at`, and
    // read: then its buffer is changed for the caller's.
    bool Take(unsigned long long at, unsigned char **cache, unsigned long long *start, unsigned long *length)
    {
        if (!Finish() || at < from || at >= from + len)
            return false;
        unsigned char *had = *cache;
        *cache = buffer;
        buffer = had;
        *start = from;
        *length = len;
        return true;
    }

private:
    static DWORD WINAPI Entry(LPVOID self)
    {
        ((NextChunk *)self)->Loop();
        return 0;
    }

    void Loop()
    {
        for (;;)
        {
            WaitForSingleObject(work, INFINITE);
            if (quit)
                return;
            {
                DriveTurn turn;
                ok = pieces->Read(from, buffer, len);
            }
            SetEvent(done);
        }
    }

    bool Finish()
    {
        if (!busy)
            return false;
        WaitForSingleObject(done, INFINITE);
        busy = false;
        return ok;
    }

    NextChunk(const NextChunk &);
    NextChunk &operator=(const NextChunk &);

    ZipPieces *pieces;
    unsigned char *buffer;
    unsigned long long from;
    unsigned long len;
    bool busy;
    volatile bool ok, quit;
    HANDLE work, done, thread;
};

class DownloadingRar : public RarUnpackAllInput
{
public:
    DownloadingRar(Download *d_, ZipPieces *pieces_, GameJob *job_, bool keep_, unsigned long long unpackGuess_ = 0)
        : d(d_), pieces(pieces_), job(job_), failed(false), consumed(0), dropped(0), lastReport(0), cache(NULL),
          cacheStart(0), cacheLen(0), keep(keep_), solid(false), opened(false), unpackTotal(unpackGuess_),
          unpackDone(0), folder(unpackGuess_ > 0), behindAt(0), next(pieces_)
    {
        cache = (unsigned char *)VirtualAlloc(NULL, READ_CHUNK, MEM_COMMIT, PAGE_READWRITE);
        if (folder) // a disc image's StreamedPackage says so for itself
        {
            EnterCriticalSection(&g_lock);
            job->snap.installsAsItComes = d->doneBytes < d->total;
            LeaveCriticalSection(&g_lock);
        }
    }

    ~DownloadingRar()
    {
        if (cache != NULL)
            VirtualFree(cache, 0, MEM_RELEASE);
    }

    bool Failed() const { return failed; }

    // The drive needs the room: the pieces go once they've been unpacked.
    void LetGo() { keep = false; }
    bool Keeping() const { return keep; }

    unsigned long long Size() { return d->total; }

    unsigned long Read(unsigned long long offset, void *buffer, unsigned long len)
    {
        if (failed || cache == NULL || offset >= d->total)
            return 0;
        if (len > d->total - offset)
            len = (unsigned long)(d->total - offset);

        unsigned char *out = (unsigned char *)buffer;
        unsigned long done = 0;
        while (done < len)
        {
            const unsigned long long at = offset + done;
            if (at < cacheStart || at >= cacheStart + cacheLen)
            {
                if (!Fill(at))
                {
                    failed = true;
                    return done;
                }
            }
            unsigned long take = (unsigned long)(cacheStart + cacheLen - at);
            if (take > len - done)
                take = len - done;
            memcpy(out + done, cache + (at - cacheStart), take);
            done += take;
        }

        if (offset + len > consumed)
            consumed = offset + len;
        Report(false);
        return done;
    }

    void ReadTwice() { solid = true; }

    void HeadersRead(unsigned long long unpacked)
    {
        opened = true;
        unpackTotal = unpacked;
    }

    void Behind(unsigned long long offset)
    {
        for (; solid && !keep && (unsigned long long)(dropped + 1) * PIECE_SIZE <= offset; ++dropped)
        {
            char path[300];
            pieces->PiecePath(dropped, path, sizeof(path));
            DeleteFileA(path);
        }
    }

    bool Unpacked(unsigned long long done, unsigned long long)
    {
        unpackDone = done;
        Report(false);
        EnterCriticalSection(&g_lock);
        bool stop = Stopping(d);
        LeaveCriticalSection(&g_lock);
        return !stop;
    }

    // Once more at the end, so the bar isn't left short.
    void Report(bool force)
    {
        const DWORD now = GetTickCount();
        if (!force && now - lastReport < 200)
            return;
        lastReport = now;

        EnterCriticalSection(&g_lock);
        bool downloaded = (d->doneBytes >= d->total);
        unsigned long long fetched = BytesHere(*d, d->total);
        const unsigned long long moved = d->movedBytes;
        const bool viaPc = !downloaded && d->helperServer >= 0 && d->serverAt == d->helperServer;
        job->viaPc = viaPc;
        if (!solid && !downloaded)
        {
            SetPhase(job, GAME_STEP_DOWNLOADING,
                     viaPc ? Tr(STR_DOWNLOADING_THROUGH_YOUR_PC) : Tr(STR_DOWNLOADING_AND_UNPACKING), fetched,
                     d->total, METER_NETWORK, moved, d->total - fetched);
            job->live = true;
        }
        LeaveCriticalSection(&g_lock);

        if (solid)
        {
            const unsigned long long whole = d->total + unpackTotal;
            if (!opened)
                SetPhase(job, GAME_STEP_DOWNLOADING, downloaded ? Tr(STR_READING_THE_ARCHIVE)
                                                          : viaPc ? Tr(STR_DOWNLOADING_THROUGH_YOUR_PC)
                                                                  : Tr(STR_LIB_DOWNLOADING),
                         fetched, whole, METER_NETWORK, moved, whole - fetched);
            else
                SetPhase(job, GAME_STEP_DOWNLOADING, Tr(STR_UNPACKING), d->total + unpackDone, whole, METER_DRIVE,
                         unpackDone, unpackTotal > unpackDone ? unpackTotal - unpackDone : 0);
            return;
        }

        if (!downloaded)
            return;
        const unsigned long long at = consumed < d->total ? consumed : d->total;
        if (folder || job->streaming)
        {
            // Down, and the last of it still to be unpacked: what's left of
            // the install, but for a moment.
            if (behindAt == 0)
                behindAt = at;
            SetPhase(job, GAME_STEP_INSTALLING, Tr(STR_UNPACKING), at - behindAt, d->total - behindAt, METER_DRIVE, at,
                     d->total - at);
        }
        else // the install comes after
            SetPhase(job, GAME_STEP_DOWNLOADING, Tr(STR_UNPACKING), d->total, d->total, METER_DRIVE, at, d->total - at);
    }

private:
    // Loads the cache from `at`, waiting for its piece. The reading goes from
    // start to end, going back no further than a file's header - so it never
    // needs a piece behind the one before, and those can go if they must.
    bool Fill(unsigned long long at)
    {
        const unsigned long index = (unsigned long)(at / PIECE_SIZE);
        if (!WaitFor(index))
            return false;

        if (!next.Take(at, &cache, &cacheStart, &cacheLen))
        {
            const unsigned long long from = at - at % ZIP_READ_ALIGN;
            const unsigned long len = ChunkFrom(from);
            bool read;
            {
                DriveTurn turn;
                read = pieces->Read(from, cache, len);
            }
            if (!read)
            {
                dprintf("[game] reading piece %lu to unpack failed\n", index);
                return false;
            }
            cacheStart = from;
            cacheLen = len;
        }

        // The one after, if it's here.
        const unsigned long long after = cacheStart + cacheLen;
        if (after < d->total)
        {
            EnterCriticalSection(&g_lock);
            const bool here = d->done[(unsigned long)(after / PIECE_SIZE)];
            LeaveCriticalSection(&g_lock);
            if (here)
                next.Start(after, ChunkFrom(after));
        }

        // Keep the one before, in case a header sits across the boundary.
        // A solid folder game's go by Behind instead.
        for (; !solid && !keep && dropped + 1 < index; ++dropped)
        {
            char path[300];
            pieces->PiecePath(dropped, path, sizeof(path));
            DeleteFileA(path);
        }
        return true;
    }

    // Up to a multiple of READ_CHUNK, as ZipPieces is quickest at it. That's
    // never past the end of a piece: the next may not be here yet.
    unsigned long ChunkFrom(unsigned long long from) const
    {
        const unsigned long len = (unsigned long)(READ_CHUNK - from % READ_CHUNK);
        return len < d->total - from ? len : (unsigned long)(d->total - from);
    }

    bool WaitFor(unsigned long index)
    {
        for (;;)
        {
            EnterCriticalSection(&g_lock);
            bool ready = d->done[index];
            bool stop = Stopping(d);
            LeaveCriticalSection(&g_lock);

            if (stop) // whether or not it's here: there can be gigabytes that are
                return false;
            if (ready)
                return true;
            Report(false);
            WaitForSingleObject(d->pieceReady, 500);
        }
    }

    Download *d;
    ZipPieces *pieces;
    GameJob *job;
    bool failed;
    unsigned long long consumed; // how far through the RAR the unpacking has read
    unsigned long dropped;       // pieces before this one are deleted
    DWORD lastReport;
    unsigned char *cache;
    unsigned long long cacheStart;
    unsigned long cacheLen;
    bool keep;                        // the pieces: there's room for them
    bool solid;                       // a folder game's RAR, read twice
    bool opened;                      // ...and its headers are read
    unsigned long long unpackTotal;   // ...and what it unpacks to
    unsigned long long unpackDone;
    bool folder;                      // a folder game's: nothing to install after
    unsigned long long behindAt;      // how far the unpacking was when the download finished
    NextChunk next;
};

// ---------------------------------------------------------------------------
// A folder game, unpacked: moved into the Games folder
// ---------------------------------------------------------------------------

void FolderGamesRoot(const char *gamesPath, char *out, size_t outSize)
{
    char drive[16];
    DriveOf(gamesPath, drive, sizeof(drive));
    _snprintf(out, outSize, "%s\\" FOLDER_GAMES_FOLDER, drive[0] != '\0' ? drive : "Hdd1:");
    out[outSize - 1] = '\0';
}

// The game's name as a FATX folder name: the characters it can hold, at most
// 42 of them, no trailing dots or spaces. A name with nothing left is "Game".
static void FolderNameFor(const char *name, char *out, size_t outSize)
{
    const size_t limit = (outSize - 1 < 42) ? outSize - 1 : 42;
    size_t at = 0;
    for (const unsigned char *p = (const unsigned char *)name; *p != '\0' && at < limit; ++p)
    {
        const unsigned char c = *p;
        if (c < 0x20 || c >= 0x7F || strchr("<>:\"/\\|?*", c) != NULL)
        {
            if (c == ':' && at > 0 && out[at - 1] != ' ')
                out[at++] = ' '; // "Combat Wings: The Great..." -> "Combat Wings The Great..."
            continue;
        }
        if (c == ' ' && (at == 0 || out[at - 1] == ' '))
            continue;
        out[at++] = (char)c;
    }
    while (at > 0 && (out[at - 1] == ' ' || out[at - 1] == '.'))
        at--;
    out[at] = '\0';
    if (at == 0)
        _snprintf(out, outSize, "%s", "Game");
}

static bool PathExists(const char *path)
{
    return GetFileAttributesA(path) != (DWORD)-1;
}

bool MoveIntoFolderGames(const char *gamesPath, const char *gameName, const char *fromDir,
                         char *target, size_t targetSize)
{
    char root[64], name[48];
    FolderGamesRoot(gamesPath, root, sizeof(root));
    CreateDirectoryA(root, NULL);
    FolderNameFor(gameName, name, sizeof(name));
    _snprintf(target, targetSize, "%s\\%s", root, name);
    target[targetSize - 1] = '\0';
    for (int n = 2; PathExists(target) && n < 100; ++n)
    {
        char suffix[8];
        _snprintf(suffix, sizeof(suffix), " (%d)", n);
        suffix[sizeof(suffix) - 1] = '\0';
        char shortName[48];
        _snprintf(shortName, sizeof(shortName), "%.*s", (int)(42 - strlen(suffix)), name);
        shortName[sizeof(shortName) - 1] = '\0';
        _snprintf(target, targetSize, "%s\\%s%s", root, shortName, suffix);
        target[targetSize - 1] = '\0';
    }

    // Both are on the games drive, so this is a rename.
    if (!MoveFileA(fromDir, target))
    {
        dprintf("[game] couldn't move %s to %s (error %lu)\n", fromDir, target, GetLastError());
        return false;
    }
    return true;
}

void RemoveFolderTree(const char *dir)
{
    RemoveFolder(dir);
}

// Renamed into place, or copied there and the original deleted when it's on
// another drive.
static bool MoveOrCopyFile(const char *from, const char *to)
{
    if (MoveFileA(from, to))
        return true;
    const DWORD moveError = GetLastError();
    if (CopyFileA(from, to, TRUE))
    {
        DeleteFileA(from);
        return true;
    }
    dprintf("[game] couldn't move %s to %s (error %lu, then %lu copying)\n", from, to, moveError, GetLastError());
    DeleteFileA(to); // what a failed copy left
    return false;
}

// An SVOD package's data folder - its Data0000... files, one level - copied
// to another drive.
static bool CopyDataFolder(const char *from, const char *to)
{
    if (!CreateDirectoryA(to, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
        return false;
    char pattern[640];
    _snprintf(pattern, sizeof(pattern), "%s\\*", from);
    pattern[sizeof(pattern) - 1] = '\0';
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return true;
    bool ok = true;
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        char a[640], b[640];
        _snprintf(a, sizeof(a), "%s\\%s", from, fd.cFileName);
        a[sizeof(a) - 1] = '\0';
        _snprintf(b, sizeof(b), "%s\\%s", to, fd.cFileName);
        b[sizeof(b) - 1] = '\0';
        ok = MoveOrCopyFile(a, b);
    } while (ok && FindNextFileA(h, &fd));
    FindClose(h);
    return ok;
}

// What MovePackagesIn takes, and where to.
struct PackageMove
{
    bool arcadeOnly;              // a compilation disc: its Arcade games, not its demos and videos
    unsigned long fallbackTitleId; // for a package whose header names no game
    unsigned long onlyTitleId;     // nonzero: that game's packages only (a play disc's own, #158)
    char firstPath[160];          // the first package now in place, for the install note
};

// One folder of a disc's walk for packages, and the ones in it: each moved
// to <gamesPath>\<title ID>\<content type> as its own header says - where
// the console looks for it, whatever folder the disc kept it in.
static int MovePackagesIn(const char *dir, const char *gamesPath, int depth, PackageMove &move)
{
    if (depth > 12)
        return 0;
    char pattern[600];
    _snprintf(pattern, sizeof(pattern), "%s\\*", dir);
    pattern[sizeof(pattern) - 1] = '\0';

    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 0;

    int moved = 0;
    do
    {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        char path[600];
        _snprintf(path, sizeof(path), "%s\\%s", dir, fd.cFileName);
        path[sizeof(path) - 1] = '\0';

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            const int more = MovePackagesIn(path, gamesPath, depth + 1, move);
            if (more < 0) { moved = -1; break; }
            moved += more;
            continue;
        }

        // A package's header is 0xA000 bytes at least - anything smaller
        // isn't one, and isn't worth opening.
        if (fd.nFileSizeHigh == 0 && fd.nFileSizeLow < 0xA000)
            continue;
        StfsTitleInfo info;
        if (!StfsReadTitleInfo(path, &info))
            continue;
        unsigned long titleId = info.titleId, contentType = info.contentType;
        dprintf("[game] disc package %s: title %08lX, type %08lX, \"%s\"\n", fd.cFileName, titleId, contentType,
                info.displayName);
        StfsFreeTitleInfo(&info);
        if (move.arcadeOnly)
        {
            // The Arcade games only. The discs carry extras too - retail
            // demos (Viva Pinata, Surf's Up) and videos - left behind.
            if (titleId == 0 || contentType != 0x000D0000UL)
                continue;
        }
        else
        {
            // The stock DLC installer keeps its packages in FFED2000 then
            // FFFFFFFF, Batman: Arkham Origins in its own ID then FFFFFFFF -
            // the headers have the real ones, but a header without them goes
            // where ConsoleMods' list puts every one of these: the game's
            // add-ons.
            if (titleId == 0 || titleId == 0xFFFFFFFFUL || titleId == 0xFFED2000UL)
                titleId = move.fallbackTitleId;
            if (contentType == 0 || contentType == 0xFFFFFFFFUL)
                contentType = 0x00000002UL;
            if (titleId == 0)
                continue;
            if (move.onlyTitleId != 0 && titleId != move.onlyTitleId)
                continue;
        }

        char titleDir[600], typeDir[600], target[600];
        _snprintf(titleDir, sizeof(titleDir), "%s\\%08lX", gamesPath, titleId);
        titleDir[sizeof(titleDir) - 1] = '\0';
        _snprintf(typeDir, sizeof(typeDir), "%s\\%08lX", titleDir, contentType);
        typeDir[sizeof(typeDir) - 1] = '\0';
        _snprintf(target, sizeof(target), "%s\\%s", typeDir, fd.cFileName);
        target[sizeof(target) - 1] = '\0';
        CreateDirectoryA(titleDir, NULL);
        CreateDirectoryA(typeDir, NULL);
        if (PathExists(target))
        {
            dprintf("[game] %s is installed already - leaving it\n", target);
            moved++; // there all the same
            if (move.firstPath[0] == '\0' && strlen(target) < sizeof(move.firstPath))
                strcpy(move.firstPath, target);
            continue;
        }
        // A rename when the staging folder is on the same drive - always for
        // the games folder; the add-ons drive can be another, and then it's
        // a copy.
        if (!MoveOrCopyFile(path, target))
        {
            moved = -1;
            break;
        }
        // An SVOD package keeps its data in a folder beside it.
        char dataFrom[620], dataTo[620];
        _snprintf(dataFrom, sizeof(dataFrom), "%s.data", path);
        dataFrom[sizeof(dataFrom) - 1] = '\0';
        _snprintf(dataTo, sizeof(dataTo), "%s.data", target);
        dataTo[sizeof(dataTo) - 1] = '\0';
        if (PathExists(dataFrom) && !MoveFileA(dataFrom, dataTo) && !CopyDataFolder(dataFrom, dataTo))
        {
            moved = -1;
            break;
        }
        moved++;
        if (move.firstPath[0] == '\0' && strlen(target) < sizeof(move.firstPath))
            strcpy(move.firstPath, target);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return moved;
}

int InstallCompilationPackages(const char *extractedDir, const char *gamesPath)
{
    CreateDirectoryA(gamesPath, NULL);
    PackageMove move;
    memset(&move, 0, sizeof(move));
    move.arcadeOnly = true;
    const int moved = MovePackagesIn(extractedDir, gamesPath, 0, move);
    dprintf("[game] compilation: %d package%s moved into %s\n", moved, moved == 1 ? "" : "s", gamesPath);
    return moved;
}

void DiscExtractDir(const char *gamesPath, char *out, size_t outSize)
{
    char root[64];
    StagingRoot(gamesPath, root, sizeof(root));
    CreateDirectoryA(root, NULL);
    _snprintf(out, outSize, "%s\\disc", root);
    out[outSize - 1] = '\0';
}

bool MoveDiscIntoFolderGames(const char *gamesPath, const char *gameName, int discNumber, int discCount,
                             const char *fromDir, char *target, size_t targetSize)
{
    if (discCount <= 1 || discNumber < 1)
        return MoveIntoFolderGames(gamesPath, gameName, fromDir, target, targetSize);

    // <Games>\<name>\Disc<N>, the layout DashLaunch's autoswap and the
    // library's scan both know (ConsoleMods: "rename the folder for each disc
    // as Disc1, Disc2"). The game's folder is the first of "<name>",
    // "<name> (2)"... that isn't another game and hasn't this disc yet, so
    // the discs of one install end up together, and a second copy of the
    // game (another version) in a folder of its own.
    char root[64], name[48];
    FolderGamesRoot(gamesPath, root, sizeof(root));
    CreateDirectoryA(root, NULL);
    FolderNameFor(gameName, name, sizeof(name));
    for (int n = 1; n < 100; ++n)
    {
        char parent[120];
        if (n == 1)
            _snprintf(parent, sizeof(parent), "%s\\%s", root, name);
        else
            _snprintf(parent, sizeof(parent), "%s\\%.38s (%d)", root, name, n);
        parent[sizeof(parent) - 1] = '\0';
        char probe[160];
        _snprintf(probe, sizeof(probe), "%s\\default.xex", parent);
        probe[sizeof(probe) - 1] = '\0';
        if (PathExists(probe))
            continue; // a game of its own, not discs
        _snprintf(target, targetSize, "%s\\Disc%d", parent, discNumber);
        target[targetSize - 1] = '\0';
        if (PathExists(target))
            continue;
        CreateDirectoryA(parent, NULL);
        if (!MoveFileA(fromDir, target))
        {
            dprintf("[game] couldn't move %s to %s (error %lu)\n", fromDir, target, GetLastError());
            return false;
        }
        return true;
    }
    return false;
}

// Where Arcade, DLC and updates go (Settings > Where new things go): a
// drive's Content\0000000000000000. Empty until main sets it - the games
// folder then.
static char g_contentPath[160] = "";

// A multi-disc game's RAR (a ZTM one) has its first disc at the top, and each
// other disc whole in a folder there: Disc2, Disc3. Set out instead in
// dir\discs as Disc1, Disc2, Disc3 - the layout MoveDiscIntoFolderGames
// makes a disc at a time, which the library and autoswap know. False if one
// couldn't be moved; out is empty for a game of one disc, left as it is.
static bool GatherRarDiscs(const char *dir, const char *imageDir, char *out, size_t outSize)
{
    out[0] = '\0';
    char from[400], to[400];
    _snprintf(from, sizeof(from), "%s\\Disc2\\default.xex", imageDir);
    from[sizeof(from) - 1] = '\0';
    if (!PathExists(from))
        return true;

    _snprintf(out, outSize, "%s\\discs", dir);
    out[outSize - 1] = '\0';
    CreateDirectoryA(out, NULL);
    for (int disc = 9; disc >= 1; --disc) // the first last: the others are in it
    {
        if (disc > 1)
            _snprintf(from, sizeof(from), "%s\\Disc%d", imageDir, disc);
        else
            _snprintf(from, sizeof(from), "%s", imageDir);
        _snprintf(to, sizeof(to), "%s\\Disc%d", out, disc);
        from[sizeof(from) - 1] = to[sizeof(to) - 1] = '\0';
        if (PathExists(from) && !MoveFileA(from, to))
        {
            dprintf("[game] couldn't move %s to %s (error %lu)\n", from, to, GetLastError());
            return false;
        }
    }
    return true;
}

// imageDir holds the game's files; they become <drive>:\Games\<name>, beside
// any game of the same name already there rather than over it - or, for one
// disc of several, <drive>:\Games\<name>\Disc<N>.
static void FinishFolderGame(GameJob *job, const char *gamesPath, const char *dir, const char *imageDir,
                             unsigned long titleId, unsigned long mediaId, int discNumber = 0, int discCount = 0)
{
    const GameRequest &req = job->request;

    char xex[400];
    _snprintf(xex, sizeof(xex), "%s\\default.xex", imageDir);
    xex[sizeof(xex) - 1] = '\0';
    if (!PathExists(xex))
    {
        // An XBLA or indie archive holds a content package rather than a
        // folder game's default.xex (issue #157): install its packages where
        // the console looks for them, as a content disc's are.
        const char *root = g_contentPath[0] != '\0' ? g_contentPath : gamesPath;
        CreateDirectoryA(root, NULL);
        PackageMove move;
        memset(&move, 0, sizeof(move));
        move.arcadeOnly = false;
        const int packages = MovePackagesIn(imageDir, root, 0, move);
        if (packages > 0 && move.firstPath[0] != '\0')
        {
            unsigned long pkgTitle = req.titleId, pkgMedia = 0;
            StfsTitleInfo info;
            if (StfsReadTitleInfo(move.firstPath, &info))
            {
                pkgTitle = info.titleId;
                pkgMedia = info.mediaId;
                StfsFreeTitleInfo(&info);
            }
            dprintf("[game] installed %d package%s as %s\n", packages, packages == 1 ? "" : "s", move.firstPath);
            EndStaging(dir, false);
            RecordInstalledZip(req.zipName, pkgTitle, pkgMedia, move.firstPath, true);
            FinishLocked(job, QUEUE_OUTCOME_INSTALLED, Tr(STR_INSTALLED), Tr(STR_PLAY_IT_FROM_OMNI360_OR), true);
            return;
        }
        dprintf("[game] %s unpacked, but there's no default.xex at its top\n", req.zipName);
        EndStaging(dir, false);
        FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL), Tr(STR_THE_ARCHIVE_DOESNT_HOLD_A), true);
        return;
    }

    char target[160], discs[400] = "";
    const bool gathered = titleId != 0 || GatherRarDiscs(dir, imageDir, discs, sizeof(discs));
    const bool everyDisc = discs[0] != '\0';
    if (!gathered || !MoveDiscIntoFolderGames(gamesPath, req.name, discNumber, discCount,
                                              everyDisc ? discs : imageDir, target, sizeof(target)))
    {
        EndStaging(dir, false);
        FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_WRITE_THE_GAME),
                     Tr(STR_CHECK_THE_DRIVE_THE_GAMES), true);
        return;
    }
    dprintf("[game] installed as a folder game: %s\n", target);
    EndStaging(dir, false);
    if (titleId == 0)
    {
        // A RAR of files, with no disc read to say which game it is: its
        // default.xex does.
        GodTitleInfo info;
        _snprintf(xex, sizeof(xex), "%s\\%sdefault.xex", target, everyDisc ? "Disc1\\" : "");
        xex[sizeof(xex) - 1] = '\0';
        if (GodReadExecutableFile(xex, &info) == GOD_OK)
        {
            titleId = info.titleId;
            mediaId = info.mediaId;
        }
    }

    // Noted with its folder, so the Store can tell which version it is - and
    // what to remove when another version replaces it.
    RecordInstalledZip(req.zipName, titleId != 0 ? titleId : req.titleId, mediaId, target);
    if (req.replaces[0] != '\0')
        RemoveReplacedVersion(req, target);
    FinishLocked(job, QUEUE_OUTCOME_INSTALLED, Tr(STR_INSTALLED), Tr(STR_PLAY_IT_FROM_OMNI360_OR), true);
}

static volatile bool g_installAsFolder = false;

void SetGameInstallAsFolder(bool asFolder)
{
    g_installAsFolder = asFolder;
}

bool IsCompilationDisc(unsigned long titleId)
{
    // A compilation's own default.xex can carry its serial's ID with 0x8000
    // set - the Arcade Compilation Disc is 4D538837 where Redump's MS-2103
    // gives 4D530837. Only that one is confirmed on a disc (PopCap Hits 1
    // and 2 are confirmed without it), so either form is taken for all.
    switch (titleId & ~0x8000UL)
    {
    case 0x4D530837: // Xbox Live Arcade Compilation Disc (the disc says 4D538837)
    case 0x4D5308DC: // Xbox Live Arcade Game Pack
    case 0x4D5307FC: // Xbox Live Arcade Unplugged Volume 1
    case 0x504707D1: // PopCap Arcade Vol 1
    case 0x504707D4: // PopCap Arcade Vol 2
    case 0x4D4B07D0: // PopCap Hits!
    case 0x4D4B07D3: // PopCap Hits! Vol. 2
    case 0x4D5309C5: // Triple Pack: Trials HD, LIMBO, 'Splosion Man (2011)
    case 0x555308AC: // Ubisoft's Triple Pack: Outland, From Dust, Beyond Good & Evil HD - read off the disc
        return true;
    default:
        return false;
    }
}

bool InstallDiscAsFolderGame(const GodTitleInfo &title)
{
    if (title.contentType == GOD_CONTENT_XBOX_ORIGINAL)
        return false;
    return g_installAsFolder || IsCompilationDisc(title.titleId);
}

// A disc image as a folder game: its files copied out into the staging
// folder, then moved into the Games folder as a RAR's folder game is.
static void InstallDiscAsFolder(GameJob *job, GodSource *image, const GodImageInfo &info, const char *gamesPath,
                                const char *dir, bool keepOnStop)
{
    char filesDir[340];
    _snprintf(filesDir, sizeof(filesDir), "%s\\files", dir);
    filesDir[sizeof(filesDir) - 1] = '\0';
    RemoveFolder(filesDir); // what a stopped extract left
    if (!CreateDirectoryA(filesDir, NULL))
    {
        EndStaging(dir, keepOnStop);
        FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_WRITE_THE_GAME),
                     Tr(STR_CHECK_THE_DRIVE_THE_GAMES), true);
        return;
    }

    ConvertProgress progress;
    progress.job = job;
    progress.started = GetTickCount();
    SetPhase(job, GAME_STEP_INSTALLING, Tr(STR_INSTALLING), 0, info.usedSize);

    GodTimings timings;
    memset(&timings, 0, sizeof(timings));
    GodResult result;
    {
        ReadAheadSource ahead(image, 1024 * 1024, 8);
        result = GodExtract(&ahead, info, filesDir, ConvertProgressFn, &progress, &timings);
    }
    DWORD seconds = (GetTickCount() - progress.started) / 1000;
    dprintf("[game] extract %s after %lu:%02lu - waiting for data %.0fs, writing %.0fs\n", GodResultText(result),
            (unsigned long)(seconds / 60), (unsigned long)(seconds % 60), timings.readMs / 1000.0,
            timings.writeMs / 1000.0);

    if (result == GOD_OK && IsCompilationDisc(info.title.titleId))
    {
        // Each Arcade game on its own; the disc's menu, which can't launch
        // them from here, goes with the rest of what was copied out.
        const int packages = InstallCompilationPackages(filesDir, gamesPath);
        if (packages != 0)
        {
            RemoveFolder(filesDir);
            EndStaging(dir, false);
            if (packages < 0)
            {
                FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_WRITE_THE_GAME),
                             Tr(STR_CHECK_THE_DRIVE_THE_GAMES), true);
                return;
            }
            char detail[96];
            char count[16];
            _snprintf(count, sizeof(count), "%d", packages);
            count[sizeof(count) - 1] = '\0';
            TrFormat(detail, sizeof(detail), packages == 1 ? STR_ARCADE_GAMES_SEPARATE_ONE : STR_ARCADE_GAMES_SEPARATE,
                     count);
            detail[sizeof(detail) - 1] = '\0';
            FinishLocked(job, QUEUE_OUTCOME_INSTALLED, Tr(STR_INSTALLED), detail, true);
            return;
        }
        dprintf("[game] the compilation disc held no packages - installing it as a folder game\n");
    }

    if (result == GOD_OK)
    {
        FinishFolderGame(job, gamesPath, dir, filesDir, info.title.titleId, info.title.mediaId,
                         info.title.discNumber, info.title.discCount);
        return;
    }

    RemoveFolder(filesDir);
    EndStaging(dir, keepOnStop && (result == GOD_WRITE_FAILED ||
                                   (result == GOD_CANCELLED && (ClosingDown() || Paused(job)))));
    if (result == GOD_CANCELLED)
        FinishLocked(job, QUEUE_OUTCOME_CANCELLED, Tr(STR_STOPPED), Tr(STR_NOTHING_WAS_INSTALLED), false);
    else if (result == GOD_WRITE_FAILED)
        FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_WRITE_THE_GAME),
                     Tr(STR_CHECK_THE_DRIVE_THE_GAMES), true);
    else
        FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL), GodResultText(result), true);
}

void SetGameInstallerContentPath(const char *contentBasePath)
{
    _snprintf(g_contentPath, sizeof(g_contentPath), "%s", contentBasePath != NULL ? contentBasePath : "");
    g_contentPath[sizeof(g_contentPath) - 1] = '\0';
}

int InstallContentDiscPackages(const char *extractedDir, const char *gamesPath, unsigned long fallbackTitleId,
                               char *firstPath, size_t firstPathSize)
{
    const char *root = g_contentPath[0] != '\0' ? g_contentPath : gamesPath;
    CreateDirectoryA(root, NULL);
    PackageMove move;
    memset(&move, 0, sizeof(move));
    move.arcadeOnly = false;
    move.fallbackTitleId = fallbackTitleId;
    const int packages = MovePackagesIn(extractedDir, root, 0, move);
    dprintf("[game] content disc: %d package%s into %s\n", packages, packages == 1 ? "" : "s", root);
    if (firstPath != NULL && firstPathSize > 0)
    {
        _snprintf(firstPath, firstPathSize, "%s", move.firstPath);
        firstPath[firstPathSize - 1] = '\0';
    }
    return packages;
}

int InstallPlayDiscPackages(const char *extractedDir, const char *gamesPath, unsigned long titleId)
{
    const char *root = g_contentPath[0] != '\0' ? g_contentPath : gamesPath;
    CreateDirectoryA(root, NULL);
    PackageMove move;
    memset(&move, 0, sizeof(move));
    move.fallbackTitleId = titleId;
    move.onlyTitleId = titleId;
    const int packages = MovePackagesIn(extractedDir, root, 0, move);
    dprintf("[game] the disc's own add-ons: %d package%s into %s\n", packages, packages == 1 ? "" : "s", root);
    return packages;
}

// After a play disc's package is written: the add-ons it carries for its
// own game, copied out of the image and installed (InstallPlayDiscPackages).
// The game is installed either way, so a failure here is only logged - it's
// no worse off than before this step existed.
static bool MayHaveOwnAddOns(const GodImageInfo &info)
{
    return info.contentBytes > 0 && info.title.contentType != GOD_CONTENT_XBOX_ORIGINAL;
}

static void InstallOwnAddOns(GameJob *job, GodSource *image, const GodImageInfo &info, const char *gamesPath,
                             const char *dir)
{
    if (!MayHaveOwnAddOns(info))
        return;
    char filesDir[340];
    _snprintf(filesDir, sizeof(filesDir), "%s\\files", dir);
    filesDir[sizeof(filesDir) - 1] = '\0';
    RemoveFolder(filesDir); // what a stopped one left
    if (!CreateDirectoryA(filesDir, NULL))
    {
        dprintf("[game] the disc's own add-ons: couldn't make %s\n", filesDir);
        return;
    }
    ConvertProgress progress;
    progress.job = job;
    progress.started = GetTickCount();
    progress.base = info.usedSize; // after the package, on the same bar
    progress.total = info.usedSize + info.contentBytes;
    progress.phase = Tr(STR_INSTALLING_ADD_ONS);
    SetPhase(job, GAME_STEP_INSTALLING, progress.phase, progress.base, progress.total);
    GodTimings timings;
    memset(&timings, 0, sizeof(timings));
    GodResult result;
    {
        ReadAheadSource ahead(image, 1024 * 1024, 8);
        result = GodExtract(&ahead, info, filesDir, ConvertProgressFn, &progress, &timings, "content");
    }
    DWORD seconds = (GetTickCount() - progress.started) / 1000;
    dprintf("[game] the disc's own add-ons: %I64u MB copied out, %s after %lu:%02lu\n",
            info.contentBytes / (1024 * 1024), GodResultText(result), (unsigned long)(seconds / 60),
            (unsigned long)(seconds % 60));
    if (result == GOD_OK)
        InstallPlayDiscPackages(filesDir, gamesPath, info.title.titleId);
    RemoveFolder(filesDir);
}

// A content disc (GodIsContentDisc): only its content folder copied out, and
// each package in it moved to where the console looks for it. No game
// package - the disc's default.xex only copies these. Noted as a "+" line,
// by its first package.
static void InstallContentDisc(GameJob *job, GodSource *image, const GodImageInfo &info, const char *gamesPath,
                               const char *dir, bool keepOnStop)
{
    const GameRequest &req = job->request;
    char filesDir[340];
    _snprintf(filesDir, sizeof(filesDir), "%s\\files", dir);
    filesDir[sizeof(filesDir) - 1] = '\0';
    RemoveFolder(filesDir); // what a stopped extract left
    if (!CreateDirectoryA(filesDir, NULL))
    {
        EndStaging(dir, keepOnStop);
        FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_WRITE_THE_GAME),
                     Tr(STR_CHECK_THE_DRIVE_THE_GAMES), true);
        return;
    }

    ConvertProgress progress;
    progress.job = job;
    progress.started = GetTickCount();
    SetPhase(job, GAME_STEP_INSTALLING, Tr(STR_INSTALLING), 0, info.contentBytes);

    GodTimings timings;
    memset(&timings, 0, sizeof(timings));
    GodResult result;
    {
        ReadAheadSource ahead(image, 1024 * 1024, 8);
        result = GodExtract(&ahead, info, filesDir, ConvertProgressFn, &progress, &timings, "content");
    }
    DWORD seconds = (GetTickCount() - progress.started) / 1000;
    dprintf("[game] content extract %s after %lu:%02lu - waiting for data %.0fs, writing %.0fs\n",
            GodResultText(result), (unsigned long)(seconds / 60), (unsigned long)(seconds % 60),
            timings.readMs / 1000.0, timings.writeMs / 1000.0);

    if (result != GOD_OK)
    {
        RemoveFolder(filesDir);
        EndStaging(dir, keepOnStop && (result == GOD_WRITE_FAILED ||
                                       (result == GOD_CANCELLED && (ClosingDown() || Paused(job)))));
        if (result == GOD_CANCELLED)
            FinishLocked(job, QUEUE_OUTCOME_CANCELLED, Tr(STR_STOPPED), Tr(STR_NOTHING_WAS_INSTALLED), false);
        else if (result == GOD_WRITE_FAILED)
            FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_WRITE_THE_GAME),
                         Tr(STR_CHECK_THE_DRIVE_THE_GAMES), true);
        else
            FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL), GodResultText(result), true);
        return;
    }

    char firstPath[160] = "";
    // The game the packages are for: the first one's header says, where the
    // disc's own default.xex is the stock installer's FFED2000.
    const unsigned long fallback = info.contentTitleId != 0 ? info.contentTitleId
                                   : req.titleId != 0       ? req.titleId
                                                            : info.title.titleId;
    const int packages = InstallContentDiscPackages(filesDir, gamesPath, fallback, firstPath, sizeof(firstPath));
    RemoveFolder(filesDir);
    EndStaging(dir, false);

    if (packages < 0)
    {
        FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_WRITE_THE_GAME), Tr(STR_CHECK_THE_DRIVE_THE_GAMES),
                     true);
        return;
    }
    if (packages == 0 || firstPath[0] == '\0')
    {
        FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL), Tr(STR_NO_ADD_ONS_ON_DISC), true);
        return;
    }

    RecordInstalledZip(req.zipName, info.title.titleId, info.title.mediaId, firstPath, true);
    char detail[160], count[16];
    _snprintf(count, sizeof(count), "%d", packages);
    count[sizeof(count) - 1] = '\0';
    TrFormat(detail, sizeof(detail), packages == 1 ? STR_ADD_ONS_INSTALLED_ONE : STR_ADD_ONS_INSTALLED, count);
    detail[sizeof(detail) - 1] = '\0';
    FinishLocked(job, QUEUE_OUTCOME_INSTALLED, Tr(STR_INSTALLED), detail, true);
}

// ---------------------------------------------------------------------------
// Games whose install disc has to be merged into the play disc
// ---------------------------------------------------------------------------
//
// Watch_Dogs' install disc has no packages, only the files its installer
// signs on the fly into an HDD install - which the play disc, started from a
// Games on Demand package, can't read ("This disc is unreadable", 2026-12-05).
// What works (ConsoleMods, "Installation Disc"): one folder game - the play
// disc's files, plus what's in the install disc's installation1 and
// installation2 folders, at its top - started through game.xex.

struct MergedDiscGame
{
    unsigned long titleId;
    const char *installFolders; // on the install disc, "a|b": their contents go to the folder's top
    const char *launchName;     // what starts it, in place of default.xex
};

static const MergedDiscGame kMergedDiscGames[] = {
    { 0x555308B7, "installation1|installation2", "game.xex" }, // Watch_Dogs
};

static const MergedDiscGame *MergedDiscGameFor(unsigned long titleId)
{
    for (size_t i = 0; i < sizeof(kMergedDiscGames) / sizeof(kMergedDiscGames[0]); ++i)
        if (kMergedDiscGames[i].titleId == titleId)
            return &kMergedDiscGames[i];
    return NULL;
}

const char *FolderGameLaunchName(unsigned long titleId)
{
    const MergedDiscGame *game = MergedDiscGameFor(titleId);
    return game != NULL ? game->launchName : NULL;
}

// Everything in fromDir moved into toDir, folders merged; a file toDir has
// already is kept (the discs' copies are the same). False if one couldn't
// be moved.
static bool MergeFolderInto(const char *fromDir, const char *toDir, int depth)
{
    if (depth > 12)
        return false;
    if (!CreateDirectoryA(toDir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
    {
        dprintf("[game] couldn't make %s (error %lu)\n", toDir, GetLastError());
        return false;
    }
    char pattern[600];
    _snprintf(pattern, sizeof(pattern), "%s\\*", fromDir);
    pattern[sizeof(pattern) - 1] = '\0';
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return true;
    bool ok = true;
    do
    {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        char from[600], to[600];
        _snprintf(from, sizeof(from), "%s\\%s", fromDir, fd.cFileName);
        from[sizeof(from) - 1] = '\0';
        _snprintf(to, sizeof(to), "%s\\%s", toDir, fd.cFileName);
        to[sizeof(to) - 1] = '\0';
        const bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (!PathExists(to))
        {
            if (!MoveFileA(from, to))
            {
                dprintf("[game] couldn't move %s to %s (error %lu)\n", from, to, GetLastError());
                ok = false;
            }
        }
        else if (isDir)
            ok = MergeFolderInto(from, to, depth + 1);
        else
            dprintf("[game] %s is there already - kept\n", to);
    } while (ok && FindNextFileA(h, &fd));
    FindClose(h);
    return ok;
}

// The first file in dir, as a path under target - what stands for the
// install disc in its note.
static bool FirstFileIn(const char *dir, const char *target, char *out, size_t outSize)
{
    char pattern[600];
    _snprintf(pattern, sizeof(pattern), "%s\\*", dir);
    pattern[sizeof(pattern) - 1] = '\0';
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    bool found = false;
    do
    {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        {
            _snprintf(out, outSize, "%s\\%s", target, fd.cFileName);
            out[outSize - 1] = '\0';
            found = strlen(out) + 1 < outSize;
        }
    } while (!found && FindNextFileA(h, &fd));
    FindClose(h);
    return found;
}

// One disc of a merged game. Its install folders are copied out first: a
// disc that has them is the install disc, and only their contents go in.
// Otherwise it's the play disc, copied out whole. Either way into
// <Games>\<name>, so the discs can come in either order.
static void InstallMergedDisc(GameJob *job, GodSource *image, const GodImageInfo &info, const char *gamesPath,
                              const char *dir, bool keepOnStop, const MergedDiscGame &game)
{
    const GameRequest &req = job->request;
    char filesDir[340];
    _snprintf(filesDir, sizeof(filesDir), "%s\\files", dir);
    filesDir[sizeof(filesDir) - 1] = '\0';
    RemoveFolder(filesDir); // what a stopped extract left
    if (!CreateDirectoryA(filesDir, NULL))
    {
        EndStaging(dir, keepOnStop);
        FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_WRITE_THE_GAME),
                     Tr(STR_CHECK_THE_DRIVE_THE_GAMES), true);
        return;
    }

    ConvertProgress progress;
    progress.job = job;
    progress.started = GetTickCount();
    SetPhase(job, GAME_STEP_INSTALLING, Tr(STR_INSTALLING), 0, info.usedSize);

    GodTimings timings;
    memset(&timings, 0, sizeof(timings));
    GodResult result;
    {
        ReadAheadSource ahead(image, 1024 * 1024, 8);
        result = GodExtract(&ahead, info, filesDir, ConvertProgressFn, &progress, &timings, game.installFolders);
    }

    // Which disc: the install disc has the first of its folders.
    char firstFolder[48];
    _snprintf(firstFolder, sizeof(firstFolder), "%s", game.installFolders);
    firstFolder[sizeof(firstFolder) - 1] = '\0';
    char *bar = strchr(firstFolder, '|');
    if (bar != NULL)
        *bar = '\0';
    char probe[400];
    _snprintf(probe, sizeof(probe), "%s\\%s", filesDir, firstFolder);
    probe[sizeof(probe) - 1] = '\0';
    const bool installDisc = (result == GOD_OK && PathExists(probe));

    if (result == GOD_OK && !installDisc)
    {
        // The play disc: the whole of it.
        dprintf("[game] %s: the play disc - copying it out whole\n", req.name);
        RemoveFolder(filesDir);
        CreateDirectoryA(filesDir, NULL);
        ReadAheadSource ahead(image, 1024 * 1024, 8);
        result = GodExtract(&ahead, info, filesDir, ConvertProgressFn, &progress, &timings);
    }
    DWORD seconds = (GetTickCount() - progress.started) / 1000;
    dprintf("[game] merged-disc extract %s after %lu:%02lu (%s disc)\n", GodResultText(result),
            (unsigned long)(seconds / 60), (unsigned long)(seconds % 60), installDisc ? "install" : "play");

    if (result != GOD_OK)
    {
        RemoveFolder(filesDir);
        EndStaging(dir, keepOnStop && (result == GOD_WRITE_FAILED ||
                                       (result == GOD_CANCELLED && (ClosingDown() || Paused(job)))));
        if (result == GOD_CANCELLED)
            FinishLocked(job, QUEUE_OUTCOME_CANCELLED, Tr(STR_STOPPED), Tr(STR_NOTHING_WAS_INSTALLED), false);
        else if (result == GOD_WRITE_FAILED)
            FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_WRITE_THE_GAME),
                         Tr(STR_CHECK_THE_DRIVE_THE_GAMES), true);
        else
            FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL), GodResultText(result), true);
        return;
    }

    // Where both discs go: the same folder every time, not one beside it.
    char root[64], name[48], target[160];
    FolderGamesRoot(gamesPath, root, sizeof(root));
    CreateDirectoryA(root, NULL);
    FolderNameFor(req.name, name, sizeof(name));
    _snprintf(target, sizeof(target), "%s\\%s", root, name);
    target[sizeof(target) - 1] = '\0';

    bool ok = true;
    char notePath[160] = "";
    if (installDisc)
    {
        // Each install folder's contents, to the top of the game's folder.
        for (const char *folder = game.installFolders; ok && *folder != '\0';)
        {
            const char *next = strchr(folder, '|');
            const size_t len = next != NULL ? (size_t)(next - folder) : strlen(folder);
            char from[400];
            _snprintf(from, sizeof(from), "%s\\%.*s", filesDir, (int)len, folder);
            from[sizeof(from) - 1] = '\0';
            if (PathExists(from))
            {
                if (notePath[0] == '\0')
                    FirstFileIn(from, target, notePath, sizeof(notePath));
                ok = MergeFolderInto(from, target, 0);
            }
            folder = next != NULL ? next + 1 : folder + len;
        }
    }
    else
        ok = MergeFolderInto(filesDir, target, 0);

    RemoveFolder(filesDir);
    EndStaging(dir, false);
    if (!ok || (installDisc && notePath[0] == '\0'))
    {
        FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_WRITE_THE_GAME), Tr(STR_CHECK_THE_DRIVE_THE_GAMES),
                     true);
        return;
    }
    dprintf("[game] %s: %s disc merged into %s\n", req.name, installDisc ? "install" : "play", target);

    // The install disc's note stands on one of its files, as it brings no
    // default.xex; the play disc's is the folder game's.
    if (installDisc)
        RecordInstalledZip(req.zipName, info.title.titleId, info.title.mediaId, notePath, true);
    else
        RecordInstalledZip(req.zipName, info.title.titleId, info.title.mediaId, target);
    if (req.replaces[0] != '\0')
        RemoveReplacedVersion(req, target);
    FinishLocked(job, QUEUE_OUTCOME_INSTALLED, Tr(STR_INSTALLED), Tr(STR_PLAY_IT_FROM_OMNI360_OR), true);
}

// ---------------------------------------------------------------------------
// Installing while it downloads
// ---------------------------------------------------------------------------
//
// Every byte of a download is unpacked once as it lands, to check it against
// the zip's CRC. That pass also hands the image to a GodStreamWriter
// (GodConvert.h), which writes the game's package in the staging folder
// beside the pieces. Once the last byte is in and the CRC matches, the package
// is moved into the games folder, which takes a moment, where unpacking it all
// a second time took as long as half the download.
//
// The pieces stay until the end all the same. They're what a pause, a lost
// connection or a power cut carries on from - the package is then written
// again from its start, as its pieces are read back - and what the disc is
// installed from the old way when it isn't one to install as a package:
// a compilation, a content disc, one that merges into another. Which it is
// shows once the disc's file table has come by (WantPackage), on some discs
// only at the very end.

struct StreamedPackage
{
    GameJob *job;
    std::auto_ptr<GodStreamWriter> writer; // none: the game is installed once it's all here
    volatile bool alone;                   // the disc is known, and needs nothing but its package

    explicit StreamedPackage(GameJob *job_) : job(job_), alone(false) { Say(false); }

    // allHere: all downloaded before it's unpacked, ahead of its turn
    // (DownloadAhead).
    void Begin(const char *dir, unsigned long long imageSize, bool allHere);

    // Whatever was written and not installed is deleted. The job still says
    // it installs as it downloads: a paused one keeps its place on the bar.
    void End() { writer.reset(); }

    // Which the job's words go by, and its bar: with little left to install
    // after the download, unless that's all there is left to do.
    void Say(bool streaming, bool allHere = false)
    {
        EnterCriticalSection(&g_lock);
        job->streaming = streaming;
        job->snap.installsAsItComes = streaming && !allHere;
        LeaveCriticalSection(&g_lock);
    }
};

static bool InstallsAsPackage(const GodImageInfo &info)
{
    if (IsCompilationDisc(info.title.titleId) || MergedDiscGameFor(info.title.titleId) != NULL)
        return false;
    return !GodIsContentDisc(info) && !InstallDiscAsFolderGame(info.title);
}

// On the writer's thread, once the disc is known.
static bool WantPackage(const GodImageInfo &info, void *context)
{
    const bool wanted = InstallsAsPackage(info);
    dprintf("[game] the disc is title %08lX, media %08lX, %I64u bytes to install - %s\n", info.title.titleId,
            info.title.mediaId, info.outputSize,
            wanted ? "installing it as it downloads" : "not as a package, so once it's all here");
    StreamedPackage *package = (StreamedPackage *)context;
    if (!wanted)
        package->Say(false);
    package->alone = wanted && !MayHaveOwnAddOns(info); // InstallOwnAddOns reads the image
    return wanted;
}

void StreamedPackage::Begin(const char *dir, unsigned long long imageSize, bool allHere)
{
    char packageDir[340];
    _snprintf(packageDir, sizeof(packageDir), "%s\\package", dir);
    packageDir[sizeof(packageDir) - 1] = '\0';
    writer.reset(new GodStreamWriter(packageDir, imageSize, WantPackage, this));
    const bool started = writer->Start();
    MEMORYSTATUS memory;
    GlobalMemoryStatus(&memory);
    if (started)
        dprintf("[game] installing it as it downloads, if it's one to install as a package (%lu MB of memory free)\n",
                (unsigned long)(memory.dwAvailPhys / (1024 * 1024)));
    else
    {
        dprintf("[game] couldn't start installing it as it downloads (%lu MB of memory free) - it installs once it's "
                "all here\n",
                (unsigned long)(memory.dwAvailPhys / (1024 * 1024)));
        writer.reset();
    }
    Say(started, allHere);
}

// Its last byte is in, and checked. If the package came to nothing, it's gone.
static GodResult CompletePackage(StreamedPackage &package, GodImageInfo *info)
{
    const GodResult result = package.writer->Complete(info);
    const GodTimings &t = package.writer->Timings();
    if (result != GOD_CANCELLED) // not one to install as a package, and WantPackage has said so
        dprintf("[game] the package written as it came: %s - waiting for it %.0fs, hashing %.0fs, writing %.0fs\n",
                GodResultText(result), t.readMs / 1000.0, t.hashMs / 1000.0, t.writeMs / 1000.0);
    if (result != GOD_OK)
    {
        package.End();
        package.Say(false);
    }
    return result;
}

// The unpacked image, on its way to the game's package, and written as pieces
// the size of the download's for a StoredSource to read back - FATX can't hold
// a file of 4GB or more.
//
// The pieces are for a disc that isn't installed as a package, or not only as
// one (StreamedPackage::alone). Once it's known that this one is, there are no
// more, and those there were are deleted: with the package and the download on
// the same drive, they were most of its work. With them DiRT 2, 5.2 GB, had 1.5
// unpacked when the last of it was down; without, it was installed a minute and
// a half after (2026-12-30).
//
// room is how much of the image the drive can take beside all of the download
// and the package. Past that, the download goes as it's unpacked - and with it
// the way back if the package comes to nothing, so the image is then kept.
class ImagePieceWriter : public RarUnpackOutput
{
public:
    // package, if there is one, is written as the image comes by.
    ImagePieceWriter(ZipPieces *image_, StreamedPackage *package_, DownloadingRar *rar_, unsigned long long room_)
        : image(image_), package(package_), rar(rar_), room(room_), written(0), dropped(false), file(NULL), index(0),
          inPiece(0), buffer(NULL)
    {
        buffer = malloc(BUFFER_SIZE);
    }

    ~ImagePieceWriter()
    {
        Close();
        free(buffer);
    }

    // The package is all there is.
    bool Dropped() const { return dropped; }

    bool Write(const void *data, unsigned long len)
    {
        const unsigned char *p = (const unsigned char *)data;
        if (package != NULL && package->writer.get() != NULL)
        {
            package->writer->Feed(p, len);
            if (!dropped && package->alone && rar->Keeping())
                Drop();
        }
        if (dropped)
            return true;
        if (written + len > room && rar->Keeping())
        {
            dprintf("[game] no room for the image beside the download, which goes as it's unpacked\n");
            rar->LetGo();
        }

        while (len > 0)
        {
            if (file == NULL || inPiece == PIECE_SIZE)
            {
                if (file != NULL)
                {
                    bool ok = (fclose(file) == 0);
                    file = NULL;
                    index++;
                    if (!ok)
                        return false;
                }
                char path[300];
                image->PiecePath(index, path, sizeof(path));
                file = fopen(path, "wb");
                if (file == NULL)
                    return false;
                if (buffer != NULL)
                    setvbuf(file, (char *)buffer, _IOFBF, BUFFER_SIZE);
                inPiece = 0;
            }

            unsigned long take = (unsigned long)(PIECE_SIZE - inPiece);
            if (take > len)
                take = len;
            {
                DriveTurn turn;
                if (fwrite(p, 1, take, file) != take)
                    return false;
            }
            p += take;
            len -= take;
            inPiece += take;
            written += take;
        }
        return true;
    }

    bool Close()
    {
        if (file == NULL)
            return true;
        bool ok = (fclose(file) == 0);
        file = NULL;
        return ok;
    }

private:
    enum { BUFFER_SIZE = 4 * 1024 * 1024 };

    void Drop()
    {
        const bool any = file != NULL;
        Close();
        for (unsigned long i = 0; any && i <= index; ++i)
        {
            char path[300];
            image->PiecePath(i, path, sizeof(path));
            DeleteFileA(path);
        }
        dropped = true;
        dprintf("[game] the package is all that's needed: no image, after %I64u MB of it\n", written / (1024 * 1024));
    }

    ZipPieces *image;
    StreamedPackage *package;
    DownloadingRar *rar;
    unsigned long long room, written;
    bool dropped;
    FILE *file;
    unsigned long index;
    unsigned long long inPiece;
    void *buffer;
};

// A game's download, under way: what was found out before it started, and what
// it's running with. Started by the installer when the game's turn comes, or
// before that by DownloadAhead, and installed from by InstallDownload.
struct GameDownload
{
    Download d;
    ConnectionArgs args[MAX_CONNECTIONS];
    HANDLE threads[MAX_CONNECTIONS];
    int started;
    bool viaHelper;

    ZipMember member;
    unsigned long long dataStart;
    bool isRar, hasCrc, compressedRar, folderGame;
    bool keepRar; // a folder game's RAR's pieces, until the game is in
    unsigned long long imageRoom; // for a compressed RAR's image (ImagePieceWriter)

    char dir[320], imageDir[340]; // its staging folder, and a compressed RAR's image in it
    char note[STAGING_NOTE_MAX];
    std::auto_ptr<ZipPieces> pieces, imagePieces;
    bool *wasStaged; // the pieces that were here before this run
    unsigned long long stagedBytes;
    InflatePoint *savedPoints; // not NULL: the whole zip was here and indexed
    int savedCount;

    // The drive when it started, and the most it takes until it's installed.
    unsigned long long freeAtStart, spaceNeeded;

    GameDownload() : started(0), wasStaged(NULL), stagedBytes(0), savedPoints(NULL), savedCount(0), freeAtStart(0),
                     spaceNeeded(0) {}
};

static bool SameDrive(const char *a, const char *b)
{
    const char *colon = strchr(a, ':');
    return colon != NULL && _strnicmp(a, b, colon - a + 1) == 0;
}

// Whether a game can download to gamesPath's drive while beside, going to
// besidePath, is still being installed. It has toFetch to download, and takes
// spaceNeeded by the time it's installed itself. A gigabyte over, as something
// else may be downloading too, and running out would cost both of them.
static bool RoomBeside(const GameDownload &beside, const char *besidePath, const char *gamesPath,
                       unsigned long long toFetch, unsigned long long spaceNeeded)
{
    const unsigned long long margin = 1024ULL * 1024 * 1024;
    unsigned long long now = 0;
    if (!DriveFreeSpace(gamesPath, &now))
        return false;
    if (!SameDrive(besidePath, gamesPath))
        return now >= spaceNeeded + margin;

    // The most there is at once: everything beside takes and this download;
    // then, with beside's own download deleted, the game it became and
    // everything this one takes. Nothing of this one is unpacked before that.
    return now >= toFetch + margin && beside.freeAtStart >= beside.spaceNeeded + toFetch + margin &&
           beside.freeAtStart >= beside.member.unpacked + spaceNeeded + margin;
}

// Finds a game's file and starts its connections. NULL when that came to
// nothing, with the job finished (or paused) and saying why.
//
// beside is the game being installed meanwhile, for one started ahead of its
// turn, and besidePath where that goes. Without the room for both, this one
// goes back to waiting.
static GameDownload *StartDownload(GameJob *job, const char *gamesPath, const GameDownload *beside = NULL,
                                   const char *besidePath = NULL, int besideId = 0)
{
    PcHelperSetThreadBypass(true); // a disc game picks the helper itself, below
    const GameRequest &req = job->request;
    const char *auth = job->auth;

    SetPhase(job, GAME_STEP_FINDING, Tr(STR_STARTING), 0, 0);

    char encodedZip[700];
    if (!UrlEncodeFormValue(req.zipName, encodedZip, sizeof(encodedZip)))
    {
        FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL), Tr(STR_THE_FILE_NAME_IS_TOO), true);
        return NULL;
    }
    std::string url = std::string("https://archive.org/download/") + req.item + "/" + encodedZip;

    // A PC helper on the LAN downloads it for us if there is one (PcHelper.h).
    while (PcHelperStillLooking() && !Cancelled(job))
        Sleep(200);
    char helperBase[64], helperToken[64], helperName[64];
    bool viaHelper = PcHelperUrl(helperBase, sizeof(helperBase), helperToken, sizeof(helperToken), helperName,
                                 sizeof(helperName));
    const std::string archiveUrl = url;
    if (viaHelper)
    {
        url = std::string(helperBase) + "/file/" + req.item + "/" + encodedZip + "?t=" + helperToken;
        dprintf("[game] downloading through the PC helper \"%s\" at %s\n", helperName, helperBase);
    }

    // The datanode, once, so every request after goes straight there.
    char small[4096];
    unsigned long long len = 0;
    int status = Get(url, auth, "Range: bytes=0-1023\r\n", small, sizeof(small) - 1, &len);
    if (viaHelper && (status != 206 || len < 30))
    {
        dprintf("[game] the PC helper answered HTTP %d - downloading from archive.org instead\n", status);
        viaHelper = false;
        url = archiveUrl;
        status = Get(url, auth, "Range: bytes=0-1023\r\n", small, sizeof(small) - 1, &len);
    }
    if (status == 401 || status == 403)
    {
        FinishLocked(job, QUEUE_OUTCOME_KEYS_REJECTED, Tr(STR_KEYS_NOT_ACCEPTED),
                     Tr(STR_ARCHIVE_ORG_REFUSED_THE_KEYS), true);
        return NULL;
    }
    if (status != 206 || len < 30)
    {
        char detail[96];
        char code[16];
        _snprintf(code, sizeof(code), "%d", status);
        code[sizeof(code) - 1] = '\0';
        TrFormat(detail, sizeof(detail), STR_ARCHIVE_ORG_ANSWERED_HTTP, code);
        detail[sizeof(detail) - 1] = '\0';
        FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_REACH_ARCHIVE_ORG), detail, true);
        return NULL;
    }

    SetPhase(job, GAME_STEP_FINDING, Tr(STR_FINDING_THE_FASTEST_SERVER), 0, 0);
    std::string servers[MAX_SERVERS];
    DWORD roundTrips[MAX_SERVERS] = {0};
    int serverCount = 1;
    if (viaHelper)
    {
        // The helper first; it picks archive.org's servers itself. archive.org
        // second, so a PC switched off part way through is struck off like any
        // failing server and the download carries on without it. Its storage
        // server, not /download/: pieces don't follow redirects.
        servers[0] = url;
        std::string backup = archiveUrl;
        char probe[2048];
        unsigned long long probeLen = 0;
        if (Get(backup, auth, "Range: bytes=0-0\r\n", probe, sizeof(probe) - 1, &probeLen) == 206 &&
            _strnicmp(backup.c_str(), "https://", 8) == 0)
        {
            servers[1] = backup;
            serverCount = 2;
            dprintf("[game] archive.org (%s) stands in if the PC stops answering\n", HostOf(backup).c_str());
        }
    }
    else
        serverCount = RankServers(job, url, auth, req.zipSize, servers, roundTrips, MAX_SERVERS);
    url = servers[0];
    if (Cancelled(job))
    {
        FinishLocked(job, QUEUE_OUTCOME_CANCELLED, Tr(STR_STOPPED), Tr(STR_NOTHING_WAS_INSTALLED), false);
        return NULL;
    }

    // A zip's one member, compressed - or a RAR's, stored.
    ZipMember member;
    memset(&member, 0, sizeof(member));
    unsigned long long dataStart = 0;
    unsigned long signatureLen = 0;
    const RarFormat rarFormat = RarDetectFormat((const unsigned char *)small, (unsigned long)len, &signatureLen);
    const bool isRar = (rarFormat != RAR_FORMAT_UNKNOWN);
    bool hasCrc = true;
    bool compressedRar = false;
    bool folderGame = false; // a game's files rather than its disc - see RarUnpackAll
    bool sizeKnown = true;   // member.unpacked isn't a guess
    if (isRar)
    {
        const RarMemberResult rar = ReadRarMember(url, auth, rarFormat, signatureLen, &member, &dataStart, &hasCrc,
                                                  &compressedRar, &folderGame);
        if (rar != RAR_MEMBER_OK)
        {
            FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL),
                         rar == RAR_MEMBER_ENCRYPTED ? Tr(STR_THIS_RAR_HAS_A_PASSWORD)
                         : rar == RAR_MEMBER_SPLIT     ? Tr(STR_THIS_RAR_IS_SPLIT_INTO)
                                                       : Tr(STR_THE_RARS_HEADERS_COULDNT_BE),
                         true);
            return NULL;
        }

        // Every file in the RAR is unpacked as it downloads, as a compressed
        // RAR's image is. What it unpacks to isn't known until its last
        // header, at the end of the download, so the Store's list has it. One
        // it hasn't got is taken as half as big again, which most are under
        // (Crysis: 3.85GB packed, 4.35GB unpacked).
        if (folderGame)
        {
            if (req.zipSize == 0)
            {
                FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL), Tr(STR_THE_RARS_SIZE_ISNT_KNOWN), true);
                return NULL;
            }
            _snprintf(member.name, sizeof(member.name), "%s", "(every file)");
            member.packed = req.zipSize;
            member.unpacked = StoreUnpackedSize(req.item, req.zipName);
            sizeKnown = member.unpacked != 0;
            if (!sizeKnown)
                member.unpacked = req.zipSize + req.zipSize / 2;
        }
    }
    else
    {
        if (!ReadZipDirectory(url, auth, req.zipSize, &member) || member.unpacked == 0)
        {
            FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL), Tr(STR_THE_ZIPS_DIRECTORY_COULDNT_BE), true);
            return NULL;
        }
        if (member.method != 8)
        {
            dprintf("[game] %s: compression method %u isn't deflate\n", req.zipName, (unsigned)member.method);
            FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL), Tr(STR_THE_ZIP_ISNT_COMPRESSED_THE), true);
            return NULL;
        }

        // The member's local header - where its compressed data starts. It's at
        // the zip's start in practice, already in the bytes just fetched.
        unsigned char local[1025];
        if (member.localHeader == 0)
        {
            memcpy(local, small, 1024);
        }
        else
        {
            char range[96];
            _snprintf(range, sizeof(range), "Range: bytes=%I64u-%I64u\r\n", member.localHeader, member.localHeader + 1023);
            range[sizeof(range) - 1] = '\0';
            std::string u = url;
            Get(u, auth, range, (char *)local, sizeof(local) - 1, &len);
        }
        if (LE32(local) != 0x04034B50)
        {
            FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL), Tr(STR_THE_ZIPS_FILE_HEADER_IS), true);
            return NULL;
        }
        dataStart = member.localHeader + 30 + LE16(local + 26) + LE16(local + 28);
    }
    const unsigned long long needed = dataStart + member.packed;
    const bool stored = isRar && !compressedRar;

    dprintf("[game] %s: \"%s\", %I64u packed from %I64u, %I64u unpacked, crc %08lX\n", req.zipName, member.name,
            member.packed, dataStart, member.unpacked, member.crc);

    char root[300], dir[320], note[STAGING_NOTE_MAX], wasHere[STAGING_NOTE_MAX];
    StagingRoot(gamesPath, root, sizeof(root));
    CreateDirectoryA(root, NULL);
    StagingDirFor(root, req, dir, sizeof(dir));
    StagingNoteText(req, dataStart, member.packed, member.crc, note, sizeof(note));

    // What a run before this one left here, if it was downloading this same
    // file. A compressed RAR's unpacking can't be picked up part way through:
    // that starts over, and fetches any pieces that had to go (DownloadingRar).
    ReadStagingNote(dir, wasHere, sizeof(wasHere));
    const bool pickUp = wasHere[0] != '\0' && strcmp(wasHere, note) == 0;
    if (!pickUp)
    {
        if (wasHere[0] != '\0')
            dprintf("[game] what's staged here isn't this download any more - starting over\n");
        DiscardStaging(dir);
    }

    if (!CreateDirectoryA(dir, NULL))
    {
        const DWORD attrs = GetFileAttributesA(dir);
        if (attrs == (DWORD)-1 || !(attrs & FILE_ATTRIBUTE_DIRECTORY))
        {
            FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL), Tr(STR_THE_STAGING_FOLDER_COULDNT_BE), true);
            return NULL;
        }
    }
    if (!WriteStagingNote(dir, note))
        dprintf("[game] couldn't write the note in %s - this download won't be picked up again\n", dir);

    // Part of a package, from a run that ended too abruptly to delete it: it's
    // written again from its start.
    char stalePackage[340];
    _snprintf(stalePackage, sizeof(stalePackage), "%s\\package", dir);
    stalePackage[sizeof(stalePackage) - 1] = '\0';
    RemoveFolder(stalePackage);

    // --- The download --------------------------------------------------------
    std::auto_ptr<GameDownload> game(new GameDownload);
    game->pieces.reset(new ZipPieces(dir, PIECE_SIZE));
    ZipPieces &pieces = *game->pieces;

    const unsigned long pieceCount = (unsigned long)((needed + PIECE_SIZE - 1) / PIECE_SIZE);
    bool *done = (bool *)calloc(pieceCount, sizeof(bool));
    bool *wasStaged = (bool *)calloc(pieceCount, sizeof(bool)); // of those, the ones that were already here
    unsigned long long stagedBytes = 0;
    unsigned long stagedPieces = 0;
    if (done != NULL && wasStaged != NULL && pickUp)
    {
        stagedBytes = ScanStagedPieces(pieces, pieceCount, needed, done, &stagedPieces);
        memcpy(wasStaged, done, pieceCount * sizeof(bool));
        if (stagedPieces > 0)
            dprintf("[game] %lu of %lu pieces are already here (%I64u MB) - carrying on from them\n", stagedPieces,
                    pieceCount, stagedBytes / (1024 * 1024));
    }

    // A run that got the whole zip down and then stopped before it finished
    // installing left its deflate index beside the pieces. With it there is
    // nothing left to fetch and nothing to read back: the install starts at
    // once. A zip's only - a RAR has no index to keep.
    InflatePoint *savedPoints = NULL;
    int savedCount = 0;
    if (!isRar && pickUp && stagedPieces == pieceCount)
        savedPoints = ReadStagingIndex(dir, note, member.unpacked, member.crc, &savedCount);
    const bool haveIndex = (savedPoints != NULL);
    if (haveIndex)
    {
        dprintf("[game] the whole zip is here and indexed (%d restart points) - straight to installing\n", savedCount);
        SetPhase(job, GAME_STEP_INSTALLING, Tr(STR_INSTALLING), 0, 0);
    }
    else
        DiscardStagingIndex(dir); // it goes with this download's pieces or not at all

    // Room for the zip and the game. The game is at most the image's size;
    // checked again, exactly, once the image says how big the game is. A
    // compressed RAR is unpacked to an image first, and its download can be
    // deleted as the unpacking passes it: at worst the whole download and the
    // image, or the image and the game. Pieces already staged are space
    // already spent, so only the rest of the download is asked for.
    unsigned long long spaceNeeded =
        (compressedRar && needed < member.unpacked ? member.unpacked : needed) - stagedBytes + member.unpacked;

    // A folder game's files are the game: moved into place, not copied. And
    // with its download going as it's unpacked (DownloadingRar), what's left
    // of that is never bigger than what's still to come out of it - so there's
    // never more here than the game, and the few pieces not let go of yet.
    if (folderGame)
        spaceNeeded = sizeKnown ? (needed < member.unpacked ? member.unpacked : needed) - stagedBytes + 3 * PIECE_SIZE
                                : needed - stagedBytes + member.unpacked;
    unsigned long long freeSpace = 0;
    const bool freeKnown = DriveFreeSpace(gamesPath, &freeSpace);
    if (beside != NULL && !RoomBeside(*beside, besidePath, gamesPath, needed - stagedBytes, spaceNeeded))
    {
        dprintf("[game] not enough room to download \"%s\" yet - it waits its turn\n", req.name);
        free(done);
        free(wasStaged);
        free(savedPoints);
        if (stagedPieces == 0)
            DiscardStaging(dir);
        EnterCriticalSection(&g_lock);
        job->notBeside = besideId;
        job->snap.phase[0] = '\0';
        // Unless it was stopped or paused just now, which Finish sees to.
        if (job->cancel || job->pause)
            Finish(job, QUEUE_OUTCOME_CANCELLED, Tr(STR_STOPPED), Tr(STR_NOTHING_WAS_INSTALLED), false);
        else
            job->snap.state = QUEUE_WAITING;
        LeaveCriticalSection(&g_lock);
        return NULL;
    }
    if (freeKnown && freeSpace < spaceNeeded + SPACE_MARGIN)
    {
        char needText[64] = "", freeText[64] = "", detail[160];
        FormatBytes(spaceNeeded, needText, sizeof(needText));
        FormatBytes(freeSpace, freeText, sizeof(freeText));
        TrFormat(detail, sizeof(detail), STR_NEEDS_UP_TO_WHILE_INSTALLING, needText, freeText);
        detail[sizeof(detail) - 1] = '\0';
        free(done);
        free(wasStaged);
        free(savedPoints);
        if (stagedPieces == 0)
            DiscardStaging(dir); // nothing of worth in it - don't leave it sitting there
        FinishLocked(job, QUEUE_OUTCOME_NO_SPACE, Tr(STR_NOT_ENOUGH_SPACE), detail, true);
        return NULL;
    }

    // A compressed RAR's image, unpacked.
    char imageDir[340];
    _snprintf(imageDir, sizeof(imageDir), "%s\\image", dir);
    imageDir[sizeof(imageDir) - 1] = '\0';
    RemoveFolder(imageDir); // part of one, as with the package
    game->imagePieces.reset(new ZipPieces(imageDir, PIECE_SIZE));
    if (compressedRar && !CreateDirectoryA(imageDir, NULL))
    {
        free(done);
        free(wasStaged);
        free(savedPoints);
        DiscardStaging(dir);
        FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL), Tr(STR_THE_STAGING_FOLDER_COULDNT_BE), true);
        return NULL;
    }
    Download &d = game->d;
    for (int i = 0; i < serverCount; ++i)
    {
        d.servers[i] = servers[i];
        d.roundTrip[i] = roundTrips[i];
    }
    d.serverCount = serverCount;
    d.serverAt = 0;
    d.strikes = 0;
    d.strikeAt = d.leftServerAt = d.serverAway = 0;
    d.helperServer = viaHelper ? 0 : -1;
    d.fastest = viaHelper && serverCount > 1 ? 1 : 0;
    d.lookSlot = d.lookServer = -1;
    d.lookAt = GetTickCount();
    d.lookWait = 0;
    d.lookFrom = 0;
    d.lookBytes = d.lookMoved = 0;
    d.leftHelperAt = 0;
    d.auth = auth;
    d.pieces = &pieces;
    d.total = needed;
    d.pieceCount = pieceCount;
    d.nextPiece = 0;
    d.active = 0;
    d.opened = 0;
    d.handedCount = 0;
    d.done = done;
    d.doneBytes = stagedBytes;
    d.movedBytes = 0;
    d.rateStart = GetTickCount();
    d.rateFrom = 0;
    d.lastRate = 0;
    d.failed = d.interrupted = false;
    d.failStatus = 0;
    d.cancel = &job->cancel;
    d.pause = &job->pause;
    d.pieceReady = CreateEvent(NULL, FALSE, FALSE, NULL);
    for (int i = 0; i < MAX_CONNECTIONS; ++i)
    {
        d.inFlight[i] = 0;
        d.resumedAt[i] = 0;
        d.threadIds[i] = 0;
        d.piece[i] = 0;
        d.windowStart[i] = 0;
        d.windowFrom[i] = 0;
        d.lastLog[i] = 0;
        d.windowRate[i] = 0;
        d.tooSlow[i] = false;
        d.trickled[i] = false;
        d.moveOver[i] = false;
    }

    if (d.done == NULL || wasStaged == NULL || d.pieceReady == NULL)
    {
        free(d.done);
        free(wasStaged);
        free(savedPoints);
        if (d.pieceReady != NULL)
            CloseHandle(d.pieceReady);
        if (stagedPieces == 0)
            DiscardStaging(dir);
        FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL), Tr(STR_OUT_OF_MEMORY), true);
        return NULL;
    }

    game->viaHelper = viaHelper;
    game->member = member;
    game->dataStart = dataStart;
    game->isRar = isRar;
    game->hasCrc = hasCrc;
    game->compressedRar = compressedRar;
    game->folderGame = folderGame;
    memcpy(game->dir, dir, sizeof(game->dir));
    memcpy(game->imageDir, imageDir, sizeof(game->imageDir));
    memcpy(game->note, note, sizeof(game->note));
    game->wasStaged = wasStaged;
    game->stagedBytes = stagedBytes;
    game->savedPoints = savedPoints;
    game->savedCount = savedCount;
    game->freeAtStart = freeKnown ? freeSpace : 0;
    game->spaceNeeded = spaceNeeded;

    // A compressed RAR's download stays until the game is in, if there's room
    // for it beside what it's unpacked to: a folder game's files, or a disc's
    // image and the package written from it.
    const unsigned long long keepNeeds = needed - stagedBytes + member.unpacked * (folderGame ? 1 : 2);
    game->keepRar = compressedRar && freeKnown && freeSpace >= keepNeeds + SPACE_MARGIN;
    if (game->keepRar && game->spaceNeeded < keepNeeds)
        game->spaceNeeded = keepNeeds; // for RoomBeside
    // Short of that, a disc's RAR still stays if its image turns out not to be
    // needed before it's this big.
    game->imageRoom = folderGame ? 0 : game->spaceNeeded - (needed - stagedBytes + member.unpacked);

    d.fromArchive = !viaHelper && !haveIndex;
    if (d.fromArchive)
        ArchiveTransferBegin(); // an Arcade game downloading too has half the line
    d.startedAt = d.endedAt = GetTickCount();
    d.running = 1; // this thread, until they've all been started
    EnterCriticalSection(&g_lock);
    g_download = &d;
    job->download = &d;
    LeaveCriticalSection(&g_lock);

    for (int i = 0; !haveIndex && i < MAX_CONNECTIONS; ++i)
    {
        game->args[i].d = &d;
        game->args[i].slot = i;
        const HANDLE thread = CreateThread(NULL, 256 * 1024, ConnectionEntry, &game->args[i], CREATE_SUSPENDED,
                                           &d.threadIds[i]);
        if (thread == NULL)
            break;
#ifdef _XBOX
        // TLS decryption is most of a connection's work, so each gets a core
        // of its own: hardware thread 1 (core 0, beside the UI; the disc
        // worker there mostly waits) and 4 (core 2, beside the cover worker).
        // Core 1 is the installer's, inflating the pieces as they arrive.
        // Past two they share those two: at a megabyte or so a second each,
        // decryption is a small part of a hardware thread.
        XSetThreadProcessor(thread, (i % 2 == 0) ? 1 : 4);
#endif
        game->threads[game->started++] = thread;
        InterlockedIncrement(&d.running);
        ResumeThread(thread);
        if (i + 1 < MAX_CONNECTIONS)
            Sleep(CONNECTION_STAGGER_MS);
    }
    if (game->started == 0 && !haveIndex)
        d.failed = true;
    ConnectionDone(&d); // this thread's own count
    return game.release();
}

// Unpacks a download as it comes in, and installs it. Whatever comes of it, the
// job is finished (or paused) at the end, and the download's own memory freed;
// game itself is the caller's.
static void InstallDownload(GameJob *job, const char *gamesPath, GameDownload *game)
{
    PcHelperSetThreadBypass(true);
    const GameRequest &req = job->request;
    Download &d = game->d;
    ZipPieces &pieces = *game->pieces, &imagePieces = *game->imagePieces;
    const ZipMember &member = game->member;
    const unsigned long long dataStart = game->dataStart, needed = d.total;
    const bool isRar = game->isRar, hasCrc = game->hasCrc, compressedRar = game->compressedRar,
               folderGame = game->folderGame, stored = isRar && !compressedRar, viaHelper = game->viaHelper;
    const char *dir = game->dir, *imageDir = game->imageDir, *note = game->note;
    bool *wasStaged = game->wasStaged;
    InflatePoint *savedPoints = game->savedPoints;
    const int savedCount = game->savedCount;
    const bool haveIndex = (savedPoints != NULL);
    const bool keepRar = game->keepRar;
    unsigned long long freeSpace = 0;

    // Stopped or paused already, perhaps before its turn (DownloadAhead):
    // straight to putting it away.
    EnterCriticalSection(&g_lock);
    const bool over = Stopping(&d);
    LeaveCriticalSection(&g_lock);

    // A zip's image is indexed for reading back out of its deflate stream;
    // a stored RAR's needs only its CRC, and a compressed one's is checked as
    // it's unpacked.
    // Either way it goes to the package on the way, unless the game is known
    // not to be one: by its title ID, if the Store had it, or the setting.
    StreamedPackage package(job);
    if (!over && !haveIndex && !folderGame && !g_installAsFolder && !IsCompilationDisc(req.titleId) &&
        MergedDiscGameFor(req.titleId) == NULL)
        package.Begin(dir, member.unpacked, d.doneBytes >= needed);
    InflateIndexer *indexer = (over || isRar || haveIndex) ? NULL : new InflateIndexer(member.unpacked, package.writer.get());
    unsigned long crc = crc32(0L, Z_NULL, 0);
    unsigned char *chunk = (unsigned char *)VirtualAlloc(NULL, READ_CHUNK, MEM_COMMIT, PAGE_READWRITE);

    const DWORD unpackStart = GetTickCount();
    const bool outOfMemory = (indexer != NULL && !indexer->Ok()) || chunk == NULL;
    bool indexOk = !over && !outOfMemory && (haveIndex || game->started > 0);
    RarUnpackResult unpacked = RAR_UNPACK_OK;
    GodImageInfo info;
    GodResult packaged = GOD_CANCELLED;

    if (folderGame && indexOk)
    {
        DownloadingRar rar(&d, &pieces, job, keepRar, member.unpacked);
        unpacked = RarUnpackAll(&rar, imageDir, dprintf);
        rar.Report(true);
        indexOk = !rar.Failed();
        DWORD unpackSeconds = (GetTickCount() - unpackStart) / 1000;
        dprintf("[game] unpacking every file %s after %lu:%02lu (result %d)\n",
                unpacked == RAR_UNPACK_OK ? "finished" : "stopped", (unsigned long)(unpackSeconds / 60),
                (unsigned long)(unpackSeconds % 60), (int)unpacked);
    }
    else if (compressedRar && indexOk)
    {
        bool noImage = false;
        for (int pass = 0; pass < 2; ++pass)
        {
            DownloadingRar rar(&d, &pieces, job, true);
            ImagePieceWriter writer(&imagePieces, &package, &rar, game->imageRoom);
            unpacked = RarUnpackFrom(&rar, member.name, &writer, NULL, dprintf);
            if (!writer.Close() && unpacked == RAR_UNPACK_OK)
                unpacked = RAR_UNPACK_WRITE_FAILED;
            rar.Report(true);
            indexOk = !rar.Failed();
            noImage = writer.Dropped();
            if (!noImage || !indexOk || unpacked != RAR_UNPACK_OK)
                break;

            packaged = CompletePackage(package, &info);
            if (packaged == GOD_OK)
                break;
            // With no image to install it from the other way. All of the
            // download is still here, so it's unpacked again, for one.
        }
        DWORD unpackSeconds = (GetTickCount() - unpackStart) / 1000;
        dprintf("[game] unpacking %s after %lu:%02lu (result %d)\n", unpacked == RAR_UNPACK_OK ? "finished" : "stopped",
                (unsigned long)(unpackSeconds / 60), (unsigned long)(unpackSeconds % 60), (int)unpacked);
    }

    unsigned long long behindAt = 0; // how far the unpacking was when the download finished
    for (unsigned long index = 0; !compressedRar && !haveIndex && indexOk && index < d.pieceCount; ++index)
    {
        // Wait for this piece, reporting progress meanwhile.
        for (;;)
        {
            EnterCriticalSection(&g_lock);
            const bool ready = d.done[index];
            LeaveCriticalSection(&g_lock);
            const bool stop = !ReportPieces(job, d, (unsigned long long)index * PIECE_SIZE, wasStaged[index],
                                            viaHelper, &behindAt);
            if (ready || stop)
            {
                indexOk = ready && !stop;
                break;
            }
            WaitForSingleObject(d.pieceReady, 500);
        }
        if (!indexOk)
            break;

        // Feed it to the indexer - only the member's compressed bytes.
        unsigned long long from = (unsigned long long)index * PIECE_SIZE;
        unsigned long long to = from + PIECE_SIZE;
        if (to > needed)
            to = needed;
        if (from < dataStart)
            from = dataStart;

        while (from < to)
        {
            // Up to a multiple of READ_CHUNK, as ZipPieces is quickest at it.
            unsigned long take = (unsigned long)(READ_CHUNK - from % READ_CHUNK);
            if (take > to - from)
                take = (unsigned long)(to - from);
            bool read;
            {
                DriveTurn turn;
                read = pieces.Read(from, chunk, take);
            }
            if (!read || (indexer != NULL && !indexer->Feed(chunk, take)))
            {
                dprintf("[game] indexing failed at %I64u\n", from);
                indexOk = false;
                break;
            }
            if (indexer == NULL)
            {
                crc = crc32(crc, chunk, take);
                if (package.writer.get() != NULL)
                    package.writer->Feed(chunk, take);
            }
            from += take;

            // A piece is tens of megabytes, and takes long enough that the bar
            // would step rather than move, and that a pause or a stop
            // shouldn't have to wait it out.
            if (!ReportPieces(job, d, from, wasStaged[index], viaHelper, &behindAt))
            {
                indexOk = false;
                break;
            }
        }
    }

    // Stop the connections if anything went wrong, and wait for them.
    if (!indexOk || unpacked != RAR_UNPACK_OK)
    {
        EnterCriticalSection(&g_lock);
        if (!d.failed)
            d.failed = true;
        LeaveCriticalSection(&g_lock);
    }
    if (game->started > 0)
        WaitForMultipleObjects(game->started, game->threads, TRUE, INFINITE);
    for (int i = 0; i < game->started; ++i)
        CloseHandle(game->threads[i]);
    EnterCriticalSection(&g_lock);
    if (g_download == &d) // not the next game's
        g_download = NULL;
    job->download = NULL; // SnapFor may be reading it
    job->live = false;
    LeaveCriticalSection(&g_lock);
    CloseHandle(d.pieceReady);
    free(d.done);
    free(wasStaged);
    if (chunk != NULL)
        VirtualFree(chunk, 0, MEM_RELEASE);

    const DWORD downloadSeconds = (d.endedAt - d.startedAt) / 1000, allSeconds = (GetTickCount() - d.startedAt) / 1000;
    dprintf("[game] downloaded %I64u MB in %lu:%02lu (%I64u MB of pieces finished) over %d connections, unpacked by "
            "%lu:%02lu\n",
            d.movedBytes / (1024 * 1024), (unsigned long)(downloadSeconds / 60), (unsigned long)(downloadSeconds % 60),
            d.doneBytes / (1024 * 1024), d.opened, (unsigned long)(allSeconds / 60), (unsigned long)(allSeconds % 60));

    const bool imageOk = indexOk && (haveIndex ? true
                                     : compressedRar ? unpacked == RAR_UNPACK_OK
                                     : stored      ? (!hasCrc || crc == member.crc)
                                                   : (indexer->Finished() && indexer->Out() == member.unpacked &&
                                                      indexer->Crc() == member.crc));
    if (!imageOk)
    {
        bool cancelled = Cancelled(job);
        int failStatus = d.failStatus;
        free(savedPoints);
        if (indexOk && !cancelled && stored)
            dprintf("[game] the image didn't check out: crc %08lX (want %08lX)\n", crc, member.crc);
        else if (indexOk && !cancelled && !compressedRar)
            dprintf("[game] the image didn't check out: finished %d, %I64u of %I64u bytes, crc %08lX (want %08lX)\n",
                    indexer->Finished() ? 1 : 0, indexer->Out(), member.unpacked, indexer->Crc(), member.crc);
        delete indexer;
        package.End();

        // The app closing keeps what's downloaded, and so does a pause - the
        // whole point of one. The user stopping it doesn't. A download that
        // simply failed - archive.org stopping, the keys refused - keeps it
        // too, as it was good as far as it got; one that arrived whole and
        // then failed its checksum does not, as its bytes are the problem.
        // Of a compressed RAR on a full drive, it's the pieces not unpacked yet
        // that are kept (DownloadingRar).
        if (compressedRar)
            RemoveFolder(imageDir);
        EndStaging(dir, cancelled ? (ClosingDown() || Paused(job)) : !indexOk);

        if (!cancelled && d.interrupted)
        {
            dprintf("[game] resumed while it was still pausing - back in line\n");
            EnterCriticalSection(&g_lock);
            job->snap.state = QUEUE_WAITING;
            job->snap.phase[0] = '\0';
            LeaveCriticalSection(&g_lock);
        }
        else if (cancelled)
            FinishLocked(job, QUEUE_OUTCOME_CANCELLED, Tr(STR_STOPPED), Tr(STR_NOTHING_WAS_INSTALLED), false);
        else if (outOfMemory)
            FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL), Tr(STR_OUT_OF_MEMORY), true);
        else if (failStatus == 401 || failStatus == 403)
            FinishLocked(job, QUEUE_OUTCOME_KEYS_REJECTED, Tr(STR_KEYS_NOT_ACCEPTED),
                         Tr(STR_ARCHIVE_ORG_REFUSED_THE_KEYS), true);
        else if (indexOk && unpacked == RAR_UNPACK_UNSUPPORTED)
            FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL),
                         Tr(STR_THIS_RAR_IS_PACKED_IN), true);
        else if (indexOk && unpacked == RAR_UNPACK_WRITE_FAILED)
            FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL),
                         Tr(STR_THE_UNPACKED_GAME_COULDNT_BE), true);
        else if (indexOk)
            FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_DOWNLOAD_WAS_DAMAGED),
                         Tr(STR_THE_GAMES_DATA_DIDNT_MATCH), true);
        else
            FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_DOWNLOAD_FAILED),
                         Tr(STR_ARCHIVE_ORG_STOPPED_ANSWERING_TRY), true);
        return;
    }

    if (folderGame)
    {
        FinishFolderGame(job, gamesPath, dir, imageDir, 0, 0);
        return;
    }

    int pointCount = savedCount;
    InflatePoint *points = haveIndex ? savedPoints : (indexer != NULL) ? indexer->TakePoints(&pointCount) : NULL;
    delete indexer;

    // Keep them beside the pieces, so a stop between here and the end of the
    // install doesn't mean reading the whole download back again.
    if (!haveIndex && points != NULL && !WriteStagingIndex(dir, note, member.unpacked, member.crc, points, pointCount))
        dprintf("[game] the index couldn't be kept - picking this up again will have to read it all back\n");
    dprintf("[game] image checks out: %I64u bytes, crc %08lX%s, %d restart points\n", member.unpacked, member.crc,
            isRar && !hasCrc ? " (the RAR has none to check)" : "", pointCount);

    // --- Install --------------------------------------------------------------
    InflateSource inflated(&pieces, dataStart, member.packed, member.unpacked, points, pointCount);
    StoredSource storedImage(&pieces, dataStart, member.unpacked);
    StoredSource unpackedImage(&imagePieces, 0, member.unpacked);
    GodSource *image = compressedRar ? (GodSource *)&unpackedImage
                       : stored      ? (GodSource *)&storedImage
                                     : (GodSource *)&inflated;

    // Most often the package is all written by now. Anything else - a disc
    // that isn't installed as one, a write that failed - starts from the
    // image, as it always did.
    GodResult result = packaged;
    if (result != GOD_OK && package.writer.get() != NULL)
        result = CompletePackage(package, &info);
    const bool streamed = (result == GOD_OK);
    if (!streamed)
    {
        // Reading the disc's file table can take a while, from deep in a zip:
        // no speed to show for it.
        if (!haveIndex)
            SetPhase(job, GAME_STEP_DOWNLOADING, Tr(STR_CHECKING_WHATS_ALREADY_DOWNLOADED), needed, needed);
        result = GodInspect(image, &info);
    }
    if (result != GOD_OK)
    {
        // Downloaded whole and checked, but it isn't a disc image this can
        // read - fetching it again would only arrive at the same place.
        free(points);
        EndStaging(dir, false);
        FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL), GodResultText(result), true);
        return;
    }

    dprintf("[game] %s image: title %08lX, media %08lX, %I64u bytes to install\n", info.imageType,
            info.title.titleId, info.title.mediaId, info.outputSize);
    EnterCriticalSection(&g_lock);
    job->snap.titleId = info.title.titleId;
    LeaveCriticalSection(&g_lock);

    // A folder game, by choice or because it's a compilation disc - never an
    // Original Xbox disc, which only runs as a package.
    const bool compilation = IsCompilationDisc(info.title.titleId);
    // A content disc - an install or DLC disc - installs its packages, not
    // itself: its default.xex only copies them, and as a Games on Demand
    // package it was a tile that did nothing useful.
    const MergedDiscGame *merged = MergedDiscGameFor(info.title.titleId);
    const bool contentDisc = !compilation && merged == NULL && GodIsContentDisc(info);
    // (Not with its package written already: the setting was changed since.)
    const bool asFolder = !contentDisc && !streamed && (merged != NULL || InstallDiscAsFolderGame(info.title));
    // A play disc's package, and the add-ons it carries for its own game
    // beside it (InstallOwnAddOns): room for both, counted as all of its
    // content folder.
    const unsigned long long installSize = contentDisc ? info.contentBytes
                                           : asFolder  ? info.usedSize
                                           : streamed  ? info.contentBytes // the package is here already
                                                       : info.outputSize + info.contentBytes;
    dprintf("[game] files %I64u bytes, %I64u of them under content\n", info.fileBytes, info.contentBytes);
    if (contentDisc)
        dprintf("[game] a content disc - installing its packages\n");
    if (asFolder)
        dprintf("[game] installing as a folder game%s\n", compilation ? " - a compilation disc" : "");

    if (DriveFreeSpace(gamesPath, &freeSpace) && freeSpace < installSize + SPACE_MARGIN)
    {
        char needText[64] = "", freeText[64] = "", detail[160];
        FormatBytes(installSize, needText, sizeof(needText));
        FormatBytes(freeSpace, freeText, sizeof(freeText));
        TrFormat(detail, sizeof(detail), STR_NEEDS_AND_FREE, needText, freeText);
        detail[sizeof(detail) - 1] = '\0';
        // The download is here and checks out - it's the game it makes that
        // won't fit. Kept, so freeing space and choosing it again installs
        // from what's already down rather than fetching it all over again.
        free(points);
        package.End();
        EndStaging(dir, !compressedRar);
        FinishLocked(job, QUEUE_OUTCOME_NO_SPACE, Tr(STR_NOT_ENOUGH_SPACE), detail, true);
        return;
    }

    if (contentDisc)
    {
        InstallContentDisc(job, image, info, gamesPath, dir, !compressedRar);
        free(points);
        return;
    }
    if (merged != NULL)
    {
        dprintf("[game] %s: install and play discs merge into one folder game\n", req.name);
        InstallMergedDisc(job, image, info, gamesPath, dir, !compressedRar, *merged);
        free(points);
        return;
    }
    if (asFolder)
    {
        InstallDiscAsFolder(job, image, info, gamesPath, dir, !compressedRar);
        free(points);
        return;
    }

    ConvertProgress progress;
    progress.job = job;
    progress.started = GetTickCount();
    // Known before a byte is written: the add-ons that follow it (see
    // InstallOwnAddOns) are on the same bar, so it runs to 100% once.
    progress.total = info.usedSize + (MayHaveOwnAddOns(info) ? info.contentBytes : 0);
    if (!streamed)
        SetPhase(job, GAME_STEP_INSTALLING, Tr(STR_INSTALLING), 0, progress.total);

    // The game's icon for the package, so the dashboard and Aurora show it.
    // Without one the install goes ahead, with the dashboard's placeholder.
    static unsigned char icon[GOD_ICON_MAX];
    unsigned long iconSize = 0;
    if (!FetchTitleIcon(info.title.titleId, icon, sizeof(icon), &iconSize))
        iconSize = 0;

    WriteInstallMarker(gamesPath, info, req.name);

    char packagePath[600] = "";
    GodTimings timings;
    memset(&timings, 0, sizeof(timings));
    if (streamed)
    {
        result = Cancelled(job) ? GOD_CANCELLED
                                : package.writer->Install(gamesPath, req.name, iconSize > 0 ? icon : NULL, iconSize,
                                                          packagePath, sizeof(packagePath));
    }
    else
    {
        // Decompressing runs on the read-ahead's thread while this one
        // hashes and writes. Scoped so it has finished before the image goes.
        ReadAheadSource ahead(image, 1024 * 1024, 16);
        result = GodConvert(&ahead, info, gamesPath, req.name, iconSize > 0 ? icon : NULL, iconSize,
                            ConvertProgressFn, &progress, packagePath, sizeof(packagePath), &timings);
    }
    ClearInstallMarker();

    DWORD seconds = (GetTickCount() - progress.started) / 1000;
    dprintf("[game] install %s after %lu:%02lu (%lu restarts): %s\n", GodResultText(result),
            (unsigned long)(seconds / 60), (unsigned long)(seconds % 60), inflated.Restarts(), packagePath);
    if (seconds > 0 && !streamed)
        dprintf("[game] %I64u MB at %.2f MB/s - waiting for data %.0fs, hashing %.0fs, writing %.0fs\n",
                info.usedSize / (1024 * 1024), (double)info.usedSize / (1024.0 * 1024.0) / (double)seconds,
                timings.readMs / 1000.0, timings.hashMs / 1000.0, timings.writeMs / 1000.0);

    // Some games install add-ons from their own disc: Need for Speed: Rivals'
    // 1.6 GB of HD content (#158). Played as Games on Demand there's no disc
    // to install them from, and the game hangs asking, so they go in now.
    if (result == GOD_OK)
        InstallOwnAddOns(job, image, info, gamesPath, dir);

    // Installed, so there's nothing left to carry on to. A convert stopped by
    // the app closing, or by a drive that wouldn't take the writes, keeps the
    // download instead: it is whole and checked, and getting it again is the
    // long part.
    free(points);
    package.End();
    EndStaging(dir, !compressedRar && (result == GOD_WRITE_FAILED ||
                                       (result == GOD_CANCELLED && (ClosingDown() || Paused(job)))));

    if (result == GOD_OK)
    {
        // Noted before it's reported, so the Store never sees it finished
        // but not installed.
        RecordInstalledZip(req.zipName, info.title.titleId, info.title.mediaId, NULL, false,
                           req.installTo[0] != '\0' ? gamesPath : NULL);
        if (req.replaces[0] != '\0')
            RemoveReplacedVersion(req, packagePath);
        FinishLocked(job, QUEUE_OUTCOME_INSTALLED, Tr(STR_INSTALLED),
                     Tr(STR_PLAY_IT_FROM_THE_DASHBOARD), true);
    }
    else if (result == GOD_CANCELLED)
        FinishLocked(job, QUEUE_OUTCOME_CANCELLED, Tr(STR_STOPPED), Tr(STR_NOTHING_WAS_INSTALLED), false);
    else if (result == GOD_WRITE_FAILED)
        FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_WRITE_THE_GAME),
                     Tr(STR_CHECK_THE_DRIVE_THE_GAMES), true);
    else
        FinishLocked(job, QUEUE_OUTCOME_FAILED, Tr(STR_COULDNT_INSTALL), GodResultText(result), true);
}

// ---------------------------------------------------------------------------
// The worker
// ---------------------------------------------------------------------------

// The game being installed. The rest are the one after it, while that
// downloads ahead of its turn (DownloadAhead): g_aheadGame is NULL while it's
// being started, or put away after a stop. All under the lock.
static GameDownload *g_current = NULL;
static int g_currentId = 0;
static char g_currentPath[512];
static GameJob *g_aheadJob = NULL;
static GameDownload *g_aheadGame = NULL;

// Something changed that either thread may be waiting for.
static void WakeWorkers()
{
    SetEvent(g_wake);
    SetEvent(g_aheadWake);
}

// Frees a download, once its job is over. The piece it had open wouldn't have
// gone with the rest of the staging folder; with that discarded, it can now.
static void PutAway(GameDownload *game)
{
    char dir[320], note[STAGING_NOTE_MAX];
    memcpy(dir, game->dir, sizeof(dir));
    delete game;
    ReadStagingNote(dir, note, sizeof(note));
    if (note[0] == '\0')
        RemoveFolder(dir);
}

static DWORD WINAPI InstallerEntry(LPVOID)
{
    for (;;)
    {
        GameJob *job = NULL;
        GameDownload *game = NULL;
        bool settling = false;
        bool addOnFirst = false; // a game to do, but not its turn (TakeLine)
        char gamesPath[512];

        EnterCriticalSection(&g_lock);
        if (g_shutdown)
        {
            LeaveCriticalSection(&g_lock);
            break;
        }
        if (g_aheadJob != NULL)
        {
            // Downloading already: it carries on, and is installed from here.
            settling = (g_aheadGame == NULL);
            if (!settling)
            {
                job = g_aheadJob;
                game = g_aheadGame;
                g_aheadJob = NULL;
                g_aheadGame = NULL;
            }
        }
        for (int slot; !settling && job == NULL && (slot = NextJob(QUEUE_WAITING, 0, false)) >= 0;)
        {
            job = &g_jobs[slot];
            if (!job->cancel && !TakeLine(LANE_GAMES))
            {
                addOnFirst = true;
                job = NULL;
                break;
            }
            if (!job->cancel)
            {
                job->snap.state = QUEUE_ACTIVE;
                MeterReset(job->meter);
                break;
            }
            Finish(job, QUEUE_OUTCOME_CANCELLED, Tr(STR_STOPPED), Tr(STR_NOTHING_WAS_INSTALLED), false);
            job = NULL;
        }
        // Its own folder, when one was picked for it.
        CopyGamesPath(job, gamesPath, sizeof(gamesPath));
        LeaveCriticalSection(&g_lock);

        if (settling)
        {
            Sleep(100);
            continue;
        }
        if (job == NULL)
        {
            WaitForSingleObject(g_wake, addOnFirst ? LINE_ASK_AGAIN_MS : INFINITE);
            continue;
        }

        dprintf("[game] installing \"%s\" from %s/%s\n", job->request.name, job->request.item, job->request.zipName);
        if (game != NULL)
        {
            // Its room is counted from now, as the game before it has used
            // what it was going to: what's free, and what it holds already.
            unsigned long long freeNow = 0;
            EnterCriticalSection(&g_lock);
            const unsigned long long here = game->d.doneBytes;
            LeaveCriticalSection(&g_lock);
            game->freeAtStart = DriveFreeSpace(gamesPath, &freeNow) ? freeNow + here - game->stagedBytes : 0;
            dprintf("[game] it started downloading ahead of its turn: %I64u of %I64u MB are here\n",
                    here / (1024 * 1024), game->d.total / (1024 * 1024));
        }
        else
            game = StartDownload(job, gamesPath);
        if (game == NULL)
        {
            LeaveLine(LANE_GAMES);
            continue; // and the job says why
        }

        EnterCriticalSection(&g_lock);
        g_current = game;
        g_currentId = job->snap.id;
        memcpy(g_currentPath, gamesPath, sizeof(g_currentPath));
        LeaveCriticalSection(&g_lock);
        SetEvent(g_aheadWake); // it may all be here already

        InstallDownload(job, gamesPath, game);

        EnterCriticalSection(&g_lock);
        g_current = NULL;
        LeaveCriticalSection(&g_lock);
        PutAway(game);
    }
    return 0;
}

// ---------------------------------------------------------------------------
// The next game's download, ahead of its turn
// ---------------------------------------------------------------------------
//
// One download nearly fills the console's network port, so two at once would
// only share it. But a game goes on unpacking and installing after its last
// byte is in - a minute or two for most -
// and the network sat idle for all of it. So once the game being installed has
// all of its bytes, this thread starts the next one's download. When the
// installer gets to that game it takes the download over as it is, with its
// connections running.
//
// One game ahead and no more, the next in line, and only if the drive has
// room for both (RoomBeside).

// How far one has got, for its row on the Queue.
static void ReportAhead(GameJob *job, GameDownload &game)
{
    EnterCriticalSection(&g_lock);
    const Download &d = game.d;
    const unsigned long long bytes = BytesHere(d, d.total);
    const bool allHere = d.doneBytes >= d.total;
    job->viaPc = !allHere && game.viaHelper && d.serverAt == 0;

    if (allHere)
        SetPhase(job, GAME_STEP_DOWNLOADING, Tr(STR_DOWNLOADED_WAITING_TO_INSTALL), bytes, d.total);
    else
        SetPhase(job, GAME_STEP_DOWNLOADING, job->viaPc ? Tr(STR_DOWNLOADING_THROUGH_YOUR_PC) : Tr(STR_LIB_DOWNLOADING),
                 bytes, d.total, METER_NETWORK, d.movedBytes, d.total - bytes);
    job->snap.downloadedAhead = allHere;
    LeaveCriticalSection(&g_lock);
}

// The next in line, if its download can start now. Under the lock.
static GameJob *NextAhead()
{
    if (g_aheadJob != NULL || g_current == NULL || g_current->d.running > 0 || g_current->d.failed)
        return NULL;
    const int slot = NextJob(QUEUE_WAITING, 0, false);
    if (slot < 0 || g_jobs[slot].cancel || g_jobs[slot].notBeside == g_currentId)
        return NULL;
    return &g_jobs[slot];
}

// What was left in the Queue last time was queued again before the PC helper
// had been heard, so it was never asked to fetch any of it (EnqueueGame). Now
// that it has, in the Queue's order: the helper goes by who asked first.
static void AskPcForQueue()
{
    while (PcHelperStillLooking() && !ClosingDown())
        Sleep(200);
    for (int after = 0; PcHelperUrl(NULL, 0, NULL, 0, NULL, 0) && !ClosingDown();)
    {
        GameJob ask;
        ask.used = false;
        EnterCriticalSection(&g_lock);
        for (int i = 0; i < MAX_GAME_JOBS; ++i)
        {
            const GameJob &j = g_jobs[i];
            if (j.used && (j.snap.state == QUEUE_WAITING || j.snap.state == QUEUE_ACTIVE) && j.snap.id > after &&
                (!ask.used || j.snap.id < ask.snap.id))
                ask = j;
        }
        LeaveCriticalSection(&g_lock);
        if (!ask.used)
            break;
        after = ask.snap.id;
        PcHelperPrefetch(ask.request.item, ask.request.zipName, ask.auth);
        Sleep(1500); // each asks on a thread of its own
    }
}

static DWORD WINAPI DownloadAhead(LPVOID)
{
    AskPcForQueue();
    for (;;)
    {
        GameJob *job = NULL;
        GameDownload beside; // only its room
        char gamesPath[512], besidePath[512];
        int besideId = 0;
        float fraction = -1.0f;
        bool addOnFirst = false; // as in InstallerEntry

        EnterCriticalSection(&g_lock);
        if (g_shutdown)
        {
            LeaveCriticalSection(&g_lock);
            break;
        }
        job = NextAhead();
        if (job != NULL && !TakeLine(LANE_GAMES))
        {
            addOnFirst = true;
            job = NULL;
        }
        if (job != NULL)
        {
            beside.freeAtStart = g_current->freeAtStart;
            beside.spaceNeeded = g_current->spaceNeeded;
            beside.member.unpacked = g_current->member.unpacked;
            besideId = g_currentId;
            memcpy(besidePath, g_currentPath, sizeof(besidePath));
            CopyGamesPath(job, gamesPath, sizeof(gamesPath));

            // The game is at least as big as its zip, which may be here
            // already. If that much doesn't fit there's no need to ask
            // archive.org about it.
            if (!RoomBeside(beside, besidePath, gamesPath, 0, job->request.zipSize))
            {
                job->notBeside = besideId;
                dprintf("[game] not enough room to download \"%s\" yet - it waits its turn\n", job->request.name);
                job = NULL;
                LeaveLine(LANE_GAMES);
            }
            else
            {
                fraction = job->snap.fraction;
                job->snap.state = QUEUE_ACTIVE;
                job->snap.installsAsItComes = job->streaming = false; // from a run before
                MeterReset(job->meter);
                g_aheadJob = job;
                g_aheadGame = NULL;
            }
        }
        LeaveCriticalSection(&g_lock);

        if (job == NULL)
        {
            WaitForSingleObject(g_aheadWake, addOnFirst ? LINE_ASK_AGAIN_MS : INFINITE);
            continue;
        }

        dprintf("[game] downloading \"%s\" while the one before it installs\n", job->request.name);
        GameDownload *game = StartDownload(job, gamesPath, &beside, besidePath, besideId);

        EnterCriticalSection(&g_lock);
        g_aheadGame = game;
        if (game == NULL)
        {
            g_aheadJob = NULL;
            if (job->snap.state == QUEUE_WAITING)
                job->snap.fraction = fraction; // no room after all: as it was
        }
        LeaveCriticalSection(&g_lock);
        if (game == NULL)
        {
            LeaveLine(LANE_GAMES);
            SetEvent(g_wake); // the installer may be waiting to hear
            continue;
        }

        // Until the installer takes it, or it stops.
        bool stopped = false;
        for (;;)
        {
            EnterCriticalSection(&g_lock);
            const bool taken = (g_aheadGame != game);
            stopped = !taken && Stopping(&game->d);
            if (stopped)
                g_aheadGame = NULL; // it's this thread's to put away
            else if (!taken)
                ReportAhead(job, *game);
            LeaveCriticalSection(&g_lock);
            if (taken || stopped)
                break;
            Sleep(200);
        }
        if (!stopped)
            continue;

        // Paused, stopped or failed. InstallDownload goes no further than
        // seeing that, and ends the job as it would any other.
        InstallDownload(job, gamesPath, game);
        PutAway(game);
        EnterCriticalSection(&g_lock);
        g_aheadJob = NULL;
        LeaveCriticalSection(&g_lock);
        SetEvent(g_wake);
    }
    return 0;
}

bool StartGameInstaller(const char *gamesPath)
{
    if (g_running)
        return true;

    InitializeCriticalSection(&g_lock);
    SetGameInstallerGamesPath(gamesPath); // reads what's installed, too

    // A session that ended mid-download leaves its pieces behind, and they
    // stay: choosing that game again carries on from them instead of fetching
    // 7-9 GB a second time. Only what no download could ever pick up again is
    // cleared out here - see SweepStaging.
    char root[300];
    StagingRoot(gamesPath, root, sizeof(root));
    SweepStaging(root);

    g_wake = CreateEvent(NULL, FALSE, FALSE, NULL);
    g_aheadWake = CreateEvent(NULL, FALSE, FALSE, NULL);
    if (g_wake == NULL || g_aheadWake == NULL)
        return false;

    g_thread = CreateThread(NULL, 256 * 1024, InstallerEntry, NULL, CREATE_SUSPENDED, NULL);
    if (g_thread == NULL)
    {
        CloseHandle(g_wake);
        g_wake = NULL;
        return false;
    }
#ifdef _XBOX
    // Hashing and writing the game; the decompressing is on the read-ahead's
    // thread 2. Core 1's second thread, beside the search worker.
    XSetThreadProcessor(g_thread, 3);
#endif
    g_running = true;
    ResumeThread(g_thread);

    // Without it, games download when their turn comes.
    g_aheadThread = CreateThread(NULL, 256 * 1024, DownloadAhead, NULL, CREATE_SUSPENDED, NULL);
    if (g_aheadThread != NULL)
    {
#ifdef _XBOX
        // Not the installer's: that's busy unpacking all the while. Beside
        // the connections, which wait for this one to start them.
        XSetThreadProcessor(g_aheadThread, 1);
#endif
        ResumeThread(g_aheadThread);
    }
    dprintf("[game] game installer started\n");
    return true;
}

bool StopGameInstaller(DWORD timeoutMs)
{
    if (!g_running)
        return true;

    EnterCriticalSection(&g_lock);
    g_shutdown = true;
    for (int i = 0; i < MAX_GAME_JOBS; ++i)
        g_jobs[i].cancel = true;
    LeaveCriticalSection(&g_lock);
    WakeWorkers();

    const DWORD began = GetTickCount();
    bool stopped = (WaitForSingleObject(g_thread, timeoutMs) == WAIT_OBJECT_0);
    if (stopped && g_aheadThread != NULL)
    {
        const DWORD gone = GetTickCount() - began;
        stopped = (WaitForSingleObject(g_aheadThread, gone < timeoutMs ? timeoutMs - gone : 0) == WAIT_OBJECT_0);
    }
    if (!stopped)
    {
        dprintf("[game] still running after %lums - leaving anyway\n", timeoutMs);
        return false;
    }
    CloseHandle(g_thread);
    g_thread = NULL;
    if (g_aheadThread != NULL)
        CloseHandle(g_aheadThread);
    g_aheadThread = NULL;
    g_running = false;
    return true;
}

void SetGameInstallerGamesPath(const char *gamesPath)
{
    if (g_running)
        EnterCriticalSection(&g_lock);
    strncpy(g_gamesPath, gamesPath != NULL ? gamesPath : "", sizeof(g_gamesPath) - 1);
    g_gamesPath[sizeof(g_gamesPath) - 1] = '\0';
    LoadInstalledZips(g_gamesPath); // against the folder they'd be in now
    if (g_running)
        LeaveCriticalSection(&g_lock);
}

// paused is for an install coming back from a previous run that was set aside
// then: everything else is queued ready to run.
static GameEnqueueResult EnqueueGame(const GameRequest &request, const char *authHeader, bool paused);

// After a restored install is queued: a paused one shows how far it had got
// before the app closed. One that's waiting says for itself once it starts.
static void RestoreProgress(bool paused, float progress)
{
    if (!paused || progress < 0.0f)
        return;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_GAME_JOBS; ++i)
    {
        GameJob &job = g_jobs[i];
        if (job.used && job.snap.id == g_nextId - 1)
            job.snap.fraction = progress > 1.0f ? 1.0f : progress;
    }
    LeaveCriticalSection(&g_lock);
}

static GameEnqueueResult EnqueueGame(const GameRequest &request, const char *authHeader, bool paused)
{
    if (!g_running)
        return GAME_INSTALLER_UNAVAILABLE;

    GameEnqueueResult result = GAME_QUEUED;
    EnterCriticalSection(&g_lock);

    int freeSlot = -1, oldest = -1;
    for (int i = 0; i < MAX_GAME_JOBS; ++i)
    {
        const GameJob &j = g_jobs[i];
        if (!j.used)
        {
            if (freeSlot < 0)
                freeSlot = i;
            continue;
        }
        if (j.snap.state != QUEUE_FINISHED && strcmp(j.request.item, request.item) == 0 &&
            strcmp(j.request.zipName, request.zipName) == 0)
            result = GAME_ALREADY_QUEUED;
        if (j.snap.state == QUEUE_FINISHED && j.handedOver && (oldest < 0 || j.snap.id < g_jobs[oldest].snap.id))
            oldest = i;
    }

    // Full of finished jobs, the oldest one already handed over makes room.
    int slot = (freeSlot >= 0) ? freeSlot : oldest;
    if (result == GAME_QUEUED && slot < 0)
        result = GAME_QUEUE_FULL;

    if (result == GAME_QUEUED)
    {
        GameJob &job = g_jobs[slot];
        memset(&job, 0, sizeof(job));
        job.used = true;
        job.request = request;
        strncpy(job.auth, authHeader != NULL ? authHeader : "", sizeof(job.auth) - 1);
        job.snap.id = g_nextId++;
        job.snap.kind = QUEUE_JOB_GAME_INSTALL;
        job.snap.state = paused ? QUEUE_PAUSED : QUEUE_WAITING;
        job.pause = paused;
        job.snap.titleId = request.titleId;
        job.snap.fraction = -1.0f;
        _snprintf(job.snap.gameName, sizeof(job.snap.gameName), "%s", request.name);
        job.snap.gameName[sizeof(job.snap.gameName) - 1] = '\0';
        _snprintf(job.snap.title, sizeof(job.snap.title), "%s", request.zipName);
        job.snap.title[sizeof(job.snap.title) - 1] = '\0';
        SaveInstallStateLocked();
    }

    LeaveCriticalSection(&g_lock);

    // A game queued behind another: ask the PC to fetch its zip ahead, so the
    // download goes on while the console is switched off and the console
    // reads the finished copy when it returns (issue #40). Outside the lock:
    // it starts a thread and may touch the network.
    if (result == GAME_QUEUED && !paused)
        PcHelperPrefetch(request.item, request.zipName, authHeader);

    if (result == GAME_QUEUED)
        WakeWorkers();
    return result;
}

GameEnqueueResult EnqueueGameInstall(const GameRequest &request, const char *authHeader)
{
    return EnqueueGame(request, authHeader, false);
}

// Queues again whatever install was still to do when the app last closed.
// Its pieces are already on the drive - see the staging notes above - so this
// is what points at them again.
void RestoreGameInstalls(const char *authHeader)
{
    if (!g_running)
        return;

    char *text = ReadQueueStateFile(INSTALL_STATE_FILE);
    if (text == NULL)
        return;

    GameRequest request;
    memset(&request, 0, sizeof(request));
    bool inJob = false;
    bool inDone = false;
    bool paused = false;
    int queued = 0;

    float progress = -1.0f; // how far a job had got, from its "progress=" line

    // A record's own fields, reset with the request at each block.
    char title[256] = "", resultText[64] = "", resultDetail[160] = "";
    int outcome = 0;
    bool told = false;

    char *at = text, *key = NULL, *value = NULL;
    while (NextQueueStateLine(&at, &key, &value))
    {
        // A "job=" or "done=" line ends the block before it and starts the
        // next: an install still to do, or a record of one that is over.
        if (strcmp(key, "job") == 0 || strcmp(key, "done") == 0)
        {
            if (inJob && request.zipName[0] != '\0' && EnqueueGame(request, authHeader, paused) == GAME_QUEUED)
            {
                queued++;
                RestoreProgress(paused, progress);
            }
            else if (inDone && request.zipName[0] != '\0')
                RestoreFinishedInstall(request, title, outcome, resultText, resultDetail, told);

            memset(&request, 0, sizeof(request));
            title[0] = resultText[0] = resultDetail[0] = '\0';
            outcome = 0;
            paused = false;
            progress = -1.0f;
            told = false;

            const bool game = (strcmp(value, "game") == 0);
            inJob = game && (strcmp(key, "job") == 0);
            inDone = game && (strcmp(key, "done") == 0);
            continue;
        }

        if (!inJob && !inDone)
            continue;

        if (inDone && strcmp(key, "title") == 0)
        {
            _snprintf(title, sizeof(title), "%s", value);
            title[sizeof(title) - 1] = '\0';
        }
        else if (inDone && strcmp(key, "outcome") == 0)
            outcome = atoi(value);
        else if (inDone && strcmp(key, "result") == 0)
        {
            _snprintf(resultText, sizeof(resultText), "%s", value);
            resultText[sizeof(resultText) - 1] = '\0';
        }
        else if (inDone && strcmp(key, "detail") == 0)
        {
            _snprintf(resultDetail, sizeof(resultDetail), "%s", value);
            resultDetail[sizeof(resultDetail) - 1] = '\0';
        }
        else if (inDone && strcmp(key, "told") == 0)
            told = (atoi(value) != 0);
        else if (strcmp(key, "item") == 0)
            _snprintf(request.item, sizeof(request.item), "%s", value);
        else if (strcmp(key, "file") == 0)
            _snprintf(request.zipName, sizeof(request.zipName), "%s", value);
        else if (strcmp(key, "size") == 0)
            request.zipSize = _strtoui64(value, NULL, 10);
        else if (strcmp(key, "name") == 0)
            _snprintf(request.name, sizeof(request.name), "%s", value);
        else if (strcmp(key, "installto") == 0)
            _snprintf(request.installTo, sizeof(request.installTo), "%s", value);
        else if (strcmp(key, "titleid") == 0)
            request.titleId = strtoul(value, NULL, 16);
        else if (strcmp(key, "replaces") == 0)
        {
            const size_t have = strlen(request.replaces);
            if (have + strlen(value) + 2 < sizeof(request.replaces))
                _snprintf(request.replaces + have, sizeof(request.replaces) - have, "%s%s", have > 0 ? "\n" : "",
                          value);
        }
        else if (strcmp(key, "paused") == 0)
            paused = (atoi(value) != 0);
        else if (strcmp(key, "progress") == 0)
            progress = atoi(value) / 1000.0f;

        request.item[sizeof(request.item) - 1] = '\0';
        request.zipName[sizeof(request.zipName) - 1] = '\0';
        request.name[sizeof(request.name) - 1] = '\0';
    }

    // The last block has no "job=" after it.
    if (inJob && request.zipName[0] != '\0' && EnqueueGame(request, authHeader, paused) == GAME_QUEUED)
    {
        queued++;
        RestoreProgress(paused, progress);
    }
    else if (inDone && request.zipName[0] != '\0')
        RestoreFinishedInstall(request, title, outcome, resultText, resultDetail, told);

    free(text);

    // What is in memory now is what the file should say. Queueing an install
    // writes it, but putting a record back doesn't - and the records come
    // after the jobs, so the last write of the restore would otherwise have
    // left them all out.
    EnterCriticalSection(&g_lock);
    SaveInstallStateLocked();
    LeaveCriticalSection(&g_lock);

    if (queued > 0)
        dprintf("[game] picked %d install%s back up from last time\n", queued, queued == 1 ? "" : "s");
}

// ---------------------------------------------------------------------------
// Games queued on the PC helper's page (issue #157)
// ---------------------------------------------------------------------------
//
// The helper serves that page on the PC, so games can be queued with the
// console off. Once this console is on and paired, it asks /pc/queue every
// few seconds and queues any game not already installed through the normal
// installer, which reads the file from the PC over the LAN. A job the user
// cancels stays on the PC page; one that installs disappears from it, and the
// helper deletes its cached copy (PcHelperGameDone above).
#define PC_QUEUE_MAX 64 * 1024 // newest list: up to 32 entries, names and paths
#define PC_QUEUE_TRIED 32      // games already handed to the installer this run

// A page entry is queued once per run. If its install fails or is cancelled,
// retrying every few seconds would just raise the same popup again; clearing
// the entry on the PC page and adding it back (or restarting) tries afresh.
struct PcQueueTried
{
    char item[96];
    char file[256];
    bool seen;
};

// Set once, before the thread starts: see StartPcQueueSync.
static PcQueueArcadeFn g_pcArcade = NULL;

static DWORD WINAPI PcQueueEntry(LPVOID param)
{
    char *auth = (char *)param;
    char *reply = (char *)malloc(PC_QUEUE_MAX);
    if (reply == NULL)
    {
        free(auth);
        return 0;
    }
    PcQueueTried tried[PC_QUEUE_TRIED];
    memset(tried, 0, sizeof(tried));

    for (;;)
    {
        const int status = PcHelperFetchQueue(reply, PC_QUEUE_MAX);
        if (status == 200)
        {
            for (int i = 0; i < PC_QUEUE_TRIED; ++i)
                tried[i].seen = false;

            cJSON *root = cJSON_Parse(reply);
            cJSON *games = root != NULL ? cJSON_GetObjectItem(root, "games") : NULL;
            if (games != NULL && games->type == cJSON_Array)
            {
                // Mark the entries tried on earlier polls that are still on
                // the page, so they survive while new ones take free slots.
                for (cJSON *g = games->child; g != NULL; g = g->next)
                {
                    cJSON *jItem = cJSON_GetObjectItem(g, "item");
                    cJSON *jFile = cJSON_GetObjectItem(g, "file");
                    if (jItem == NULL || jItem->type != cJSON_String || jFile == NULL || jFile->type != cJSON_String)
                        continue;
                    for (int i = 0; i < PC_QUEUE_TRIED; ++i)
                        if (tried[i].item[0] != '\0' && strcmp(tried[i].item, jItem->valuestring) == 0 &&
                            strcmp(tried[i].file, jFile->valuestring) == 0)
                            tried[i].seen = true;
                }
                for (cJSON *g = games->child; g != NULL; g = g->next)
                {
                    cJSON *jName = cJSON_GetObjectItem(g, "name");
                    cJSON *jItem = cJSON_GetObjectItem(g, "item");
                    cJSON *jFile = cJSON_GetObjectItem(g, "file");
                    cJSON *jSize = cJSON_GetObjectItem(g, "size");
                    if (jName == NULL || jName->type != cJSON_String || jItem == NULL || jItem->type != cJSON_String ||
                        jFile == NULL || jFile->type != cJSON_String || jSize == NULL || jSize->type != cJSON_Number)
                        continue;
                    const char *name = jName->valuestring;
                    const char *item = jItem->valuestring;
                    const char *file = jFile->valuestring;
                    const double size = jSize->valuedouble;
                    GameRequest request;
                    memset(&request, 0, sizeof(request));
                    if (name[0] == '\0' || item[0] == '\0' || file[0] == '\0' || !(size > 0.0) ||
                        size >= 9007199254740992.0 || strlen(item) >= sizeof(request.item) ||
                        strlen(file) >= sizeof(request.zipName) || strlen(name) >= sizeof(request.name))
                        continue;
                    _snprintf(request.item, sizeof(request.item), "%s", item);
                    _snprintf(request.zipName, sizeof(request.zipName), "%s", file);
                    _snprintf(request.name, sizeof(request.name), "%s", name);
                    request.zipSize = (unsigned long long)size;

                    if (IsGameZipInstalled(request.zipName))
                    {
                        // Already on the console: let the helper clear the
                        // stale page entry and its cached copy.
                        PcHelperGameDone(request.item, request.zipName);
                        continue;
                    }

                    int slot = -1;
                    for (int i = 0; i < PC_QUEUE_TRIED; ++i)
                    {
                        if (tried[i].item[0] != '\0' && strcmp(tried[i].item, request.item) == 0 &&
                            strcmp(tried[i].file, request.zipName) == 0)
                        {
                            tried[i].seen = true;
                            slot = i;
                            break;
                        }
                    }
                    if (slot >= 0)
                        continue;

                    // An Arcade or indie game is a package, not a disc: the
                    // disc installer would download it and then refuse it.
                    bool handled = false;
                    GameEnqueueResult result = GAME_QUEUE_FULL;
                    if (g_pcArcade != NULL)
                        result = g_pcArcade(request.item, request.zipName, auth, &handled);
                    if (!handled)
                        result = EnqueueGameInstall(request, auth);
                    if (result == GAME_QUEUED || result == GAME_ALREADY_QUEUED)
                    {
                        slot = -1;
                        for (int i = 0; i < PC_QUEUE_TRIED && slot < 0; ++i)
                            if (tried[i].item[0] == '\0' || !tried[i].seen)
                                slot = i;
                        if (slot >= 0)
                        {
                            _snprintf(tried[slot].item, sizeof(tried[slot].item), "%s", request.item);
                            _snprintf(tried[slot].file, sizeof(tried[slot].file), "%s", request.zipName);
                            tried[slot].seen = true;
                        }
                    }
                    if (result == GAME_QUEUED)
                    {
                        char safe[400];
                        LogEscapePercent(request.zipName, safe, sizeof(safe));
                        dprintf("[game] picked up %s from the PC queue\n", safe);
                    }
                }
            }
            // An entry gone from the page is forgotten, so adding the game
            // back tries again without restarting Omni360.
            for (int i = 0; i < PC_QUEUE_TRIED; ++i)
                if (!tried[i].seen)
                    tried[i].item[0] = tried[i].file[0] = '\0';
            if (root != NULL)
                cJSON_Delete(root);
            Sleep(10000);
        }
        else if (status == 0)
            Sleep(2000); // no paired helper yet: check again soon
        else if (status == 404)
            Sleep(30000); // an older helper without the PC queue endpoint
        else
            Sleep(10000);
    }
}

void StartPcQueueSync(const char *authHeader, PcQueueArcadeFn arcade)
{
    if (!g_running)
        return;
    g_pcArcade = arcade;
    const size_t size = authHeader != NULL ? strlen(authHeader) + 1 : 1;
    char *auth = (char *)malloc(size);
    if (auth == NULL)
        return;
    if (authHeader != NULL)
        strncpy(auth, authHeader, size);
    else
        auth[0] = '\0';
    auth[size - 1] = '\0';

    HANDLE h = CreateThread(NULL, 0, PcQueueEntry, auth, 0, NULL);
    if (h != NULL)
        XSetThreadProcessor(h, 5);
    if (h == NULL)
        free(auth);
    else
        CloseHandle(h);
}

// A job's row, with what the PC helper adds: whether it's coming through the
// PC now, or how much of it the PC has fetched ahead while it waits.
static QueueJobSnapshot SnapFor(GameJob &job)
{
    // Straight from the connections while it downloads: the worker is busy
    // unpacking for seconds at a time, and what it last said would stand
    // still for as long.
    if (job.live && job.download != NULL && job.snap.state == QUEUE_ACTIVE)
    {
        const unsigned long long total = job.snap.bytesTotal, bytes = BytesHere(*job.download, total);
        job.snap.bytesDone = bytes;
        job.snap.stepFraction = total > 0 ? (float)((double)bytes / (double)total) : -1.0f;
        job.snap.fraction = JobFraction(job.snap.installsAsItComes ? kStreamedStepShares : kGameStepShares,
                                        job.snap.step, job.snap.stepFraction);
        MeterNote(job.meter, GetTickCount(), METER_NETWORK, job.download->movedBytes, total);
        job.meterLeft = total - bytes;
    }

    QueueJobSnapshot s = job.snap;
    if (s.state == QUEUE_ACTIVE)
        MeterRead(job.meter, GetTickCount(), job.meterLeft, &s.bytesPerSec, &s.secondsLeft);
    else
        s.bytesPerSec = s.secondsLeft = 0;
    s.viaPc = s.state == QUEUE_ACTIVE && job.viaPc;
    s.pcKnown = false;
    if (s.state == QUEUE_WAITING || s.state == QUEUE_PAUSED)
        s.pcKnown = PcHelperAheadPercent(job.request.item, job.request.zipName, &s.pcPercent);
    return s;
}

int SnapshotGameJobs(QueueJobSnapshot *out, int maxJobs)
{
    if (!g_running)
        return 0;

    int n = 0;
    EnterCriticalSection(&g_lock);
    for (int i = NextJob(QUEUE_ACTIVE, 0, false); i >= 0 && n < maxJobs; i = NextJob(QUEUE_ACTIVE, g_jobs[i].snap.id, false))
        out[n++] = SnapFor(g_jobs[i]);
    for (int i = NextJob(QUEUE_WAITING, 0, false); i >= 0 && n < maxJobs; i = NextJob(QUEUE_WAITING, g_jobs[i].snap.id, false))
        out[n++] = SnapFor(g_jobs[i]);
    // After the ones still going, before the ones that are over.
    for (int i = NextJob(QUEUE_PAUSED, 0, false); i >= 0 && n < maxJobs; i = NextJob(QUEUE_PAUSED, g_jobs[i].snap.id, false))
        out[n++] = SnapFor(g_jobs[i]);
    for (int i = NextJob(QUEUE_FINISHED, 0x7FFFFFFF, true); i >= 0 && n < maxJobs; i = NextJob(QUEUE_FINISHED, g_jobs[i].snap.id, true))
        out[n++] = SnapFor(g_jobs[i]);
    LeaveCriticalSection(&g_lock);
    return n;
}

int PendingGameJobCount()
{
    if (!g_running)
        return 0;

    int n = 0;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_GAME_JOBS; ++i)
    {
        if (g_jobs[i].used && g_jobs[i].snap.state != QUEUE_FINISHED)
            n++;
    }
    LeaveCriticalSection(&g_lock);
    return n;
}

int RunnableGameJobCount()
{
    if (!g_running)
        return 0;

    int n = 0;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_GAME_JOBS; ++i)
    {
        // One being paused is still counted: its download hasn't stopped
        // yet, and it drops out of this the moment it has.
        if (g_jobs[i].used &&
            (g_jobs[i].snap.state == QUEUE_WAITING || g_jobs[i].snap.state == QUEUE_ACTIVE))
            n++;
    }
    LeaveCriticalSection(&g_lock);
    return n;
}

void CancelGameJob(int id)
{
    if (!g_running)
        return;

    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_GAME_JOBS; ++i)
    {
        GameJob &job = g_jobs[i];
        if (!job.used || job.snap.id != id || job.snap.state == QUEUE_FINISHED)
            continue;

        job.cancel = true;

        // Fetched ahead on the PC, perhaps: it needn't be any more.
        if (job.snap.state == QUEUE_WAITING || job.snap.state == QUEUE_PAUSED)
            PcHelperForget(job.request.item, job.request.zipName);

        // A waiting or paused job has no worker to notice - it finishes here,
        // rather than sitting at "Waiting" until the queue reaches it. Its
        // download goes with it, as any cancelled one's does.
        if (job.snap.state == QUEUE_PAUSED || job.snap.state == QUEUE_WAITING)
        {
            char root[300], dir[320];
            StagingRoot(JobGamesPath(job), root, sizeof(root));
            StagingDirFor(root, job.request, dir, sizeof(dir));
            Finish(&job, QUEUE_OUTCOME_CANCELLED, Tr(STR_STOPPED), Tr(STR_NOTHING_WAS_INSTALLED), false);
            LeaveCriticalSection(&g_lock);
            DiscardStaging(dir);
            WakeWorkers();
            return;
        }
    }
    LeaveCriticalSection(&g_lock);
    WakeWorkers();
}

void PauseGameJob(int id)
{
    if (!g_running)
        return;

    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_GAME_JOBS; ++i)
    {
        GameJob &job = g_jobs[i];
        if (!job.used || job.snap.id != id || job.snap.state == QUEUE_FINISHED ||
            job.snap.state == QUEUE_PAUSED)
            continue;

        job.pause = true;

        if (job.snap.state == QUEUE_WAITING)
        {
            // Nothing is in flight, so it is paused as of now, keeping how
            // far it had got.
            job.snap.state = QUEUE_PAUSED;
            SaveInstallStateLocked();
        }
        else
        {
            // The connections stop at their next progress report; until then
            // it is still downloading, and the row says so rather than
            // claiming a pause that hasn't happened yet. Finish sets the
            // state.
            _snprintf(job.snap.phase, sizeof(job.snap.phase), "%s", Tr(STR_PAUSING));
            job.snap.phase[sizeof(job.snap.phase) - 1] = '\0';
            SaveInstallStateLocked(); // saved as paused in case the app closes meanwhile
        }
        break;
    }
    LeaveCriticalSection(&g_lock);
}

void ResumeGameJob(int id)
{
    if (!g_running)
        return;

    bool woken = false;
    // Copied under the lock, asked for after it (issue #40): resuming is
    // queueing again, so the PC fetches ahead as it would for a fresh job.
    char fetchItem[96] = "";
    char fetchFile[256] = "";
    char fetchAuth[AUTH_MAX] = "";

    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_GAME_JOBS; ++i)
    {
        GameJob &job = g_jobs[i];
        if (!job.used || job.snap.id != id)
            continue;

        if (job.snap.state == QUEUE_PAUSED)
        {
            job.pause = false;
            job.snap.state = QUEUE_WAITING;
            SaveInstallStateLocked();
            woken = true;
            strncpy(fetchItem, job.request.item, sizeof(fetchItem) - 1);
            strncpy(fetchFile, job.request.zipName, sizeof(fetchFile) - 1);
            strncpy(fetchAuth, job.auth, sizeof(fetchAuth) - 1);
        }
        else if (job.snap.state == QUEUE_ACTIVE && job.pause)
        {
            // Changed their mind before the download noticed - it never
            // stopped, so there is nothing to start again.
            job.pause = false;
            job.snap.phase[0] = '\0';
            SaveInstallStateLocked();
        }
        break;
    }
    LeaveCriticalSection(&g_lock);

    if (fetchFile[0] != '\0')
        PcHelperPrefetch(fetchItem, fetchFile, fetchAuth);
    if (woken)
        WakeWorkers();
}

void RemoveGameJob(int id)
{
    if (!g_running)
        return;

    char dir[320] = "";

    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_GAME_JOBS; ++i)
    {
        // Only once main.cpp has seen it finish, so no popup goes missing.
        if (g_jobs[i].used && g_jobs[i].snap.id == id && g_jobs[i].snap.state == QUEUE_FINISHED &&
            g_jobs[i].handedOver)
        {
            g_jobs[i].used = false;

            // A job that failed or ran out of space keeps its download, for
            // choosing the game again to carry on from. Clearing the row is
            // the user saying they're done with it, so the pieces go with it
            // - unless the game has since been queued again, in which case
            // that job is downloading into them as we speak.
            const unsigned long key = StagingKey(g_jobs[i].request.item, g_jobs[i].request.zipName);
            bool inUse = false;
            for (int j = 0; j < MAX_GAME_JOBS && !inUse; ++j)
            {
                inUse = g_jobs[j].used && g_jobs[j].snap.state != QUEUE_FINISHED &&
                        StagingKey(g_jobs[j].request.item, g_jobs[j].request.zipName) == key;
            }

            if (!inUse)
            {
                char root[300];
                StagingRoot(JobGamesPath(g_jobs[i]), root, sizeof(root));
                StagingDirFor(root, g_jobs[i].request, dir, sizeof(dir));
            }

            // Now that a finished install is kept, clearing its row is a
            // change to what the file holds. It wasn't before, which is why
            // this didn't write it.
            SaveInstallStateLocked();
        }
    }
    LeaveCriticalSection(&g_lock);

    if (dir[0] != '\0')
        DiscardStaging(dir);
}

bool TakeFinishedGameJob(QueueJobSnapshot *out)
{
    if (!g_running)
        return false;

    bool found = false;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < MAX_GAME_JOBS; ++i)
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

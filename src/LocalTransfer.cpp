/*
FILE : LocalTransfer.cpp
PROJECT : Omni360
DESCRIPTION : watches the PC helper for local games prepared on its page and
              copies their files into the console's folders on DownloadQueue's
              worker thread. See LocalTransfer.h.
*/

#include "LocalTransfer.h"
#include "PcHelper.h"
#include "HttpPlain.h"
#include "ArchiveOrgDLC.h" // DriveFreeSpace
#include "GameInstaller.h" // FolderGamesRoot
#include "OutputConsole.h"
#include "Strings.h"
#include "parsing.h" // LogEscapePercent: names from a PC can hold anything
#include "cJSON.h"

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <string>
#include <vector>

#define LOCAL_QUEUE_SUMMARY_MAX (32 * 1024)
#define LOCAL_FILES_PAGE_MAX    (64 * 1024)
#define LOCAL_FILES_PAGE_LIMIT  100
#define LOCAL_SPACE_MARGIN      (64ULL * 1024 * 1024)
#define LOCAL_CLUSTER           (16 * 1024)
#define LOCAL_POLL_MS           8000
#define LOCAL_TELL_AGAIN_MS 10000
#define LOCAL_HTTP_RETRIES      3
#define LOCAL_TRIED_MAX         32
#define FATX_NAME_MAX           42

static char g_gamesPath[512];
static char g_ogPath[512];
static char g_contentPath[512];
static CRITICAL_SECTION g_lock;
static bool g_lockReady = false;
static bool g_running = false;

static void EnsureLock()
{
    if (!g_lockReady)
    {
        InitializeCriticalSection(&g_lock);
        g_lockReady = true;
    }
}

void SetLocalTransferPaths(const char *gamesPath, const char *ogPath, const char *contentPath)
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    _snprintf(g_gamesPath, sizeof(g_gamesPath), "%s", gamesPath != NULL ? gamesPath : "");
    g_gamesPath[sizeof(g_gamesPath) - 1] = '\0';
    _snprintf(g_ogPath, sizeof(g_ogPath), "%s", ogPath != NULL ? ogPath : g_gamesPath);
    g_ogPath[sizeof(g_ogPath) - 1] = '\0';
    _snprintf(g_contentPath, sizeof(g_contentPath), "%s", contentPath != NULL ? contentPath : "");
    g_contentPath[sizeof(g_contentPath) - 1] = '\0';
    LeaveCriticalSection(&g_lock);
}

void GetLocalTransferPaths(char *games, unsigned int gamesSize, char *og, unsigned int ogSize,
                           char *content, unsigned int contentSize)
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    if (games != NULL && gamesSize > 0)
    {
        _snprintf(games, gamesSize, "%s", g_gamesPath);
        games[gamesSize - 1] = '\0';
    }
    if (og != NULL && ogSize > 0)
    {
        _snprintf(og, ogSize, "%s", g_ogPath);
        og[ogSize - 1] = '\0';
    }
    if (content != NULL && contentSize > 0)
    {
        _snprintf(content, contentSize, "%s", g_contentPath);
        content[contentSize - 1] = '\0';
    }
    LeaveCriticalSection(&g_lock);
}

static void SetError(char *out, unsigned int outSize, const char *msg)
{
    if (out == NULL || outSize == 0)
        return;
    _snprintf(out, outSize, "%s", msg != NULL ? msg : "");
    out[outSize - 1] = '\0';
}

static void FatxComponent(const char *in, char *out, size_t outSize)
{
    size_t at = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p != '\0' && at + 1 < outSize && at < FATX_NAME_MAX; ++p)
    {
        const unsigned char c = *p;
        if (c < 0x20 || c >= 0x7F || strchr("\"*+,/:;<=>?|\\", c) != NULL)
            out[at++] = '_';
        else
            out[at++] = (char)c;
    }
    while (at > 0 && (out[at - 1] == ' ' || out[at - 1] == '.'))
        --at;
    if (at == 0 && outSize > 1)
        out[at++] = '_';
    out[at] = '\0';
}

// A name or path from the PC, as a log line can take it.
static std::string LogText(const char *text)
{
    char safe[900];
    return LogEscapePercent(text, safe, sizeof(safe)) ? safe : "(long name)";
}

static bool FatxRelPath(const char *rel, char *out, size_t outSize)
{
    out[0] = '\0';
    size_t used = 0;
    const char *p = rel;
    while (*p == '/' || *p == '\\')
        ++p;
    while (*p != '\0')
    {
        char part[128];
        size_t n = 0;
        while (*p != '\0' && *p != '/' && *p != '\\' && n + 1 < sizeof(part))
            part[n++] = *p++;
        part[n] = '\0';
        while (*p != '\0' && *p != '/' && *p != '\\')
            ++p; // the rest of a name longer than FATX holds anyway
        while (*p == '/' || *p == '\\')
            ++p;
        if (part[0] == '\0' || strcmp(part, ".") == 0 || strcmp(part, "..") == 0)
            return false;
        char fatx[48];
        FatxComponent(part, fatx, sizeof(fatx));
        const size_t need = strlen(fatx) + (used > 0 ? 1 : 0);
        if (used + need + 1 > outSize)
            return false;
        if (used > 0)
            out[used++] = '\\';
        memcpy(out + used, fatx, strlen(fatx) + 1);
        used += strlen(fatx);
    }
    return used > 0;
}

static bool EnsureParentDirs(const char *filePath)
{
    char dir[600];
    _snprintf(dir, sizeof(dir), "%s", filePath);
    dir[sizeof(dir) - 1] = '\0';
    char *slash = strrchr(dir, '\\');
    if (slash == NULL)
        return true;
    *slash = '\0';
    for (char *p = dir; *p != '\0'; ++p)
    {
        if (*p == '\\' && p != dir && *(p - 1) != ':')
        {
            *p = '\0';
            CreateDirectoryA(dir, NULL);
            *p = '\\';
        }
    }
    CreateDirectoryA(dir, NULL);
    return true;
}

static unsigned long long FileSizeOf(const char *path)
{
    WIN32_FIND_DATAA found;
    HANDLE h = FindFirstFileA(path, &found);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    FindClose(h);
    return ((unsigned long long)found.nFileSizeHigh << 32) | found.nFileSizeLow;
}

static bool FileExists(const char *path)
{
    return GetFileAttributesA(path) != (DWORD)-1;
}

// ---------------------------------------------------------------------------
// The record of a transfer: game:\PcTransfer-<id>.txt
// ---------------------------------------------------------------------------
//
// One line for each file Omni360 has taken on, in the PC's order, written
// before the file is. So a file already on the drive is known for what it is:
// in the record, it's this transfer's and is carried on with; not in it, it
// was there before - an older copy of the game, say - and is replaced whole,
// not added to. Stopping deletes what's in the record and nothing else.
//
// Once a transfer has ended, the record is the one word the PC hasn't been
// told yet, in case it's away: kept until it answers.
#define RECORD_DONE    "=done"
#define RECORD_STOPPED "=stopped"

static bool GoodId(const char *id)
{
    size_t n = 0;
    for (; id[n] != '\0'; ++n)
        if (!isalnum((unsigned char)id[n]))
            return false;
    return n > 0 && n <= 20;
}

static void RecordPath(const char *id, char *out, size_t outSize)
{
    _snprintf(out, outSize, "game:\\PcTransfer-%s.txt", id);
    out[outSize - 1] = '\0';
}

static bool WriteRecord(const char *id, const std::string &text, bool append)
{
    char path[64];
    RecordPath(id, path, sizeof(path));
    FILE *f = fopen(path, append ? "ab" : "wb");
    if (f == NULL)
        return false;
    const bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    return (fclose(f) == 0) && ok;
}

// The lines of it, or false with none. A last line cut short, by the console
// turning off while it was written, is left out and taken out of the file.
static bool ReadRecord(const char *id, std::vector<std::string> &lines)
{
    lines.clear();
    char path[64];
    RecordPath(id, path, sizeof(path));
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return false;
    std::string text;
    char buf[4096];
    size_t got;
    while ((got = fread(buf, 1, sizeof(buf), f)) > 0)
        text.append(buf, got);
    fclose(f);

    size_t from = 0, end;
    while ((end = text.find('\n', from)) != std::string::npos)
    {
        lines.push_back(text.substr(from, end - from));
        from = end + 1;
    }
    if (from < text.size())
        WriteRecord(id, text.substr(0, from), false);
    return true;
}

static void DropRecord(const char *id)
{
    char path[64];
    RecordPath(id, path, sizeof(path));
    DeleteFileA(path);
}

static bool RecordSays(const char *id, const char *word)
{
    std::vector<std::string> lines;
    return ReadRecord(id, lines) && lines.size() == 1 && lines[0] == word;
}

static bool DeleteOne(const char *path)
{
    if (!FileExists(path))
        return true;
    if (DeleteFileA(path))
        return true;
    SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
    return DeleteFileA(path) != 0;
}

// Deletes what the record lists, and the folders that leaves empty: a folder
// with anything else in it stays, as RemoveDirectory won't take it.
static void DeleteRecorded(const char *id)
{
    std::vector<std::string> lines;
    if (!ReadRecord(id, lines))
        return;
    int files = 0;
    for (size_t i = lines.size(); i-- > 0;)
    {
        if (lines[i].empty() || lines[i][0] == '=')
            continue;
        std::string path = lines[i];
        if (FileExists(path.c_str()) && DeleteOne(path.c_str()))
            files++;
        for (;;)
        {
            const size_t slash = path.rfind('\\');
            if (slash == std::string::npos || slash == 0 || path[slash - 1] == ':')
                break;
            path.erase(slash);
            if (!RemoveDirectoryA(path.c_str()))
                break;
        }
    }
    dprintf("[local] stopped: %d files taken back off the drive\n", files);
}

static void TriedForget(const char *id);

// What the PC is told, on a thread of its own: it deletes its copy before it
// answers, which can take a while, and it may not be there. Then it's told
// when it's back.

struct TellJob
{
    char id[48];
    char word[16];
    bool deleteFirst;
};

static DWORD WINAPI TellEntry(LPVOID param)
{
    TellJob *job = (TellJob *)param;
    if (job->deleteFirst)
    {
        DeleteRecorded(job->id);
        WriteRecord(job->id, RECORD_STOPPED "\n", false);
    }
    while (!PcHelperLocalEnded(job->id, job->word))
        Sleep(LOCAL_TELL_AGAIN_MS);
    if (RecordSays(job->id, RECORD_DONE) || RecordSays(job->id, RECORD_STOPPED))
        DropRecord(job->id);
    // Off the PC's list now, and new to us if it's sent again. Not at once, as
    // the thread below may be going through a list from just before.
    Sleep(1000);
    TriedForget(job->id);
    free(job);
    return 0;
}

static void Tell(const char *id, const char *word, bool deleteFirst)
{
    if (!GoodId(id))
        return;
    TellJob *job = (TellJob *)malloc(sizeof(TellJob));
    if (job == NULL)
        return;
    _snprintf(job->id, sizeof(job->id), "%s", id);
    job->id[sizeof(job->id) - 1] = '\0';
    _snprintf(job->word, sizeof(job->word), "%s", word);
    job->word[sizeof(job->word) - 1] = '\0';
    job->deleteFirst = deleteFirst;
    HANDLE h = CreateThread(NULL, 0, TellEntry, job, CREATE_SUSPENDED, NULL);
    if (h == NULL)
    {
        free(job);
        return;
    }
    XSetThreadProcessor(h, 2); // the drive's core: it may have a game to delete
    ResumeThread(h);
    CloseHandle(h);
}

// The jobs already queued from the PC's page, so one that failed or was
// stopped isn't queued again every few seconds. One gone from the page is
// forgotten, and so is one the PC went away in the middle of.
struct LocalTried
{
    char id[48];
    bool seen;
};
static LocalTried g_tried[LOCAL_TRIED_MAX];

static void TriedUnsee()
{
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < LOCAL_TRIED_MAX; ++i)
        g_tried[i].seen = false;
    LeaveCriticalSection(&g_lock);
}

static bool TriedSee(const char *id)
{
    bool found = false;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < LOCAL_TRIED_MAX && !found; ++i)
        if (g_tried[i].id[0] != '\0' && strcmp(g_tried[i].id, id) == 0)
            found = g_tried[i].seen = true;
    LeaveCriticalSection(&g_lock);
    return found;
}

static void TriedAdd(const char *id)
{
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < LOCAL_TRIED_MAX; ++i)
    {
        if (g_tried[i].id[0] != '\0' && g_tried[i].seen)
            continue;
        _snprintf(g_tried[i].id, sizeof(g_tried[i].id), "%s", id);
        g_tried[i].id[sizeof(g_tried[i].id) - 1] = '\0';
        g_tried[i].seen = true;
        break;
    }
    LeaveCriticalSection(&g_lock);
}

// id NULL: every one not seen since TriedUnsee.
static void TriedForget(const char *id)
{
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < LOCAL_TRIED_MAX; ++i)
        if (id != NULL ? strcmp(g_tried[i].id, id) == 0 : !g_tried[i].seen)
            g_tried[i].id[0] = '\0';
    LeaveCriticalSection(&g_lock);
}

void LocalTransferDone(const char *id)
{
    if (!GoodId(id))
        return;
    WriteRecord(id, RECORD_DONE "\n", false);
    Tell(id, "done", false);
}

void LocalTransferStopped(const char *id)
{
    Tell(id, "stopped", true);
}

void LocalTransferFailed(const char *id, const char *why)
{
    Tell(id, why, false);
}

void LocalTransferLost(const char *id)
{
    TriedForget(id);
}

static bool SleepCheckingStop(unsigned long totalMs, LocalStopFn stopFn)
{
    unsigned long elapsed = 0;
    while (elapsed < totalMs)
    {
        if (stopFn != NULL && stopFn())
            return false;
        const unsigned long step = (totalMs - elapsed > 200) ? 200 : (totalMs - elapsed);
        Sleep(step);
        elapsed += step;
    }
    return !(stopFn != NULL && stopFn());
}

// before is what the game's earlier files came to, for the row's progress.
static LocalRunStatus DownloadOneWithRetry(const char *id, const char *rel, const char *dest,
                                           unsigned long long size, unsigned long long before,
                                           DownloadProgressFn progressFn,
                                           LocalStopFn stopFn, unsigned long long *progressBase,
                                           char *errorOut, unsigned int errorOutSize)
{
    if (stopFn != NULL && stopFn())
        return LOCAL_RUN_CANCELLED;

    if (FileExists(dest) && FileSizeOf(dest) == size)
        return LOCAL_RUN_OK;

    EnsureParentDirs(dest);

    int lastStatus = 0;
    for (int attempt = 0; attempt < LOCAL_HTTP_RETRIES; ++attempt)
    {
        if (stopFn != NULL && stopFn())
            return LOCAL_RUN_CANCELLED;

        // Each time, as the PC can come back at another address.
        char url[1200];
        if (!PcHelperLocalFileUrl(id, rel, url, sizeof(url)))
        {
            lastStatus = 0;
            if (attempt + 1 < LOCAL_HTTP_RETRIES && !SleepCheckingStop((unsigned long)(2000 * (attempt + 1)), stopFn))
                return LOCAL_RUN_CANCELLED;
            continue;
        }

        unsigned long long have = FileExists(dest) ? FileSizeOf(dest) : 0;
        char range[80];
        range[0] = '\0';
        bool append = false;
        if (have > 0 && have < size)
        {
            _snprintf(range, sizeof(range), "Range: bytes=%I64u-\r\n", have);
            range[sizeof(range) - 1] = '\0';
            append = true;
        }
        else if (have > size)
        {
            DeleteFileA(dest);
            have = 0;
        }

        if (progressBase != NULL)
            *progressBase = before + have;

        const unsigned long long remaining = size > have ? (size - have) : 0;
        const int status = HttpGetToFilePlain(url, range[0] != '\0' ? range : NULL, dest,
                                              remaining, 30000, progressFn, append);
        if (status == HTTP_STATUS_CANCELLED || (stopFn != NULL && stopFn()))
            return LOCAL_RUN_CANCELLED;

        if ((status == 200 || status == 206) && FileExists(dest) && FileSizeOf(dest) == size)
            return LOCAL_RUN_OK;

        lastStatus = status;
        dprintf("[local] attempt %d/%d failed for %s (HTTP %d, have %I64u of %I64u)\n",
                attempt + 1, LOCAL_HTTP_RETRIES, LogText(rel).c_str(), status, FileSizeOf(dest), size);

        // 404 means the game or file is gone on the PC: no point retrying.
        if (status == 404)
            break;

        if (attempt + 1 < LOCAL_HTTP_RETRIES)
        {
            if (!SleepCheckingStop((unsigned long)(2000 * (attempt + 1)), stopFn))
                return LOCAL_RUN_CANCELLED;
        }
    }

    // Whether it's the PC that's gone, or something wrong with the copy, which
    // trying again on its own wouldn't put right. A connection that drops looks
    // like neither, so the PC is asked.
    char reply[4096];
    if (lastStatus != 404 && PcHelperFetchLocalFiles(id, 0, 1, reply, sizeof(reply)) <= 0)
    {
        SetError(errorOut, errorOutSize, Tr(STR_LOCAL_PC_WENT_AWAY));
        return LOCAL_RUN_LOST;
    }
    SetError(errorOut, errorOutSize, Tr(lastStatus == 404 ? STR_LOCAL_GONE_FROM_PC : STR_LOCAL_COPY_FAILED));
    return LOCAL_RUN_FAILED;
}

static bool DestForJob(const char *kind, const char *name, const char *titleId, const char *contentType,
                       const char *platform, const char *games, const char *og, const char *content,
                       char *root, size_t rootSize, bool *folderGame)
{
    *folderGame = false;
    if (strcmp(kind, "godog") == 0)
    {
        _snprintf(root, rootSize, "%s", og[0] != '\0' ? og : games);
        root[rootSize - 1] = '\0';
        return root[0] != '\0';
    }
    if (strcmp(kind, "god360") == 0)
    {
        _snprintf(root, rootSize, "%s", games);
        root[rootSize - 1] = '\0';
        return root[0] != '\0';
    }
    if (strcmp(kind, "xbla") == 0)
    {
        if (content[0] == '\0' || titleId[0] == '\0')
            return false;
        const char *type = contentType[0] != '\0' ? contentType : "000D0000";
        _snprintf(root, rootSize, "%s\\%s\\%s", content, titleId, type);
        root[rootSize - 1] = '\0';
        return true;
    }
    if (strcmp(kind, "folder") == 0)
    {
        *folderGame = true;
        char folderRoot[80];
        const char *base = (strcmp(platform, "xbox") == 0 && og[0] != '\0') ? og : games;
        FolderGamesRoot(base, folderRoot, sizeof(folderRoot));
        char fatx[48];
        FatxComponent(name[0] != '\0' ? name : "Game", fatx, sizeof(fatx));
        _snprintf(root, rootSize, "%s\\%s", folderRoot, fatx);
        root[rootSize - 1] = '\0';
        return true;
    }
    return false;
}

static const char *StripGamePrefix(const char *rel)
{
    if (_strnicmp(rel, "game/", 5) == 0 || _strnicmp(rel, "game\\", 5) == 0)
        return rel + 5;
    return rel;
}

// Where one file of the game goes.
static bool DestForFile(const LocalTransferRequest &req, const char *root, const char *rel, bool folderGame,
                        char *dest, size_t destSize)
{
    char fatxRel[400];
    if (!FatxRelPath(folderGame ? StripGamePrefix(rel) : rel, fatxRel, sizeof(fatxRel)))
        return false;
    const char *name = fatxRel;
    if (strcmp(req.kind, "xbla") == 0 && strrchr(fatxRel, '\\') != NULL)
        name = strrchr(fatxRel, '\\') + 1; // one file, straight into its game's folder
    const int n = _snprintf(dest, destSize, "%s\\%s", root, name);
    dest[destSize - 1] = '\0';
    return n > 0 && n < (int)destSize;
}

static int FetchFilesPageWithRetry(const char *id, int offset, int limit, char *buf, unsigned int bufSize,
                                   LocalStopFn stopFn)
{
    int lastStatus = 0;
    for (int attempt = 0; attempt < LOCAL_HTTP_RETRIES; ++attempt)
    {
        if (stopFn != NULL && stopFn())
            return HTTP_STATUS_CANCELLED;
        const int status = PcHelperFetchLocalFiles(id, offset, limit, buf, bufSize);
        if (status == 200 || status == 404)
            return status;
        lastStatus = status;
        if (attempt + 1 < LOCAL_HTTP_RETRIES)
        {
            if (!SleepCheckingStop((unsigned long)(2000 * (attempt + 1)), stopFn))
                return HTTP_STATUS_CANCELLED;
        }
    }
    return lastStatus;
}

LocalRunStatus RunLocalTransferJob(const LocalTransferRequest &req,
                                   DownloadProgressFn progressFn,
                                   LocalStopFn stopFn,
                                   LocalPhaseFn phaseFn,
                                   unsigned long long *progressBase,
                                   char *destOut, unsigned int destOutSize,
                                   char *errorOut, unsigned int errorOutSize,
                                   unsigned long long *spaceNeeded,
                                   unsigned long long *spaceFree)
{
    if (destOut != NULL && destOutSize > 0)
        destOut[0] = '\0';
    SetError(errorOut, errorOutSize, "");

    char games[512], og[512], content[512];
    GetLocalTransferPaths(games, sizeof(games), og, sizeof(og), content, sizeof(content));

    char root[600];
    bool folderGame = false;
    if (!DestForJob(req.kind, req.name, req.titleId, req.contentType, req.platform,
                    games, og, content, root, sizeof(root), &folderGame))
    {
        dprintf("[local] no destination for %s\n", LogText(req.name).c_str());
        SetError(errorOut, errorOutSize, Tr(STR_LOCAL_COPY_FAILED));
        return LOCAL_RUN_FAILED;
    }
    if (destOut != NULL && destOutSize > 0)
    {
        _snprintf(destOut, destOutSize, "%s", root);
        destOut[destOutSize - 1] = '\0';
    }

    // What's in the record is on the drive already, from before a pause or a
    // restart. Files take whole clusters of 16 KB, which a folder of small
    // ones adds up.
    std::vector<std::string> recorded;
    ReadRecord(req.id, recorded);
    unsigned long long have = 0;
    for (size_t i = 0; i < recorded.size(); ++i)
        have += FileSizeOf(recorded[i].c_str());
    unsigned long long needed = req.size + (unsigned long long)req.fileCount * LOCAL_CLUSTER / 2 + LOCAL_SPACE_MARGIN;
    needed = needed > have ? needed - have : 0;
    if (have > 0)
        dprintf("[local] carrying on with %s: %d files and %I64u bytes are here\n", LogText(req.name).c_str(),
                (int)recorded.size(), have);

    unsigned long long freeSpace = 0;
    if (req.size > 0 && DriveFreeSpace(std::string(root), &freeSpace) && freeSpace < needed)
    {
        dprintf("[local] not enough room for %s\n", LogText(req.name).c_str());
        if (spaceNeeded != NULL)
            *spaceNeeded = needed;
        if (spaceFree != NULL)
            *spaceFree = freeSpace;
        return LOCAL_RUN_NO_SPACE;
    }

    char *pageBuf = (char *)malloc(LOCAL_FILES_PAGE_MAX);
    if (pageBuf == NULL)
    {
        SetError(errorOut, errorOutSize, Tr(STR_LOCAL_COPY_FAILED));
        return LOCAL_RUN_FAILED;
    }

    // The PC helper orders each job's file list with data files first and the
    // GOD header last, so paging through in order keeps a partial copy from
    // showing up until the very last file lands.
    int totalFiles = req.fileCount > 0 ? req.fileCount : 0;
    int offset = 0;
    int filesDone = 0;
    unsigned long long bytesDone = 0;
    LocalRunStatus result = LOCAL_RUN_OK;

    for (;;)
    {
        if (stopFn != NULL && stopFn())
        {
            result = LOCAL_RUN_CANCELLED;
            break;
        }

        if (phaseFn != NULL && offset == 0)
            phaseFn(Tr(STR_READING_THE_FILE_LIST), filesDone, totalFiles, bytesDone, false);

        const int status = FetchFilesPageWithRetry(req.id, offset, LOCAL_FILES_PAGE_LIMIT,
                                                   pageBuf, LOCAL_FILES_PAGE_MAX, stopFn);
        if (status == HTTP_STATUS_CANCELLED)
        {
            result = LOCAL_RUN_CANCELLED;
            break;
        }
        if (status != 200)
        {
            dprintf("[local] couldn't read file list for %s at %d (HTTP %d)\n", LogText(req.name).c_str(), offset,
                    status);
            result = (status == 404 || status == 200) ? LOCAL_RUN_FAILED : LOCAL_RUN_LOST;
            SetError(errorOut, errorOutSize,
                     Tr(status == 404 ? STR_LOCAL_GONE_FROM_PC : STR_LOCAL_PC_WENT_AWAY));
            break;
        }

        cJSON *pageJson = cJSON_Parse(pageBuf);
        cJSON *jTotal = pageJson != NULL ? cJSON_GetObjectItem(pageJson, "total") : NULL;
        cJSON *jFiles = pageJson != NULL ? cJSON_GetObjectItem(pageJson, "files") : NULL;
        if (jFiles == NULL || jFiles->type != cJSON_Array)
        {
            if (pageJson != NULL)
                cJSON_Delete(pageJson);
            SetError(errorOut, errorOutSize, Tr(STR_LOCAL_COPY_FAILED));
            result = LOCAL_RUN_FAILED;
            break;
        }
        if (jTotal != NULL && jTotal->type == cJSON_Number && jTotal->valueint > 0)
            totalFiles = jTotal->valueint;

        // Taken on, a page at a time: what was there before is deleted and the
        // names go in the record, before any of them is copied.
        std::string taken;
        int index = offset;
        char first[700];
        cJSON *jFirst = jFiles->child != NULL ? cJSON_GetObjectItem(jFiles->child, "path") : NULL;
        if (offset == 0 && !recorded.empty() && jFirst != NULL && jFirst->type == cJSON_String &&
            DestForFile(req, root, jFirst->valuestring, folderGame, first, sizeof(first)) && recorded[0] != first)
        {
            // The folder it goes to was changed in Settings since: from the
            // start, in the new one.
            dprintf("[local] its folder has changed: starting again\n");
            DeleteRecorded(req.id);
            DropRecord(req.id);
            recorded.clear();
        }
        for (cJSON *f = jFiles->child; f != NULL && result == LOCAL_RUN_OK; f = f->next, ++index)
        {
            cJSON *jPath = cJSON_GetObjectItem(f, "path");
            char dest[700];
            if (jPath == NULL || jPath->type != cJSON_String ||
                !DestForFile(req, root, jPath->valuestring, folderGame, dest, sizeof(dest)))
            {
                dprintf("[local] a file has no name the drive can take\n");
                SetError(errorOut, errorOutSize, Tr(STR_LOCAL_COPY_FAILED));
                result = LOCAL_RUN_FAILED;
            }
            else if (index >= (int)recorded.size())
            {
                if (!DeleteOne(dest))
                {
                    dprintf("[local] couldn't replace %s\n", LogText(dest).c_str());
                    SetError(errorOut, errorOutSize, Tr(STR_LOCAL_COPY_FAILED));
                    result = LOCAL_RUN_FAILED;
                }
                taken += dest;
                taken += '\n';
            }
        }
        if (result == LOCAL_RUN_OK && !taken.empty() && !WriteRecord(req.id, taken, true))
        {
            dprintf("[local] couldn't write the transfer's record\n");
            SetError(errorOut, errorOutSize, Tr(STR_LOCAL_COPY_FAILED));
            result = LOCAL_RUN_FAILED;
        }

        int pageCount = 0;
        for (cJSON *f = jFiles->child; f != NULL && result == LOCAL_RUN_OK; f = f->next)
        {
            ++pageCount;
            if (stopFn != NULL && stopFn())
            {
                result = LOCAL_RUN_CANCELLED;
                break;
            }
            cJSON *jPath = cJSON_GetObjectItem(f, "path");
            cJSON *jFileSize = cJSON_GetObjectItem(f, "size");
            char dest[700];
            if (jFileSize == NULL || jFileSize->type != cJSON_Number ||
                !DestForFile(req, root, jPath->valuestring, folderGame, dest, sizeof(dest)))
            {
                SetError(errorOut, errorOutSize, Tr(STR_LOCAL_COPY_FAILED));
                result = LOCAL_RUN_FAILED;
                break;
            }

            const unsigned long long fileSize = jFileSize->valuedouble > 0.0
                                                    ? (unsigned long long)jFileSize->valuedouble
                                                    : 0ULL;
            if (phaseFn != NULL)
            {
                unsigned long long here = FileExists(dest) ? FileSizeOf(dest) : 0;
                if (here > fileSize)
                    here = 0; // not this file: it starts again
                char idxStr[16], totalStr[16], phase[96];
                _snprintf(idxStr, sizeof(idxStr), "%d", filesDone + 1);
                idxStr[sizeof(idxStr) - 1] = '\0';
                _snprintf(totalStr, sizeof(totalStr), "%d", totalFiles > 0 ? totalFiles : filesDone + 1);
                totalStr[sizeof(totalStr) - 1] = '\0';
                TrFormat(phase, sizeof(phase), STR_DOWNLOADING_FILE_OF, idxStr, totalStr);
                phaseFn(phase, filesDone, totalFiles > 0 ? totalFiles : filesDone + 1, bytesDone + here,
                        here > 0);
            }

            const LocalRunStatus fileRes = DownloadOneWithRetry(req.id, jPath->valuestring, dest, fileSize,
                                                                bytesDone, progressFn, stopFn, progressBase,
                                                                errorOut, errorOutSize);
            if (fileRes != LOCAL_RUN_OK)
            {
                result = fileRes;
                break;
            }
            ++filesDone;
            bytesDone += fileSize;
        }

        cJSON_Delete(pageJson);

        if (result != LOCAL_RUN_OK)
            break;
        if (pageCount == 0)
            break;
        offset += pageCount;
        if (totalFiles > 0 && offset >= totalFiles)
            break;
    }

    free(pageBuf);
    if (result == LOCAL_RUN_OK && filesDone == 0)
    {
        SetError(errorOut, errorOutSize, Tr(STR_LOCAL_COPY_FAILED));
        return LOCAL_RUN_FAILED;
    }
    return result;
}

static void CopyJsonStr(cJSON *obj, const char *key, char *out, size_t outSize)
{
    out[0] = '\0';
    cJSON *v = cJSON_GetObjectItem(obj, key);
    if (v != NULL && v->type == cJSON_String && v->valuestring != NULL)
    {
        _snprintf(out, outSize, "%s", v->valuestring);
        out[outSize - 1] = '\0';
    }
}

static DWORD WINAPI LocalTransferEntry(LPVOID)
{
    char *reply = (char *)malloc(LOCAL_QUEUE_SUMMARY_MAX);
    if (reply == NULL)
        return 0;

    for (;;)
    {
        const int status = PcHelperFetchLocalQueue(reply, LOCAL_QUEUE_SUMMARY_MAX);
        if (status == 200)
        {
            TriedUnsee();

            cJSON *root = cJSON_Parse(reply);
            cJSON *jobs = root != NULL ? cJSON_GetObjectItem(root, "jobs") : NULL;
            if (jobs != NULL && jobs->type == cJSON_Array)
            {
                // Those queued on earlier polls and still on the page keep
                // their places while new ones take the free ones.
                for (cJSON *job = jobs->child; job != NULL; job = job->next)
                {
                    cJSON *jId = cJSON_GetObjectItem(job, "id");
                    if (jId != NULL && jId->type == cJSON_String)
                        TriedSee(jId->valuestring);
                }

                for (cJSON *job = jobs->child; job != NULL; job = job->next)
                {
                    LocalTransferRequest req;
                    memset(&req, 0, sizeof(req));
                    CopyJsonStr(job, "id", req.id, sizeof(req.id));
                    CopyJsonStr(job, "kind", req.kind, sizeof(req.kind));
                    CopyJsonStr(job, "name", req.name, sizeof(req.name));
                    CopyJsonStr(job, "titleId", req.titleId, sizeof(req.titleId));
                    CopyJsonStr(job, "contentType", req.contentType, sizeof(req.contentType));
                    CopyJsonStr(job, "platform", req.platform, sizeof(req.platform));
                    cJSON *jSize = cJSON_GetObjectItem(job, "size");
                    cJSON *jCount = cJSON_GetObjectItem(job, "fileCount");
                    if (jSize != NULL && jSize->type == cJSON_Number && jSize->valuedouble > 0.0)
                        req.size = (unsigned long long)jSize->valuedouble;
                    if (jCount != NULL && jCount->type == cJSON_Number && jCount->valueint > 0)
                        req.fileCount = jCount->valueint;

                    if (!GoodId(req.id) || req.kind[0] == '\0' || req.name[0] == '\0' || TriedSee(req.id))
                        continue;

                    // Over with already, and the PC was away when it ended.
                    if (RecordSays(req.id, RECORD_DONE) || RecordSays(req.id, RECORD_STOPPED))
                    {
                        Tell(req.id, RecordSays(req.id, RECORD_DONE) ? "done" : "stopped", false);
                        TriedAdd(req.id);
                        continue;
                    }

                    // ALREADY_QUEUED is a job just coming to its end, asked
                    // about again next time.
                    if (EnqueueLocalTransfer(req) == ENQUEUE_ADDED)
                    {
                        TriedAdd(req.id);
                        dprintf("[local] queued %s from the PC helper\n", LogText(req.name).c_str());
                    }
                }
            }

            // A job gone from the PC's page is forgotten, so adding it back
            // tries again without restarting Omni360.
            TriedForget(NULL);

            if (root != NULL)
                cJSON_Delete(root);
            Sleep(LOCAL_POLL_MS);
        }
        else if (status == 0)
            Sleep(2000);
        else if (status == 404)
            Sleep(30000); // older helper without local jobs
        else
            Sleep(10000);
    }
}

void StartLocalTransfer(const char *gamesPath, const char *ogPath, const char *contentPath)
{
    if (g_running)
        return;
    EnsureLock();
    SetLocalTransferPaths(gamesPath, ogPath, contentPath);
    HANDLE h = CreateThread(NULL, 0, LocalTransferEntry, NULL, 0, NULL);
    if (h != NULL)
    {
        XSetThreadProcessor(h, 5);
        CloseHandle(h);
        g_running = true;
        dprintf("[local] watching the PC helper for games queued on this PC\n");
    }
}

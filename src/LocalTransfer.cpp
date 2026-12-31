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
#include "cJSON.h"

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

#define LOCAL_QUEUE_SUMMARY_MAX (32 * 1024)
#define LOCAL_FILES_PAGE_MAX    (64 * 1024)
#define LOCAL_FILES_PAGE_LIMIT  100
#define LOCAL_SPACE_MARGIN      (64ULL * 1024 * 1024)
#define LOCAL_POLL_MS           8000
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

static LocalRunStatus DownloadOneWithRetry(const char *id, const char *rel, const char *dest,
                                           unsigned long long size, DownloadProgressFn progressFn,
                                           LocalStopFn stopFn, unsigned long long *progressBase,
                                           char *errorOut, unsigned int errorOutSize)
{
    if (stopFn != NULL && stopFn())
        return LOCAL_RUN_CANCELLED;

    if (FileExists(dest) && FileSizeOf(dest) == size)
        return LOCAL_RUN_OK;

    char url[1200];
    if (!PcHelperLocalFileUrl(id, rel, url, sizeof(url)))
    {
        SetError(errorOut, errorOutSize, "Couldn't build the PC helper URL for a file.");
        return LOCAL_RUN_FAILED;
    }
    if (!EnsureParentDirs(dest))
    {
        SetError(errorOut, errorOutSize, "Couldn't create the destination folder on the drive.");
        return LOCAL_RUN_FAILED;
    }

    int lastStatus = 0;
    for (int attempt = 0; attempt < LOCAL_HTTP_RETRIES; ++attempt)
    {
        if (stopFn != NULL && stopFn())
            return LOCAL_RUN_CANCELLED;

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
            *progressBase = have;

        const unsigned long long remaining = size > have ? (size - have) : 0;
        const int status = HttpGetToFilePlain(url, range[0] != '\0' ? range : NULL, dest,
                                              remaining, 30000, progressFn, append);
        if (progressBase != NULL)
            *progressBase = 0;

        if (status == HTTP_STATUS_CANCELLED || (stopFn != NULL && stopFn()))
            return LOCAL_RUN_CANCELLED;

        if ((status == 200 || status == 206) && FileExists(dest) && FileSizeOf(dest) == size)
            return LOCAL_RUN_OK;

        lastStatus = status;
        dprintf("[local] attempt %d/%d failed for %s (HTTP %d, have %I64u of %I64u)\n",
                attempt + 1, LOCAL_HTTP_RETRIES, rel, status, FileSizeOf(dest), size);

        // 404 means the game or file is gone on the PC: no point retrying.
        if (status == 404)
            break;

        if (attempt + 1 < LOCAL_HTTP_RETRIES)
        {
            if (!SleepCheckingStop((unsigned long)(2000 * (attempt + 1)), stopFn))
                return LOCAL_RUN_CANCELLED;
        }
    }

    if (lastStatus == 404)
        SetError(errorOut, errorOutSize, "This game is no longer on the PC.");
    else if (lastStatus == 0)
        SetError(errorOut, errorOutSize, "Lost the connection to the PC helper.");
    else
    {
        char msg[160];
        _snprintf(msg, sizeof(msg), "Couldn't copy a file from the PC (HTTP %d).", lastStatus);
        msg[sizeof(msg) - 1] = '\0';
        SetError(errorOut, errorOutSize, msg);
    }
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
        dprintf("[local] no destination for %s\n", req.name);
        SetError(errorOut, errorOutSize, "No install folder is set for this game.");
        return LOCAL_RUN_FAILED;
    }
    if (destOut != NULL && destOutSize > 0)
    {
        _snprintf(destOut, destOutSize, "%s", root);
        destOut[destOutSize - 1] = '\0';
    }

    unsigned long long freeSpace = 0;
    if (req.size > 0 && DriveFreeSpace(std::string(root), &freeSpace) && freeSpace < req.size + LOCAL_SPACE_MARGIN)
    {
        dprintf("[local] not enough room for %s\n", req.name);
        if (spaceNeeded != NULL)
            *spaceNeeded = req.size + LOCAL_SPACE_MARGIN;
        if (spaceFree != NULL)
            *spaceFree = freeSpace;
        return LOCAL_RUN_NO_SPACE;
    }

    char *pageBuf = (char *)malloc(LOCAL_FILES_PAGE_MAX);
    if (pageBuf == NULL)
    {
        SetError(errorOut, errorOutSize, "Out of memory reading the file list.");
        return LOCAL_RUN_FAILED;
    }

    // The PC helper orders each job's file list with data files first and the
    // GOD header last, so paging through in order keeps a partial copy from
    // showing up until the very last file lands.
    int totalFiles = req.fileCount > 0 ? req.fileCount : 0;
    int offset = 0;
    int filesDone = 0;
    LocalRunStatus result = LOCAL_RUN_OK;

    for (;;)
    {
        if (stopFn != NULL && stopFn())
        {
            result = LOCAL_RUN_CANCELLED;
            break;
        }

        if (phaseFn != NULL)
        {
            const float frac = totalFiles > 0 ? (float)filesDone / (float)totalFiles : -1.0f;
            phaseFn(Tr(STR_READING_THE_FILE_LIST), filesDone, totalFiles, frac);
        }

        const int status = FetchFilesPageWithRetry(req.id, offset, LOCAL_FILES_PAGE_LIMIT,
                                                   pageBuf, LOCAL_FILES_PAGE_MAX, stopFn);
        if (status == HTTP_STATUS_CANCELLED)
        {
            result = LOCAL_RUN_CANCELLED;
            break;
        }
        if (status != 200)
        {
            dprintf("[local] couldn't read file list for %s at %d (HTTP %d)\n", req.name, offset, status);
            if (status == 404)
                SetError(errorOut, errorOutSize, "This game is no longer on the PC.");
            else
                SetError(errorOut, errorOutSize, "Couldn't read the file list from the PC helper.");
            result = LOCAL_RUN_FAILED;
            break;
        }

        cJSON *pageJson = cJSON_Parse(pageBuf);
        cJSON *jTotal = pageJson != NULL ? cJSON_GetObjectItem(pageJson, "total") : NULL;
        cJSON *jFiles = pageJson != NULL ? cJSON_GetObjectItem(pageJson, "files") : NULL;
        if (jFiles == NULL || jFiles->type != cJSON_Array)
        {
            if (pageJson != NULL)
                cJSON_Delete(pageJson);
            SetError(errorOut, errorOutSize, "Couldn't read the file list from the PC helper.");
            result = LOCAL_RUN_FAILED;
            break;
        }
        if (jTotal != NULL && jTotal->type == cJSON_Number && jTotal->valueint > 0)
            totalFiles = jTotal->valueint;

        int pageCount = 0;
        for (cJSON *f = jFiles->child; f != NULL; f = f->next)
        {
            ++pageCount;
            if (stopFn != NULL && stopFn())
            {
                result = LOCAL_RUN_CANCELLED;
                break;
            }
            cJSON *jPath = cJSON_GetObjectItem(f, "path");
            cJSON *jFileSize = cJSON_GetObjectItem(f, "size");
            if (jPath == NULL || jPath->type != cJSON_String ||
                jFileSize == NULL || jFileSize->type != cJSON_Number)
                continue;

            const char *rel = folderGame ? StripGamePrefix(jPath->valuestring) : jPath->valuestring;
            char fatxRel[400];
            if (!FatxRelPath(rel, fatxRel, sizeof(fatxRel)))
            {
                dprintf("[local] bad path %s\n", jPath->valuestring);
                SetError(errorOut, errorOutSize, "A file in this game has an invalid path.");
                result = LOCAL_RUN_FAILED;
                break;
            }

            char dest[700];
            if (strcmp(req.kind, "xbla") == 0)
            {
                char fatxName[48];
                const char *base = strrchr(fatxRel, '\\');
                FatxComponent(base != NULL ? base + 1 : fatxRel, fatxName, sizeof(fatxName));
                _snprintf(dest, sizeof(dest), "%s\\%s", root, fatxName);
            }
            else
            {
                _snprintf(dest, sizeof(dest), "%s\\%s", root, fatxRel);
            }
            dest[sizeof(dest) - 1] = '\0';

            if (phaseFn != NULL)
            {
                char idxStr[16], totalStr[16], phase[64];
                _snprintf(idxStr, sizeof(idxStr), "%d", filesDone + 1);
                idxStr[sizeof(idxStr) - 1] = '\0';
                _snprintf(totalStr, sizeof(totalStr), "%d", totalFiles > 0 ? totalFiles : filesDone + 1);
                totalStr[sizeof(totalStr) - 1] = '\0';
                TrFormat(phase, sizeof(phase), STR_DOWNLOADING_FILE_OF, idxStr, totalStr);
                const float frac = totalFiles > 0 ? (float)filesDone / (float)totalFiles : -1.0f;
                phaseFn(phase, filesDone, totalFiles > 0 ? totalFiles : filesDone + 1, frac);
            }

            const unsigned long long fileSize = jFileSize->valuedouble > 0.0
                                                    ? (unsigned long long)jFileSize->valuedouble
                                                    : 0ULL;
            const LocalRunStatus fileRes = DownloadOneWithRetry(req.id, jPath->valuestring, dest, fileSize,
                                                                progressFn, stopFn, progressBase,
                                                                errorOut, errorOutSize);
            if (fileRes != LOCAL_RUN_OK)
            {
                result = fileRes;
                break;
            }
            ++filesDone;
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
        SetError(errorOut, errorOutSize, "Nothing to install from the PC helper.");
        return LOCAL_RUN_FAILED;
    }
    return result;
}

struct LocalTried
{
    char id[48];
    bool seen;
};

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

    LocalTried tried[LOCAL_TRIED_MAX];
    memset(tried, 0, sizeof(tried));

    for (;;)
    {
        const int status = PcHelperFetchLocalQueue(reply, LOCAL_QUEUE_SUMMARY_MAX);
        if (status == 200)
        {
            for (int i = 0; i < LOCAL_TRIED_MAX; ++i)
                tried[i].seen = false;

            cJSON *root = cJSON_Parse(reply);
            cJSON *jobs = root != NULL ? cJSON_GetObjectItem(root, "jobs") : NULL;
            if (jobs != NULL && jobs->type == cJSON_Array)
            {
                // Keep IDs still on the PC page marked seen so a failed or
                // cancelled job isn't re-queued in a loop.
                for (cJSON *job = jobs->child; job != NULL; job = job->next)
                {
                    cJSON *jId = cJSON_GetObjectItem(job, "id");
                    if (jId == NULL || jId->type != cJSON_String)
                        continue;
                    for (int i = 0; i < LOCAL_TRIED_MAX; ++i)
                    {
                        if (tried[i].id[0] != '\0' && strcmp(tried[i].id, jId->valuestring) == 0)
                            tried[i].seen = true;
                    }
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

                    if (req.id[0] == '\0' || req.kind[0] == '\0' || req.name[0] == '\0')
                        continue;

                    bool alreadyTried = false;
                    for (int i = 0; i < LOCAL_TRIED_MAX; ++i)
                    {
                        if (tried[i].id[0] != '\0' && strcmp(tried[i].id, req.id) == 0)
                        {
                            tried[i].seen = true;
                            alreadyTried = true;
                            break;
                        }
                    }
                    if (alreadyTried)
                        continue;

                    const EnqueueResult res = EnqueueLocalTransfer(req);
                    if (res == ENQUEUE_ADDED || res == ENQUEUE_ALREADY_QUEUED)
                    {
                        int slot = -1;
                        for (int i = 0; i < LOCAL_TRIED_MAX && slot < 0; ++i)
                            if (tried[i].id[0] == '\0' || !tried[i].seen)
                                slot = i;
                        if (slot >= 0)
                        {
                            _snprintf(tried[slot].id, sizeof(tried[slot].id), "%s", req.id);
                            tried[slot].id[sizeof(tried[slot].id) - 1] = '\0';
                            tried[slot].seen = true;
                        }
                        if (res == ENQUEUE_ADDED)
                            dprintf("[local] queued %s from the PC helper\n", req.name);
                    }
                }
            }

            // A job removed from the PC page is forgotten, so adding it back
            // tries again without restarting Omni360.
            for (int i = 0; i < LOCAL_TRIED_MAX; ++i)
                if (!tried[i].seen)
                    tried[i].id[0] = '\0';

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

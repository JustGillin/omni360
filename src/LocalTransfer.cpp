/*
FILE : LocalTransfer.cpp
PROJECT : Omni360
DESCRIPTION : copies games the PC helper prepared on its local page onto the
              console. See LocalTransfer.h.
*/

#include "LocalTransfer.h"
#include "PcHelper.h"
#include "HttpPlain.h"
#include "ArchiveOrgDLC.h" // DriveFreeSpace
#include "GameInstaller.h" // FolderGamesRoot
#include "OutputConsole.h"
#include "cJSON.h"

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

#define LOCAL_QUEUE_MAX     (256 * 1024)
#define LOCAL_SPACE_MARGIN  (64ULL * 1024 * 1024)
#define LOCAL_POLL_MS       8000
#define FATX_NAME_MAX       42

static char g_gamesPath[512];
static char g_ogPath[512];
static char g_contentPath[512];
static volatile LONG g_finished = 0;
static char g_finishedName[128];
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

bool TakeLocalTransferFinished(char *name, unsigned int nameSize)
{
    if (InterlockedCompareExchange(&g_finished, 0, 1) != 1)
        return false;
    if (name != NULL && nameSize > 0)
    {
        EnsureLock();
        EnterCriticalSection(&g_lock);
        _snprintf(name, nameSize, "%s", g_finishedName);
        name[nameSize - 1] = '\0';
        LeaveCriticalSection(&g_lock);
    }
    return true;
}

static void CopyPaths(char *games, size_t gamesSize, char *og, size_t ogSize, char *content, size_t contentSize)
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    _snprintf(games, gamesSize, "%s", g_gamesPath);
    games[gamesSize - 1] = '\0';
    _snprintf(og, ogSize, "%s", g_ogPath);
    og[ogSize - 1] = '\0';
    _snprintf(content, contentSize, "%s", g_contentPath);
    content[contentSize - 1] = '\0';
    LeaveCriticalSection(&g_lock);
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
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

static bool DownloadOne(const char *id, const char *rel, const char *dest, unsigned long long size)
{
    if (FileExists(dest) && FileSizeOf(dest) == size)
        return true;

    char url[1200];
    if (!PcHelperLocalFileUrl(id, rel, url, sizeof(url)))
        return false;
    if (!EnsureParentDirs(dest))
        return false;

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

    const int status = HttpGetToFilePlain(url, range[0] != '\0' ? range : NULL, dest, size, 30000, NULL, append);
    if (status != 200 && status != 206)
    {
        dprintf("[local] couldn't fetch %s (HTTP %d)\n", rel, status);
        return false;
    }
    if (FileSizeOf(dest) != size)
    {
        dprintf("[local] %s is %I64u bytes, expected %I64u\n", rel, FileSizeOf(dest), size);
        return false;
    }
    return true;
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

static bool InstallJob(cJSON *job)
{
    cJSON *jId = cJSON_GetObjectItem(job, "id");
    cJSON *jKind = cJSON_GetObjectItem(job, "kind");
    cJSON *jName = cJSON_GetObjectItem(job, "name");
    cJSON *jTitle = cJSON_GetObjectItem(job, "titleId");
    cJSON *jType = cJSON_GetObjectItem(job, "contentType");
    cJSON *jPlatform = cJSON_GetObjectItem(job, "platform");
    cJSON *jSize = cJSON_GetObjectItem(job, "size");
    cJSON *jFiles = cJSON_GetObjectItem(job, "files");
    if (jId == NULL || jId->type != cJSON_String || jKind == NULL || jKind->type != cJSON_String ||
        jName == NULL || jName->type != cJSON_String || jFiles == NULL || jFiles->type != cJSON_Array)
        return false;

    const char *id = jId->valuestring;
    const char *kind = jKind->valuestring;
    const char *name = jName->valuestring;
    const char *titleId = (jTitle != NULL && jTitle->type == cJSON_String) ? jTitle->valuestring : "";
    const char *contentType = (jType != NULL && jType->type == cJSON_String) ? jType->valuestring : "";
    const char *platform = (jPlatform != NULL && jPlatform->type == cJSON_String) ? jPlatform->valuestring : "";
    const unsigned long long size = (jSize != NULL && jSize->type == cJSON_Number) ? (unsigned long long)jSize->valuedouble : 0;

    char games[512], og[512], content[512];
    CopyPaths(games, sizeof(games), og, sizeof(og), content, sizeof(content));

    char root[600];
    bool folderGame = false;
    if (!DestForJob(kind, name, titleId, contentType, platform, games, og, content, root, sizeof(root), &folderGame))
    {
        dprintf("[local] no destination for %s\n", name);
        return false;
    }

    unsigned long long freeSpace = 0;
    if (size > 0 && DriveFreeSpace(std::string(root), &freeSpace) && freeSpace < size + LOCAL_SPACE_MARGIN)
    {
        dprintf("[local] not enough room for %s\n", name);
        return false;
    }

    // Data files first, GOD header last, so a partial copy never shows up.
    for (int pass = 0; pass < 2; ++pass)
    {
        for (cJSON *f = jFiles->child; f != NULL; f = f->next)
        {
            cJSON *jPath = cJSON_GetObjectItem(f, "path");
            cJSON *jFileSize = cJSON_GetObjectItem(f, "size");
            cJSON *jHeader = cJSON_GetObjectItem(f, "header");
            if (jPath == NULL || jPath->type != cJSON_String || jFileSize == NULL || jFileSize->type != cJSON_Number)
                continue;
            const bool header = jHeader != NULL && ((jHeader->type == cJSON_True) ||
                                                    (jHeader->type == cJSON_Number && jHeader->valueint != 0));
            if ((pass == 0 && header) || (pass == 1 && !header))
                continue;

            const char *rel = folderGame ? StripGamePrefix(jPath->valuestring) : jPath->valuestring;
            char fatxRel[400];
            if (!FatxRelPath(rel, fatxRel, sizeof(fatxRel)))
            {
                dprintf("[local] bad path %s\n", jPath->valuestring);
                return false;
            }
            char dest[700];
            if (strcmp(kind, "xbla") == 0)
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

            if (!DownloadOne(id, jPath->valuestring, dest, (unsigned long long)jFileSize->valuedouble))
                return false;
        }
    }

    PcHelperLocalDone(id);
    EnsureLock();
    EnterCriticalSection(&g_lock);
    _snprintf(g_finishedName, sizeof(g_finishedName), "%s", name);
    g_finishedName[sizeof(g_finishedName) - 1] = '\0';
    LeaveCriticalSection(&g_lock);
    InterlockedExchange(&g_finished, 1);
    dprintf("[local] installed %s\n", name);
    return true;
}

static DWORD WINAPI LocalTransferEntry(LPVOID)
{
    char *reply = (char *)malloc(LOCAL_QUEUE_MAX);
    if (reply == NULL)
        return 0;

    for (;;)
    {
        const int status = PcHelperFetchLocalQueue(reply, LOCAL_QUEUE_MAX);
        if (status == 200)
        {
            cJSON *root = cJSON_Parse(reply);
            cJSON *jobs = root != NULL ? cJSON_GetObjectItem(root, "jobs") : NULL;
            if (jobs != NULL && jobs->type == cJSON_Array)
            {
                for (cJSON *job = jobs->child; job != NULL; job = job->next)
                    InstallJob(job);
            }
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

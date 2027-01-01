/*
FILE : ConsoleStatus.cpp
PROJECT : Omni360
DESCRIPTION : posts live console activity to the PC helper. See ConsoleStatus.h.

Console Status: live queue, speeds and activity on the helper page.
This feature idea came from IDIR54.
*/

#include "ConsoleStatus.h"
#include "PcHelper.h"
#include "HttpPlain.h"
#include "DownloadQueue.h"
#include "GameInstaller.h"
#include "DiscWorker.h"
#include "OutputConsole.h"

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STATUS_POST_MS 3000
#define STATUS_JSON_MAX (12 * 1024)
#define STATUS_JOBS 48

static bool g_running = false;
static volatile LONG g_rescanning = 0;

void SetConsoleStatusRescanning(bool rescanning)
{
    InterlockedExchange(&g_rescanning, rescanning ? 1 : 0);
}

static void JsonEscape(const char *in, char *out, size_t outSize)
{
    size_t at = 0;
    if (outSize == 0)
        return;
    for (const unsigned char *p = (const unsigned char *)(in != NULL ? in : ""); *p != '\0' && at + 2 < outSize; ++p)
    {
        if (*p == '"' || *p == '\\')
        {
            if (at + 3 >= outSize)
                break;
            out[at++] = '\\';
            out[at++] = (char)*p;
        }
        else if (*p < 0x20)
        {
            out[at++] = ' ';
        }
        else
        {
            out[at++] = (char)*p;
        }
    }
    out[at] = '\0';
}

static int ProgressOf(const QueueJobSnapshot &job)
{
    if (job.fraction >= 0.0f)
    {
        int p = (int)(job.fraction * 100.0f + 0.5f);
        if (p < 0) p = 0;
        if (p > 100) p = 100;
        return p;
    }
    if (job.bytesTotal > 0)
        return (int)(job.bytesDone * 100 / job.bytesTotal);
    return 0;
}

static const char *KindName(QueueJobKind kind)
{
    switch (kind)
    {
    case QUEUE_JOB_GAME_INSTALL: return "Store game";
    case QUEUE_JOB_DISC_INSTALL: return "Disc install";
    case QUEUE_JOB_DLC_PACK: return "DLC or arcade";
    case QUEUE_JOB_TITLE_UPDATE: return "Title update";
    case QUEUE_JOB_HOMEBREW: return "Homebrew";
    case QUEUE_JOB_FILE: return "File job";
    case QUEUE_JOB_LOCAL_TRANSFER: return "From PC";
    }
    return "Job";
}

static const char *StateName(QueueJobState state)
{
    switch (state)
    {
    case QUEUE_ACTIVE: return "active";
    case QUEUE_WAITING: return "waiting";
    case QUEUE_PAUSED: return "paused";
    case QUEUE_FINISHED: return "finished";
    }
    return "waiting";
}

static void PhaseFromJob(const QueueJobSnapshot &job, char *phase, size_t phaseSize, char *text, size_t textSize)
{
    const char *p = "downloading";
    const char *t = "Downloading";
    if (job.kind == QUEUE_JOB_DISC_INSTALL || job.kind == QUEUE_JOB_GAME_INSTALL)
    {
        if (strstr(job.phase, "Install") != NULL || strstr(job.phase, "Convert") != NULL ||
            strstr(job.phase, "Writing") != NULL)
        {
            p = "converting";
            t = "Converting to GOD";
        }
        else if (strstr(job.phase, "Extract") != NULL || strstr(job.phase, "Unpack") != NULL)
        {
            p = "extracting";
            t = "Extracting";
        }
    }
    else if (strstr(job.phase, "Extract") != NULL || strstr(job.phase, "Unpack") != NULL ||
             strstr(job.phase, "Reading") != NULL)
    {
        p = "extracting";
        t = "Extracting";
    }
    _snprintf(phase, phaseSize, "%s", p);
    phase[phaseSize - 1] = '\0';
    _snprintf(text, textSize, "%s", job.phase[0] != '\0' ? job.phase : t);
    text[textSize - 1] = '\0';
}

static void AppendJob(char *json, size_t jsonSize, size_t *at, const QueueJobSnapshot &job, bool *first)
{
    if (job.state == QUEUE_FINISHED)
        return;
    char name[280], kind[40], state[16];
    JsonEscape(job.gameName[0] != '\0' ? job.gameName : job.title, name, sizeof(name));
    JsonEscape(KindName(job.kind), kind, sizeof(kind));
    JsonEscape(StateName(job.state), state, sizeof(state));
    const int n = _snprintf(json + *at, jsonSize - *at, "%s{\"name\":\"%s\",\"kind\":\"%s\",\"state\":\"%s\",\"progress\":%d,\"viaPc\":%s}",
                            *first ? "" : ",", name, kind, state, ProgressOf(job), job.viaPc ? "true" : "false");
    if (n > 0 && *at + (size_t)n < jsonSize)
        *at += (size_t)n;
    *first = false;
}

static void BuildStatusJson(char *json, size_t jsonSize)
{
    static QueueJobSnapshot jobs[STATUS_JOBS]; // about 36 KB: off the worker's stack, as main.cpp's are
    int count = 0;
    count += SnapshotGameJobs(jobs + count, STATUS_JOBS - count);
    count += SnapshotDiscJobs(jobs + count, STATUS_JOBS - count);
    count += SnapshotDownloadQueue(jobs + count, STATUS_JOBS - count);

    char phase[24] = "idle";
    char phaseText[80] = "Idle";
    char title[128] = "";
    int progress = 0;
    unsigned long long speed = 0;

    const QueueJobSnapshot *active = NULL;
    for (int i = 0; i < count; ++i)
    {
        if (jobs[i].state == QUEUE_ACTIVE)
        {
            active = &jobs[i];
            break;
        }
    }

    if (active != NULL)
    {
        PhaseFromJob(*active, phase, sizeof(phase), phaseText, sizeof(phaseText));
        _snprintf(title, sizeof(title), "%s", active->gameName[0] != '\0' ? active->gameName : active->title);
        progress = ProgressOf(*active);
        speed = active->bytesPerSec;
    }
    else if (InterlockedCompareExchange(&g_rescanning, 0, 0) != 0)
    {
        _snprintf(phase, sizeof(phase), "rescanning");
        _snprintf(phaseText, sizeof(phaseText), "Rescanning library");
    }
    phase[sizeof(phase) - 1] = '\0';
    phaseText[sizeof(phaseText) - 1] = '\0';
    title[sizeof(title) - 1] = '\0';

    char escPhase[32], escText[160], escTitle[280];
    JsonEscape(phase, escPhase, sizeof(escPhase));
    JsonEscape(phaseText, escText, sizeof(escText));
    JsonEscape(title, escTitle, sizeof(escTitle));

    int n = _snprintf(json, jsonSize,
                      "{\"phase\":\"%s\",\"phaseText\":\"%s\",\"title\":\"%s\",\"progress\":%d,\"consoleBytesPerSec\":%I64u,\"queue\":[",
                      escPhase, escText, escTitle, progress, speed);
    if (n < 0)
        n = 0;
    size_t at = (size_t)n;
    bool first = true;
    for (int i = 0; i < count; ++i)
        AppendJob(json, jsonSize, &at, jobs[i], &first);
    if (at + 3 < jsonSize)
    {
        json[at++] = ']';
        json[at++] = '}';
        json[at] = '\0';
    }
    else
    {
        json[jsonSize - 1] = '\0';
    }
}

static DWORD WINAPI StatusEntry(LPVOID)
{
    char *json = (char *)malloc(STATUS_JSON_MAX);
    if (json == NULL)
        return 0;
    for (;;)
    {
        char base[64], token[64];
        if (PcHelperUrl(base, sizeof(base), token, sizeof(token), NULL, 0))
        {
            BuildStatusJson(json, STATUS_JSON_MAX);
            char url[160];
            _snprintf(url, sizeof(url), "%s/pc/console/status?t=%s", base, token);
            url[sizeof(url) - 1] = '\0';
            HttpPostPlain(url, json);
        }
        Sleep(STATUS_POST_MS);
    }
}

void StartConsoleStatus()
{
    if (g_running)
        return;
    HANDLE h = CreateThread(NULL, 0, StatusEntry, NULL, 0, NULL);
    if (h != NULL)
    {
        XSetThreadProcessor(h, 5);
        CloseHandle(h);
        g_running = true;
        dprintf("[helper] posting console status to the PC helper\n");
    }
}

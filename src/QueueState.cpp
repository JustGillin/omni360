/*
FILE : QueueState.cpp
PROJECT : Omni360
DESCRIPTION : reading and writing the small text files that carry each queue's
              unfinished jobs from one run to the next. See QueueState.h.
*/

#include "QueueState.h"
#include "Behind.h"
#include "OutputConsole.h"

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

// Larger than any queue this writes - 32 jobs of a few hundred bytes - and
// small enough that a file which isn't one of ours is refused rather than
// read into memory.
#define QUEUE_STATE_FILE_MAX (256 * 1024)

static void TempPathFor(const char *path, char *out, size_t outSize)
{
    _snprintf(out, outSize, "%s.tmp", path);
    out[outSize - 1] = '\0';
}

static bool WriteStateFile(const char *path, const char *text)
{
    char temp[600];
    TempPathFor(path, temp, sizeof(temp));

    // Written beside the real file and renamed over it, so a console switched
    // off mid-write leaves the old queue rather than half a new one.
    FILE *f = fopen(temp, "wb");
    if (f == NULL)
    {
        dprintf("[queue] couldn't write %s\n", temp);
        return false;
    }

    const size_t n = strlen(text);
    const bool written = (fwrite(text, 1, n, f) == n);
    if (fclose(f) != 0 || !written)
    {
        dprintf("[queue] couldn't finish writing %s\n", temp);
        remove(temp);
        return false;
    }

    remove(path); // rename won't replace an existing file
    if (rename(temp, path) != 0)
    {
        dprintf("[queue] couldn't put %s into place\n", path);
        remove(temp);
        return false;
    }

    return true;
}

// What's to be done to each file next: its new text, or its removal. One a
// queue.
struct WaitingState
{
    const char *path;
    char *text;  // NULL to remove it
    bool any;    // whether there's anything to do
};
#define WAITING_STATES 4
struct WaitingStates
{
    CRITICAL_SECTION lock;
    WaitingState at[WAITING_STATES];
    WaitingStates()
    {
        InitializeCriticalSection(&lock);
        memset(at, 0, sizeof(at));
    }
};
static WaitingStates g_waiting;

static void WriteWaiting(void *with)
{
    WaitingState &w = *(WaitingState *)with;
    EnterCriticalSection(&g_waiting.lock);
    char *text = w.text;
    const bool any = w.any;
    w.text = NULL;
    w.any = false;
    LeaveCriticalSection(&g_waiting.lock);
    if (!any)
        return; // a newer one was already written in its place
    if (text != NULL)
        WriteStateFile(w.path, text);
    else
        remove(w.path);
    free(text);
}

// text is this function's from here on; NULL removes the file.
static void WriteBehind(const char *path, char *text)
{
    WaitingState *slot = NULL;
    EnterCriticalSection(&g_waiting.lock);
    for (int i = 0; i < WAITING_STATES && slot == NULL; ++i)
    {
        if (g_waiting.at[i].path == NULL || strcmp(g_waiting.at[i].path, path) == 0)
            slot = &g_waiting.at[i];
    }
    if (slot != NULL)
    {
        slot->path = path;
        free(slot->text);
        slot->text = text;
        slot->any = true;
    }
    LeaveCriticalSection(&g_waiting.lock);
    if (slot != NULL)
        RunBehind(WriteWaiting, slot);
}

void WriteQueueStateFile(const char *path, const char *text)
{
    const size_t size = strlen(text) + 1;
    char *copy = (char *)malloc(size);
    if (copy == NULL)
    {
        dprintf("[queue] no memory to write %s\n", path);
        return;
    }
    memcpy(copy, text, size);
    WriteBehind(path, copy);
}

char *ReadQueueStateFile(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return NULL;

    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (size <= 0 || size > QUEUE_STATE_FILE_MAX)
    {
        if (size > QUEUE_STATE_FILE_MAX)
            dprintf("[queue] ignoring %s - %ld bytes is not one of ours\n", path, size);
        fclose(f);
        return NULL;
    }

    char *text = (char *)malloc((size_t)size + 1);
    if (text == NULL)
    {
        fclose(f);
        return NULL;
    }

    const size_t got = fread(text, 1, (size_t)size, f);
    fclose(f);
    text[got] = '\0';
    return text;
}

void DeleteQueueStateFile(const char *path)
{
    WriteBehind(path, NULL);
}

bool NextQueueStateLine(char **at, char **key, char **value)
{
    char *line = *at;

    for (;;)
    {
        if (line == NULL || *line == '\0')
        {
            *at = line;
            return false;
        }

        // The line ends at the next break, whichever kind it is.
        char *end = line;
        while (*end != '\0' && *end != '\n' && *end != '\r')
            end++;

        char *next = end;
        while (*next == '\n' || *next == '\r')
            next++;
        *end = '\0';

        if (*line == '\0' || *line == '#')
        {
            line = next;
            continue;
        }

        char *equals = strchr(line, '=');
        if (equals != NULL)
        {
            *equals = '\0';
            *value = equals + 1;
        }
        else
        {
            *value = end; // the empty string at the line's end
        }

        *key = line;
        *at = next;
        return true;
    }
}

// ---------------------------------------------------------------------------
// What was put back at launch - see QueueState.h
// ---------------------------------------------------------------------------

static int g_restoredFinished = 0;
static int g_restoredFailed = 0;

void NoteRestoredRecord(bool failed)
{
    g_restoredFinished++;
    if (failed)
        g_restoredFailed++;
}

void TakeRestoredTally(int *finished, int *failed)
{
    if (finished != NULL)
        *finished = g_restoredFinished;
    if (failed != NULL)
        *failed = g_restoredFailed;

    g_restoredFinished = 0;
    g_restoredFailed = 0;
}

void AppendQueueStateText(char *buffer, size_t size, size_t *at, const char *format, ...)
{
    if (*at + 1 >= size)
        return;

    va_list args;
    va_start(args, format);
    const int n = _vsnprintf(buffer + *at, size - *at - 1, format, args);
    va_end(args);

    // This toolchain returns -1 rather than the length it wanted when the
    // text doesn't fit, and doesn't terminate what it did write.
    *at = (n < 0) ? size - 1 : *at + (size_t)n;
    buffer[*at] = '\0';
}

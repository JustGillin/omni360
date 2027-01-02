/*
FILE : Behind.cpp
PROJECT : Omni360
DESCRIPTION : the thread for the small jobs the page mustn't wait on. See
              Behind.h.
*/

#include "Behind.h"
#include "LibraryCache.h"
#include "SystemLink.h"
#include "OutputConsole.h"

#include <xtl.h>

#define BEHIND_MOST 64

struct Behind
{
    CRITICAL_SECTION lock;
    HANDLE wake;   // one was added
    HANDLE idle;   // signalled while there are none
    HANDLE thread;
    BehindJob jobs[BEHIND_MOST];
    void *with[BEHIND_MOST];
    int first, count;
    bool working;
    Behind() : wake(NULL), idle(NULL), thread(NULL), first(0), count(0), working(false)
    {
        InitializeCriticalSection(&lock);
    }
};
static Behind g_behind;

static DWORD WINAPI BehindEntry(LPVOID)
{
    for (;;)
    {
        BehindJob job = NULL;
        void *with = NULL;
        EnterCriticalSection(&g_behind.lock);
        if (g_behind.count > 0)
        {
            job = g_behind.jobs[g_behind.first];
            with = g_behind.with[g_behind.first];
            g_behind.first = (g_behind.first + 1) % BEHIND_MOST;
            g_behind.count--;
        }
        g_behind.working = job != NULL;
        if (job == NULL)
            SetEvent(g_behind.idle);
        LeaveCriticalSection(&g_behind.lock);

        if (job != NULL)
            job(with);
        else
            WaitForSingleObject(g_behind.wake, INFINITE);
    }
}

// Under the lock.
static bool ThreadThere()
{
    if (g_behind.thread != NULL)
        return true;
    if (g_behind.wake == NULL)
        g_behind.wake = CreateEvent(NULL, FALSE, FALSE, NULL);
    if (g_behind.idle == NULL)
        g_behind.idle = CreateEvent(NULL, TRUE, TRUE, NULL);
    if (g_behind.wake == NULL || g_behind.idle == NULL)
        return false;
    g_behind.thread = CreateThread(NULL, 128 * 1024, BehindEntry, NULL, CREATE_SUSPENDED, NULL);
    if (g_behind.thread == NULL)
        return false;
    // Beside the library's reads: off the UI's core, and clear of XAudio2's.
    XSetThreadProcessor(g_behind.thread, 2);
    ResumeThread(g_behind.thread);
    return true;
}

void RunBehind(BehindJob job, void *with)
{
    bool given = false;
    EnterCriticalSection(&g_behind.lock);
    if (ThreadThere() && g_behind.count < BEHIND_MOST)
    {
        const int at = (g_behind.first + g_behind.count) % BEHIND_MOST;
        g_behind.jobs[at] = job;
        g_behind.with[at] = with;
        g_behind.count++;
        ResetEvent(g_behind.idle);
        given = true;
    }
    LeaveCriticalSection(&g_behind.lock);
    if (given)
        SetEvent(g_behind.wake);
    else
        job(with);
}

void SayDone(volatile long *done)
{
    MemoryBarrier();
    *done = 1;
}

bool IsDone(const volatile long *done)
{
    if (*done == 0)
        return false;
    MemoryBarrier();
    return true;
}

bool FinishBehind(unsigned long ms)
{
    EnterCriticalSection(&g_behind.lock);
    const bool any = g_behind.thread != NULL && (g_behind.count > 0 || g_behind.working);
    LeaveCriticalSection(&g_behind.lock);
    return !any || WaitForSingleObject(g_behind.idle, ms) == WAIT_OBJECT_0;
}

void FinishWriting()
{
    FinishLibraryCacheWrite(5000);
    if (!FinishBehind(5000))
        dprintf("[behind] still busy after 5 s; leaving anyway\n");
    SystemLinkSettled(); // leaving in order isn't the console stopping
    LogFlush();
}

// Host stand-in for the XDK's xtl.h, for tools/test_multidisc.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef unsigned long DWORD;
typedef void *HANDLE;
typedef int BOOL;
typedef void *LPVOID;

#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif

#define WAIT_OBJECT_0 0
#define INFINITE 0xFFFFFFFF
#define CREATE_SUSPENDED 0x00000004
#define WINAPI
#define __cdecl

typedef struct _CRITICAL_SECTION
{
    int unused;
} CRITICAL_SECTION;

static inline void InitializeCriticalSection(CRITICAL_SECTION *cs) { (void)cs; }
static inline void EnterCriticalSection(CRITICAL_SECTION *cs) { (void)cs; }
static inline void LeaveCriticalSection(CRITICAL_SECTION *cs) { (void)cs; }
static inline HANDLE CreateEvent(void *a, BOOL b, BOOL c, void *d)
{
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    return (HANDLE)(intptr_t)1;
}
static inline BOOL SetEvent(HANDLE h)
{
    (void)h;
    return TRUE;
}
static inline BOOL ResetEvent(HANDLE h)
{
    (void)h;
    return TRUE;
}
static inline DWORD WaitForSingleObject(HANDLE h, DWORD ms)
{
    (void)h;
    (void)ms;
    return WAIT_OBJECT_0;
}
static inline HANDLE CreateThread(void *a, DWORD b, DWORD (*fn)(LPVOID), LPVOID p, DWORD f, DWORD *id)
{
    (void)a;
    (void)b;
    (void)fn;
    (void)p;
    (void)f;
    (void)id;
    return NULL; // LibraryCache then writes on the caller's thread
}
static inline DWORD ResumeThread(HANDLE h)
{
    (void)h;
    return 0;
}
static inline void XSetThreadProcessor(HANDLE h, DWORD p)
{
    (void)h;
    (void)p;
}
static inline DWORD GetTickCount(void) { return 0; }
static inline DWORD GetLastError(void) { return 0; }
static inline BOOL DeleteFileA(const char *path) { return unlink(path) == 0; }
static inline BOOL MoveFileA(const char *from, const char *to) { return rename(from, to) == 0; }

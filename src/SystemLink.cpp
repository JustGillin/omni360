/*
FILE : SystemLink.cpp
PROJECT : Omni360
DESCRIPTION : Silta360's plugin, for System Link over the internet: loaded
              with Omni360, and asked how it's doing. See SystemLink.h.
*/

#include "SystemLink.h"
#include "Launch.h"        // StartSystemModule, DevicePathOf
#include "OutputConsole.h" // dprintf

#include <xtl.h>
#include <stdio.h>
#include <string.h>

extern "C" LONG XexGetModuleHandle(PSZ moduleName, PHANDLE outHandle);
extern "C" BOOLEAN MmIsAddressValid(PVOID address);

// Beside Omni360's own files from just before the plugin is loaded until the
// console has stayed up with it.
#define STARTING_MARKER "SystemLink.starting"

static volatile LONG g_starting = 0; // the marker is there, and is this run's

// ---------------------------------------------------------------------------
// Loading it
// ---------------------------------------------------------------------------

static bool ModuleLoaded(const char *name)
{
    HANDLE module = NULL;
    return XexGetModuleHandle((PSZ)name, &module) >= 0 && module != NULL;
}

bool SystemLinkRunning()
{
    return ModuleLoaded(SYSTEM_LINK_PLUGIN);
}

bool SystemLinkStartCut()
{
    char marker[600];
    OwnDataPath(STARTING_MARKER, marker, sizeof(marker), false);
    return g_starting == 0 && GetFileAttributesA(marker) != (DWORD)-1;
}

void SystemLinkSettled()
{
    if (InterlockedExchange(&g_starting, 0) != 0)
        ForgetSystemLinkStart();
}

void ForgetSystemLinkStart()
{
    char marker[600];
    OwnDataPath(STARTING_MARKER, marker, sizeof(marker), false);
    DeleteFileA(marker);
}

// On the drive itself before this returns, as what it's for is the console
// stopping the moment after.
static bool WriteMarker()
{
    char folder[512], marker[600];
    OwnDataFolder(folder, sizeof(folder), false);
    OwnDataPath(STARTING_MARKER, marker, sizeof(marker), false);
    CreateDirectoryA(folder, NULL);
    HANDLE file = CreateFileA(marker, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_WRITE_THROUGH, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(file, "1", 1, &wrote, NULL) && wrote == 1 && FlushFileBuffers(file);
    CloseHandle(file);
    return ok;
}

SystemLinkStart StartSystemLink(const char *path)
{
    if (SystemLinkRunning())
    {
        dprintf("[system link] Silta360 is loaded already\n");
        return SYSTEM_LINK_ALREADY;
    }
    if (ModuleLoaded("Nova.xex"))
    {
        dprintf("[system link] Aurora's Nova is loaded - not adding Silta360\n");
        return SYSTEM_LINK_NOVA;
    }
    if (!DashLaunchLoaded())
    {
        dprintf("[system link] DashLaunch isn't loaded: no Silta360\n");
        return SYSTEM_LINK_NO_DASHLAUNCH;
    }
    char device[128]; // as long as StartSystemModule takes
    if (!DevicePathOf(path, device, sizeof(device)))
    {
        dprintf("[system link] no device path for the plugin's folder\n");
        return SYSTEM_LINK_FAILED;
    }
    // Without the marker a console that stops here would stop at every start.
    if (!WriteMarker())
    {
        dprintf("[system link] couldn't write %s - not loading Silta360\n", STARTING_MARKER);
        return SYSTEM_LINK_FAILED;
    }
    InterlockedExchange(&g_starting, 1);

    const DWORD from = GetTickCount();
    DWORD status = 0;
    const bool answered = StartSystemModule(device, &status, "system link");
    const bool loaded = SystemLinkRunning();
    dprintf("[system link] Silta360: status %08lX, now loaded: %s, %lu ms\n", (unsigned long)status,
            loaded ? "yes" : "no", (unsigned long)(GetTickCount() - from));
    // An answer, and nothing loaded: there's nothing left to go wrong. With no
    // answer it may be loading yet.
    if (!loaded && answered)
        SystemLinkSettled();
    return loaded ? SYSTEM_LINK_STARTED : SYSTEM_LINK_FAILED;
}

// ---------------------------------------------------------------------------
// Asking it
// ---------------------------------------------------------------------------
//
// The plugin has no exports to ask for. Its image holds one table, found by
// its first 16 bytes, with the functions an app may call: Silta360's
// src/control.h, version 1 of it.

#define CONTROL_VERSION 1

typedef LONG (*ControlRequest)(const char *command);
typedef LONG (*ControlState)(void *out, DWORD bytes);

struct ControlTable
{
    char magic[16];
    DWORD self; // its own address
    DWORD version;
    ControlRequest request;
    ControlState state;
};
static const char kControlMagic[17] = "Silta360 control";

// What state() fills in, as far as is used here: it copies no more than it's
// given room for, and only ever grows at its end.
struct ControlAnswer
{
    DWORD bytes;
    DWORD inRoom;
    DWORD relaysUp, relays;
    DWORD peers;
    DWORD framesOut, framesIn, framesDropped;
    DWORD clockFromNetwork, unixTime;
    DWORD automatic;
    DWORD inLobby;
    DWORD titleId;
    char room[80];
    BYTE notUsed[1544]; // the room's players, the relays, and the games others host
    DWORD noticeSeen;
};

// The kernel's record of a loaded module, as far as its image.
struct ModuleRecord
{
    LIST_ENTRY links[3];
    PVOID ntHeaders;
    BYTE *image;     // 0x1C
    DWORD imageSize; // 0x20
};

static bool InImage(const ModuleRecord &module, const void *address, DWORD size)
{
    const BYTE *at = (const BYTE *)address;
    return at >= module.image && at + size <= module.image + module.imageSize;
}

static bool IsControlTable(const ModuleRecord &module, const ControlTable *table)
{
    return memcmp(table->magic, kControlMagic, sizeof(table->magic)) == 0 && table->self == (DWORD)table &&
           table->version == CONTROL_VERSION && InImage(module, (const void *)table->request, 4) &&
           InImage(module, (const void *)table->state, 4);
}

// The table of the plugin that's loaded now. Looked for once, as nothing
// unloads the plugin but a restart; a plugin without one isn't searched again.
static const ControlTable *FindControlTable()
{
    HANDLE handle = NULL;
    if (XexGetModuleHandle((PSZ)SYSTEM_LINK_PLUGIN, &handle) < 0 || handle == NULL)
        return NULL;
    const ModuleRecord &module = *(const ModuleRecord *)handle;
    static const ControlTable *found = NULL;
    static const BYTE *searched = NULL;
    if (found != NULL && searched == module.image)
        return IsControlTable(module, found) ? found : NULL;
    if (searched == module.image)
        return NULL;
    searched = module.image;
    found = NULL;

    const DWORD page = 4096;
    DWORD first;
    memcpy(&first, kControlMagic, sizeof(first));
    bool readable = false;
    for (DWORD at = 0; at + sizeof(ControlTable) <= module.imageSize; at += 4)
    {
        // A page at a time, and the one after it, which a table may run into.
        if (at % page == 0)
            readable = MmIsAddressValid(module.image + at) &&
                       (at + page >= module.imageSize || MmIsAddressValid(module.image + at + page));
        if (!readable || *(const DWORD *)(module.image + at) != first)
            continue;
        const ControlTable *table = (const ControlTable *)(module.image + at);
        if (IsControlTable(module, table))
        {
            found = table;
            break;
        }
    }
    dprintf("[system link] Silta360's controls: %s\n", found != NULL ? "found" : "not found - another version's?");
    return found;
}

bool GetSystemLinkStatus(SystemLinkStatus *out)
{
    memset(out, 0, sizeof(*out));
    const ControlTable *table = FindControlTable();
    if (table == NULL)
        return false;
    static ControlAnswer answer; // the drawing thread's
    memset(&answer, 0, sizeof(answer));
    if (table->state(&answer, sizeof(answer)) < 0)
        return false;
    out->automatic = answer.automatic != 0;
    // bytes is what the plugin filled in: one from before the notice has none.
    out->noticeSeen = answer.noticeSeen != 0 || answer.bytes < sizeof(answer);
    out->inRoom = answer.inRoom != 0;
    out->relaysUp = (int)answer.relaysUp;
    out->players = (int)answer.peers;
    memcpy(out->room, answer.room, sizeof(out->room));
    out->room[sizeof(out->room) - 1] = '\0';
    return true;
}

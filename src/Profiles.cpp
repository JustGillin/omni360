/*
FILE : Profiles.cpp
PROJECT : Omni360
DESCRIPTION : Lists the console's profiles and signs one in - see Profiles.h.
*/

#include "Profiles.h"
#include "OutputConsole.h"
#include "PngDecode.h"
#include <xtl.h>
#include <stdio.h>
#include <string.h>

// xkelib's layout, packed: 0x17C and 0x188 bytes.
#pragma pack(push, 1)
struct XamAccountInfo
{
    DWORD reserved;
    DWORD liveFlags;
    WCHAR gamertag[0x10];
    XUID xuidOnline;
    DWORD cachedUserFlags;
    DWORD onlineServiceNetworkId;
    BYTE passcode[4];
    char onlineDomain[0x14];
    char onlineKerberosRealm[0x18];
    BYTE onlineKey[0x10];
    char userPassportMembername[0x72];
    char userPassportPassword[0x20];
    char ownerPassportMembername[0x72];
};
struct ProfileEnumResult
{
    XUID xuidOffline;
    XamAccountInfo account;
    DWORD deviceId;
};
#pragma pack(pop)
C_ASSERT(sizeof(XamAccountInfo) == 0x17C);
C_ASSERT(sizeof(ProfileEnumResult) == 0x188);

extern "C"
{
    // Device 0 is every device.
    DWORD XamProfileCreateEnumerator(DWORD deviceId, PHANDLE enumerator);
    DWORD XamProfileEnumerate(HANDLE enumerator, DWORD flags, ProfileEnumResult *result, PXOVERLAPPED overlapped);
    DWORD XamUserLogon(const XUID *users, DWORD flags, PXOVERLAPPED overlapped);
}

// XAMUSERLOGON_ADDUSERS | NOPOPUPNOTIFICATION | ALLOWUSERSWITHREQUIREDMESSAGE,
// the value Freestyle Dash passes. The values are xkelib's and Xenia's,
// which agree.
#define XAM_LOGON_ADD_USERS          0x00000004
#define XAM_LOGON_NO_POPUP           0x00000020
#define XAM_LOGON_ALLOW_REQUIRED_MSG 0x00000400

int ListProfiles(ProfileEntry *out, int max)
{
    HANDLE enumerator = NULL;
    const DWORD created = XamProfileCreateEnumerator(0, &enumerator);
    if (created != ERROR_SUCCESS || enumerator == NULL)
    {
        dprintf("[profile] couldn't list profiles: %08lX\n", (unsigned long)created);
        return 0;
    }

    static bool logged = false;
    int count = 0;
    ProfileEnumResult result;
    while (count < max)
    {
        memset(&result, 0, sizeof(result));
        if (XamProfileEnumerate(enumerator, 0, &result, NULL) != ERROR_SUCCESS)
            break;
        if (result.xuidOffline == INVALID_XUID)
            continue;

        ProfileEntry &entry = out[count];
        entry.xuid = result.xuidOffline;
        // Gamertags are ASCII; anything else shows as '?' rather than
        // being cut in half.
        int i = 0;
        for (; i < PROFILE_GAMERTAG_SIZE - 1 && result.account.gamertag[i] != 0; ++i)
        {
            const WCHAR c = result.account.gamertag[i];
            entry.gamertag[i] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
        }
        entry.gamertag[i] = '\0';
        // Once a session: whether each is linked to a Live account - an
        // online XUID that isn't 0 - for telling which can try Live (#29).
        if (!logged)
            dprintf("[profile] %s: offline %016llX, online %016llX, live flags %08lX\n", entry.gamertag,
                    entry.xuid, (unsigned long long)result.account.xuidOnline,
                    (unsigned long)result.account.liveFlags);
        ++count;
    }
    logged = true;
    CloseHandle(enumerator);
    return count;
}

// An STFS package's header: the thumbnail's size at 0x1712, the PNG itself
// at 0x171A, room for 0x3D00 bytes.
#define STFS_THUMB_SIZE_AT 0x1712
#define STFS_THUMB_AT      0x171A
#define STFS_THUMB_MAX     0x3D00

bool ReadProfilePicture(unsigned long long xuid, unsigned long **pixels, unsigned long *width,
                        unsigned long *height)
{
    *pixels = NULL;
    // Profiles live in Content\<XUID>\FFFE07D1\00010000\<XUID> on the hard
    // drive, a FAT32 USB drive, or an Xbox-formatted one (UsbMu).
    static const char *const kDrives[] = { "Hdd1:", "Usb0:", "Usb1:", "Usb2:", "UsbMu0:", "UsbMu1:", "UsbMu2:" };
    static unsigned char header[STFS_THUMB_AT + STFS_THUMB_MAX];
    for (int d = 0; d < (int)(sizeof(kDrives) / sizeof(kDrives[0])); ++d)
    {
        char path[96];
        _snprintf(path, sizeof(path), "%s\\Content\\%016llX\\FFFE07D1\\00010000\\%016llX", kDrives[d], xuid, xuid);
        path[sizeof(path) - 1] = '\0';
        HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (file == INVALID_HANDLE_VALUE)
            continue;
        DWORD read = 0;
        const BOOL ok = ReadFile(file, header, sizeof(header), &read, NULL);
        CloseHandle(file);
        if (!ok || read < STFS_THUMB_AT)
            continue;
        const unsigned long size = ((unsigned long)header[STFS_THUMB_SIZE_AT] << 24) |
                                   ((unsigned long)header[STFS_THUMB_SIZE_AT + 1] << 16) |
                                   ((unsigned long)header[STFS_THUMB_SIZE_AT + 2] << 8) |
                                   (unsigned long)header[STFS_THUMB_SIZE_AT + 3];
        if (size == 0 || size > STFS_THUMB_MAX || STFS_THUMB_AT + size > read)
            continue;
        const char *error = NULL;
        if (PngDecodeToArgb(header + STFS_THUMB_AT, size, pixels, width, height, &error))
            return true;
        dprintf("[profile] %016llX's picture on %s didn't decode: %s\n", xuid, kDrives[d], error);
    }
    return false;
}

bool AnyoneSignedIn()
{
    for (DWORD user = 0; user < XUSER_MAX_COUNT; ++user)
    {
        if (XUserGetSigninState(user) != eXUserSigninState_NotSignedIn)
            return true;
    }
    return false;
}

bool AnyoneOnLive()
{
    for (DWORD user = 0; user < XUSER_MAX_COUNT; ++user)
    {
        if (XUserGetSigninState(user) == eXUserSigninState_SignedInToLive)
            return true;
    }
    return false;
}

bool SignInProfile(unsigned long long xuid)
{
    // Only one that's still on a drive: XAM's answer for a missing one
    // isn't something to find out at every start.
    ProfileEntry profiles[32];
    const int count = ListProfiles(profiles, 32);
    const char *gamertag = NULL;
    for (int i = 0; i < count && gamertag == NULL; ++i)
    {
        if (profiles[i].xuid == xuid)
            gamertag = profiles[i].gamertag;
    }
    if (gamertag == NULL)
    {
        dprintf("[profile] %016llX isn't on any drive - not signing in\n", xuid);
        return false;
    }

    int slot = -1;
    for (DWORD user = 0; user < XUSER_MAX_COUNT && slot < 0; ++user)
    {
        if (XUserGetSigninState(user) == eXUserSigninState_NotSignedIn)
            slot = (int)user;
    }
    if (slot < 0)
    {
        dprintf("[profile] every slot is signed in already\n");
        return false;
    }

    XUID users[XUSER_MAX_COUNT] = { INVALID_XUID, INVALID_XUID, INVALID_XUID, INVALID_XUID };
    users[slot] = xuid;
    const DWORD result = XamUserLogon(users, XAM_LOGON_ADD_USERS | XAM_LOGON_NO_POPUP | XAM_LOGON_ALLOW_REQUIRED_MSG, NULL);
    dprintf("[profile] signing in %s to slot %d: %08lX\n", gamertag, slot, (unsigned long)result);
    return result == ERROR_SUCCESS;
}

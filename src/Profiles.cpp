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

// Signing out: REMOVEUSERS | OFFLINEONLY | NOPOPUPNOTIFICATION. xamp.h's
// values; the Blades dashboard also logs users out with REMOVEUSERS. The
// XUIDs are offline ones, as ListProfiles reads them (on Live, XUserGetXUID
// reports the online XUID instead).
#define XAM_LOGON_OFFLINE_ONLY       0x00000001
#define XAM_LOGON_REMOVE_USERS       0x00000008

// XAM applies a logon after the call returns even without an OVERLAPPED, so
// the slots can't be read as final on the line after it.
#define SWITCH_WAIT_MS 5000
#define SWITCH_POLL_MS 50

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

bool SignInProfile(unsigned long long xuid, const char *listed)
{
    // Only one that's still on a drive: XAM's answer for a missing one
    // isn't something to find out at every start.
    ProfileEntry profiles[32];
    const int count = listed == NULL ? ListProfiles(profiles, 32) : 0;
    const char *gamertag = listed;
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
    const DWORD started = GetTickCount();
    const DWORD result = XamUserLogon(users, XAM_LOGON_ADD_USERS | XAM_LOGON_NO_POPUP | XAM_LOGON_ALLOW_REQUIRED_MSG, NULL);
    dprintf("[profile] signing in %s to slot %d: %08lX, %lu ms\n", gamertag, slot, (unsigned long)result,
            (unsigned long)(GetTickCount() - started));
    return result == ERROR_SUCCESS;
}

static unsigned long long SlotOfflineXuid(DWORD user)
{
    if (XUserGetSigninState(user) == eXUserSigninState_NotSignedIn)
        return INVALID_XUID;
    XUSER_SIGNIN_INFO info;
    if (XUserGetSigninInfo(user, XUSER_GET_SIGNIN_INFO_OFFLINE_XUID_ONLY, &info) == ERROR_SUCCESS &&
        info.xuid != INVALID_XUID)
        return info.xuid;
    XUID xuid = INVALID_XUID;
    if (XUserGetXUID(user, &xuid) != ERROR_SUCCESS)
        return INVALID_XUID;
    return xuid;
}

bool SignedInOfflineXuid(unsigned long user, unsigned long long *xuid)
{
    const unsigned long long offline = SlotOfflineXuid(user);
    if ((offline >> 60) != 0xE) // an online one is 0009...
        return false;
    *xuid = offline;
    return true;
}

bool SwitchToProfile(unsigned long long xuid, const char *listed)
{
    if (xuid == INVALID_XUID)
        return false;

    XUID toRemove[XUSER_MAX_COUNT];
    int signedCount = 0, chosenSlot = -1;
    for (DWORD user = 0; user < XUSER_MAX_COUNT; ++user)
    {
        toRemove[user] = SlotOfflineXuid(user);
        if (XUserGetSigninState(user) != eXUserSigninState_NotSignedIn)
        {
            ++signedCount;
            if (toRemove[user] == xuid)
                chosenSlot = (int)user;
        }
    }
    // Already the only one signed in: Home already shows it.
    if (signedCount == 1 && chosenSlot >= 0)
        return true;

    if (signedCount > 0)
    {
        // Signed-in slots whose offline XUID couldn't be read would survive
        // REMOVEUSERS and hold slot 0; don't start a switch over them.
        bool missingXuid = false;
        for (int i = 0; i < XUSER_MAX_COUNT; ++i)
        {
            if (toRemove[i] == INVALID_XUID && XUserGetSigninState((DWORD)i) != eXUserSigninState_NotSignedIn)
                missingXuid = true;
        }
        if (missingXuid)
        {
            dprintf("[profile] switch refused: a signed-in slot didn't give its XUID\n");
            return false;
        }

        const DWORD out = XamUserLogon(toRemove,
                                       XAM_LOGON_REMOVE_USERS | XAM_LOGON_OFFLINE_ONLY | XAM_LOGON_NO_POPUP, NULL);
        dprintf("[profile] switching to %016llX: signing out %d user(s): %08lX\n", xuid, signedCount,
                (unsigned long)out);
        if (out != ERROR_SUCCESS)
            return false;

        const DWORD started = GetTickCount();
        while (AnyoneSignedIn() && GetTickCount() - started < SWITCH_WAIT_MS)
            Sleep(SWITCH_POLL_MS);
        if (AnyoneSignedIn())
        {
            dprintf("[profile] switch to %016llX: old profiles still signed in after %d ms\n",
                    xuid, (int)SWITCH_WAIT_MS);
            return false;
        }
    }

    if (!SignInProfile(xuid, listed))
        return false;

    const DWORD started = GetTickCount();
    while (GetTickCount() - started < SWITCH_WAIT_MS)
    {
        bool in = false;
        for (DWORD user = 0; user < XUSER_MAX_COUNT && !in; ++user)
            in = SlotOfflineXuid(user) == xuid;
        if (in)
            return true;
        Sleep(SWITCH_POLL_MS);
    }
    // Asked for and accepted by XAM: let it finish rather than opening the
    // console's screen over a sign-in already on its way.
    dprintf("[profile] switch to %016llX: sign-in still pending after %d ms\n", xuid, (int)SWITCH_WAIT_MS);
    return true;
}

#ifndef PROFILES_H
#define PROFILES_H

// ---------------------------------------------------------------------------
// Profiles on the console, and signing one in without the Guide
// ---------------------------------------------------------------------------
//
// Auto sign-in the way Aurora does it: a profile is picked once in Settings,
// and Omni360 signs it in at every start when nobody is signed in yet - no
// sign-in screen, nothing to press.
//
// None of this is in the XDK's headers, but xapilib.lib - linked already -
// exports all three XAM calls by name, so there are no ordinals to get
// wrong. Signatures and the enumerator's structure are xkelib's; the sign-in
// is Freestyle Dash's own ForcePlayerSignIn (Tools/Generic/xboxtools.cpp),
// from the team that went on to write Aurora: the profile's offline XUID in
// one of four slots, the rest INVALID_XUID, and flags 0x424.

#define PROFILE_GAMERTAG_SIZE 16 // 15 characters and the terminator

struct ProfileEntry
{
    unsigned long long xuid; // offline XUID, E000...
    char gamertag[PROFILE_GAMERTAG_SIZE];
};

// The profiles on every connected drive, up to max. Returns how many.
int ListProfiles(ProfileEntry *out, int max);

// Signs the profile in to the first free controller slot. False when it
// isn't on any drive, every slot is taken, or XAM refused - the log says
// which. listed is its gamertag, from a caller that has just listed the
// drives: without it they're listed here to look for it, which is 0.4 s of
// the 0.7 it took with six profiles (2026-12-31).
bool SignInProfile(unsigned long long xuid, const char *listed = 0);

// Switches to a profile from the drives: signs out whoever is signed in now
// and signs the chosen one in to the first free slot (slot 0 once nobody is
// left). Nothing happens when it is already the only one signed in. False
// when XAM refused, or the old profiles didn't sign out in time - then none
// of the chosen sign-in was asked for, so the caller can open the console's
// own sign-in screen. Once the chosen sign-in is asked for it returns true,
// even if XAM is still finishing it. listed is as SignInProfile's.
bool SwitchToProfile(unsigned long long xuid, const char *listed = 0);

// The offline XUID of whoever is signed in as user - what the drives' profiles
// are known by - straight from XAM: listing them reads every profile on every
// drive, two seconds of it at a start with the drive busy (2026-12-31). False
// when nobody is, or XAM only gives an online one.
bool SignedInOfflineXuid(unsigned long user, unsigned long long *xuid);

// The profile's gamer picture without signing it in: the PNG in its profile
// file's header (an STFS package's thumbnail, 64x64), from whichever drive
// holds it. ARGB pixels for PngFree, or false - not found, or the file is
// open because the profile is signed in.
bool ReadProfilePicture(unsigned long long xuid, unsigned long **pixels, unsigned long *width,
                        unsigned long *height);

// True when any profile is signed in.
bool AnyoneSignedIn();

// True when any profile is signed in to Xbox Live - or to what stands in for
// it on the console (Insignia, a stealth server), which the system reports
// the same way.
bool AnyoneOnLive();

#endif

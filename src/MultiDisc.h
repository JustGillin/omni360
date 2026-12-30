#ifndef MULTI_DISC_H
#define MULTI_DISC_H

// ---------------------------------------------------------------------------
// Multi-disc games: disc suffixes, grouping, and which disc to start
// ---------------------------------------------------------------------------
//
// Portable helpers with no Xbox headers, so tools/test_multidisc can run them
// on a PC. The library scan still lists every disc; grouping into one tile
// happens afterwards, and only when Settings → Library → Group multi-disc
// games is on.
//
// Two entries are discs of one game when they share a title ID, aren't the
// same disc, and either
//  - both headers say they're one disc of several, whatever they're called:
//    "Lost Odyssey" and "LO_D2" are discs 1 and 2 of 4; or
//  - a header doesn't say (ISO2GOD and others leave it blank), and their
//    names match once "Disc 2", "Play Disc" and the like come off.
// Never on the title ID alone: GTA IV and Episodes from Liberty City share
// one, and so can a modded copy of a game.

#define DISC_HINT_NONE    0
#define DISC_HINT_PLAY    1
#define DISC_HINT_INSTALL 2
#define DISC_HINT_CONTENT 3

// Content types that can be discs of a set. Arcade, indie and homebrew never
// group this way.
#define MULTI_DISC_CONTENT_GOD      0x00007000UL
#define MULTI_DISC_CONTENT_XBOX     0x00005000UL

// What a name or folder says about one disc.
struct DiscNameInfo
{
    unsigned char discNumber; // 1-based, 0 if the name doesn't say
    unsigned char hint;       // DISC_HINT_*
    bool hadSuffix;           // a Disc/Disk/DVD/CD token, or Play/Install Disc
};

// One library entry, as grouping sees it. The strings are the entry's own,
// not copies: comparing thousands of them would be slow otherwise.
struct MultiDiscEntry
{
    unsigned long titleId;
    unsigned long contentType;
    unsigned char discNumber;
    unsigned char discCount; // as the header has it: above 1, a disc of a set
    unsigned char discHint;
    bool alone;              // never a disc of anything, whatever it says
    const char *displayName;
    const char *path;
};

// Trailing "Disc 1", "- Disc 1", "(Disc 1)", "[Disc 1]", "DVD1", "CD 1",
// "Play Disc", "Install Disc" go. Unchanged if nothing would be left.
void StripDiscSuffix(char *name);

// The same, into out, without changing name.
void StrippedDiscName(const char *name, char *out, unsigned long outSize);

// Disc number and Play/Install/Content hint from a display name or a folder
// name ("Disc 2", "GTA V (Install Disc)").
void ParseDiscName(const char *name, DiscNameInfo *out);

// The last part of an Xbox path, for ParseDiscName on a folder.
const char *MultiDiscLastPart(const char *path);

// Fills in what the header leaves out - the disc's number, and whether it's
// the Play or Install disc - from the display name, then from the folder.
// discCount stays as the header has it.
void ApplyDiscNameFallback(MultiDiscEntry *entry);

// Whether a and b are two discs of one game - see the top of this file.
bool MultiDiscCanGroup(const MultiDiscEntry &a, const MultiDiscEntry &b);

// Which set each of count entries belongs to: set[i] is the index of the
// first entry of its set, i itself for one that starts a set or is on its
// own. A set has each disc once, so a second release of a game is a set of
// its own.
void MultiDiscAssignSets(const MultiDiscEntry *entries, int count, int *set);

// Rank for the default highlight: Play ahead of Install/Content, then the
// lowest disc number. Lower is better.
int MultiDiscPlayRank(unsigned char discNumber, unsigned char hint);

// Settings → Library → Group multi-disc games, from the group-multidisc:
// value as GetSettingsPath returns it. Off only for "off"; missing, "yes",
// "on" and anything else (including a value under 3 characters, which
// GetSettingsPath ignores) leave grouping on.
bool MultiDiscGroupingSettingOn(const char *value);

#endif

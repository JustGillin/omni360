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
// Two entries group only when they share a non-zero title ID, are Xbox 360
// or Original Xbox games, are not distinct standalones that happen to share
// that ID (GTA IV and Episodes from Liberty City), and either both headers
// say they belong to a set of several discs or their names match once a
// trailing Disc/Disk/DVD/CD token is stripped.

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

// One library entry, as the grouping predicate sees it.
struct MultiDiscEntry
{
    unsigned long titleId;
    unsigned long contentType;
    unsigned long mediaId;
    unsigned char discNumber;
    unsigned char discCount;
    unsigned char discHint;
    bool folder;
    char displayName[256];
    char path[512];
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

// Fill missing discNumber / discCount / discHint from the display name, then
// from the folder or package path. ISO2GOD packages often leave the STFS
// disc bytes at 0.
void ApplyDiscNameFallback(MultiDiscEntry *entry);

// STFS metadata: media ID at 0x354, disc number and count at 0x366/0x367.
// headerLen is how many bytes were read. False if the buffer is too short.
bool ParseStfsDiscFields(const unsigned char *header, unsigned long headerLen, unsigned long *mediaId,
                         unsigned char *discNumber, unsigned char *discCount);

// XEX2 optional header 0x00040006: MediaID, TitleID, DiscNum, DiscsInSet.
// False if this isn't a readable XEX2 execution header.
bool ParseXexDiscFields(const unsigned char *xex, unsigned long xexLen, unsigned long *titleId,
                        unsigned long *mediaId, unsigned char *discNumber, unsigned char *discCount);

// Whether a and b are discs of one game. distinctStandalone is true when
// Omni360 already treats them as two games that share a title ID (covers
// listed by name). Never groups on title ID alone.
bool MultiDiscCanGroup(const MultiDiscEntry &a, const MultiDiscEntry &b, bool distinctStandalone);

// Rank for the default highlight: Play ahead of Install/Content, then the
// lowest disc number. Lower is better.
int MultiDiscPlayRank(unsigned char discNumber, unsigned char hint);

// Settings → Library → Group multi-disc games, from the group-multidisc:
// value as GetSettingsPath returns it. Off only for "off"; missing, "yes",
// "on" and anything else (including a value under 3 characters, which
// GetSettingsPath ignores) leave grouping on.
bool MultiDiscGroupingSettingOn(const char *value);

// True when path looks like it is still on a mounted drive: a non-empty
// path whose first part is a drive alias. The caller still checks the file.
bool MultiDiscPathLooksMounted(const char *path);

#endif

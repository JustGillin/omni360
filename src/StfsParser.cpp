/*
FILE : StfsParser.cpp
PROJECT : Omni360
DESCRIPTION : reads Title ID / display name / box-art icon directly out of
              installed STFS content packages, and enumerates installed
              titles from the console's Content folder. Offsets are from the
              Free60 wiki's STFS page (Metadata Version 1 only - Version 2 is
              TV/series content and isn't relevant to games/DLC).

NOT compiled or tested on real hardware - see the fork's plan notes. The
Display Name encoding in particular is genuinely ambiguous between sources
(see DecodeDisplayName below) and is one of the first things worth verifying
against your own installed games once this builds.
*/

#include "StfsParser.h"
#include "ScanProgress.h" // a library read's progress, issue #21
#include "FolderGames.h"  // an extracted game left in a content folder, issue #46
#include "MultiDisc.h"    // disc numbers ISO2GOD left at 0, from the name

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned long ReadBE32(const unsigned char *p)
{
    return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) |
           ((unsigned long)p[2] << 8) | (unsigned long)p[3];
}

// True if these bytes are well-formed UTF-8 AND contain at least one
// multi-byte sequence.
//
// Used to recognise a package whose UTF-16 Display Name field actually holds
// UTF-8 BYTES widened one-per-unit - confirmed on real titles, where a
// trademark sign was stored as the three units 00E2 0084 00A2 rather than as
// the single unit 2122.
//
// The multi-byte requirement is what makes this safe to act on. Plain ASCII
// passes UTF-8 validation trivially and says nothing either way, so it is
// excluded. Genuine Latin-1 text is very unlikely to validate: an accented
// character sitting on its own is an invalid lead byte or a stray
// continuation byte, and fails immediately. Something that validates AND has
// a real multi-byte sequence in it is UTF-8 that lost its encoding somewhere,
// not a coincidence.
static bool LooksLikeWidenedUtf8(const unsigned char *bytes, int len)
{
    bool sawMultiByte = false;
    int i = 0;

    while (i < len)
    {
        unsigned char b = bytes[i];
        int extra;

        if (b < 0x80)
        {
            i++;
            continue;
        }
        else if ((b & 0xE0) == 0xC0) extra = 1;
        else if ((b & 0xF0) == 0xE0) extra = 2;
        else if ((b & 0xF8) == 0xF0) extra = 3;
        else return false; // stray continuation or invalid lead byte

        if (i + extra >= len)
            return false; // truncated sequence

        for (int k = 1; k <= extra; ++k)
        {
            if ((bytes[i + k] & 0xC0) != 0x80)
                return false;
        }

        sawMultiByte = true;
        i += 1 + extra;
    }

    return sawMultiByte;
}

// Codepoints a display name plausibly holds when judging an encoding. CJK
// Unified Ideographs, Hangul syllables, kana and CJK/fullwidth punctuation are
// the non-Latin ranges real titles use. Deliberately left out: surrogates and
// Private Use (where misread UTF-8 byte pairs often land), C1 controls,
// and CJK Extension A (0x3400-0x4DBF) - ASCII capitals A-M sit in 0x41-0x4D, so
// pairs of ordinary ASCII letters land there.
static bool IsPlausibleNameUnit(unsigned long cp)
{
    return (cp >= 0x20 && cp <= 0x7E) ||      // printable ASCII
           (cp >= 0xA0 && cp <= 0x24F) ||     // Latin-1 text and Latin extended
           (cp >= 0x2013 && cp <= 0x2027) ||  // dashes, curly quotes, bullet, ellipsis
           (cp >= 0x25A0 && cp <= 0x26FF) ||  // geometric shapes and stars
           (cp >= 0x3000 && cp <= 0x30FF) ||  // CJK punctuation, hiragana, katakana
           (cp >= 0x4E00 && cp <= 0x9FFF) ||  // CJK unified ideographs
           (cp >= 0xAC00 && cp <= 0xD7A3) ||  // Hangul syllables
           (cp >= 0xFF01 && cp <= 0xFF9F);    // fullwidth forms, halfwidth katakana
}

// True if the buffer is a non-empty run of plausible UTF-16BE code units
// followed by a pair-aligned 00 00 terminator and nothing but zero padding to
// the end of the field. A real UTF-16BE name can hold a NUL byte inside a unit
// (an ASCII letter's high byte, or the low byte of a codepoint like U+4E00), so
// the terminator has to be found on two-byte boundaries, not at the first NUL.
static bool CleanUtf16Units(const unsigned char *raw, int rawLen)
{
    int termAt = -1;

    for (int i = 0; i + 1 < rawLen; i += 2)
    {
        const unsigned long cp = ((unsigned long)raw[i] << 8) | raw[i + 1];
        if (cp == 0)
        {
            termAt = i;
            break;
        }
        if (!IsPlausibleNameUnit(cp))
            return false;
    }

    if (termAt <= 0)
        return false; // no terminator pair inside the field, or nothing before it

    for (int i = termAt; i < rawLen; ++i)
    {
        if (raw[i] != 0)
            return false; // bytes after the terminator: not clean zero padding
    }

    return true;
}

// Display Name is documented as UTF-8 by the Free60 wiki, but established
// STFS tooling (Modio, Velocity, Horizon) has historically treated it as
// UTF-16BE. Rather than bet on either, detect per-field:
// - Starting with a 00 XX unit is ASCII-range UTF-16BE (a non-empty narrow
//   string never starts with a NUL byte). Widened UTF-8 starts that way too
//   and is sorted out below.
// - Narrow bytes that are valid multi-byte UTF-8 stay narrow UTF-8.
// - Otherwise, when the bytes also read as clean UTF-16BE units, take UTF-16BE
//   if the narrow view is not clean zero-padded printable ASCII, or if other
//   text fields in the package are UTF-16BE (packageUtf16). The pure-ASCII
//   overlap matters both ways: CJK units with both bytes below 0x80 are pure
//   ASCII bytes (U+6230 U+722D U+6A5F U+5668 is "b0r-j_Vh"), yet an English
//   title pairs into CJK ranges too: "Oblivion" is 4F62 6C69 7669 6F6E.
//   Without UTF-16BE evidence elsewhere in the package, a clean ASCII string
//   stays ASCII rather than turn into CJK.
//
// Both paths now produce real UTF-8, which is what this buffer is declared to
// hold and what GameListUI's Utf8ToWide expects. The UTF-16BE branch used to
// clamp to Latin-1 and emit '?' for anything else; see the comment on that
// branch for what that cost. Characters outside the BMP still become '?',
// which is a limit of the WCHAR conversion downstream rather than this
// function, and does not arise for title names in practice.
static void DecodeDisplayName(const unsigned char *raw, int rawLen, char *out, int outSize,
                              bool packageUtf16)
{
    bool looksUtf16BE = false;

    if (rawLen >= 2 && raw[0] == 0x00 && raw[1] != 0x00)
    {
        looksUtf16BE = true;
    }
    else if (rawLen >= 2)
    {
        int narrowLen = 0;
        while (narrowLen < rawLen && raw[narrowLen] != '\0')
            ++narrowLen;

        // LooksLikeWidenedUtf8 is a byte validator: true here means the narrow
        // view already is multi-byte UTF-8 (the masks Utf8ToWide reads with).
        if (!LooksLikeWidenedUtf8(raw, narrowLen))
        {
            if (CleanUtf16Units(raw, rawLen))
            {
                bool narrowCleanPad = true;
                for (int i = narrowLen; i < rawLen; ++i)
                {
                    if (raw[i] != 0)
                    {
                        narrowCleanPad = false;
                        break;
                    }
                }

                bool narrowPrintableAscii = true;
                for (int i = 0; i < narrowLen; ++i)
                {
                    if (raw[i] < 0x20 || raw[i] > 0x7E)
                    {
                        narrowPrintableAscii = false;
                        break;
                    }
                }

                if (!narrowCleanPad || !narrowPrintableAscii || packageUtf16)
                    looksUtf16BE = true;
            }
        }
    }

    int o = 0;

    if (looksUtf16BE)
    {
        // Two different things get stored in this field, and they need
        // opposite handling.
        //
        // Normally each unit is a real codepoint and has to be encoded to
        // UTF-8, since that is what this buffer is - GameListUI's Utf8ToWide
        // decodes it later. An older version instead wrote "(hi == 0) ?
        // (char)lo : '?'", which destroyed everything above 0x7F: a codepoint
        // over 0xFF became '?' outright, and one between 0x80 and 0xFF was
        // written as a lone byte that is not valid UTF-8 at all.
        //
        // But some packages store UTF-8 BYTES here, widened one per unit.
        // Confirmed on this library: a trademark sign arrives as the three
        // units 00E2 0084 00A2 - which is UTF-8's E2 84 A2 - rather than as
        // the single unit 2122. Encoding those three "codepoints" is
        // technically correct and gives the wrong answer, because they were
        // never codepoints. That is what turned "Spider-Man(TM)" into
        // mojibake, and why the old lossy code accidentally looked right here:
        // writing raw bytes collapsed the widening straight back.
        //
        // So: if every unit fits in a byte and those bytes are well-formed
        // UTF-8 with a genuine multi-byte sequence in them, take them as the
        // UTF-8 they already are. Otherwise encode each unit properly.
        int unitCount = 0;
        unsigned long units[64];

        for (int i = 0; i + 1 < rawLen && unitCount < 64; i += 2)
        {
            unsigned long cp = ((unsigned long)raw[i] << 8) | raw[i + 1];
            if (cp == 0)
                break;
            units[unitCount++] = cp;
        }

        bool allFitInAByte = true;
        for (int u = 0; u < unitCount; ++u)
        {
            if (units[u] > 0xFF)
            {
                allFitInAByte = false;
                break;
            }
        }

        if (allFitInAByte && unitCount > 0)
        {
            unsigned char asBytes[64];
            for (int u = 0; u < unitCount; ++u)
                asBytes[u] = (unsigned char)units[u];

            if (LooksLikeWidenedUtf8(asBytes, unitCount))
            {
                for (int u = 0; u < unitCount && o + 1 < outSize; ++u)
                    out[o++] = (char)asBytes[u];

                out[o] = '\0';
                return;
            }
        }

        for (int i = 0; i + 1 < rawLen && o + 1 < outSize; i += 2)
        {
            unsigned long cp = ((unsigned long)raw[i] << 8) | raw[i + 1];

            if (cp == 0)
                break;

            // Surrogates only carry meaning in pairs, and a paired value lands
            // outside the BMP where Utf8ToWide substitutes '?' regardless. Not
            // worth decoding for a title name.
            if (cp >= 0xD800 && cp <= 0xDFFF)
            {
                out[o++] = '?';
                continue;
            }

            if (cp < 0x80)
            {
                out[o++] = (char)cp;
            }
            else if (cp < 0x800)
            {
                if (o + 2 >= outSize)
                    break; // truncate on a whole character, never mid-sequence
                out[o++] = (char)(0xC0 | (cp >> 6));
                out[o++] = (char)(0x80 | (cp & 0x3F));
            }
            else
            {
                if (o + 3 >= outSize)
                    break;
                out[o++] = (char)(0xE0 | (cp >> 12));
                out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                out[o++] = (char)(0x80 | (cp & 0x3F));
            }
        }
    }
    else
    {
        for (int i = 0; i < rawLen && o + 1 < outSize; ++i)
        {
            if (raw[i] == '\0')
                break;
            out[o++] = (char)raw[i];
        }
    }

    out[o] = '\0';
}

// Whether an embedded thumbnail starts with a magic number D3DX can actually
// decode.
//
// This gate is not cosmetic. GOD conversion tools have a long history of
// leaving the thumbnail field zeroed or garbage despite a nonzero declared
// size - thumbnails aren't needed for gameplay, so plenty of converters don't
// bother - and feeding those bytes straight to
// D3DXCreateTextureFromFileInMemoryEx crashed the GPU hard enough to need a
// cold boot. Confirmed the hard way earlier in this project.
//
// It accepted PNG only until now. D3DX decodes JPEG too, and a package whose
// art happens to be JPEG would have been refused for no reason - one candidate
// for why a few titles come out blank. Widening it keeps the protection that
// matters (a known-good magic, not merely a nonzero size) while removing a
// restriction nothing justified.
static bool ImageMagicLooksDecodable(const unsigned char *data)
{
    static const unsigned char PNG[8]  = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    static const unsigned char JPEG[3] = {0xFF, 0xD8, 0xFF};

    if (memcmp(data, PNG, sizeof(PNG)) == 0)
        return true;

    if (memcmp(data, JPEG, sizeof(JPEG)) == 0)
        return true;

    return false;
}

// True if another text slot in this header proves the package uses UTF-16BE:
// a slot starting with 00 XX (never the first bytes of a non-empty narrow
// string) that holds clean UTF-16BE. Slots past actuallyRead aren't read.
static bool PackageUsesUtf16BE(const unsigned char *header, long actuallyRead)
{
    // The other locale Display Name slots: 17 more 0x80-byte slots after the
    // first, ending where Display Description starts at 0x0D11.
    for (long off = 0x0491; off < 0x0D11; off += 0x80)
    {
        if (off + 0x80 > actuallyRead)
            break;
        if (header[off] == 0x00 && header[off + 1] != 0x00 && CleanUtf16Units(header + off, 0x80))
            return true;
    }

    // Publisher Name (0x1611) and Title Name (0x1691), 0x80 bytes each.
    const long otherNames[2] = {0x1611, 0x1691};
    for (int i = 0; i < 2; ++i)
    {
        const long off = otherNames[i];
        if (off + 0x80 <= actuallyRead &&
            header[off] == 0x00 && header[off + 1] != 0x00 && CleanUtf16Units(header + off, 0x80))
            return true;
    }

    return false;
}

// The same, from the start of a package already in memory - up to 0x971A
// bytes of it; fewer gives fewer of its parts. outInfo is cleared first.
bool StfsParseTitleInfo(const unsigned char *header, unsigned long length, StfsTitleInfo *outInfo)
{
    memset(outInfo, 0, sizeof(StfsTitleInfo));
    if (length < 4 || (memcmp(header, "CON ", 4) != 0 && memcmp(header, "LIVE", 4) != 0 &&
                        memcmp(header, "PIRS", 4) != 0))
        return false;
    const long actuallyRead = (long)length;

    // Only require enough bytes for what's actually needed to identify the
    // title (through Display Name, ending at 0x491) - NOT through the
    // thumbnail fields. GOD header files in particular can be much smaller
    // than a full DLC/game package's header and may carry no thumbnail data
    // at all; the earlier version of this check required room for the
    // Thumbnail Image Size field too, which silently rejected otherwise
    // perfectly valid, smaller headers as "not a real package."
    if (actuallyRead < 0x0491)
        return false;

    unsigned long metadataVersion = ReadBE32(header + 0x0348);

    // Version 1 vs 2 only changes the layout AFTER offset 0x03B1 (Series/
    // Season ID for TV content, and a smaller max thumbnail size) - Content
    // Type (0x0344), Title ID (0x0360), and Display Name (0x0411) are at
    // identical offsets in both, so both are readable the same way. An
    // earlier version of this function rejected all v2 metadata outright on
    // the wrong assumption that v2 only ever meant TV/series content; in
    // practice plenty of ordinary GOD game packages use v2 too (confirmed
    // against a real console's Games-on-Demand library this session), so
    // that was silently discarding valid titles.
    unsigned long maxThumbSize = (metadataVersion == 2) ? 0x3D00 : 0x4000;

    outInfo->contentType = ReadBE32(header + 0x0344);
    outInfo->titleId = ReadBE32(header + 0x0360);

    // The execution info: media ID at 0x354, disc number and the set's disc
    // count at 0x366/0x367 (as GodConvert writes them).
    ParseStfsDiscFields(header, actuallyRead, &outInfo->mediaId, &outInfo->discNumber, &outInfo->discCount);
    outInfo->discHint = DISC_HINT_NONE;

    DecodeDisplayName(header + 0x0411, 0x80, outInfo->displayName, sizeof(outInfo->displayName),
                      PackageUsesUtf16BE(header, actuallyRead));

    // ISO2GOD and some other converters leave the disc bytes at 0. The
    // display name often still says "Disc 2" or "Play Disc".
    {
        MultiDiscEntry hint;
        memset(&hint, 0, sizeof(hint));
        hint.mediaId = outInfo->mediaId;
        hint.discNumber = outInfo->discNumber;
        hint.discCount = outInfo->discCount;
        strncpy(hint.displayName, outInfo->displayName, sizeof(hint.displayName) - 1);
        ApplyDiscNameFallback(&hint);
        outInfo->discNumber = hint.discNumber;
        outInfo->discCount = hint.discCount;
        outInfo->discHint = hint.discHint;
    }

    // Only look for a thumbnail if the file actually extends that far - a
    // small header (common for GOD packages) may not have this section at
    // all, and reading past actuallyRead would be uninitialized memory.
    unsigned long thumbSize = 0;
    if (actuallyRead >= 0x1716 + 4)
    {
        thumbSize = ReadBE32(header + 0x1716); // Title Thumbnail Image Size
        if (thumbSize > maxThumbSize)
            thumbSize = maxThumbSize; // clamp to this version's documented max in case of a bogus value
    }

    // The second embedded image. The two sit next to each other in the
    // metadata - sizes at 0x1712/0x1716, images at 0x171A/0x571A - and
    // READ_SIZE (0x971A) is exactly 0x571A + 0x4000, so this one is already
    // in the buffer: reading it costs no extra I/O at all.
    unsigned long contentThumbSize = 0;
    if (actuallyRead >= 0x1712 + 4)
    {
        contentThumbSize = ReadBE32(header + 0x1712); // Thumbnail Image Size
        if (contentThumbSize > maxThumbSize)
            contentThumbSize = maxThumbSize;
    }

    // Each image has to clear three separate gates: a plausible declared
    // size, bounds against how much of the header this file actually yielded,
    // and a magic number D3DX can decode. See ImageMagicLooksDecodable for
    // why the last one is not optional.

    // Shortest magic the helper accepts; at or under this it cannot be an image.
    const unsigned long MIN_IMAGE_BYTES = 8;

    if (thumbSize > MIN_IMAGE_BYTES && (long)(0x571A + thumbSize) <= actuallyRead &&
        ImageMagicLooksDecodable(header + 0x571A))
    {
        outInfo->titleThumbnail = (unsigned char *)malloc(thumbSize);
        if (outInfo->titleThumbnail != NULL)
        {
            memcpy(outInfo->titleThumbnail, header + 0x571A, thumbSize);
            outInfo->titleThumbnailSize = thumbSize;
        }
    }

    // Same magic gate for the content thumbnail, for exactly the same reason -
    // a converter that zeroed one field very plausibly zeroed both.
    if (contentThumbSize > MIN_IMAGE_BYTES && (long)(0x171A + contentThumbSize) <= actuallyRead &&
        ImageMagicLooksDecodable(header + 0x171A))
    {
        outInfo->contentThumbnail = (unsigned char *)malloc(contentThumbSize);
        if (outInfo->contentThumbnail != NULL)
        {
            memcpy(outInfo->contentThumbnail, header + 0x171A, contentThumbSize);
            outInfo->contentThumbnailSize = contentThumbSize;
        }
    }

    return true;
}

bool StfsReadTitleInfo(const char *packagePath, StfsTitleInfo *outInfo)
{
    memset(outInfo, 0, sizeof(StfsTitleInfo));

    FILE *f = fopen(packagePath, "rb");
    if (f == NULL)
        return false;

    unsigned char magic[4];
    if (fread(magic, 1, 4, f) != 4)
    {
        fclose(f);
        return false;
    }

    bool validMagic = (memcmp(magic, "CON ", 4) == 0) ||
                      (memcmp(magic, "LIVE", 4) == 0) ||
                      (memcmp(magic, "PIRS", 4) == 0);

    if (!validMagic)
    {
        fclose(f);
        return false;
    }

    // Everything we care about (Version 1 metadata + the title thumbnail)
    // lives within the first 0x971A bytes regardless of the package's real,
    // potentially multi-GB, total size.
    const long READ_SIZE = 0x971A;
    unsigned char *header = (unsigned char *)malloc(READ_SIZE);
    if (header == NULL)
    {
        fclose(f);
        return false;
    }

    fseek(f, 0, SEEK_SET);
    long actuallyRead = (long)fread(header, 1, READ_SIZE, f);
    fclose(f);

    const bool parsed = StfsParseTitleInfo(header, (unsigned long)actuallyRead, outInfo);
    free(header);
    return parsed;
}

void StfsFreeTitleInfo(StfsTitleInfo *info)
{
    if (info->titleThumbnail != NULL)
    {
        free(info->titleThumbnail);
        info->titleThumbnail = NULL;
    }

    if (info->contentThumbnail != NULL)
    {
        free(info->contentThumbnail);
        info->contentThumbnail = NULL;
    }
}

bool IsGameContentType(unsigned long contentType)
{
    switch (contentType)
    {
    // The last four were written a digit short - 0x0000D000 for Arcade
    // Title - so arcade games, demos and indie games were never found.
    case 0x00001000: // Xbox 360 Title
    case 0x00004000: // Installed Game
    case 0x00005000: // Xbox Original / Xbox Title
    case 0x00007000: // Game on Demand
    case 0x00080000: // Game Demo
    case 0x000A0000: // Game Title
    case 0x000D0000: // Arcade Title
    case 0x000E0000: // XNA (Indie Games)
        return true;
    default:
        return false;
    }
}

bool IsIndieGame(unsigned long titleId, unsigned long contentType)
{
    return titleId == INDIE_GAMES_TITLE_ID && contentType == INDIE_GAMES_CONTENT_TYPE;
}

// An indie game's save: XNA games keep theirs as CON packages of content type
// 0x000E0000 under the indie games' title ID, named whatever the game likes
// ("AlliedAssaultSquadronSave", "dbz") - a game's content type, so they were
// listed as games. The games themselves are 0x00000002 there (IsIndieGame).
static bool IsIndieSave(unsigned long titleId, unsigned long contentType)
{
    return titleId == INDIE_GAMES_TITLE_ID && contentType == 0x000E0000;
}

void FreeInstalledGames(InstalledGame *games, int count)
{
    for (int i = 0; i < count; ++i)
    {
        if (games[i].titleThumbnail != NULL)
            free(games[i].titleThumbnail);
        if (games[i].contentThumbnail != NULL)
            free(games[i].contentThumbnail);

        if (games[i].otherDiscs != NULL)
            free(games[i].otherDiscs);

        games[i].titleThumbnail = NULL;
        games[i].titleThumbnailSize = 0;
        games[i].contentThumbnail = NULL;
        games[i].contentThumbnailSize = 0;
        games[i].otherDiscs = NULL;
        games[i].otherDiscCount = 0;
    }
}

// A content-type folder's name as the type it holds: eight hex digits, e.g.
// "00007000". False for anything else.
static bool ContentTypeFromFolderName(const char *name, unsigned long *outType)
{
    if (strlen(name) != 8)
        return false;

    char *end = NULL;
    unsigned long type = strtoul(name, &end, 16);
    if (end == NULL || *end != '\0')
        return false;

    *outType = type;
    return true;
}

int EnumerateInstalledGames(const char *contentBasePath, InstalledGame *outGames, int maxGames,
                            void printFunction(const char *_format, ...))
{
    const DWORD startedAt = GetTickCount();

    int count = 0;
    int titleFoldersSeen = 0;
    int contentTypeFoldersSeen = 0;
    int contentTypeFoldersSkipped = 0;
    int packageFilesSeen = 0;

    char titleSearchPattern[512];
    _snprintf(titleSearchPattern, sizeof(titleSearchPattern), "%s\\*", contentBasePath);

    WIN32_FIND_DATAA titleFindData;
    HANDLE hTitleFind = FindFirstFileA(titleSearchPattern, &titleFindData);
    if (hTitleFind == INVALID_HANDLE_VALUE)
    {
        printFunction("ERROR: could not list %s\n", contentBasePath);
        return 0;
    }

    do
    {
        if (!(titleFindData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            continue;
        if (strcmp(titleFindData.cFileName, ".") == 0 || strcmp(titleFindData.cFileName, "..") == 0)
            continue;
        if (count >= maxGames)
            break;

        titleFoldersSeen++;

        char titleDir[512];
        _snprintf(titleDir, sizeof(titleDir), "%s\\%s", contentBasePath, titleFindData.cFileName);

        char contentTypeSearchPattern[512];
        _snprintf(contentTypeSearchPattern, sizeof(contentTypeSearchPattern), "%s\\*", titleDir);

        WIN32_FIND_DATAA ctFindData;
        HANDLE hCtFind = FindFirstFileA(contentTypeSearchPattern, &ctFindData);
        if (hCtFind == INVALID_HANDLE_VALUE)
            continue;

        // Every package in a game folder is read: a multi-disc game's discs
        // sit side by side in it, and two games can share a title ID. The
        // library folds discs together and drops second copies.
        unsigned long folderTitleId = 0;
        const bool indieTitle = ContentTypeFromFolderName(titleFindData.cFileName, &folderTitleId) &&
                                folderTitleId == INDIE_GAMES_TITLE_ID;

        do
        {
            if (!(ctFindData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                continue;
            if (strcmp(ctFindData.cFileName, ".") == 0 || strcmp(ctFindData.cFileName, "..") == 0)
                continue;

            contentTypeFoldersSeen++;

            // DLC, title updates, avatar items, themes... - none of them can
            // be the game, so don't open them to find that out.
            unsigned long folderType = 0;
            if (!ContentTypeFromFolderName(ctFindData.cFileName, &folderType) ||
                !(IsGameContentType(folderType) || (indieTitle && folderType == INDIE_GAMES_CONTENT_TYPE)) ||
                (indieTitle && folderType == 0x000E0000)) // indie games' saves (IsIndieSave)
            {
                contentTypeFoldersSkipped++;
                continue;
            }

            char contentTypeDir[512];
            _snprintf(contentTypeDir, sizeof(contentTypeDir), "%s\\%s", titleDir, ctFindData.cFileName);

            char packageSearchPattern[512];
            _snprintf(packageSearchPattern, sizeof(packageSearchPattern), "%s\\*", contentTypeDir);

            // An extracted game copied straight into the content folder -
            // default.xex beside its files, as modded games such as Rock
            // Band 3 Deluxe are installed (issue #46): a folder game. Its
            // loose files aren't packages, so they aren't logged as ones.
            char looseExe[600];
            _snprintf(looseExe, sizeof(looseExe), "%s\\default.xex", contentTypeDir);
            looseExe[sizeof(looseExe) - 1] = '\0';
            const DWORD looseAttrs = GetFileAttributesA(looseExe);
            const bool extractedHere =
                looseAttrs != (DWORD)-1 && !(looseAttrs & FILE_ATTRIBUTE_DIRECTORY);
            if (extractedHere && count < maxGames)
            {
                const int found = EnumerateFolderGames(contentTypeDir, outGames + count, maxGames - count, 0,
                                                       printFunction);
                printFunction("  %s -> an extracted game, %d found\n", contentTypeDir, found);
                count += found;
            }

            WIN32_FIND_DATAA pkgFindData;
            HANDLE hPkgFind = FindFirstFileA(packageSearchPattern, &pkgFindData);
            if (hPkgFind == INVALID_HANDLE_VALUE)
                continue;

            do
            {
                if (pkgFindData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                    continue; // Games-on-Demand-style split package folder - known gap, see header comment

                packageFilesSeen++;

                char packagePath[512];
                _snprintf(packagePath, sizeof(packagePath), "%s\\%s", contentTypeDir, pkgFindData.cFileName);

                StfsTitleInfo info;
                if (StfsReadTitleInfo(packagePath, &info))
                {
                    // Successes aren't logged: each line is a write to the
                    // log file, and a library is dozens of them. A package in
                    // a game folder that isn't a game is worth a line.
                    const bool indie = IsIndieGame(info.titleId, info.contentType);
                    const bool game =
                        (IsGameContentType(info.contentType) && !IsIndieSave(info.titleId, info.contentType)) || indie;
                    if (!game)
                        printFunction("  %s -> contentType=%08lX in a game folder, skipped\n",
                                      packagePath, info.contentType);

                    if (game && count < maxGames)
                    {
                        InstalledGame *g = &outGames[count];
                        memset(g, 0, sizeof(*g));
                        g->titleId = info.titleId;
                        g->contentType = info.contentType;
                        g->mediaId = info.contentType == 0x00005000 ? 0 : info.mediaId;
                        g->discNumber = info.discNumber;
                        g->discCount = info.discCount;
                        g->discHint = info.discHint;
                        strncpy(g->displayName, info.displayName, sizeof(g->displayName) - 1);
                        g->displayName[sizeof(g->displayName) - 1] = '\0';
                        strncpy(g->packagePath, packagePath, sizeof(g->packagePath) - 1);
                        g->packagePath[sizeof(g->packagePath) - 1] = '\0';
                        g->folder = false;
                        {
                            MultiDiscEntry hint;
                            memset(&hint, 0, sizeof(hint));
                            hint.titleId = g->titleId;
                            hint.contentType = g->contentType;
                            hint.mediaId = g->mediaId;
                            hint.discNumber = g->discNumber;
                            hint.discCount = g->discCount;
                            hint.discHint = g->discHint;
                            strncpy(hint.displayName, g->displayName, sizeof(hint.displayName) - 1);
                            strncpy(hint.path, g->packagePath, sizeof(hint.path) - 1);
                            ApplyDiscNameFallback(&hint);
                            g->discNumber = hint.discNumber;
                            g->discCount = hint.discCount;
                            g->discHint = hint.discHint;
                        }

                        // The images move into the game, so the library
                        // never has to read this header again.
                        g->titleThumbnail = info.titleThumbnail;
                        g->titleThumbnailSize = info.titleThumbnailSize;
                        g->contentThumbnail = info.contentThumbnail;
                        g->contentThumbnailSize = info.contentThumbnailSize;
                        info.titleThumbnail = NULL;
                        info.contentThumbnail = NULL;

                        count++;
                        ScanProgressGame();
                    }

                    StfsFreeTitleInfo(&info);
                }
                else if (extractedHere)
                {
                    // One of the extracted game's own files.
                }
                else
                {
                    ScanProgressSkipped();

                    // StfsReadTitleInfo's failure reasons (bad magic / too
                    // small / v2 metadata) all look identical from the
                    // outside - read the raw file directly here just for
                    // diagnosis, to pin down which one this actually is.
                    FILE *diagFile = fopen(packagePath, "rb");
                    if (diagFile == NULL)
                    {
                        printFunction("  %s -> FAILED TO OPEN (errno-level failure, not an STFS parsing issue)\n", packagePath);
                    }
                    else
                    {
                        fseek(diagFile, 0, SEEK_END);
                        long size = ftell(diagFile);
                        fseek(diagFile, 0, SEEK_SET);

                        unsigned char first16[16];
                        memset(first16, 0, sizeof(first16));
                        size_t got = fread(first16, 1, sizeof(first16), diagFile);
                        fclose(diagFile);

                        char hex[64];
                        char *h = hex;
                        for (size_t i = 0; i < got; ++i)
                        {
                            h += _snprintf(h, 4, "%02X ", first16[i]);
                        }
                        *h = '\0';

                        printFunction("  %s -> size=%ld bytes, first %u bytes: %s\n", packagePath, size, (unsigned)got, hex);
                    }
                }

            } while (count < maxGames && FindNextFileA(hPkgFind, &pkgFindData));

            FindClose(hPkgFind);

        } while (count < maxGames && FindNextFileA(hCtFind, &ctFindData));

        FindClose(hCtFind);

    } while (count < maxGames && FindNextFileA(hTitleFind, &titleFindData));

    FindClose(hTitleFind);

    printFunction("Scan summary: %d title folder(s), %d content-type folder(s) (%d skipped by name), "
                  "%d package file(s) read, %d game(s), %lu ms\n",
                  titleFoldersSeen, contentTypeFoldersSeen, contentTypeFoldersSkipped, packageFilesSeen, count,
                  (unsigned long)(GetTickCount() - startedAt));

    return count;
}

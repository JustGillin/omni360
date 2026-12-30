/*
FILE : MultiDisc.cpp
PROJECT : Omni360
DESCRIPTION : Disc-suffix names, grouping, and STFS/XEX disc fields. See MultiDisc.h.
              No Xbox headers: tools/test_multidisc compiles this on a PC.
*/

#include "MultiDisc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

static unsigned long ReadBE32(const unsigned char *p)
{
    return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) | ((unsigned long)p[2] << 8) |
           (unsigned long)p[3];
}

static int StricmpAscii(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0')
    {
        const int ca = tolower((unsigned char)*a);
        const int cb = tolower((unsigned char)*b);
        if (ca != cb)
            return ca - cb;
        ++a;
        ++b;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static int StrnicmpAscii(const char *a, const char *b, unsigned long n)
{
    for (unsigned long i = 0; i < n; ++i)
    {
        const int ca = tolower((unsigned char)a[i]);
        const int cb = tolower((unsigned char)b[i]);
        if (ca != cb)
            return ca - cb;
        if (a[i] == '\0')
            return 0;
    }
    return 0;
}

static bool IsAlnumAscii(unsigned char c)
{
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static void CopyName(char *out, unsigned long outSize, const char *name)
{
    if (outSize == 0)
        return;
    if (name == NULL)
        name = "";
    strncpy(out, name, outSize - 1);
    out[outSize - 1] = '\0';
}

const char *MultiDiscLastPart(const char *path)
{
    if (path == NULL)
        return "";
    const char *slash = strrchr(path, '\\');
    const char *part = slash != NULL ? slash + 1 : path;
    return strchr(part, ':') != NULL ? "" : part;
}

// "play disc", "install disc", "content disc" anywhere, or as the whole
// trailing token. Sets hint; does not strip.
static unsigned char HintFromName(const char *name)
{
    if (name == NULL)
        return DISC_HINT_NONE;
    char lower[256];
    CopyName(lower, sizeof(lower), name);
    for (char *p = lower; *p != '\0'; ++p)
        *p = (char)tolower((unsigned char)*p);

    if (strstr(lower, "play disc") != NULL || strstr(lower, "play disk") != NULL ||
        strstr(lower, "playdvd") != NULL)
        return DISC_HINT_PLAY;
    if (strstr(lower, "install disc") != NULL || strstr(lower, "install disk") != NULL ||
        strstr(lower, "installation disc") != NULL)
        return DISC_HINT_INSTALL;
    if (strstr(lower, "content disc") != NULL || strstr(lower, "content disk") != NULL)
        return DISC_HINT_CONTENT;
    return DISC_HINT_NONE;
}

void ParseDiscName(const char *name, DiscNameInfo *out)
{
    memset(out, 0, sizeof(*out));
    if (name == NULL || name[0] == '\0')
        return;

    out->hint = HintFromName(name);

    // Work on a copy with a trailing ) or ] dropped, as StripDiscSuffix does.
    char buf[256];
    CopyName(buf, sizeof(buf), name);
    size_t len = strlen(buf);
    if (len > 0 && (buf[len - 1] == ')' || buf[len - 1] == ']'))
        buf[--len] = '\0';

    // Drop a trailing Play/Install/Content word so "Disc 2 Play" still yields 2,
    // and "Play Disc" still counts as a suffix even without a number.
    size_t end = len;
    while (end > 0 && (buf[end - 1] == ' ' || buf[end - 1] == '_' || buf[end - 1] == '-'))
        end--;
    static const char *const hints[] = { "play", "install", "installation", "content" };
    for (int h = 0; h < 4; ++h)
    {
        const size_t n = strlen(hints[h]);
        if (end >= n && StrnicmpAscii(buf + end - n, hints[h], (unsigned long)n) == 0 &&
            (end == n || !IsAlnumAscii((unsigned char)buf[end - n - 1])))
        {
            end -= n;
            while (end > 0 && (buf[end - 1] == ' ' || buf[end - 1] == '_' || buf[end - 1] == '-'))
                end--;
            break;
        }
    }

    size_t numEnd = end;
    while (end > 0 && buf[end - 1] >= '0' && buf[end - 1] <= '9')
        end--;
    unsigned char number = 0;
    if (end < numEnd)
    {
        int value = 0;
        for (size_t i = end; i < numEnd; ++i)
            value = value * 10 + (buf[i] - '0');
        if (value >= 1 && value <= 255)
            number = (unsigned char)value;
        while (end > 0 && (buf[end - 1] == ' ' || buf[end - 1] == '_' || buf[end - 1] == '-'))
            end--;
    }

    static const char *const words[] = { "disc", "disk", "dvd", "cd" };
    size_t word = 0;
    for (int w = 0; w < 4 && word == 0; ++w)
    {
        const size_t n = strlen(words[w]);
        if (end >= n && StrnicmpAscii(buf + end - n, words[w], (unsigned long)n) == 0 &&
            (end == n || !IsAlnumAscii((unsigned char)buf[end - n - 1])))
            word = n;
    }

    if (word != 0)
    {
        out->hadSuffix = true;
        out->discNumber = number;
        return;
    }

    // "Play Disc" / "Install Disc" with no number still marks a set member.
    if (out->hint != DISC_HINT_NONE)
        out->hadSuffix = true;
}

void StripDiscSuffix(char *name)
{
    if (name == NULL || name[0] == '\0')
        return;

    DiscNameInfo info;
    ParseDiscName(name, &info);
    if (!info.hadSuffix)
        return;

    size_t len = strlen(name);
    if (len > 0 && (name[len - 1] == ')' || name[len - 1] == ']'))
        len--;

    size_t end = len;
    while (end > 0 && (name[end - 1] == ' ' || name[end - 1] == '_' || name[end - 1] == '-'))
        end--;

    static const char *const hints[] = { "play", "install", "installation", "content" };
    for (int h = 0; h < 4; ++h)
    {
        const size_t n = strlen(hints[h]);
        if (end >= n && StrnicmpAscii(name + end - n, hints[h], (unsigned long)n) == 0 &&
            (end == n || !IsAlnumAscii((unsigned char)name[end - n - 1])))
        {
            end -= n;
            while (end > 0 && (name[end - 1] == ' ' || name[end - 1] == '_' || name[end - 1] == '-'))
                end--;
            break;
        }
    }

    while (end > 0 && name[end - 1] >= '0' && name[end - 1] <= '9')
        end--;
    while (end > 0 && (name[end - 1] == ' ' || name[end - 1] == '_' || name[end - 1] == '-'))
        end--;

    static const char *const words[] = { "disc", "disk", "dvd", "cd" };
    size_t word = 0;
    for (int w = 0; w < 4 && word == 0; ++w)
    {
        const size_t n = strlen(words[w]);
        if (end >= n && StrnicmpAscii(name + end - n, words[w], (unsigned long)n) == 0 &&
            (end == n || !IsAlnumAscii((unsigned char)name[end - n - 1])))
            word = n;
    }
    if (word == 0 && info.hint == DISC_HINT_NONE)
        return;
    if (word != 0)
        end -= word;

    // A Play/Install token may sit before the disc word: "Play Disc".
    while (end > 0 && (name[end - 1] == ' ' || name[end - 1] == '_' || name[end - 1] == '-'))
        end--;
    for (int h = 0; h < 4; ++h)
    {
        const size_t n = strlen(hints[h]);
        if (end >= n && StrnicmpAscii(name + end - n, hints[h], (unsigned long)n) == 0 &&
            (end == n || !IsAlnumAscii((unsigned char)name[end - n - 1])))
        {
            end -= n;
            break;
        }
    }

    if (end > 0 && (name[end - 1] == '(' || name[end - 1] == '['))
        end--;
    while (end > 0 && (name[end - 1] == ' ' || name[end - 1] == '-' || name[end - 1] == '_' || name[end - 1] == ','))
        end--;
    if (end > 0)
        name[end] = '\0';
}

void StrippedDiscName(const char *name, char *out, unsigned long outSize)
{
    CopyName(out, outSize, name);
    StripDiscSuffix(out);
}

void ApplyDiscNameFallback(MultiDiscEntry *entry)
{
    if (entry == NULL)
        return;

    DiscNameInfo fromName, fromPath;
    ParseDiscName(entry->displayName, &fromName);
    ParseDiscName(MultiDiscLastPart(entry->path), &fromPath);

    if (entry->discHint == DISC_HINT_NONE)
        entry->discHint = fromName.hint != DISC_HINT_NONE ? fromName.hint : fromPath.hint;

    if (entry->discNumber == 0)
    {
        if (fromName.discNumber != 0)
            entry->discNumber = fromName.discNumber;
        else if (fromPath.discNumber != 0)
            entry->discNumber = fromPath.discNumber;
    }

    if (entry->discCount <= 1 && entry->discNumber > 1)
        entry->discCount = entry->discNumber;
}

bool ParseStfsDiscFields(const unsigned char *header, unsigned long headerLen, unsigned long *mediaId,
                         unsigned char *discNumber, unsigned char *discCount)
{
    if (header == NULL || headerLen < 0x368)
        return false;
    if (mediaId != NULL)
        *mediaId = ReadBE32(header + 0x0354);
    if (discNumber != NULL)
        *discNumber = header[0x0366];
    if (discCount != NULL)
        *discCount = header[0x0367];
    return true;
}

bool ParseXexDiscFields(const unsigned char *xex, unsigned long xexLen, unsigned long *titleId,
                        unsigned long *mediaId, unsigned char *discNumber, unsigned char *discCount)
{
    if (xex == NULL || xexLen < 24 || memcmp(xex, "XEX2", 4) != 0)
        return false;
    const unsigned long fieldCount = ReadBE32(xex + 20);
    if (fieldCount > 0x400 || 24 + fieldCount * 8 > xexLen)
        return false;

    unsigned long infoOffset = 0;
    bool found = false;
    for (unsigned long i = 0; i < fieldCount; ++i)
    {
        const unsigned char *field = xex + 24 + i * 8;
        if (ReadBE32(field) == 0x00040006UL)
        {
            infoOffset = ReadBE32(field + 4);
            found = true;
            break;
        }
    }
    if (!found || infoOffset > xexLen || xexLen - infoOffset < 20)
        return false;

    const unsigned char *info = xex + infoOffset;
    if (mediaId != NULL)
        *mediaId = ReadBE32(info + 0);
    if (titleId != NULL)
        *titleId = ReadBE32(info + 12);
    if (discNumber != NULL)
        *discNumber = info[18];
    if (discCount != NULL)
        *discCount = info[19];
    return true;
}

static bool IsDiscGameKind(unsigned long contentType)
{
    return contentType == MULTI_DISC_CONTENT_GOD || contentType == MULTI_DISC_CONTENT_XBOX;
}

static bool DistinctIdentity(const MultiDiscEntry &a, const MultiDiscEntry &b)
{
    if (a.discNumber != 0 && b.discNumber != 0 && a.discNumber != b.discNumber)
        return true;
    if (a.mediaId != 0 && b.mediaId != 0 && a.mediaId != b.mediaId)
        return true;
    if (a.path[0] != '\0' && b.path[0] != '\0' && StricmpAscii(a.path, b.path) != 0)
        return true;
    return false;
}

bool MultiDiscCanGroup(const MultiDiscEntry &a, const MultiDiscEntry &b, bool distinctStandalone)
{
    if (distinctStandalone)
        return false;
    if (a.titleId == 0 || b.titleId == 0 || a.titleId != b.titleId)
        return false;
    if (!IsDiscGameKind(a.contentType) || !IsDiscGameKind(b.contentType))
        return false;

    char nameA[256], nameB[256];
    StrippedDiscName(a.displayName, nameA, sizeof(nameA));
    StrippedDiscName(b.displayName, nameB, sizeof(nameB));
    if (nameA[0] == '\0' || nameB[0] == '\0' || StricmpAscii(nameA, nameB) != 0)
        return false;

    DiscNameInfo infoA, infoB;
    ParseDiscName(a.displayName, &infoA);
    ParseDiscName(b.displayName, &infoB);
    if (!infoA.hadSuffix)
        ParseDiscName(MultiDiscLastPart(a.path), &infoA);
    if (!infoB.hadSuffix)
        ParseDiscName(MultiDiscLastPart(b.path), &infoB);

    const bool setA = a.discCount > 1 && a.discNumber >= 1;
    const bool setB = b.discCount > 1 && b.discNumber >= 1;
    if (setA && setB && DistinctIdentity(a, b))
        return true;

    // ISO2GOD and some folder copies leave disc bytes at 0: group when the
    // names carried a disc token and the stripped titles match.
    if ((infoA.hadSuffix || infoB.hadSuffix) && DistinctIdentity(a, b))
        return true;

    return false;
}

int MultiDiscPlayRank(unsigned char discNumber, unsigned char hint)
{
    int rank = 1000;
    if (hint == DISC_HINT_PLAY)
        rank = 0;
    else if (hint == DISC_HINT_INSTALL || hint == DISC_HINT_CONTENT)
        rank = 200;
    const int number = discNumber >= 1 ? discNumber : 99;
    return rank + number;
}

bool MultiDiscGroupingSettingOn(const char *value)
{
    if (value == NULL || strlen(value) < 3)
        return true;
    // Case-insensitive, as _stricmp on the console.
    return !(tolower((unsigned char)value[0]) == 'o' && tolower((unsigned char)value[1]) == 'f' &&
             tolower((unsigned char)value[2]) == 'f' && value[3] == '\0');
}

bool MultiDiscPathLooksMounted(const char *path)
{
    if (path == NULL || path[0] == '\0')
        return false;
    const char *colon = strchr(path, ':');
    return colon != NULL && colon != path;
}

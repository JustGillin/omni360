/*
FILE : ZipExtract.cpp
PROJECT : Omni360
DESCRIPTION : Unpacking .zip archives. See ZipExtract.h.
*/

#include "ZipExtract.h"
#include "OutputConsole.h" // dprintf
#include "zlib/zlib.h"

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ZIP_CHUNK      (64 * 1024)
#define ZIP_TAIL_MAX   (65535 + 22) // the longest comment, and the record itself
#define FATX_NAME_MAX  42

const char *ZipResultText(ZipResult result)
{
    switch (result)
    {
    case ZIP_OK:           return "Unpacked";
    case ZIP_NOT_ZIP:      return "Not a zip, or a damaged one";
    case ZIP_UNSUPPORTED:  return "The zip uses a method Omni360 can't unpack";
    case ZIP_NO_MEMORY:    return "Not enough memory to unpack it";
    case ZIP_CORRUPT:      return "The zip is damaged";
    case ZIP_WRITE_FAILED: return "A file couldn't be written - is the drive full?";
    case ZIP_CANCELLED:    return "Cancelled";
    case ZIP_WRONG_FILE:   return "It isn't the version of the game needed";
    case ZIP_EMPTY:        return "Nothing in the zip was for here";
    case ZIP_BAD_READ_BACK: return "A file didn't read back as it was written";
    }
    return "Unknown error";
}

// Zip is little-endian and the 360 isn't, so every field is read by byte.
static unsigned long Le16(const unsigned char *p) { return (unsigned long)p[0] | ((unsigned long)p[1] << 8); }
static unsigned long Le32(const unsigned char *p)
{
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8) | ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

// Every size and seek in here is 64-bit: a long stops at 2GB, and a zip can be
// up to FATX's 4GB. ftell's answer for a bigger one is -1, which as a size to
// allocate made a 2.4GB port "Not enough memory to unpack it".
static bool ReadAt(FILE *f, unsigned long offset, void *buffer, size_t size)
{
    return _fseeki64(f, (__int64)offset, SEEK_SET) == 0 && fread(buffer, 1, size, f) == size;
}

// How long f is; 0 if it can't say.
static unsigned long long FileLength(FILE *f)
{
    const __int64 length = _fseeki64(f, 0, SEEK_END) == 0 ? _ftelli64(f) : -1;
    return length > 0 ? (unsigned long long)length : 0;
}

// Every folder along path, made in turn; already there is fine.
static void MakeFolders(const char *path)
{
    char partial[600];
    _snprintf(partial, sizeof(partial), "%s", path);
    partial[sizeof(partial) - 1] = '\0';
    for (char *p = partial; *p != '\0'; ++p)
    {
        if (*p == '\\' && p > partial && p[-1] != ':')
        {
            *p = '\0';
            CreateDirectoryA(partial, NULL);
            *p = '\\';
        }
    }
    CreateDirectoryA(partial, NULL);
}

// The member's name as it lands under destDir, with backslashes, into out:
// false to leave it out - outside stripFolder, unsafe, or a folder entry.
// *tooLong is set for a part FATX can't hold.
static bool LandingName(const char *name, const char *stripFolder, char *out, size_t outSize, bool *tooLong)
{
    *tooLong = false;
    const char *rest = name;

    if (stripFolder != NULL && strchr(stripFolder, '/') != NULL)
    {
        // A path from the root: under exactly it, or left out.
        const size_t pathLen = strlen(stripFolder);
        if (_strnicmp(name, stripFolder, pathLen) != 0)
            return false;
        rest = name + pathLen;
    }
    else if (stripFolder != NULL && stripFolder[0] != '\0')
    {
        // Past the first path part named stripFolder - or, when it ends in
        // '*', the first that starts with the rest: "batrider360_*" for a
        // release whose folder carries its version (batrider360_v0.43).
        size_t stripLen = strlen(stripFolder);
        const bool prefix = stripFolder[stripLen - 1] == '*';
        if (prefix)
            stripLen--;
        const char *found = NULL;
        for (const char *part = name; *part != '\0';)
        {
            const char *end = strchr(part, '/');
            if (end == NULL)
                break; // a file's own name, not a folder
            const size_t partLen = (size_t)(end - part);
            if ((prefix ? partLen >= stripLen : partLen == stripLen) && _strnicmp(part, stripFolder, stripLen) == 0)
            {
                found = end + 1;
                break;
            }
            part = end + 1;
        }
        if (found == NULL)
            return false;
        rest = found;
    }

    const size_t len = strlen(rest);
    if (len == 0 || rest[len - 1] == '/' || len >= outSize)
        return false; // a folder of its own, made when a file needs it

    if (rest[0] == '/' || strchr(rest, ':') != NULL || strchr(rest, '\\') != NULL)
        return false;

    size_t partLen = 0;
    for (size_t i = 0; i <= len; ++i)
    {
        const char c = rest[i];
        if (c == '/' || c == '\0')
        {
            if (partLen == 2 && rest[i - 1] == '.' && rest[i - 2] == '.')
                return false;
            if (partLen > FATX_NAME_MAX)
                *tooLong = true;
            partLen = 0;
        }
        else
            ++partLen;
        out[i] = (c == '/') ? '\\' : c;
    }
    return !*tooLong;
}

struct ZipMember
{
    unsigned long method, crc, packed, size, localOffset;
};

// Which of pick's types the name ends in, 0 for the first; -1 for none.
static int PickedType(const char *name, const char *types)
{
    const size_t nameLen = strlen(name);
    int index = 0;
    for (const char *t = types; t != NULL && *t != '\0'; ++index)
    {
        const char *end = strchr(t, ';');
        const size_t len = end != NULL ? (size_t)(end - t) : strlen(t);
        if (len > 0 && nameLen > len && _strnicmp(name + nameLen - len, t, len) == 0)
            return index;
        t = end != NULL ? end + 1 : t + len;
    }
    return -1;
}

// One member, from its local header's data to destPath. progress, if any,
// hears of it every megabyte, counted on from done.
static ZipResult UnpackMember(FILE *zip, const ZipMember &m, const char *destPath, unsigned char *in,
                              unsigned char *out, ZipProgressFn progress = NULL, unsigned long long done = 0,
                              unsigned long long total = 0)
{
    unsigned char local[30];
    if (!ReadAt(zip, m.localOffset, local, sizeof(local)) || Le32(local) != 0x04034b50)
        return ZIP_CORRUPT;
    const __int64 dataStart = (__int64)m.localOffset + 30 + Le16(local + 26) + Le16(local + 28);
    if (_fseeki64(zip, dataStart, SEEK_SET) != 0)
        return ZIP_CORRUPT;

    FILE *file = fopen(destPath, "wb");
    if (file == NULL)
        return ZIP_WRITE_FAILED;

    ZipResult result = ZIP_OK;
    unsigned long crc = crc32(0L, Z_NULL, 0);
    unsigned long remaining = m.packed, written = 0;

    if (m.method == 0)
    {
        while (remaining > 0 && result == ZIP_OK)
        {
            const size_t n = remaining < ZIP_CHUNK ? remaining : ZIP_CHUNK;
            if (fread(in, 1, n, zip) != n)
                result = ZIP_CORRUPT;
            else if (fwrite(in, 1, n, file) != n)
                result = ZIP_WRITE_FAILED;
            else
            {
                crc = crc32(crc, in, (uInt)n);
                remaining -= (unsigned long)n;
                written += (unsigned long)n;
                if (progress != NULL && (written & 0xFFFFF) < n && !progress(done + written, total))
                    result = ZIP_CANCELLED;
            }
        }
    }
    else
    {
        z_stream zs;
        memset(&zs, 0, sizeof(zs));
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK)
        {
            fclose(file);
            return ZIP_NO_MEMORY;
        }
        int z = Z_OK;
        while (z != Z_STREAM_END && result == ZIP_OK)
        {
            if (zs.avail_in == 0)
            {
                if (remaining == 0)
                {
                    result = ZIP_CORRUPT; // ran out before the deflate stream ended
                    break;
                }
                const size_t n = remaining < ZIP_CHUNK ? remaining : ZIP_CHUNK;
                if (fread(in, 1, n, zip) != n)
                {
                    result = ZIP_CORRUPT;
                    break;
                }
                remaining -= (unsigned long)n;
                zs.next_in = in;
                zs.avail_in = (uInt)n;
            }
            zs.next_out = out;
            zs.avail_out = ZIP_CHUNK;
            z = inflate(&zs, Z_NO_FLUSH);
            if (z != Z_OK && z != Z_STREAM_END)
            {
                result = ZIP_CORRUPT;
                break;
            }
            const size_t produced = ZIP_CHUNK - zs.avail_out;
            if (produced > 0)
            {
                if (fwrite(out, 1, produced, file) != produced)
                    result = ZIP_WRITE_FAILED;
                crc = crc32(crc, out, (uInt)produced);
                written += (unsigned long)produced;
                if (progress != NULL && (written & 0xFFFFF) < produced && !progress(done + written, total))
                    result = ZIP_CANCELLED;
            }
        }
        inflateEnd(&zs);
    }

    if (fclose(file) != 0 && result == ZIP_OK)
        result = ZIP_WRITE_FAILED;
    if (result == ZIP_OK && (written != m.size || crc != m.crc))
        result = ZIP_CORRUPT;
    if (result != ZIP_OK)
        remove(destPath);
    return result;
}

// Whether the file at destPath is the member m, whole.
static bool ReadsBack(const ZipMember &m, const char *destPath, unsigned char *in)
{
    FILE *file = fopen(destPath, "rb");
    if (file == NULL)
        return false;
    unsigned long crc = crc32(0L, Z_NULL, 0), size = 0;
    size_t n;
    while ((n = fread(in, 1, ZIP_CHUNK, file)) > 0)
    {
        crc = crc32(crc, in, (uInt)n);
        size += (unsigned long)n;
    }
    fclose(file);
    return size == m.size && crc == m.crc;
}

static ZipResult Extract(const char *archivePath, const char *destDir, const char *stripFolder, const ZipPick *pick,
                         ZipProgressFn progress, int *skippedNames, bool readBack)
{
    if (skippedNames != NULL)
        *skippedNames = 0;

    FILE *zip = fopen(archivePath, "rb");
    if (zip == NULL)
        return ZIP_NOT_ZIP;
    const unsigned long long fileSize = FileLength(zip);

    // The end-of-central-directory record, searched for from the end.
    const unsigned long tailSize = (unsigned long)(fileSize < ZIP_TAIL_MAX ? fileSize : ZIP_TAIL_MAX);
    unsigned char *tail = (unsigned char *)malloc(tailSize);
    unsigned char *in = (unsigned char *)malloc(ZIP_CHUNK);
    unsigned char *out = (unsigned char *)malloc(ZIP_CHUNK);
    unsigned char *dir = NULL;
    ZipResult result = ZIP_OK;

    if (tail == NULL || in == NULL || out == NULL)
        result = ZIP_NO_MEMORY;
    else if (tailSize < 22 || !ReadAt(zip, (unsigned long)(fileSize - tailSize), tail, tailSize))
        result = ZIP_NOT_ZIP;

    unsigned long entries = 0, dirSize = 0, dirOffset = 0;
    if (result == ZIP_OK)
    {
        long at = (long)tailSize - 22;
        while (at >= 0 && Le32(tail + at) != 0x06054b50)
            --at;
        if (at < 0)
            result = ZIP_NOT_ZIP;
        else
        {
            entries = Le16(tail + at + 10);
            dirSize = Le32(tail + at + 12);
            dirOffset = Le32(tail + at + 16);
            if (entries == 0xFFFF || dirOffset == 0xFFFFFFFF)
                result = ZIP_UNSUPPORTED; // zip64
            else if ((unsigned long long)dirOffset + dirSize > fileSize)
                result = ZIP_CORRUPT;
        }
    }

    if (result == ZIP_OK)
    {
        dir = (unsigned char *)malloc(dirSize + 1);
        if (dir == NULL)
            result = ZIP_NO_MEMORY;
        else if (!ReadAt(zip, dirOffset, dir, dirSize))
            result = ZIP_CORRUPT;
    }

    // The unpacked total first, for the progress bar.
    unsigned long long total = 0;
    int unpacked = 0; // files written
    int landing0 = 0; // files that would be, counted on the first pass
    for (int pass = 0; pass < (readBack ? 3 : 2) && result == ZIP_OK; ++pass)
    {
        unsigned long long done = 0;
        unsigned long at = 0;
        for (unsigned long e = 0; e < entries && result == ZIP_OK; ++e)
        {
            if (at + 46 > dirSize || Le32(dir + at) != 0x02014b50)
            {
                result = ZIP_CORRUPT;
                break;
            }
            const unsigned char *h = dir + at;
            const unsigned long nameLen = Le16(h + 28);
            const unsigned long next = at + 46 + nameLen + Le16(h + 30) + Le16(h + 32);
            if (next > dirSize)
            {
                result = ZIP_CORRUPT;
                break;
            }

            ZipMember m;
            const unsigned long flags = Le16(h + 8);
            m.method = Le16(h + 10);
            m.crc = Le32(h + 16);
            m.packed = Le32(h + 20);
            m.size = Le32(h + 24);
            m.localOffset = Le32(h + 42);

            char name[600];
            const unsigned long copyLen = nameLen < sizeof(name) - 1 ? nameLen : sizeof(name) - 1;
            memcpy(name, h + 46, copyLen);
            name[copyLen] = '\0';
            at = next;
            // Zips made on Windows - PowerShell's Compress-Archive, for one -
            // separate folders with '\', which the format says is '/'.
            // XenonNow's releases are: read as '/', its one file landed
            // nowhere.
            for (char *c = name; *c != '\0'; ++c)
                if (*c == '\\')
                    *c = '/';

            char landing[600];
            bool tooLong = false;
            if (pick != NULL)
            {
                // By its type, under its own name or the one asked for.
                const int type = PickedType(name, pick->types);
                if (type < 0)
                    continue;
                const char *own = strrchr(name, '/');
                own = own != NULL ? own + 1 : name;
                const char *as = (type == 0 && pick->saveAs != NULL && pick->saveAs[0] != '\0') ? pick->saveAs : own;
                if (strlen(as) > FATX_NAME_MAX || strchr(as, ':') != NULL || strchr(as, '\\') != NULL)
                {
                    dprintf("[zip] left out %s - a name too long for the drive\n", name);
                    continue;
                }
                _snprintf(landing, sizeof(landing), "%s", as);
                landing[sizeof(landing) - 1] = '\0';
                if (type == 0 && ((pick->size != 0 && m.size != pick->size) || (pick->crc != 0 && m.crc != pick->crc)))
                {
                    dprintf("[zip] %s is %lu bytes, CRC %08lX - wanted %lu bytes, CRC %08lX\n", name, m.size, m.crc,
                            pick->size, pick->crc);
                    result = ZIP_WRONG_FILE;
                    break;
                }
            }
            else if (!LandingName(name, stripFolder, landing, sizeof(landing), &tooLong))
            {
                if (tooLong && pass == 1)
                {
                    dprintf("[zip] left out %s - a name too long for the drive\n", name);
                    if (skippedNames != NULL)
                        ++*skippedNames;
                }
                continue;
            }

            if (pass == 0)
            {
                total += m.size;
                ++landing0;
                continue;
            }

            if ((flags & 1) != 0 || (m.method != 0 && m.method != 8))
            {
                dprintf("[zip] %s: method %lu, flags %04lX\n", name, m.method, flags);
                result = ZIP_UNSUPPORTED;
                break;
            }

            char destPath[1200];
            _snprintf(destPath, sizeof(destPath), "%s\\%s", destDir, landing);
            destPath[sizeof(destPath) - 1] = '\0';
            if (pass == 2)
            {
                if (!ReadsBack(m, destPath, in))
                {
                    result = ZIP_BAD_READ_BACK;
                    dprintf("[zip] %s: %s\n", name, ZipResultText(result));
                }
                continue;
            }
            char *slash = strrchr(destPath, '\\');
            *slash = '\0';
            MakeFolders(destPath);
            *slash = '\\';

            result = UnpackMember(zip, m, destPath, in, out, progress, done, total);
            if (result != ZIP_OK)
            {
                ULARGE_INTEGER room;
                if (result == ZIP_WRITE_FAILED && GetDiskFreeSpaceExA(destDir, &room, NULL, NULL))
                    dprintf("[zip] %I64u KB free there, %lu KB needed for this one\n", room.QuadPart / 1024,
                            m.size / 1024);
                dprintf("[zip] %s: %s\n", name, ZipResultText(result));
                break;
            }
            done += m.size;
            ++unpacked;
            if (progress != NULL && !progress(done, total))
                result = ZIP_CANCELLED;
        }

        // No stripFolder in it at all: everything, as it is, as ExtractSevenZip
        // does - a homebrew zipped without a folder of its own.
        if (pass == 0 && landing0 == 0 && result == ZIP_OK && pick == NULL && stripFolder != NULL &&
            stripFolder[0] != '\0')
        {
            dprintf("[zip] no %s folder in it - unpacking it as it is\n", stripFolder);
            stripFolder = NULL;
            total = 0;
            pass = -1;
        }
    }

    // Nothing in it was for here - every file outside stripFolder, say. Not
    // an install, whatever else went right.
    if (result == ZIP_OK && unpacked == 0)
        result = ZIP_EMPTY;

    free(dir);
    free(out);
    free(in);
    free(tail);
    fclose(zip);
    return result;
}

ZipResult ExtractZip(const char *archivePath, const char *destDir, const char *stripFolder, ZipProgressFn progress,
                     int *skippedNames, bool readBack)
{
    return Extract(archivePath, destDir, stripFolder, NULL, progress, skippedNames, readBack);
}

ZipResult ExtractZipPicked(const char *archivePath, const char *destDir, const ZipPick &pick, ZipProgressFn progress)
{
    return Extract(archivePath, destDir, NULL, &pick, progress, NULL, false);
}

bool ZipXexFolder(const char *archivePath, char *folder, size_t folderSize)
{
    if (folder == NULL || folderSize == 0)
        return false;
    folder[0] = '\0';
    FILE *zip = fopen(archivePath, "rb");
    if (zip == NULL)
        return false;
    const unsigned long long fileSize = FileLength(zip);
    const unsigned long tailSize = (unsigned long)(fileSize < ZIP_TAIL_MAX ? fileSize : ZIP_TAIL_MAX);
    unsigned char *tail = (unsigned char *)malloc(tailSize > 0 ? tailSize : 1);
    unsigned char *dir = NULL;
    bool found = false;
    int bestDepth = 0x7fffffff;
    bool bestIsDefault = false;

    // The end-of-central-directory record and the directory, as Extract reads them.
    unsigned long entries = 0, dirSize = 0, dirOffset = 0;
    bool ok = tail != NULL && tailSize >= 22 && ReadAt(zip, (unsigned long)(fileSize - tailSize), tail, tailSize);
    if (ok)
    {
        long at = (long)tailSize - 22;
        while (at >= 0 && Le32(tail + at) != 0x06054b50)
            --at;
        ok = at >= 0;
        if (ok)
        {
            entries = Le16(tail + at + 10);
            dirSize = Le32(tail + at + 12);
            dirOffset = Le32(tail + at + 16);
            ok = entries != 0xFFFF && dirOffset != 0xFFFFFFFF &&
                 (unsigned long long)dirOffset + dirSize <= fileSize;
        }
    }
    if (ok)
    {
        dir = (unsigned char *)malloc(dirSize + 1);
        ok = dir != NULL && ReadAt(zip, dirOffset, dir, dirSize);
    }

    unsigned long at = 0;
    for (unsigned long e = 0; ok && e < entries; ++e)
    {
        if (at + 46 > dirSize || Le32(dir + at) != 0x02014b50)
            break;
        const unsigned char *h = dir + at;
        const unsigned long nameLen = Le16(h + 28);
        const unsigned long next = at + 46 + nameLen + Le16(h + 30) + Le16(h + 32);
        if (next > dirSize)
            break;
        char name[600];
        const unsigned long copyLen = nameLen < sizeof(name) - 1 ? nameLen : sizeof(name) - 1;
        memcpy(name, h + 46, copyLen);
        name[copyLen] = '\0';
        at = next;
        for (char *c = name; *c != '\0'; ++c)
            if (*c == '\\')
                *c = '/';

        const size_t len = strlen(name);
        if (len < 5 || _stricmp(name + len - 4, ".xex") != 0 || (len > 8 && _stricmp(name + len - 8, ".dll.xex") == 0))
            continue;
        const char *slash = strrchr(name, '/');
        const char *own = slash != NULL ? slash + 1 : name;
        const bool isDefault = _stricmp(own, "default.xex") == 0;
        int depth = 0;
        for (const char *c = name; *c != '\0'; ++c)
            depth += *c == '/';
        // Shallowest first; at the same depth, default.xex.
        if (depth < bestDepth || (depth == bestDepth && isDefault && !bestIsDefault))
        {
            const size_t pathLen = slash != NULL ? (size_t)(slash - name) + 1 : 0;
            if (pathLen + 1 > folderSize || strstr(name, "..") != NULL || strchr(name, ':') != NULL)
                continue;
            memcpy(folder, name, pathLen);
            folder[pathLen] = '\0';
            bestDepth = depth;
            bestIsDefault = isDefault;
            found = true;
        }
    }
    free(dir);
    free(tail);
    fclose(zip);
    if (!found)
        folder[0] = '\0';
    return found;
}

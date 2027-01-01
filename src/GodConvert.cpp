/*
FILE : GodConvert.cpp
PROJECT : Omni360
DESCRIPTION : Xbox 360 disc image to Games on Demand package. See
              GodConvert.h for the layout.

The disc side is XDVDFS (also called GDF): a volume descriptor at sector 0x20
of the game partition, then directory tables of little-endian entries. The
package side is an SVOD "LIVE" package. Offsets for both are from free60.org
and were checked against the original Iso2God and iso2god-rs.
*/

#include "GodConvert.h"
#include "Strings.h" // Tr() - every string the UI shows
#include "OutputConsole.h" // dprintf

#ifdef _XBOX
#include <xtl.h>
#else
#include <windows.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <vector>

#include "inc\bearssl_hash.h"

#define SECTOR_SIZE       0x800ULL
#define BLOCK_SIZE        0x1000UL
#define BLOCKS_PER_GROUP  0xCCUL                                 // data blocks under one sub-hash block
#define GROUPS_PER_PART   0xCBUL                                 // sub-hash blocks under one master hash block
#define BLOCKS_PER_PART   (BLOCKS_PER_GROUP * GROUPS_PER_PART)   // 0xA1C4 data blocks in a full Data file
#define PART_FILE_BLOCKS  (1 + GROUPS_PER_PART * (1 + BLOCKS_PER_GROUP)) // 0xA290 blocks on disk, hashes included
#define GROUPS_PER_WRITE  8UL                                    // 6.4 MB a write, so the drive seeks less
#define GROUP_FILE_SIZE   ((1 + BLOCKS_PER_GROUP) * BLOCK_SIZE)  // a sub-hash block and its data blocks
#define HEADER_SIZE       0xB000UL
#define CONTENT_TYPE_GOD  GOD_CONTENT_GAMES_ON_DEMAND

// Limits on what the directory walk will accept. Real discs are nowhere near
// them; they are there so a corrupt table can't recurse forever or claim a
// multi-gigabyte directory.
#define MAX_DIR_DEPTH     32
#define MAX_DIR_ENTRIES   200000UL
#define MAX_TABLE_SIZE    (16UL * 1024 * 1024)

// Made the first time it's wanted, by whichever thread gets there first.
static CRITICAL_SECTION g_driveTurn;
static volatile LONG g_driveTurnState = 0; // 1 while it's being made, 2 once it is

DriveTurn::DriveTurn()
{
    while (g_driveTurnState != 2)
    {
        if (InterlockedCompareExchange(&g_driveTurnState, 1, 0) == 0)
        {
            InitializeCriticalSection(&g_driveTurn);
            InterlockedExchange(&g_driveTurnState, 2);
        }
        else
            Sleep(1);
    }
    EnterCriticalSection(&g_driveTurn);
}

DriveTurn::~DriveTurn()
{
    LeaveCriticalSection(&g_driveTurn);
}

static unsigned long ReadLE16(const unsigned char *p)
{
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8);
}

static unsigned long ReadLE32(const unsigned char *p)
{
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8) |
           ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

static unsigned long ReadBE32(const unsigned char *p)
{
    return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) |
           ((unsigned long)p[2] << 8) | (unsigned long)p[3];
}

static void WriteBE16(unsigned char *p, unsigned long v)
{
    p[0] = (unsigned char)(v >> 8);
    p[1] = (unsigned char)v;
}

static void WriteBE24(unsigned char *p, unsigned long v)
{
    p[0] = (unsigned char)(v >> 16);
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)v;
}

static void WriteBE32(unsigned char *p, unsigned long v)
{
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

static void WriteBE64(unsigned char *p, unsigned long long v)
{
    WriteBE32(p, (unsigned long)(v >> 32));
    WriteBE32(p + 4, (unsigned long)v);
}

static void Sha1(const void *data, unsigned long len, unsigned char out[20])
{
    br_sha1_context ctx;
    br_sha1_init(&ctx);
    br_sha1_update(&ctx, data, len);
    br_sha1_out(&ctx, out);
}

const char *GodResultText(GodResult result)
{
    switch (result)
    {
    case GOD_OK:               return "OK";
    case GOD_NOT_A_DISC_IMAGE: return Tr(STR_GOD_NOT_DISC_IMAGE);
    case GOD_BAD_FILESYSTEM:   return Tr(STR_GOD_BAD_FILESYSTEM);
    case GOD_NO_DEFAULT_XEX:   return Tr(STR_GOD_NO_DEFAULT_XEX);
    case GOD_BAD_XEX:          return Tr(STR_GOD_BAD_XEX);
    case GOD_READ_FAILED:      return Tr(STR_GOD_READ_FAILED);
    case GOD_WRITE_FAILED:     return Tr(STR_GOD_WRITE_FAILED);
    case GOD_OUT_OF_MEMORY:    return Tr(STR_OUT_OF_MEMORY);
    case GOD_CANCELLED:        return Tr(STR_CANCELLED);
    }
    return Tr(STR_UNKNOWN_ERROR);
}

// ---------------------------------------------------------------------------
// Reading the disc
// ---------------------------------------------------------------------------

// Where the game partition sits, by disc format. Checked in this order - the
// order both reference tools use - because an XGD3 disc's descriptor offset
// is the least distinctive.
struct ImageType
{
    const char *name;
    unsigned long long rootOffset;
};

static const ImageType kImageTypes[] =
{
    { "XSF",  0x0ULL },        // just the game partition, already cut out of a disc
    { "XGD2", 0xFD90000ULL },
    { "XGD1", 0x18300000ULL }, // original Xbox
    { "XGD3", 0x2080000ULL },
};

static const char kVolumeMagic[] = "MICROSOFT*XBOX*MEDIA"; // 20 bytes on disc, no terminator

struct DirWalk
{
    GodSource *source;
    unsigned long long rootOffset;
    unsigned long long partitionSize;

    unsigned long long usedEnd; // furthest byte any table or file reaches
    unsigned long entries;
    unsigned long long fileBytes;
    unsigned long long contentBytes; // under a top-level "content" folder
    unsigned long contentTitleId;    // the first package's there, from its header

    bool foundXex;
    unsigned long xexSector;
    unsigned long xexSize;

    bool foundXbe;           // an Original Xbox disc's
    unsigned long xbeSector;
    unsigned long xbeSize;

    // Every table's and file's byte range, when UsedSectorsSource wants
    // them; NULL otherwise.
    unsigned long long *starts;
    unsigned long long *ends;
    unsigned long extentCount;
    unsigned long extentCapacity;
    bool outOfMemory;
};

static void AddExtent(DirWalk &w, unsigned long long start, unsigned long long length)
{
    if (w.starts == NULL || length == 0 || w.outOfMemory)
        return;
    if (w.extentCount == w.extentCapacity)
    {
        const unsigned long grow = w.extentCapacity * 2;
        unsigned long long *s2 = (unsigned long long *)realloc(w.starts, grow * sizeof(unsigned long long));
        if (s2 == NULL) { w.outOfMemory = true; return; }
        w.starts = s2;
        unsigned long long *e2 = (unsigned long long *)realloc(w.ends, grow * sizeof(unsigned long long));
        if (e2 == NULL) { w.outOfMemory = true; return; }
        w.ends = e2;
        w.extentCapacity = grow;
    }
    // Whole sectors: the drive reads no less.
    const unsigned long long first = start / SECTOR_SIZE * SECTOR_SIZE;
    const unsigned long long end = (start + length + SECTOR_SIZE - 1) / SECTOR_SIZE * SECTOR_SIZE;
    w.starts[w.extentCount] = first;
    w.ends[w.extentCount] = end;
    w.extentCount++;
}

static bool NameIs(const unsigned char *name, unsigned long len, const char *want)
{
    if (strlen(want) != len)
        return false;
    for (unsigned long i = 0; i < len; ++i)
    {
        char a = (char)name[i], b = want[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b)
            return false;
    }
    return true;
}

// One directory table. Entries are packed into its sectors, 4-byte aligned,
// and never cross a sector boundary; the rest of a sector is 0xFF. The tables
// are really binary trees (the first two fields are child offsets), but every
// entry of a table is in its sectors, so reading them in order finds them all.
static GodResult WalkTable(DirWalk &w, unsigned long sector, unsigned long size, int depth, bool isRoot,
                           bool inContent = false)
{
    if (size == 0)
        return GOD_OK;
    if (depth > MAX_DIR_DEPTH || size > MAX_TABLE_SIZE)
        return GOD_BAD_FILESYSTEM;

    unsigned long long tableStart = (unsigned long long)sector * SECTOR_SIZE;
    unsigned long sectors = (unsigned long)((size + SECTOR_SIZE - 1) / SECTOR_SIZE);
    unsigned long long tableBytes = (unsigned long long)sectors * SECTOR_SIZE;

    if (tableStart + tableBytes > w.partitionSize)
        return GOD_BAD_FILESYSTEM;

    if (tableStart + size > w.usedEnd)
        w.usedEnd = tableStart + size;
    AddExtent(w, tableStart, tableBytes);

    unsigned char *table = (unsigned char *)malloc((size_t)tableBytes);
    if (table == NULL)
        return GOD_OUT_OF_MEMORY;

    if (!w.source->ReadAt(w.rootOffset + tableStart, table, (unsigned long)tableBytes))
    {
        free(table);
        return GOD_READ_FAILED;
    }

    GodResult result = GOD_OK;

    for (unsigned long s = 0; s < sectors && result == GOD_OK; ++s)
    {
        const unsigned char *sec = table + s * SECTOR_SIZE;
        unsigned long pos = 0;

        while (pos + 14 <= SECTOR_SIZE)
        {
            const unsigned char *e = sec + pos;

            if (ReadLE16(e) == 0xFFFF || ReadLE16(e + 2) == 0xFFFF)
                break; // padding - the rest of this sector is empty

            unsigned long entSector = ReadLE32(e + 4);
            unsigned long entSize = ReadLE32(e + 8);
            unsigned char attributes = e[12];
            unsigned long nameLen = e[13];

            // No real entry has an empty name, and a name can't run past the
            // sector; either means the rest of it is zero fill.
            if (nameLen == 0 || pos + 14 + nameLen > SECTOR_SIZE)
                break;

            if (++w.entries > MAX_DIR_ENTRIES)
            {
                result = GOD_BAD_FILESYSTEM;
                break;
            }

            const bool isDirectory = (attributes & 0x10) != 0;

            if (entSize > 0)
            {
                unsigned long long end = (unsigned long long)entSector * SECTOR_SIZE + entSize;
                if (end > w.usedEnd)
                    w.usedEnd = end;
                if (!isDirectory) // a directory's table is added as it's walked
                {
                    AddExtent(w, (unsigned long long)entSector * SECTOR_SIZE, entSize);
                    w.fileBytes += entSize;
                    if (inContent)
                        w.contentBytes += entSize;
                    // The game a content disc is for: the stock DLC
                    // installer's own default.xex says FFED2000, but each
                    // package's header names its game. The first package
                    // is enough - "CON ", "LIVE" or "PIRS", title ID at 0x360.
                    if (inContent && w.contentTitleId == 0 && entSize >= 0xA000 &&
                        (unsigned long long)entSector * SECTOR_SIZE + 0x364 <= w.partitionSize)
                    {
                        unsigned char head[0x364];
                        if (w.source->ReadAt(w.rootOffset + (unsigned long long)entSector * SECTOR_SIZE, head,
                                             sizeof(head)) &&
                            (memcmp(head, "CON ", 4) == 0 || memcmp(head, "LIVE", 4) == 0 ||
                             memcmp(head, "PIRS", 4) == 0))
                            w.contentTitleId = ReadBE32(head + 0x360);
                    }
                }
            }

            if (isRoot && !isDirectory && NameIs(e + 14, nameLen, "default.xex"))
            {
                w.foundXex = true;
                w.xexSector = entSector;
                w.xexSize = entSize;
            }
            if (isRoot && !isDirectory && NameIs(e + 14, nameLen, "default.xbe"))
            {
                w.foundXbe = true;
                w.xbeSector = entSector;
                w.xbeSize = entSize;
            }

            if (isDirectory)
            {
                result = WalkTable(w, entSector, entSize, depth + 1, false,
                                   inContent || (isRoot && NameIs(e + 14, nameLen, "content")));
                if (result != GOD_OK)
                    break;
            }

            pos = (pos + 14 + nameLen + 3) & ~3UL;
        }
    }

    free(table);
    return result;
}

// The execution ID (optional header 0x00040006) out of default.xex's header.
// The header itself is plain even on a retail disc - only the image after it
// is encrypted - so no keys are needed.
static GodResult ReadExecutionInfo(GodSource *source, unsigned long long xexOffset, unsigned long xexSize,
                                   GodTitleInfo *out)
{
    unsigned char head[24];
    if (xexSize < sizeof(head))
        return GOD_BAD_XEX;
    if (!source->ReadAt(xexOffset, head, sizeof(head)))
        return GOD_READ_FAILED;
    if (memcmp(head, "XEX2", 4) != 0)
        return GOD_BAD_XEX;

    unsigned long fieldCount = ReadBE32(head + 20);
    if (fieldCount > 0x400 || 24 + fieldCount * 8 > xexSize)
        return GOD_BAD_XEX;

    unsigned char *fields = (unsigned char *)malloc(fieldCount * 8 + 1);
    if (fields == NULL)
        return GOD_OUT_OF_MEMORY;
    if (fieldCount > 0 && !source->ReadAt(xexOffset + 24, fields, fieldCount * 8))
    {
        free(fields);
        return GOD_READ_FAILED;
    }

    unsigned long infoOffset = 0;
    bool found = false;
    for (unsigned long i = 0; i < fieldCount; ++i)
    {
        if (ReadBE32(fields + i * 8) == 0x00040006UL)
        {
            infoOffset = ReadBE32(fields + i * 8 + 4);
            found = true;
            break;
        }
    }
    free(fields);

    unsigned char info[20];
    if (!found || infoOffset > xexSize || xexSize - infoOffset < sizeof(info))
        return GOD_BAD_XEX;
    if (!source->ReadAt(xexOffset + infoOffset, info, sizeof(info)))
        return GOD_READ_FAILED;

    // The regions, from the security info (its offset at +16 in the header):
    // a byte each for North America, Asia and Europe/Australia at +0x178.
    out->regions = 0;
    const unsigned long securityOffset = ReadBE32(head + 16);
    unsigned char region[4];
    if (securityOffset < xexSize && xexSize - securityOffset >= 0x17C &&
        source->ReadAt(xexOffset + securityOffset + 0x178, region, sizeof(region)))
    {
        const unsigned long r = ReadBE32(region);
        if (r & 0x000000FFUL) out->regions |= GOD_REGION_NTSC_U;
        if (r & 0x0000FF00UL) out->regions |= GOD_REGION_NTSC_J;
        if (r & 0x00FF0000UL) out->regions |= GOD_REGION_PAL;
    }

    out->contentType = CONTENT_TYPE_GOD;
    out->mediaId = ReadBE32(info + 0);
    out->version = ReadBE32(info + 4);
    out->baseVersion = ReadBE32(info + 8);
    out->titleId = ReadBE32(info + 12);
    out->platform = info[16];
    out->executableType = info[17];
    out->discNumber = info[18];
    out->discCount = info[19];
    return GOD_OK;
}

// An Original Xbox disc's title, from default.xbe's certificate: "XBEH", the
// image's base address at 0x104 and the certificate's at 0x118, both
// little-endian; the certificate's title ID at +0x08 and version at +0xAC.
// The disc has no media ID - its title ID names the package - and is one
// disc, as iso2god-rs writes it.
static GodResult ReadXbeInfo(GodSource *source, unsigned long long xbeOffset, unsigned long xbeSize,
                             GodTitleInfo *out)
{
    unsigned char head[0x120];
    if (xbeSize < sizeof(head))
        return GOD_BAD_XEX;
    if (!source->ReadAt(xbeOffset, head, sizeof(head)))
        return GOD_READ_FAILED;
    if (memcmp(head, "XBEH", 4) != 0)
        return GOD_BAD_XEX;

    const unsigned long base = ReadLE32(head + 0x104);
    const unsigned long certAddress = ReadLE32(head + 0x118);
    if (certAddress < base)
        return GOD_BAD_XEX;
    const unsigned long certOffset = certAddress - base;
    unsigned char cert[0xB0];
    if (certOffset > xbeSize || xbeSize - certOffset < sizeof(cert))
        return GOD_BAD_XEX;
    if (!source->ReadAt(xbeOffset + certOffset, cert, sizeof(cert)))
        return GOD_READ_FAILED;

    out->contentType = GOD_CONTENT_XBOX_ORIGINAL;
    out->titleId = ReadLE32(cert + 0x08);
    out->mediaId = out->titleId;
    out->version = ReadLE32(cert + 0xAC);
    out->baseVersion = 0;
    out->platform = 0;
    out->executableType = 0;
    out->discNumber = 1;
    out->discCount = 1;

    // Its game regions at +0xA0: 1 North America, 2 Japan, 4 the rest.
    const unsigned long r = ReadLE32(cert + 0xA0);
    out->regions = 0;
    if (r & 0x1UL) out->regions |= GOD_REGION_NTSC_U;
    if (r & 0x2UL) out->regions |= GOD_REGION_NTSC_J;
    if (r & 0x4UL) out->regions |= GOD_REGION_PAL;

    // The certificate's title name: 40 UTF-16LE characters at +0x0C, to
    // UTF-8 - the name to show for a disc no list knows.
    size_t n = 0;
    for (int i = 0; i < 40; ++i)
    {
        const unsigned long c = ReadLE16(cert + 0x0C + i * 2);
        if (c == 0)
            break;
        if (c < 0x80 && n + 1 < sizeof(out->name))
            out->name[n++] = (char)c;
        else if (c < 0x800 && n + 2 < sizeof(out->name))
        {
            out->name[n++] = (char)(0xC0 | (c >> 6));
            out->name[n++] = (char)(0x80 | (c & 0x3F));
        }
        else if (c >= 0x800 && n + 3 < sizeof(out->name))
        {
            out->name[n++] = (char)(0xE0 | (c >> 12));
            out->name[n++] = (char)(0x80 | ((c >> 6) & 0x3F));
            out->name[n++] = (char)(0x80 | (c & 0x3F));
        }
    }
    out->name[n] = '\0';
    while (n > 0 && out->name[n - 1] == ' ')
        out->name[--n] = '\0';
    return out->titleId != 0 ? GOD_OK : GOD_BAD_XEX;
}

// Blocks in the last Data file, and its size on disk with its hash blocks.
static unsigned long LastPartBlocks(const GodImageInfo &info)
{
    return info.blockCount - (info.partCount - 1) * BLOCKS_PER_PART;
}

static unsigned long long PartFileSize(unsigned long blocks)
{
    unsigned long groups = (blocks + BLOCKS_PER_GROUP - 1) / BLOCKS_PER_GROUP;
    return (unsigned long long)(1 + groups + blocks) * BLOCK_SIZE;
}

// A file on the drive as a source, for GodReadExecutableFile.
class FileGodSource : public GodSource
{
public:
    explicit FileGodSource(FILE *file_) : file(file_), size(0)
    {
        if (fseek(file, 0, SEEK_END) == 0)
        {
            const long end = ftell(file);
            size = end > 0 ? (unsigned long long)end : 0;
        }
    }
    bool ReadAt(unsigned long long offset, void *buffer, unsigned long len)
    {
        if (offset + len > size || fseek(file, (long)offset, SEEK_SET) != 0)
            return false;
        return fread(buffer, 1, len, file) == len;
    }
    unsigned long long Size() { return size; }

private:
    FILE *file;
    unsigned long long size;
};

GodResult GodReadExecutableFile(const char *path, GodTitleInfo *out)
{
    memset(out, 0, sizeof(*out));
    FILE *file = fopen(path, "rb");
    if (file == NULL)
        return GOD_READ_FAILED;
    FileGodSource source(file);
    unsigned char magic[4];
    GodResult result = GOD_BAD_XEX;
    if (source.Size() > 0x7FFFFFFFULL)
        result = GOD_BAD_XEX;
    else if (!source.ReadAt(0, magic, sizeof(magic)))
        result = GOD_READ_FAILED;
    else if (memcmp(magic, "XEX2", 4) == 0)
        result = ReadExecutionInfo(&source, 0, (unsigned long)source.Size(), out);
    else if (memcmp(magic, "XBEH", 4) == 0)
        result = ReadXbeInfo(&source, 0, (unsigned long)source.Size(), out);
    fclose(file);
    return result;
}

GodResult GodInspect(GodSource *source, GodImageInfo *outInfo)
{
    memset(outInfo, 0, sizeof(*outInfo));

    const unsigned long long imageSize = source->Size();

    const ImageType *type = NULL;
    unsigned char descriptor[28];

    for (size_t i = 0; i < sizeof(kImageTypes) / sizeof(kImageTypes[0]); ++i)
    {
        unsigned long long at = kImageTypes[i].rootOffset + 0x20 * SECTOR_SIZE;
        if (at + sizeof(descriptor) > imageSize)
            continue;
        if (!source->ReadAt(at, descriptor, sizeof(descriptor)))
            return GOD_READ_FAILED;
        if (memcmp(descriptor, kVolumeMagic, 20) == 0)
        {
            type = &kImageTypes[i];
            break;
        }
    }

    if (type == NULL)
        return GOD_NOT_A_DISC_IMAGE;

    DirWalk w;
    memset(&w, 0, sizeof(w));
    w.source = source;
    w.rootOffset = type->rootOffset;
    w.partitionSize = imageSize - type->rootOffset;
    w.usedEnd = 0x21 * SECTOR_SIZE; // through the volume descriptor itself

    GodResult result = WalkTable(w, ReadLE32(descriptor + 20), ReadLE32(descriptor + 24), 0, true);
    if (result != GOD_OK)
        return result;

    if (w.foundXex)
    {
        unsigned long long xexStart = (unsigned long long)w.xexSector * SECTOR_SIZE;
        if (xexStart + w.xexSize > w.partitionSize)
            return GOD_BAD_FILESYSTEM;
        result = ReadExecutionInfo(source, type->rootOffset + xexStart, w.xexSize, &outInfo->title);
    }
    else if (w.foundXbe)
    {
        // An Original Xbox disc.
        unsigned long long xbeStart = (unsigned long long)w.xbeSector * SECTOR_SIZE;
        if (xbeStart + w.xbeSize > w.partitionSize)
            return GOD_BAD_FILESYSTEM;
        result = ReadXbeInfo(source, type->rootOffset + xbeStart, w.xbeSize, &outInfo->title);
    }
    else
    {
        return GOD_NO_DEFAULT_XEX;
    }
    if (result != GOD_OK)
        return result;

    outInfo->imageType = type->name;
    outInfo->rootOffset = type->rootOffset;
    outInfo->usedSize = (w.usedEnd < w.partitionSize) ? w.usedEnd : w.partitionSize;
    outInfo->fileBytes = w.fileBytes;
    outInfo->contentBytes = w.contentBytes;
    outInfo->contentTitleId = w.contentTitleId;

    outInfo->blockCount = (unsigned long)((outInfo->usedSize + BLOCK_SIZE - 1) / BLOCK_SIZE);
    outInfo->partCount = (outInfo->blockCount + BLOCKS_PER_PART - 1) / BLOCKS_PER_PART;
    if (outInfo->partCount == 0)
        outInfo->partCount = 1;

    outInfo->outputSize = HEADER_SIZE
                        + (unsigned long long)(outInfo->partCount - 1) * PART_FILE_BLOCKS * BLOCK_SIZE
                        + PartFileSize(LastPartBlocks(*outInfo));
    return GOD_OK;
}

bool GodIsContentDisc(const GodImageInfo &info)
{
    // Most of what's on it, and enough to matter: a play disc can carry a
    // few small packages (avatar items, a demo) beside the game.
    return info.title.contentType != GOD_CONTENT_XBOX_ORIGINAL && info.contentBytes >= 64ULL * 1024 * 1024 &&
           info.contentBytes * 2 > info.fileBytes;
}

// ---------------------------------------------------------------------------
// Reading only what the filesystem uses
// ---------------------------------------------------------------------------

UsedSectorsSource::UsedSectorsSource(GodSource *inner_, unsigned long long rootOffset_)
    : inner(inner_), rootOffset(rootOffset_), starts(NULL), ends(NULL), count(0), usedBytes(0)
{
}

UsedSectorsSource::~UsedSectorsSource()
{
    free(starts);
    free(ends);
}

GodResult UsedSectorsSource::Build()
{
    unsigned char descriptor[28];
    if (!inner->ReadAt(rootOffset + 0x20 * SECTOR_SIZE, descriptor, sizeof(descriptor)))
        return GOD_READ_FAILED;
    if (memcmp(descriptor, kVolumeMagic, 20) != 0)
        return GOD_NOT_A_DISC_IMAGE;

    DirWalk w;
    memset(&w, 0, sizeof(w));
    w.source = inner;
    w.rootOffset = rootOffset;
    w.partitionSize = inner->Size() - rootOffset;
    w.usedEnd = 0x21 * SECTOR_SIZE;
    w.extentCapacity = 1024;
    w.starts = (unsigned long long *)malloc(w.extentCapacity * sizeof(unsigned long long));
    w.ends = (unsigned long long *)malloc(w.extentCapacity * sizeof(unsigned long long));
    if (w.starts == NULL || w.ends == NULL)
    {
        free(w.starts);
        free(w.ends);
        return GOD_OUT_OF_MEMORY;
    }
    // The volume descriptor and what's before it.
    AddExtent(w, 0, 0x22 * SECTOR_SIZE);

    GodResult result = WalkTable(w, ReadLE32(descriptor + 20), ReadLE32(descriptor + 24), 0, true);
    if (result == GOD_OK && w.outOfMemory)
        result = GOD_OUT_OF_MEMORY;
    if (result != GOD_OK)
    {
        free(w.starts);
        free(w.ends);
        return result;
    }

    // Sorted by start (an insertion sort: a disc's files are nearly in
    // order already), then overlapping and touching ranges merged.
    for (unsigned long i = 1; i < w.extentCount; ++i)
    {
        const unsigned long long ks = w.starts[i], ke = w.ends[i];
        unsigned long j = i;
        while (j > 0 && w.starts[j - 1] > ks)
        {
            w.starts[j] = w.starts[j - 1];
            w.ends[j] = w.ends[j - 1];
            --j;
        }
        w.starts[j] = ks;
        w.ends[j] = ke;
    }
    unsigned long n = 0;
    for (unsigned long i = 0; i < w.extentCount; ++i)
    {
        if (n > 0 && w.starts[i] <= w.ends[n - 1])
        {
            if (w.ends[i] > w.ends[n - 1])
                w.ends[n - 1] = w.ends[i];
        }
        else
        {
            w.starts[n] = w.starts[i];
            w.ends[n] = w.ends[i];
            n++;
        }
    }

    free(starts);
    free(ends);
    starts = w.starts;
    ends = w.ends;
    count = n;
    usedBytes = 0;
    for (unsigned long i = 0; i < n; ++i)
        usedBytes += ends[i] - starts[i];
    return GOD_OK;
}

bool UsedSectorsSource::ReadAt(unsigned long long offset, void *buffer, unsigned long len)
{
    if (starts == NULL || offset < rootOffset)
        return inner->ReadAt(offset, buffer, len);

    unsigned char *out = (unsigned char *)buffer;
    memset(out, 0, len);
    const unsigned long long from = offset - rootOffset, to = from + len;

    // The first range that ends after from, by binary search.
    unsigned long lo = 0, hi = count;
    while (lo < hi)
    {
        const unsigned long mid = (lo + hi) / 2;
        if (ends[mid] <= from)
            lo = mid + 1;
        else
            hi = mid;
    }
    for (unsigned long i = lo; i < count && starts[i] < to; ++i)
    {
        const unsigned long long a = (starts[i] > from) ? starts[i] : from;
        const unsigned long long b = (ends[i] < to) ? ends[i] : to;
        if (b > a && !inner->ReadAt(rootOffset + a, out + (a - from), (unsigned long)(b - a)))
            return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Writing the package
// ---------------------------------------------------------------------------

struct PackagePaths
{
    char titleDir[512];   // <root>\<TitleID>
    char typeDir[512];    // <root>\<TitleID>\00007000, or 00005000
    char header[512];     // ...\<MediaID>
    char dataDir[512];    // ...\<MediaID>.data
};

static bool BuildPaths(const char *contentRoot, const GodTitleInfo &title, PackagePaths *p)
{
    int n1 = _snprintf(p->titleDir, sizeof(p->titleDir), "%s\\%08lX", contentRoot, title.titleId);
    const unsigned long type = (title.contentType != 0) ? title.contentType : CONTENT_TYPE_GOD;
    int n2 = _snprintf(p->typeDir, sizeof(p->typeDir), "%s\\%08lX", p->titleDir, type);
    int n3 = _snprintf(p->header, sizeof(p->header), "%s\\%08lX", p->typeDir, title.mediaId);
    int n4 = _snprintf(p->dataDir, sizeof(p->dataDir), "%s.data", p->header);

    // _snprintf on this toolchain doesn't terminate on truncation.
    p->titleDir[sizeof(p->titleDir) - 1] = p->typeDir[sizeof(p->typeDir) - 1] = '\0';
    p->header[sizeof(p->header) - 1] = p->dataDir[sizeof(p->dataDir) - 1] = '\0';

    return n1 > 0 && n2 > 0 && n3 > 0 && n4 > 0 && (size_t)n4 < sizeof(p->dataDir) - 16;
}

static void PartPath(const PackagePaths &p, unsigned long part, char *out, size_t outSize)
{
    _snprintf(out, outSize, "%s\\Data%04lu", p.dataDir, part);
    out[outSize - 1] = '\0';
}

static bool EnsureDirectory(const char *path)
{
    if (CreateDirectoryA(path, NULL))
        return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

// Takes away a package at these paths - a previous install of the same disc,
// or what a failed conversion left. The header goes first, so the package
// stops being visible before its data does. The title and type folders are
// only removed if empty: they also hold the game's DLC and title updates.
static void RemovePackage(const PackagePaths &p)
{
    DeleteFileA(p.header);

    char part[600];
    for (unsigned long i = 0; i < 10000; ++i)
    {
        PartPath(p, i, part, sizeof(part));
        if (!DeleteFileA(part))
            break; // Data files are numbered without gaps
    }

    RemoveDirectoryA(p.dataDir);
    RemoveDirectoryA(p.typeDir);
    RemoveDirectoryA(p.titleDir);
}

static bool PathsFor(const char *contentRoot, unsigned long titleId, unsigned long mediaId, PackagePaths *p)
{
    GodTitleInfo title;
    memset(&title, 0, sizeof(title));
    title.titleId = titleId;
    title.mediaId = mediaId;
    // Named for its title ID: an Original Xbox package.
    title.contentType = (mediaId == titleId) ? GOD_CONTENT_XBOX_ORIGINAL : CONTENT_TYPE_GOD;
    return BuildPaths(contentRoot, title, p);
}

static unsigned long long FileSize(const char *path, bool *exists)
{
    *exists = false;
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return 0;
    *exists = true;
    unsigned long long size = 0;
    if (_fseeki64(f, 0, SEEK_END) == 0)
    {
        __int64 at = _ftelli64(f);
        if (at > 0)
            size = (unsigned long long)at;
    }
    fclose(f);
    return size;
}

unsigned long long GodPackageSizeOnDisk(const char *contentRoot, unsigned long titleId, unsigned long mediaId)
{
    PackagePaths paths;
    if (!PathsFor(contentRoot, titleId, mediaId, &paths))
        return 0;

    bool exists = false;
    unsigned long long total = FileSize(paths.header, &exists);
    if (!exists)
        return 0;

    char part[600];
    for (unsigned long i = 0; i < 10000; ++i)
    {
        PartPath(paths, i, part, sizeof(part));
        unsigned long long size = FileSize(part, &exists);
        if (!exists)
            break;
        total += size;
    }
    return total;
}

void GodRemovePackage(const char *contentRoot, unsigned long titleId, unsigned long mediaId)
{
    PackagePaths paths;
    if (PathsFor(contentRoot, titleId, mediaId, &paths))
        RemovePackage(paths);
}

// UTF-8 to UTF-16 big-endian, into a header field of fieldBytes, always
// terminated. Characters outside the BMP become '?' - the field is UCS-2.
static void WriteTitleField(unsigned char *field, size_t fieldBytes, const char *utf8)
{
    size_t maxChars = fieldBytes / 2 - 1;
    size_t n = 0;
    const unsigned char *s = (const unsigned char *)utf8;

    while (*s != 0 && n < maxChars)
    {
        unsigned long c = *s++;
        int extra = 0;

        if (c >= 0xF0)      { c &= 0x07; extra = 3; }
        else if (c >= 0xE0) { c &= 0x0F; extra = 2; }
        else if (c >= 0xC0) { c &= 0x1F; extra = 1; }
        else if (c >= 0x80) { c = '?'; }

        for (; extra > 0 && (*s & 0xC0) == 0x80; --extra)
            c = (c << 6) | (*s++ & 0x3F);
        if (extra > 0 || c > 0xFFFF)
            c = '?';

        WriteBE16(field + n * 2, c);
        ++n;
    }
    WriteBE16(field + n * 2, 0);
}

static void BuildHeader(unsigned char *h, const GodImageInfo &info, const char *titleName,
                        const unsigned char *iconPng, unsigned long iconPngSize,
                        const unsigned char mhtHash[20], unsigned long long partsTotalSize)
{
    memset(h, 0, HEADER_SIZE);

    memcpy(h + 0x000, "LIVE", 4);  // signature left blank - modded consoles don't check it
    memset(h + 0x22C, 0xFF, 8);    // first license entry: any

    WriteBE32(h + 0x340, 0xAD0E);  // header size
    WriteBE32(h + 0x344, info.title.contentType != 0 ? info.title.contentType : CONTENT_TYPE_GOD);
    WriteBE32(h + 0x348, 2);       // metadata version

    // Version and base version (0x358, 0x35C) stay 0, as in both reference
    // tools' output.
    // An Original Xbox disc has no media ID: 0, as iso2god-rs writes it.
    WriteBE32(h + 0x354, info.title.contentType == GOD_CONTENT_XBOX_ORIGINAL ? 0 : info.title.mediaId);
    WriteBE32(h + 0x360, info.title.titleId);
    h[0x364] = info.title.platform;
    h[0x365] = info.title.executableType;
    h[0x366] = info.title.discNumber;
    h[0x367] = info.title.discCount;

    // SVOD volume descriptor.
    h[0x379] = 0x24;               // descriptor size
    h[0x37A] = 0x05;               // block cache element count
    h[0x37B] = 0x05;               // worker thread processor
    h[0x37C] = 0x11;               // worker thread priority
    memcpy(h + 0x37D, mhtHash, 20);// first Data file's master hash block
    WriteBE24(h + 0x392, info.blockCount);
    WriteBE16(h + 0x395, 0);       // blocks not allocated

    WriteBE32(h + 0x39D, info.partCount);
    WriteBE64(h + 0x3A1, partsTotalSize);
    WriteBE32(h + 0x3A9, 1);       // descriptor type: SVOD

    WriteTitleField(h + 0x411, 0x80, titleName);  // display name (first locale)
    WriteTitleField(h + 0x1691, 0x80, titleName); // title name

    // The same icon as both the package thumbnail and the title thumbnail,
    // as Iso2God does - for a game they are one and the same. Without one,
    // both sizes stay 0 and the dashboard shows its placeholder.
    if (iconPng != NULL && iconPngSize > 0 && iconPngSize <= GOD_ICON_MAX)
    {
        WriteBE32(h + 0x1712, iconPngSize);
        WriteBE32(h + 0x1716, iconPngSize);
        memcpy(h + 0x171A, iconPng, iconPngSize);
        memcpy(h + 0x571A, iconPng, iconPngSize);
    }

    Sha1(h + 0x344, HEADER_SIZE - 0x344, h + 0x32C);
}

// Reads len bytes of the partition at offset, zero-filling anything past the
// end of the image. A game's last file can end mid-block, and the image may
// be cut short right after it.
static bool ReadPartition(GodSource *source, const GodImageInfo &info, unsigned long long offset,
                          unsigned char *out, unsigned long len)
{
    unsigned long long imageSize = source->Size();
    unsigned long long at = info.rootOffset + offset;

    unsigned long avail = 0;
    if (at < imageSize)
        avail = (imageSize - at < len) ? (unsigned long)(imageSize - at) : len;

    if (avail > 0 && !source->ReadAt(at, out, avail))
        return false;
    if (avail < len)
        memset(out + avail, 0, len - avail);
    return true;
}

// A sub-hash block for the n data blocks after it, and its own hash into the
// Data file's master block.
static void HashGroup(unsigned char *hashBlock, unsigned long n, unsigned char *masterEntry)
{
    const unsigned char *data = hashBlock + BLOCK_SIZE;
    memset(hashBlock, 0, BLOCK_SIZE);
    for (unsigned long b = 0; b < n; ++b)
        Sha1(data + b * BLOCK_SIZE, BLOCK_SIZE, hashBlock + b * 20);
    Sha1(hashBlock, BLOCK_SIZE, masterEntry);
}

// What can only be written once all the data has been: the Data files' master
// hash blocks, then the header.
static GodResult WriteMastersAndHeader(const PackagePaths &paths, const GodImageInfo &info, unsigned char *masters,
                                       const char *titleName, const unsigned char *iconPng, unsigned long iconPngSize)
{
    // Chain the master blocks, last to first: each gets the hash of the one
    // after it appended. A full part's master holds 0xCB entries, so the
    // chain entry is the 0xCC'th - the block has room for exactly that.
    // Every part but the last is full.
    for (unsigned long part = info.partCount - 1; part > 0; --part)
        Sha1(masters + part * BLOCK_SIZE, BLOCK_SIZE, masters + (part - 1) * BLOCK_SIZE + GROUPS_PER_PART * 20);

    for (unsigned long part = 0; part < info.partCount; ++part)
    {
        char partPath[600];
        PartPath(paths, part, partPath, sizeof(partPath));
        FILE *f = fopen(partPath, "r+b");
        if (f == NULL)
            return GOD_WRITE_FAILED;
        const bool wrote = fwrite(masters + part * BLOCK_SIZE, 1, BLOCK_SIZE, f) == BLOCK_SIZE;
        if (fclose(f) != 0 || !wrote)
            return GOD_WRITE_FAILED;
    }

    // The header last: until it exists, nothing shows the package.
    unsigned char *header = (unsigned char *)malloc(HEADER_SIZE);
    if (header == NULL)
        return GOD_OUT_OF_MEMORY;
    unsigned char mhtHash[20];
    Sha1(masters, BLOCK_SIZE, mhtHash);
    BuildHeader(header, info, titleName, iconPng, iconPngSize, mhtHash, info.outputSize - HEADER_SIZE);

    FILE *f = fopen(paths.header, "wb");
    bool ok = f != NULL && fwrite(header, 1, HEADER_SIZE, f) == HEADER_SIZE;
    if (f != NULL && fclose(f) != 0)
        ok = false;
    free(header);
    return ok ? GOD_OK : GOD_WRITE_FAILED;
}

GodResult GodConvert(GodSource *source, const GodImageInfo &info, const char *contentRoot,
                     const char *titleName, const unsigned char *iconPng, unsigned long iconPngSize,
                     GodProgressFn progress, void *progressContext,
                     char *outPackagePath, unsigned long outPackagePathSize,
                     GodTimings *outTimings)
{
    GodTimings timings;
    memset(&timings, 0, sizeof(timings));

    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);
    const double msPerTick = 1000.0 / (double)freq.QuadPart;

    PackagePaths paths;
    if (!BuildPaths(contentRoot, info.title, &paths))
        return GOD_WRITE_FAILED;

    // A previous install of this disc is replaced, not merged: a leftover
    // Data file past the new last one would be harmless, a stale header not.
    RemovePackage(paths);

    if (!EnsureDirectory(paths.titleDir) || !EnsureDirectory(paths.typeDir) || !EnsureDirectory(paths.dataDir))
    {
        RemovePackage(paths);
        return GOD_WRITE_FAILED;
    }

    // Every master hash block is kept until the end: each one's last entry is
    // the hash of the next, so none is final until all the data is written.
    // Under 200KB for a full dual-layer disc.
    unsigned char *masters = (unsigned char *)calloc(info.partCount, BLOCK_SIZE);

    // Hash blocks, each followed by the data blocks it covers, laid out as
    // they go on disk, so several groups are a single write.
    // Straight to the drive, not through the console's file cache, so the
    // memory is aligned; every write here is a whole number of blocks.
    unsigned char *groups =
        (unsigned char *)VirtualAlloc(NULL, GROUPS_PER_WRITE * GROUP_FILE_SIZE, MEM_COMMIT, PAGE_READWRITE);

    if (masters == NULL || groups == NULL)
    {
        free(masters);
        if (groups != NULL)
            VirtualFree(groups, 0, MEM_RELEASE);
        RemovePackage(paths);
        return GOD_OUT_OF_MEMORY;
    }

    GodResult result = GOD_OK;
    unsigned long blocksDone = 0;
    char partPath[600];

    for (unsigned long part = 0; part < info.partCount && result == GOD_OK; ++part)
    {
        PartPath(paths, part, partPath, sizeof(partPath));

        HANDLE f = CreateFileA(partPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_NO_BUFFERING, NULL);
        if (f == INVALID_HANDLE_VALUE)
        {
            result = GOD_WRITE_FAILED;
            break;
        }

        unsigned char *master = masters + part * BLOCK_SIZE;
        unsigned long blocksThisPart = (part + 1 < info.partCount) ? BLOCKS_PER_PART : LastPartBlocks(info);

        // Placeholder for the master hash block, filled in once the chain is known.
        memset(groups, 0, BLOCK_SIZE);
        DWORD wrote = 0;
        if (!WriteFile(f, groups, BLOCK_SIZE, &wrote, NULL) || wrote != BLOCK_SIZE)
            result = GOD_WRITE_FAILED;
        DWORD waiting = 0; // bytes of groups not written yet

        for (unsigned long g = 0; result == GOD_OK && g * BLOCKS_PER_GROUP < blocksThisPart; ++g)
        {
            unsigned long n = blocksThisPart - g * BLOCKS_PER_GROUP;
            if (n > BLOCKS_PER_GROUP)
                n = BLOCKS_PER_GROUP;

            unsigned char *hashBlock = groups + waiting;
            unsigned char *data = hashBlock + BLOCK_SIZE;

            QueryPerformanceCounter(&t0);
            bool readOk = ReadPartition(source, info, (unsigned long long)blocksDone * BLOCK_SIZE, data, n * BLOCK_SIZE);
            QueryPerformanceCounter(&t1);
            timings.readMs += (double)(t1.QuadPart - t0.QuadPart) * msPerTick;
            if (!readOk)
            {
                result = GOD_READ_FAILED;
                break;
            }

            HashGroup(hashBlock, n, master + g * 20);
            QueryPerformanceCounter(&t0);
            timings.hashMs += (double)(t0.QuadPart - t1.QuadPart) * msPerTick;

            waiting += (1 + n) * BLOCK_SIZE;
            const bool lastOfPart = (g + 1) * BLOCKS_PER_GROUP >= blocksThisPart;
            bool writeOk = true;
            if (lastOfPart || waiting + GROUP_FILE_SIZE > GROUPS_PER_WRITE * GROUP_FILE_SIZE)
            {
                DriveTurn turn;
                writeOk = WriteFile(f, groups, waiting, &wrote, NULL) && wrote == waiting;
                waiting = 0;
            }
            QueryPerformanceCounter(&t1);
            timings.writeMs += (double)(t1.QuadPart - t0.QuadPart) * msPerTick;
            if (!writeOk)
            {
                result = GOD_WRITE_FAILED;
                break;
            }

            blocksDone += n;
            if (progress != NULL)
            {
                unsigned long long done = (unsigned long long)blocksDone * BLOCK_SIZE;
                if (done > info.usedSize)
                    done = info.usedSize;
                bool keepGoing = progress(done, info.usedSize, progressContext);
                QueryPerformanceCounter(&t0);
                timings.progressMs += (double)(t0.QuadPart - t1.QuadPart) * msPerTick;
                if (!keepGoing)
                    result = GOD_CANCELLED;
            }
        }

        if (!CloseHandle(f) && result == GOD_OK)
            result = GOD_WRITE_FAILED;
    }

    if (result == GOD_OK)
        result = WriteMastersAndHeader(paths, info, masters, titleName, iconPng, iconPngSize);

    free(masters);
    VirtualFree(groups, 0, MEM_RELEASE);

    if (outTimings != NULL)
        *outTimings = timings;

    if (result != GOD_OK)
    {
        RemovePackage(paths);
        return result;
    }

    if (outPackagePath != NULL && outPackagePathSize > 0)
    {
        _snprintf(outPackagePath, outPackagePathSize, "%s", paths.header);
        outPackagePath[outPackagePathSize - 1] = '\0';
    }
    return GOD_OK;
}

// ---------------------------------------------------------------------------
// Writing the package while the image arrives
// ---------------------------------------------------------------------------

#define GROUP_DATA_SIZE (BLOCKS_PER_GROUP * BLOCK_SIZE)

// Room for a Data file's master hash block, then the groups.
#define BATCH_SIZE (BLOCK_SIZE + GROUPS_PER_WRITE * GROUP_FILE_SIZE)

// How much more of the partition to have before looking for the file system
// again, when some of it wasn't there yet: doubling, so a disc with its tables
// spread all over it is walked a few times and not hundreds.
#define INSPECT_STEP     (64ULL * 1024 * 1024)
#define INSPECT_STEP_MAX (512ULL * 1024 * 1024)

struct GodStreamWriter::Batch
{
    unsigned char *memory;    // BATCH_SIZE, aligned: it's written straight to the drive
    unsigned long firstBlock; // the partition's
    unsigned long blocks;
};

#define STREAM_LOCK ((CRITICAL_SECTION *)lock)

// The image as far as it has been written, for GodInspect. A read past that
// fails and is noted: GodInspect shrugs off some reads that fail, so its
// answer only counts if none did.
class GodStreamWriter::WrittenImage : public GodSource
{
public:
    explicit WrittenImage(GodStreamWriter *writer) : w(writer), needed(0) {}

    bool ReadAt(unsigned long long offset, void *buffer, unsigned long len)
    {
        unsigned char *out = (unsigned char *)buffer;
        // Before the partition is only another kind of disc's volume
        // descriptor, and that was looked for, and not there, on the way.
        while (len > 0 && offset < w->rootOffset)
        {
            *out++ = 0;
            offset++;
            len--;
        }
        if (len == 0)
            return true;
        const unsigned long long from = offset - w->rootOffset;
        if (from + len > (unsigned long long)w->writtenBlocks * BLOCK_SIZE)
        {
            if (from + len > needed)
                needed = from + len;
            return false;
        }
        return w->ReadBack(from, out, len);
    }
    unsigned long long Size() { return w->imageSize; }

    unsigned long long Needed() const { return needed; } // of the partition; 0 if it was all there

private:
    GodStreamWriter *w;
    unsigned long long needed;
};

static DWORD WINAPI StreamWriterEntry(LPVOID param)
{
    ((GodStreamWriter *)param)->WorkerLoop();
    return 0;
}

GodStreamWriter::GodStreamWriter(const char *stagingDir, unsigned long long size, GodWantPackageFn wantFn,
                                 void *context)
    : imageSize(size), want(wantFn), wantContext(context), batches(NULL), masters(NULL), readBuffer(NULL),
      imagePos(0), candidate(0), rooted(false), fillAt(-1), fillBytes(0), fillCapacity(0), nextBlock(0), ended(false),
      file(INVALID_HANDLE_VALUE), filePart(0), readFile(INVALID_HANDLE_VALUE), readPart(0), writtenBlocks(0),
      partsMade(0), inspectAt(0), inspectStep(INSPECT_STEP), lock(NULL), batchReady(NULL), batchFree(NULL),
      thread(NULL), head(0), count(0), noMore(false), stopped(false), result(GOD_OK), inspected(false),
      rootOffset(0), complete(false)
{
    _snprintf(dir, sizeof(dir), "%s", stagingDir);
    dir[sizeof(dir) - 1] = '\0';
    memset(&info, 0, sizeof(info));
    memset(&timings, 0, sizeof(timings));
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    msPerTick = 1000.0 / (double)freq.QuadPart;
}

bool GodStreamWriter::Start()
{
    if (!EnsureDirectory(dir))
        return false;

    const unsigned long maxBlocks = (unsigned long)((imageSize + BLOCK_SIZE - 1) / BLOCK_SIZE);
    masters = (unsigned char *)calloc(maxBlocks / BLOCKS_PER_PART + 1, BLOCK_SIZE);
    readBuffer = (unsigned char *)VirtualAlloc(NULL, BLOCK_SIZE, MEM_COMMIT, PAGE_READWRITE);
    batches = (Batch *)calloc(BATCHES, sizeof(Batch));
    if (masters == NULL || readBuffer == NULL || batches == NULL)
        return false;
    for (int i = 0; i < BATCHES; ++i)
    {
        batches[i].memory = (unsigned char *)VirtualAlloc(NULL, BATCH_SIZE, MEM_COMMIT, PAGE_READWRITE);
        if (batches[i].memory == NULL)
            return false;
    }

    lock = malloc(sizeof(CRITICAL_SECTION));
    if (lock == NULL)
        return false;
    InitializeCriticalSection(STREAM_LOCK);
    batchReady = CreateEvent(NULL, FALSE, FALSE, NULL);
    batchFree = CreateEvent(NULL, FALSE, FALSE, NULL);
    if (batchReady == NULL || batchFree == NULL)
        return false;

    // The directory walk is recursive, and this is where it runs.
    thread = CreateThread(NULL, 256 * 1024, StreamWriterEntry, this, CREATE_SUSPENDED, NULL);
    if (thread == NULL)
        return false;
#ifdef _XBOX
    // Beside the thread that feeds it (3), as the read-ahead is for an
    // install after the download: core 1 has the install to itself.
    XSetThreadProcessor((HANDLE)thread, 2);
#endif
    ResumeThread((HANDLE)thread);
    return true;
}

GodStreamWriter::~GodStreamWriter()
{
    if (thread != NULL)
    {
        EnterCriticalSection(STREAM_LOCK);
        noMore = true;
        if (!ended)
            stopped = true; // what's waiting isn't wanted
        LeaveCriticalSection(STREAM_LOCK);
        SetEvent((HANDLE)batchReady);
        WaitForSingleObject((HANDLE)thread, INFINITE);
        CloseHandle((HANDLE)thread);
    }
    CloseParts();
    DeleteStaged();

    if (batches != NULL)
    {
        for (int i = 0; i < BATCHES; ++i)
            if (batches[i].memory != NULL)
                VirtualFree(batches[i].memory, 0, MEM_RELEASE);
        free(batches);
    }
    if (readBuffer != NULL)
        VirtualFree(readBuffer, 0, MEM_RELEASE);
    free(masters);
    if (batchReady != NULL)
        CloseHandle((HANDLE)batchReady);
    if (batchFree != NULL)
        CloseHandle((HANDLE)batchFree);
    if (lock != NULL)
    {
        DeleteCriticalSection(STREAM_LOCK);
        free(lock);
    }
}

void GodStreamWriter::StagedPart(unsigned long part, char *out, unsigned long outSize) const
{
    _snprintf(out, outSize, "%s\\Data%04lu", dir, part);
    out[outSize - 1] = '\0';
}

void GodStreamWriter::CloseParts()
{
    if ((HANDLE)file != INVALID_HANDLE_VALUE)
        CloseHandle((HANDLE)file);
    if ((HANDLE)readFile != INVALID_HANDLE_VALUE)
        CloseHandle((HANDLE)readFile);
    file = readFile = INVALID_HANDLE_VALUE;
}

void GodStreamWriter::DeleteStaged()
{
    for (unsigned long part = 0; part < partsMade; ++part)
    {
        char path[360];
        StagedPart(part, path, sizeof(path));
        DeleteFileA(path);
    }
    partsMade = 0;
    RemoveDirectoryA(dir);
}

// Where in a batch its at'th byte of data goes, past the hash blocks before it.
unsigned char *GodStreamWriter::DataAt(Batch &b, unsigned long at) const
{
    return b.memory + BLOCK_SIZE + at / GROUP_DATA_SIZE * GROUP_FILE_SIZE + BLOCK_SIZE + at % GROUP_DATA_SIZE;
}

// A batch to fill, waiting for one if need be. False once no more is wanted.
bool GodStreamWriter::Claim()
{
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    for (;;)
    {
        EnterCriticalSection(STREAM_LOCK);
        const bool over = stopped || (inspected && nextBlock >= info.blockCount);
        if (!over && count < BATCHES)
            fillAt = (head + count) % BATCHES;
        LeaveCriticalSection(STREAM_LOCK);
        if (over)
            return false;
        if (fillAt >= 0)
            break;
        WaitForSingleObject((HANDLE)batchFree, 1000);
    }
    QueryPerformanceCounter(&t1);
    timings.readMs += (double)(t1.QuadPart - t0.QuadPart) * msPerTick;

    // Whole groups, up to the end of the Data file they're in.
    unsigned long groups = GROUPS_PER_PART - nextBlock % BLOCKS_PER_PART / BLOCKS_PER_GROUP;
    if (groups > GROUPS_PER_WRITE)
        groups = GROUPS_PER_WRITE;
    fillBytes = 0;
    fillCapacity = groups * GROUP_DATA_SIZE;
    return true;
}

// Hands over the batch being filled.
void GodStreamWriter::Push()
{
    // The image can end part way through a block: the rest of it is zeros.
    const unsigned long over = fillBytes % BLOCK_SIZE;
    if (over != 0)
    {
        memset(DataAt(batches[fillAt], fillBytes), 0, BLOCK_SIZE - over);
        fillBytes += BLOCK_SIZE - over;
    }
    Batch &b = batches[fillAt];
    b.firstBlock = nextBlock;
    b.blocks = fillBytes / BLOCK_SIZE;
    nextBlock += b.blocks;
    fillAt = -1;
    fillBytes = 0;

    EnterCriticalSection(STREAM_LOCK);
    count++;
    LeaveCriticalSection(STREAM_LOCK);
    SetEvent((HANDLE)batchReady);
}

void GodStreamWriter::Copy(const unsigned char *data, unsigned long len)
{
    imagePos += len;
    while (len > 0)
    {
        unsigned long run = GROUP_DATA_SIZE - fillBytes % GROUP_DATA_SIZE;
        if (run > len)
            run = len;
        memcpy(DataAt(batches[fillAt], fillBytes), data, run);
        fillBytes += run;
        data += run;
        len -= run;
    }
}

void GodStreamWriter::Feed(const unsigned char *data, unsigned long len)
{
    // GodInspect's places for a partition, in the order they go by.
    static const unsigned long long kRoots[] = { 0x0ULL, 0x2080000ULL, 0xFD90000ULL, 0x18300000ULL };
    const int rootCount = sizeof(kRoots) / sizeof(kRoots[0]);

    while (len > 0 && thread != NULL && !ended)
    {
        if (!rooted)
        {
            if (candidate == rootCount)
                return; // not a disc: Complete says so
            const unsigned long long root = kRoots[candidate];
            if (imagePos < root)
            {
                const unsigned long skip = root - imagePos < len ? (unsigned long)(root - imagePos) : len;
                imagePos += skip;
                data += skip;
                len -= skip;
                continue;
            }

            // Kept as if this were it, until the volume descriptor says.
            if (fillAt < 0 && !Claim())
                return;
            const unsigned long at = 0x20UL * (unsigned long)SECTOR_SIZE;
            const unsigned long rest = at + (unsigned long)SECTOR_SIZE - fillBytes;
            const unsigned long take = rest < len ? rest : len;
            Copy(data, take);
            data += take;
            len -= take;
            if (take == rest)
            {
                rooted = memcmp(DataAt(batches[fillAt], at), kVolumeMagic, 20) == 0;
                if (rooted)
                    rootOffset = root;
                else
                {
                    candidate++;
                    fillBytes = 0;
                }
            }
            continue;
        }

        if (fillAt < 0 && !Claim())
            return;
        const unsigned long room = fillCapacity - fillBytes;
        const unsigned long take = room < len ? room : len;
        Copy(data, take);
        data += take;
        len -= take;
        if (fillBytes == fillCapacity)
            Push();
    }
}

GodResult GodStreamWriter::Complete(GodImageInfo *outInfo)
{
    if (thread == NULL)
        return GOD_OUT_OF_MEMORY;
    if (rooted && fillAt >= 0 && fillBytes > 0)
        Push();
    ended = true;
    EnterCriticalSection(STREAM_LOCK);
    noMore = true;
    LeaveCriticalSection(STREAM_LOCK);
    SetEvent((HANDLE)batchReady);
    WaitForSingleObject((HANDLE)thread, INFINITE);
    CloseHandle((HANDLE)thread);
    thread = NULL;

    if (!rooted)
        StopWith(GOD_NOT_A_DISC_IMAGE);
    else if (!stopped && writtenBlocks < info.blockCount)
        StopWith(GOD_READ_FAILED); // the image stopped short of its own files
    else if (!stopped && writtenBlocks > info.blockCount)
    {
        const GodResult trimmed = TrimTo(info);
        if (trimmed != GOD_OK)
            StopWith(trimmed);
    }
    CloseParts();
    if (inspected)
        *outInfo = info;
    complete = !stopped;
    return result;
}

// The writing is over, and what there is of the package goes now: a disc that
// isn't wanted as one needs the room for what it's installed as.
void GodStreamWriter::StopWith(GodResult why)
{
    EnterCriticalSection(STREAM_LOCK);
    stopped = true;
    result = why;
    LeaveCriticalSection(STREAM_LOCK);
    CloseParts();
    DeleteStaged();
    SetEvent((HANDLE)batchFree);
}

void GodStreamWriter::WorkerLoop()
{
    for (;;)
    {
        EnterCriticalSection(STREAM_LOCK);
        const bool have = count > 0;
        const bool last = noMore;
        const bool stop = stopped;
        const int at = head;
        LeaveCriticalSection(STREAM_LOCK);

        if (stop)
            return;
        if (!have)
        {
            if (last)
                break;
            WaitForSingleObject((HANDLE)batchReady, 1000);
            continue;
        }

        const GodResult wrote = WriteBatch(batches[at]);

        EnterCriticalSection(STREAM_LOCK);
        head = (head + 1) % BATCHES;
        count--;
        LeaveCriticalSection(STREAM_LOCK);
        SetEvent((HANDLE)batchFree);

        if (wrote != GOD_OK)
        {
            StopWith(wrote);
            return;
        }
        if (!inspected)
            Inspect(false);
    }
    if (!inspected && writtenBlocks > 0)
        Inspect(true);
}

GodResult GodStreamWriter::WriteBatch(Batch &b)
{
    // No further than the disc's files reach, once that's known.
    unsigned long blocks = b.blocks;
    if (inspected)
    {
        if (b.firstBlock >= info.blockCount)
            return GOD_OK;
        if (blocks > info.blockCount - b.firstBlock)
            blocks = info.blockCount - b.firstBlock;
    }

    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    const unsigned long part = b.firstBlock / BLOCKS_PER_PART;
    const unsigned long firstGroup = b.firstBlock % BLOCKS_PER_PART / BLOCKS_PER_GROUP;
    unsigned long groups = 0;
    for (unsigned long done = 0; done < blocks; done += BLOCKS_PER_GROUP, ++groups)
    {
        const unsigned long n = blocks - done < BLOCKS_PER_GROUP ? blocks - done : BLOCKS_PER_GROUP;
        HashGroup(b.memory + BLOCK_SIZE + groups * GROUP_FILE_SIZE, n,
                  masters + part * BLOCK_SIZE + (firstGroup + groups) * 20);
    }
    QueryPerformanceCounter(&t1);
    timings.hashMs += (double)(t1.QuadPart - t0.QuadPart) * msPerTick;

    // A new Data file starts with its master hash block: zeros, until the end.
    const unsigned char *from = b.memory + BLOCK_SIZE;
    DWORD bytes = (groups + blocks) * BLOCK_SIZE;
    DWORD at = (1 + firstGroup * (1 + BLOCKS_PER_GROUP)) * BLOCK_SIZE;
    if (firstGroup == 0)
    {
        memset(b.memory, 0, BLOCK_SIZE);
        from -= BLOCK_SIZE;
        bytes += BLOCK_SIZE;
        at = 0;

        if ((HANDLE)file != INVALID_HANDLE_VALUE)
        {
            const bool closed = CloseHandle((HANDLE)file) != 0;
            file = INVALID_HANDLE_VALUE;
            if (!closed)
                return GOD_WRITE_FAILED;
        }
        char path[360];
        StagedPart(part, path, sizeof(path));
        file = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_NO_BUFFERING, NULL);
        if ((HANDLE)file == INVALID_HANDLE_VALUE)
            return GOD_WRITE_FAILED;
        filePart = part;
        partsMade = part + 1;
    }

    bool ok;
    {
        DriveTurn turn;
        DWORD wrote = 0;
        // ReadBack moves the same file about.
        ok = SetFilePointer((HANDLE)file, (LONG)at, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
             WriteFile((HANDLE)file, from, bytes, &wrote, NULL) && wrote == bytes;
    }
    QueryPerformanceCounter(&t0);
    timings.writeMs += (double)(t0.QuadPart - t1.QuadPart) * msPerTick;
    if (!ok)
        return GOD_WRITE_FAILED;
    writtenBlocks = b.firstBlock + blocks;
    return GOD_OK;
}

// The partition's bytes from offset, out of the Data files. All of them are
// known to be written.
bool GodStreamWriter::ReadBack(unsigned long long offset, unsigned char *out, unsigned long len)
{
    while (len > 0)
    {
        const unsigned long block = (unsigned long)(offset / BLOCK_SIZE);
        const unsigned long within = (unsigned long)(offset % BLOCK_SIZE);
        const unsigned long part = block / BLOCKS_PER_PART, inPart = block % BLOCKS_PER_PART;

        HANDLE from = (HANDLE)file;
        if (part != filePart)
        {
            if ((HANDLE)readFile == INVALID_HANDLE_VALUE || readPart != part)
            {
                if ((HANDLE)readFile != INVALID_HANDLE_VALUE)
                    CloseHandle((HANDLE)readFile);
                char path[360];
                StagedPart(part, path, sizeof(path));
                readFile = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                       FILE_FLAG_NO_BUFFERING, NULL);
                readPart = part;
            }
            from = (HANDLE)readFile;
        }
        // Past the master block, and a hash block for each group up to its own.
        const LONG at = (LONG)((1 + inPart / BLOCKS_PER_GROUP + 1 + inPart) * BLOCK_SIZE);
        DWORD got = 0;
        if (from == INVALID_HANDLE_VALUE ||
            SetFilePointer(from, at, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER ||
            !ReadFile(from, readBuffer, BLOCK_SIZE, &got, NULL) || got != BLOCK_SIZE)
            return false;

        const unsigned long take = BLOCK_SIZE - within < len ? BLOCK_SIZE - within : len;
        memcpy(out, readBuffer + within, take);
        out += take;
        offset += take;
        len -= take;
    }
    return true;
}

// Reads the disc's file system out of what's written, if it's all there.
void GodStreamWriter::Inspect(bool everythingWritten)
{
    const unsigned long long have = (unsigned long long)writtenBlocks * BLOCK_SIZE;
    if (!everythingWritten && have < inspectAt)
        return;

    WrittenImage image(this);
    GodImageInfo found;
    GodResult read = GodInspect(&image, &found);
    if (image.Needed() > 0)
    {
        if (everythingWritten)
        {
            StopWith(GOD_READ_FAILED);
            return;
        }
        inspectAt = have + inspectStep;
        if (inspectAt < image.Needed())
            inspectAt = image.Needed();
        if (inspectStep < INSPECT_STEP_MAX)
            inspectStep *= 2;
        return;
    }
    if (read == GOD_OK && found.rootOffset != rootOffset)
        read = GOD_BAD_FILESYSTEM; // two partitions, and GodInspect chose the other
    if (read != GOD_OK)
    {
        StopWith(read);
        return;
    }

    EnterCriticalSection(STREAM_LOCK);
    info = found;
    inspected = true;
    LeaveCriticalSection(STREAM_LOCK);
    if (want != NULL && !want(found, wantContext))
        StopWith(GOD_CANCELLED);
}

// Takes off what was written past the last block a file is in, before that
// was known. The last group left is hashed again over the blocks it keeps.
GodResult GodStreamWriter::TrimTo(const GodImageInfo &to)
{
    CloseParts();
    const unsigned long part = to.partCount - 1;
    while (partsMade > to.partCount)
    {
        char path[360];
        StagedPart(--partsMade, path, sizeof(path));
        if (!DeleteFileA(path))
            return GOD_WRITE_FAILED;
    }

    const unsigned long blocks = LastPartBlocks(to);
    const unsigned long group = (blocks - 1) / BLOCKS_PER_GROUP, n = blocks - group * BLOCKS_PER_GROUP;
    const LONG hashAt = (LONG)((1 + group * (1 + BLOCKS_PER_GROUP)) * BLOCK_SIZE);
    char path[360];
    StagedPart(part, path, sizeof(path));
    HANDLE f = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return GOD_WRITE_FAILED;
    DWORD moved = 0;
    bool ok = SetFilePointer(f, hashAt, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
              ReadFile(f, readBuffer, BLOCK_SIZE, &moved, NULL) && moved == BLOCK_SIZE;
    if (ok)
    {
        unsigned char *master = masters + part * BLOCK_SIZE;
        memset(readBuffer + n * 20, 0, BLOCK_SIZE - n * 20);
        memset(master + group * 20, 0, BLOCK_SIZE - group * 20);
        Sha1(readBuffer, BLOCK_SIZE, master + group * 20);
        ok = SetFilePointer(f, hashAt, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
             WriteFile(f, readBuffer, BLOCK_SIZE, &moved, NULL) && moved == BLOCK_SIZE &&
             SetFilePointer(f, (LONG)PartFileSize(blocks), NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
             SetEndOfFile(f);
    }
    if (!CloseHandle(f))
        ok = false;
    if (!ok)
        return GOD_WRITE_FAILED;
    writtenBlocks = to.blockCount;
    return GOD_OK;
}

GodResult GodStreamWriter::Install(const char *contentRoot, const char *titleName, const unsigned char *iconPng,
                                   unsigned long iconPngSize, char *outPackagePath, unsigned long outPackagePathSize)
{
    PackagePaths paths;
    if (!complete || !BuildPaths(contentRoot, info.title, &paths))
        return GOD_WRITE_FAILED;

    RemovePackage(paths); // a previous install of this disc, as in GodConvert
    GodResult placed = GOD_OK;
    if (!EnsureDirectory(paths.titleDir) || !EnsureDirectory(paths.typeDir) || !EnsureDirectory(paths.dataDir))
        placed = GOD_WRITE_FAILED;
    for (unsigned long part = 0; part < info.partCount && placed == GOD_OK; ++part)
    {
        char from[360], to[600];
        StagedPart(part, from, sizeof(from));
        PartPath(paths, part, to, sizeof(to));
        if (!MoveFileA(from, to))
            placed = GOD_WRITE_FAILED;
    }
    if (placed == GOD_OK)
        placed = WriteMastersAndHeader(paths, info, masters, titleName, iconPng, iconPngSize);
    if (placed != GOD_OK)
    {
        RemovePackage(paths);
        return placed;
    }

    if (outPackagePath != NULL && outPackagePathSize > 0)
    {
        _snprintf(outPackagePath, outPackagePathSize, "%s", paths.header);
        outPackagePath[outPackagePathSize - 1] = '\0';
    }
    return GOD_OK;
}

bool GodPatchIcon(const char *headerPath, const unsigned char *iconPng, unsigned long iconPngSize)
{
    if (headerPath == NULL || iconPng == NULL || iconPngSize == 0 || iconPngSize > GOD_ICON_MAX)
        return false;

    unsigned char *h = (unsigned char *)malloc(HEADER_SIZE);
    if (h == NULL)
        return false;

    FILE *f = fopen(headerPath, "rb");
    if (f == NULL) { free(h); return false; }
    bool ok = fread(h, 1, HEADER_SIZE, f) == HEADER_SIZE;
    fclose(f);
    if (!ok) { free(h); return false; }

    // Already has an icon - leave it alone.
    if (ReadBE32(h + 0x1712) != 0 || ReadBE32(h + 0x1716) != 0)
        { free(h); return false; }

    WriteBE32(h + 0x1712, iconPngSize);
    WriteBE32(h + 0x1716, iconPngSize);
    memcpy(h + 0x171A, iconPng, iconPngSize);
    memcpy(h + 0x571A, iconPng, iconPngSize);
    Sha1(h + 0x344, HEADER_SIZE - 0x344, h + 0x32C);

    f = fopen(headerPath, "wb");
    if (f == NULL) { free(h); return false; }
    ok = fwrite(h, 1, HEADER_SIZE, f) == HEADER_SIZE;
    if (fclose(f) != 0) ok = false;
    free(h);
    return ok;
}

// ---------------------------------------------------------------------------
// An installed package, read back as its disc
// ---------------------------------------------------------------------------

GodPackageSource::GodPackageSource() : file(INVALID_HANDLE_VALUE), part(0), blocks(0)
{
    dataDir[0] = '\0';
}

GodPackageSource::~GodPackageSource() { Close(); }

void GodPackageSource::Close()
{
    if ((HANDLE)file != INVALID_HANDLE_VALUE)
        CloseHandle((HANDLE)file);
    file = INVALID_HANDLE_VALUE;
    part = blocks = 0;
}

// Every Data file but the last is full, so the sizes say how much there is:
// all of them from one listing of the folder.
bool GodPackageSource::Open(const char *packagePath)
{
    Close();
    _snprintf(dataDir, sizeof(dataDir), "%s.data", packagePath);
    dataDir[sizeof(dataDir) - 1] = '\0';
    char pattern[600];
    _snprintf(pattern, sizeof(pattern), "%s\\Data*", dataDir);
    pattern[sizeof(pattern) - 1] = '\0';
    WIN32_FIND_DATAA found;
    HANDLE h = FindFirstFileA(pattern, &found);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    do
    {
        const unsigned long fileBlocks = found.nFileSizeLow / BLOCK_SIZE; // 162.6 MB at most
        if (fileBlocks < 3)
            continue; // no room for both hash blocks and any data
        blocks += fileBlocks - 1 - (fileBlocks - 1 + BLOCKS_PER_GROUP) / (1 + BLOCKS_PER_GROUP);
    } while (FindNextFileA(h, &found));
    FindClose(h);
    return blocks > 0;
}

unsigned long long GodPackageSource::Size() { return (unsigned long long)blocks * BLOCK_SIZE; }

bool GodPackageSource::ReadAt(unsigned long long offset, void *buffer, unsigned long len)
{
    unsigned char *out = (unsigned char *)buffer;
    if (offset + len > Size())
        return false;
    while (len > 0)
    {
        // A run at a time: what's left of the group, before its next hash block.
        const unsigned long block = (unsigned long)(offset / BLOCK_SIZE);
        const unsigned long within = (unsigned long)(offset % BLOCK_SIZE);
        const unsigned long wantPart = block / BLOCKS_PER_PART, inPart = block % BLOCKS_PER_PART;
        const unsigned long run = (BLOCKS_PER_GROUP - inPart % BLOCKS_PER_GROUP) * BLOCK_SIZE - within;
        const unsigned long take = run < len ? run : len;

        if ((HANDLE)file == INVALID_HANDLE_VALUE || wantPart != part)
        {
            if ((HANDLE)file != INVALID_HANDLE_VALUE)
                CloseHandle((HANDLE)file);
            char path[600];
            _snprintf(path, sizeof(path), "%s\\Data%04lu", dataDir, wantPart);
            path[sizeof(path) - 1] = '\0';
            file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
            part = wantPart;
            if ((HANDLE)file == INVALID_HANDLE_VALUE)
                return false;
        }
        LARGE_INTEGER at;
        at.QuadPart = (LONGLONG)(2 + inPart / BLOCKS_PER_GROUP + inPart) * BLOCK_SIZE + within; // the hash blocks so far
        DWORD got = 0;
        if (!SetFilePointerEx((HANDLE)file, at, NULL, FILE_BEGIN) || !ReadFile((HANDLE)file, out, take, &got, NULL) ||
            got != take)
            return false;
        out += take;
        offset += take;
        len -= take;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Extracting the disc's files: a folder game
// ---------------------------------------------------------------------------

#define FATX_NAME_MAX 42
#define EXTRACT_CHUNK (1024UL * 1024)
#define EXTRACT_SKIP_MAX (16ULL * 1024 * 1024) // a gap up to this is read through, to keep the read-ahead going

struct ExtractEntry
{
    std::string path;       // relative to the destination, '\' separated
    unsigned long sector;
    unsigned long size;
    bool isDirectory;
};

static bool EntrySectorLess(const ExtractEntry &a, const ExtractEntry &b)
{
    return a.sector < b.sector;
}

// The same tables WalkTable reads, collecting every entry with its path.
// A directory is added before what's in it, so creating them in order always
// finds the parent there. With onlyIn, just that top-level folder and what's
// in it: no other folder's table is read.
static GodResult CollectTable(GodSource *source, unsigned long long rootOffset, unsigned long long partitionSize,
                              unsigned long sector, unsigned long size, const std::string &prefix, int depth,
                              std::vector<ExtractEntry> &out, const char *onlyIn = NULL)
{
    if (size == 0)
        return GOD_OK;
    if (depth > MAX_DIR_DEPTH || size > MAX_TABLE_SIZE)
        return GOD_BAD_FILESYSTEM;

    const unsigned long long tableStart = (unsigned long long)sector * SECTOR_SIZE;
    const unsigned long sectors = (unsigned long)((size + SECTOR_SIZE - 1) / SECTOR_SIZE);
    const unsigned long long tableBytes = (unsigned long long)sectors * SECTOR_SIZE;
    if (tableStart + tableBytes > partitionSize)
        return GOD_BAD_FILESYSTEM;

    unsigned char *table = (unsigned char *)malloc((size_t)tableBytes);
    if (table == NULL)
        return GOD_OUT_OF_MEMORY;
    if (!source->ReadAt(rootOffset + tableStart, table, (unsigned long)tableBytes))
    {
        free(table);
        return GOD_READ_FAILED;
    }

    GodResult result = GOD_OK;
    for (unsigned long s = 0; s < sectors && result == GOD_OK; ++s)
    {
        const unsigned char *sec = table + s * SECTOR_SIZE;
        unsigned long pos = 0;
        while (pos + 14 <= SECTOR_SIZE)
        {
            const unsigned char *e = sec + pos;
            if (ReadLE16(e) == 0xFFFF || ReadLE16(e + 2) == 0xFFFF)
                break;
            const unsigned long nameLen = e[13];
            if (nameLen == 0 || pos + 14 + nameLen > SECTOR_SIZE)
                break;
            if (out.size() > MAX_DIR_ENTRIES)
            {
                result = GOD_BAD_FILESYSTEM;
                break;
            }

            ExtractEntry entry;
            entry.sector = ReadLE32(e + 4);
            entry.size = ReadLE32(e + 8);
            entry.isDirectory = (e[12] & 0x10) != 0;
            const std::string name((const char *)e + 14, nameLen);
            entry.path = prefix.empty() ? name : prefix + "\\" + name;
            if (onlyIn != NULL && depth == 0 && (!entry.isDirectory || !NameIs(e + 14, nameLen, onlyIn)))
            {
                pos = (pos + 14 + nameLen + 3) & ~3UL;
                continue;
            }

            if (!entry.isDirectory && (unsigned long long)entry.sector * SECTOR_SIZE + entry.size > partitionSize)
            {
                result = GOD_BAD_FILESYSTEM;
                break;
            }

            out.push_back(entry);
            if (entry.isDirectory)
            {
                result = CollectTable(source, rootOffset, partitionSize, entry.sector, entry.size, entry.path,
                                      depth + 1, out);
                if (result != GOD_OK)
                    break;
            }
            pos = (pos + 14 + nameLen + 3) & ~3UL;
        }
    }
    free(table);
    return result;
}

int GodListFolder(GodSource *source, unsigned long long rootOffset, const char *folder, GodDiscFile *out, int max)
{
    if (source->Size() <= rootOffset)
        return -1;
    unsigned char descriptor[28];
    if (!source->ReadAt(rootOffset + 0x20 * SECTOR_SIZE, descriptor, sizeof(descriptor)) ||
        memcmp(descriptor, kVolumeMagic, 20) != 0)
        return -1;
    std::vector<ExtractEntry> entries;
    if (CollectTable(source, rootOffset, source->Size() - rootOffset, ReadLE32(descriptor + 20),
                     ReadLE32(descriptor + 24), std::string(), 0, entries, folder) != GOD_OK)
        return -1;

    const size_t prefix = strlen(folder) + 1; // "content\\"
    int n = 0;
    for (size_t i = 0; i < entries.size() && n < max; ++i)
    {
        const ExtractEntry &entry = entries[i];
        if (entry.isDirectory || entry.path.size() <= prefix || entry.path.size() - prefix >= sizeof(out[n].path))
            continue;
        strcpy(out[n].path, entry.path.c_str() + prefix);
        out[n].offset = rootOffset + (unsigned long long)entry.sector * SECTOR_SIZE;
        out[n].size = entry.size;
        n++;
    }
    return n;
}

static bool NameFitsFatx(const std::string &path)
{
    size_t start = 0;
    for (;;)
    {
        const size_t end = path.find('\\', start);
        const size_t len = (end == std::string::npos ? path.size() : end) - start;
        if (len == 0 || len > FATX_NAME_MAX)
            return false;
        if (end == std::string::npos)
            return true;
        start = end + 1;
    }
}

// Whether path is one of the folders - "a|b" - or inside one, case aside, as
// discs differ.
static bool PathUnder(const std::string &path, const char *folders)
{
    for (const char *folder = folders; *folder != '\0';)
    {
        const char *bar = strchr(folder, '|');
        const size_t len = bar != NULL ? (size_t)(bar - folder) : strlen(folder);
        if (len > 0 && path.size() >= len && _strnicmp(path.c_str(), folder, len) == 0 &&
            (path.size() == len || path[len] == '\\'))
            return true;
        if (bar == NULL)
            break;
        folder = bar + 1;
    }
    return false;
}

GodResult GodExtract(GodSource *source, const GodImageInfo &info, const char *destDir,
                     GodProgressFn progress, void *progressContext, GodTimings *outTimings, const char *onlyUnder)
{
    GodTimings timings;
    memset(&timings, 0, sizeof(timings));
    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);
    const double msPerTick = 1000.0 / (double)freq.QuadPart;

    const unsigned long long partitionSize = source->Size() - info.rootOffset;
    unsigned char descriptor[28];
    if (!source->ReadAt(info.rootOffset + 0x20 * SECTOR_SIZE, descriptor, sizeof(descriptor)))
        return GOD_READ_FAILED;
    if (memcmp(descriptor, kVolumeMagic, 20) != 0)
        return GOD_NOT_A_DISC_IMAGE;

    std::vector<ExtractEntry> entries;
    GodResult result = CollectTable(source, info.rootOffset, partitionSize, ReadLE32(descriptor + 20),
                                    ReadLE32(descriptor + 24), std::string(), 0, entries);
    if (result != GOD_OK)
        return result;
    if (onlyUnder != NULL)
    {
        size_t kept = 0;
        for (size_t i = 0; i < entries.size(); ++i)
            if (PathUnder(entries[i].path, onlyUnder))
                entries[kept++] = entries[i];
        entries.resize(kept);
    }

    // FATX refuses some characters a disc allows - '+' in "pegi_portugal_4+.png"
    // gave error 123 - so they become '_'. Only menu art on compilation discs
    // has them, and that's dropped after the extract.
    for (size_t i = 0; i < entries.size(); ++i)
    {
        std::string &path = entries[i].path;
        for (size_t c = 0; c < path.size(); ++c)
        {
            const unsigned char ch = (unsigned char)path[c];
            if (ch == '\\' || isalnum(ch) || (ch < 0x80 && strchr(" !#$%&'()-.@[]^_`{}~", ch) != NULL))
                continue;
            path[c] = '_';
        }
    }

    // Folders first, in walk order; then the files, front of the disc first.
    unsigned long long total = 0;
    std::vector<ExtractEntry> files;
    for (size_t i = 0; i < entries.size(); ++i)
    {
        const ExtractEntry &entry = entries[i];
        const std::string full = std::string(destDir) + "\\" + entry.path;
        if (!NameFitsFatx(entry.path) || full.size() >= 240)
        {
            dprintf("[extract] too long a name for FATX: %s\n", entry.path.c_str());
            return GOD_WRITE_FAILED;
        }
        if (entry.isDirectory)
        {
            if (!CreateDirectoryA(full.c_str(), NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
            {
                dprintf("[extract] couldn't make the folder %s (error %lu)\n", full.c_str(), GetLastError());
                return GOD_WRITE_FAILED;
            }
        }
        else
        {
            files.push_back(entry);
            total += entry.size;
        }
    }
    std::sort(files.begin(), files.end(), EntrySectorLess);

    unsigned char *buffer = (unsigned char *)malloc(EXTRACT_CHUNK);
    if (buffer == NULL)
        return GOD_OUT_OF_MEMORY;

    unsigned long long done = 0;
    unsigned long long cursor = 0; // where the last read ended, partition-relative; 0 before any
    for (size_t i = 0; i < files.size() && result == GOD_OK; ++i)
    {
        const ExtractEntry &file = files[i];
        unsigned long long at = (unsigned long long)file.sector * SECTOR_SIZE;

        // A short gap since the last file is read through and dropped, so the
        // reads stay one run and the read-ahead keeps going.
        if (cursor > 0 && at > cursor && at - cursor <= EXTRACT_SKIP_MAX)
        {
            while (cursor < at && result == GOD_OK)
            {
                const unsigned long n = (unsigned long)((at - cursor < EXTRACT_CHUNK) ? at - cursor : EXTRACT_CHUNK);
                QueryPerformanceCounter(&t0);
                if (!source->ReadAt(info.rootOffset + cursor, buffer, n))
                    result = GOD_READ_FAILED;
                QueryPerformanceCounter(&t1);
                timings.readMs += (double)(t1.QuadPart - t0.QuadPart) * msPerTick;
                cursor += n;
            }
            if (result != GOD_OK)
                break;
        }

        const std::string full = std::string(destDir) + "\\" + file.path;
        HANDLE h = CreateFileA(full.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE)
        {
            dprintf("[extract] couldn't create %s (error %lu)\n", full.c_str(), GetLastError());
            result = GOD_WRITE_FAILED;
            break;
        }

        unsigned long left = file.size;
        while (left > 0)
        {
            const unsigned long n = left < EXTRACT_CHUNK ? left : EXTRACT_CHUNK;
            // Whole sectors from the source where the partition has them, so
            // the next file's read carries straight on; only the file's own
            // bytes are written.
            unsigned long readLen = (unsigned long)((n + SECTOR_SIZE - 1) / SECTOR_SIZE * SECTOR_SIZE);
            if (at + readLen > partitionSize)
                readLen = n;

            QueryPerformanceCounter(&t0);
            const bool ok = source->ReadAt(info.rootOffset + at, buffer, readLen);
            QueryPerformanceCounter(&t1);
            timings.readMs += (double)(t1.QuadPart - t0.QuadPart) * msPerTick;
            if (!ok) { result = GOD_READ_FAILED; break; }

            DWORD written = 0;
            QueryPerformanceCounter(&t0);
            const BOOL wrote = WriteFile(h, buffer, n, &written, NULL);
            QueryPerformanceCounter(&t1);
            timings.writeMs += (double)(t1.QuadPart - t0.QuadPart) * msPerTick;
            if (!wrote || written != n)
            {
                dprintf("[extract] couldn't write %s (error %lu, %lu of %lu bytes)\n",
                        full.c_str(), GetLastError(), written, n);
                result = GOD_WRITE_FAILED;
                break;
            }

            at += readLen;
            cursor = at;
            left -= n;
            done += n;

            if (progress != NULL)
            {
                QueryPerformanceCounter(&t0);
                const bool keepGoing = progress(done, total, progressContext);
                QueryPerformanceCounter(&t1);
                timings.progressMs += (double)(t1.QuadPart - t0.QuadPart) * msPerTick;
                if (!keepGoing) { result = GOD_CANCELLED; break; }
            }
        }
        CloseHandle(h);
    }

    free(buffer);
    if (outTimings != NULL)
        *outTimings = timings;
    return result;
}

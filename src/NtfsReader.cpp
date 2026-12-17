/*
FILE : NtfsReader.cpp
PROJECT : Omni360
DESCRIPTION : Lists folders and reads files on an NTFS volume.
              See NtfsReader.h.
*/

#include "NtfsReader.h"

#include <string.h>

#define SECTOR 512
#define BOUNCE_SIZE (64 * 1024)

// Attribute types.
#define ATTR_LIST       0x20
#define ATTR_DATA       0x80
#define ATTR_INDEX_ROOT 0x90
#define ATTR_INDEX      0xA0
#define ATTR_BITMAP     0xB0
#define ATTR_REPARSE    0xC0

// Limits no real volume reaches, so a damaged one can't ask for the console's
// whole memory.
#define MAX_RUNS      (1024 * 1024)
#define MAX_LIST_SIZE (1024 * 1024)
#define MAX_UNIT_SIZE (1024 * 1024)

#define ROOT_RECORD 5
#define FIRST_USER_RECORD 24

// Everything on disk is little-endian, and the console isn't.
static NtfsU16 Le16(const NtfsU8 *p) { return (NtfsU16)(p[0] | (p[1] << 8)); }
static NtfsU32 Le32(const NtfsU8 *p)
{
    return (NtfsU32)p[0] | ((NtfsU32)p[1] << 8) | ((NtfsU32)p[2] << 16) | ((NtfsU32)p[3] << 24);
}
static NtfsU64 Le64(const NtfsU8 *p) { return (NtfsU64)Le32(p) | ((NtfsU64)Le32(p + 4) << 32); }

void NtfsStream::Clear()
{
    resident = true;
    value.clear();
    runs.clear();
    size = initialized = 0;
    unitClusters = 0;
    encrypted = false;
    unit.clear();
    unitAt = 0;
    unitValid = false;
    lastRun = 0;
}

// --- The volume's bytes -------------------------------------------------------

// Any offset and length within the volume; what isn't whole sectors goes
// through the bounce buffer.
static bool ReadVolume(NtfsVolume *v, NtfsU64 offset, void *buffer, NtfsU32 length)
{
    const NtfsU64 bytes = v->clusters * v->clusterSize;
    if (offset > bytes || length > bytes - offset)
        return false;
    NtfsU8 *to = (NtfsU8 *)buffer;
    offset += v->start;
    while (length > 0)
    {
        const NtfsU32 into = (NtfsU32)(offset % SECTOR);
        if (into == 0 && length >= SECTOR && ((size_t)to & 3) == 0)
        {
            const NtfsU32 whole = length - length % SECTOR;
            if (!v->read(v->context, offset, to, whole))
                return false;
            to += whole;
            offset += whole;
            length -= whole;
            continue;
        }
        NtfsU32 span = into + length;
        span = (span + SECTOR - 1) / SECTOR * SECTOR;
        if (span > BOUNCE_SIZE)
            span = BOUNCE_SIZE;
        if (!v->read(v->context, offset - into, &v->bounce[0], span))
            return false;
        NtfsU32 take = span - into;
        if (take > length)
            take = length;
        memcpy(to, &v->bounce[into], take);
        to += take;
        offset += take;
        length -= take;
    }
    return true;
}

// The last two bytes of each sector of a record are kept in its header, with
// a check number in their place: puts them back. False if a sector's number is
// wrong - half the record was written - or the header makes no sense.
static bool Unprotect(NtfsU8 *record, NtfsU32 size, const char *magic)
{
    if (memcmp(record, magic, 4) != 0)
        return false;
    const NtfsU32 at = Le16(record + 4), count = Le16(record + 6);
    if (count < 2 || at + count * 2 > size || (at & 1) != 0)
        return false;
    const NtfsU32 stride = size / (count - 1);
    if (stride * (count - 1) != size || stride < SECTOR || at + count * 2 > stride - 2)
        return false;
    for (NtfsU32 i = 1; i < count; ++i)
    {
        NtfsU8 *end = record + i * stride - 2;
        if (end[0] != record[at] || end[1] != record[at + 1])
            return false;
        end[0] = record[at + i * 2];
        end[1] = record[at + i * 2 + 1];
    }
    return true;
}

// --- Streams --------------------------------------------------------------------

// The run holding a cluster of the stream, or NULL past the last.
static const NtfsRun *FindRun(NtfsStream *s, NtfsU64 vcn)
{
    size_t i = s->lastRun;
    if (i >= s->runs.size() || vcn < s->runs[i].vcn || vcn - s->runs[i].vcn >= s->runs[i].length)
    {
        size_t low = 0, high = s->runs.size();
        while (low < high)
        {
            const size_t middle = low + (high - low) / 2;
            if (vcn < s->runs[middle].vcn)
                high = middle;
            else
                low = middle + 1;
        }
        if (low == 0)
            return NULL;
        i = low - 1;
        if (vcn - s->runs[i].vcn >= s->runs[i].length)
            return NULL;
        s->lastRun = i;
    }
    return &s->runs[i];
}

// From the clusters as they are on the drive: no compression, no zeroed tail.
static bool ReadClusters(NtfsVolume *v, NtfsStream *s, NtfsU64 offset, NtfsU8 *to, NtfsU32 length)
{
    while (length > 0)
    {
        const NtfsU64 vcn = offset / v->clusterSize;
        const NtfsU32 into = (NtfsU32)(offset % v->clusterSize);
        const NtfsRun *run = FindRun(s, vcn);
        if (run == NULL)
            return false;
        const NtfsU64 left = (run->length - (vcn - run->vcn)) * v->clusterSize - into;
        const NtfsU32 piece = left < length ? (NtfsU32)left : length;
        if (run->sparse)
            memset(to, 0, piece);
        else if (!ReadVolume(v, (run->lcn + (vcn - run->vcn)) * v->clusterSize + into, to, piece))
            return false;
        to += piece;
        offset += piece;
        length -= piece;
    }
    return true;
}

// LZNT1, NTFS's compression: chunks of 4 KB, each on its own. out is zeroed
// already, so a chunk that comes up short is right as it is.
static bool Unpack(const NtfsU8 *in, size_t inSize, NtfsU8 *out, size_t outSize)
{
    const size_t CHUNK = 4096;
    size_t at = 0, outAt = 0;
    while (at + 2 <= inSize && outAt < outSize)
    {
        const NtfsU32 header = Le16(in + at);
        if (header == 0)
            break;
        at += 2;
        const size_t length = (header & 0xFFF) + 1;
        if (length > inSize - at)
            return false;
        const NtfsU8 *p = in + at, *end = p + length;
        at += length;
        NtfsU8 *chunk = out + outAt;
        const size_t room = outSize - outAt < CHUNK ? outSize - outAt : CHUNK;
        outAt += CHUNK;
        if ((header & 0x8000) == 0)
        {
            memcpy(chunk, p, length < room ? length : room);
            continue;
        }
        size_t done = 0;
        while (p < end && done < room)
        {
            NtfsU32 tags = *p++;
            for (int i = 0; i < 8 && p < end && done < room; ++i, tags >>= 1)
            {
                if ((tags & 1) == 0)
                {
                    chunk[done++] = *p++;
                    continue;
                }
                if (end - p < 2 || done == 0)
                    return false;
                const NtfsU32 token = Le16(p);
                p += 2;
                // The further into the chunk, the more bits say how far back.
                NtfsU32 lengthBits = 12;
                for (size_t d = done - 1; d >= 0x10; d >>= 1)
                    lengthBits--;
                size_t count = (token & ((1U << lengthBits) - 1)) + 3;
                const size_t back = (token >> lengthBits) + 1;
                if (back > done)
                    return false;
                if (count > room - done)
                    return false;
                for (; count > 0; --count, ++done)
                    chunk[done] = chunk[done - back];
            }
        }
    }
    return true;
}

// Into s->unit: one compression unit. Its clusters all there, it's stored as
// it is; none there, it's zeros; some there, they're what it packed into.
static bool LoadUnit(NtfsVolume *v, NtfsStream *s, NtfsU64 index)
{
    if (s->unitValid && s->unitAt == index)
        return true;
    s->unitValid = false;
    const NtfsU32 bytes = s->unitClusters * v->clusterSize;
    const NtfsU64 first = index * s->unitClusters;
    NtfsU32 present = 0;
    while (present < s->unitClusters)
    {
        const NtfsRun *run = FindRun(s, first + present);
        if (run == NULL || run->sparse)
            break;
        present++;
    }
    s->unit.assign(bytes, 0);
    if (present == s->unitClusters)
    {
        if (!ReadClusters(v, s, first * v->clusterSize, &s->unit[0], bytes))
            return false;
    }
    else if (present > 0)
    {
        std::vector<NtfsU8> packed(present * v->clusterSize);
        if (!ReadClusters(v, s, first * v->clusterSize, &packed[0], (NtfsU32)packed.size()) ||
            !Unpack(&packed[0], packed.size(), &s->unit[0], bytes))
            return false;
    }
    s->unitAt = index;
    s->unitValid = true;
    return true;
}

bool NtfsRead(NtfsVolume *v, NtfsStream *s, NtfsU64 offset, void *buffer, NtfsU32 length)
{
    if (offset > s->size || length > s->size - offset)
        return false;
    if (length == 0)
        return true;
    NtfsU8 *to = (NtfsU8 *)buffer;
    if (s->resident)
    {
        memcpy(to, &s->value[(size_t)offset], length);
        return true;
    }
    if (offset + length > s->initialized)
    {
        const NtfsU32 real = offset < s->initialized ? (NtfsU32)(s->initialized - offset) : 0;
        memset(to + real, 0, length - real);
        length = real;
    }
    if (s->unitClusters == 0)
        return ReadClusters(v, s, offset, to, length);
    const NtfsU32 bytes = s->unitClusters * v->clusterSize;
    while (length > 0)
    {
        if (!LoadUnit(v, s, offset / bytes))
            return false;
        const NtfsU32 into = (NtfsU32)(offset % bytes);
        const NtfsU32 piece = bytes - into < length ? bytes - into : length;
        memcpy(to, &s->unit[into], piece);
        to += piece;
        offset += piece;
        length -= piece;
    }
    return true;
}

// --- File records -----------------------------------------------------------------

// A record of the file table, checked. ref's top 16 bits say which use of
// the record is meant; 0 for whichever it is now.
static bool ReadRecord(NtfsVolume *v, NtfsU64 ref, std::vector<NtfsU8> &record)
{
    const NtfsU64 number = ref & 0xFFFFFFFFFFFFULL;
    const NtfsU32 use = (NtfsU32)(ref >> 48);
    record.resize(v->recordSize);
    if (number == 0)
    {
        // The table's own record, which says where the rest of it is.
        if (!ReadVolume(v, v->mftAt * v->clusterSize, &record[0], v->recordSize))
            return false;
    }
    else if (number >= v->mft.size / v->recordSize ||
             !NtfsRead(v, &v->mft, number * v->recordSize, &record[0], v->recordSize))
        return false;
    if (!Unprotect(&record[0], v->recordSize, "FILE"))
        return false;
    return (Le16(&record[0x16]) & 1) != 0 && (use == 0 || use == Le16(&record[0x10]));
}

// The attribute at or after *at, its header checked; *at moves past it. NULL
// at the end.
static const NtfsU8 *NextAttribute(const std::vector<NtfsU8> &record, size_t *at, NtfsU32 *length)
{
    size_t used = Le32(&record[0x18]);
    if (used > record.size())
        used = record.size();
    if (*at == 0)
        *at = Le16(&record[0x14]);
    if (*at > used || used - *at < 0x18)
        return NULL;
    const NtfsU8 *a = &record[*at];
    if (Le32(a) == 0xFFFFFFFF)
        return NULL;
    *length = Le32(a + 4);
    if (*length < 0x18 || *length > used - *at || (*length & 7) != 0)
        return NULL;
    if (a[8] != 0 && *length < 0x40)
        return NULL;
    *at += *length;
    return a;
}

// Whether a name on disk is name, which is ASCII.
static bool SameName(const NtfsU8 *onDisk, NtfsU32 count, const char *name)
{
    if (count != strlen(name))
        return false;
    for (NtfsU32 i = 0; i < count; ++i)
        if (Le16(onDisk + i * 2) != (NtfsU8)name[i])
            return false;
    return true;
}

static bool IsAttribute(const NtfsU8 *a, NtfsU32 length, NtfsU32 type, const char *name)
{
    const NtfsU32 count = a[9], at = Le16(a + 10);
    return Le32(a) == type && at + count * 2 <= length && SameName(a + at, count, name);
}

// Adds an attribute to the stream: all of it, or its next stretch of runs.
static bool AddPiece(NtfsVolume *v, const NtfsU8 *a, NtfsU32 length, NtfsStream *s)
{
    const NtfsU32 flags = Le16(a + 12);
    if (a[8] == 0)
    {
        const NtfsU32 size = Le32(a + 0x10), at = Le16(a + 0x14);
        if (at > length || size > length - at)
            return false;
        s->resident = true;
        s->value.assign(a + at, a + at + size);
        s->size = s->initialized = size;
        s->encrypted = (flags & 0x4000) != 0;
        return true;
    }

    const NtfsU64 first = Le64(a + 0x10);
    NtfsU64 vcn = s->runs.empty() ? 0 : s->runs.back().vcn + s->runs.back().length;
    if (first != vcn)
        return false; // a stretch missing, or out of order
    if (first == 0)
    {
        s->resident = false;
        s->size = Le64(a + 0x30);
        s->initialized = Le64(a + 0x38);
        s->encrypted = (flags & 0x4000) != 0;
        if ((flags & 0xFF) != 0)
        {
            const NtfsU32 shift = a[0x22];
            if (shift == 0 || shift > 8 || (v->clusterSize << shift) > MAX_UNIT_SIZE)
                return false;
            s->unitClusters = 1U << shift;
        }
    }

    // Pairs of a length and how far the place is from the last one, each in
    // as few bytes as it needs.
    const NtfsU8 *p = a + Le16(a + 0x20), *end = a + length;
    if (Le16(a + 0x20) < 0x40 || p > end)
        return false;
    long long lcn = 0;
    while (p < end && *p != 0)
    {
        const int lengthBytes = *p & 15, placeBytes = *p >> 4;
        ++p;
        if (lengthBytes == 0 || lengthBytes > 8 || placeBytes > 8 || end - p < lengthBytes + placeBytes)
            return false;
        NtfsRun run;
        run.vcn = vcn;
        run.lcn = 0;
        run.length = 0;
        for (int i = 0; i < lengthBytes; ++i)
            run.length |= (NtfsU64)p[i] << (8 * i);
        p += lengthBytes;
        run.sparse = (placeBytes == 0);
        if (placeBytes > 0)
        {
            NtfsU64 move = 0;
            for (int i = 0; i < placeBytes; ++i)
                move |= (NtfsU64)p[i] << (8 * i);
            if (placeBytes < 8 && (p[placeBytes - 1] & 0x80) != 0)
                move |= ~(NtfsU64)0 << (8 * placeBytes);
            p += placeBytes;
            lcn = (long long)((NtfsU64)lcn + move);
            if (lcn < 0 || (NtfsU64)lcn >= v->clusters || run.length > v->clusters - (NtfsU64)lcn)
                return false;
            run.lcn = (NtfsU64)lcn;
        }
        if (run.length == 0 || run.length > (1ULL << 48) || vcn > (1ULL << 48) || s->runs.size() >= MAX_RUNS)
            return false;
        vcn += run.length;
        s->runs.push_back(run);
    }
    return true;
}

enum Loaded
{
    LOADED,
    NOT_THERE,
    LOAD_FAILED
};

// Finds an attribute of the file and works out where all of it is. A file
// with more attributes than one record holds has a list of which records the
// rest are in, and a much-fragmented stream is split between several.
static Loaded LoadStream(NtfsVolume *v, const std::vector<NtfsU8> &record, NtfsU32 type, const char *name,
                         NtfsStream *out)
{
    out->Clear();
    size_t at = 0;
    NtfsU32 length = 0;
    const NtfsU8 *a, *list = NULL, *found = NULL;
    NtfsU32 listLength = 0, foundLength = 0;
    while ((a = NextAttribute(record, &at, &length)) != NULL)
    {
        if (Le32(a) == ATTR_LIST)
        {
            list = a;
            listLength = length;
        }
        else if (found == NULL && IsAttribute(a, length, type, name))
        {
            found = a;
            foundLength = length;
        }
    }
    if (list == NULL)
    {
        if (found == NULL)
            return NOT_THERE;
        return AddPiece(v, found, foundLength, out) ? LOADED : LOAD_FAILED;
    }

    NtfsStream where;
    if (!AddPiece(v, list, listLength, &where) || where.size > MAX_LIST_SIZE || where.size == 0)
        return LOAD_FAILED;
    std::vector<NtfsU8> entries((size_t)where.size);
    if (!NtfsRead(v, &where, 0, &entries[0], (NtfsU32)entries.size()))
        return LOAD_FAILED;

    bool any = false;
    std::vector<NtfsU8> other;
    for (size_t e = 0; entries.size() - e >= 0x1A;)
    {
        const NtfsU8 *entry = &entries[e];
        const NtfsU32 entryLength = Le16(entry + 4);
        if (entryLength < 0x1A || entryLength > entries.size() - e)
            break;
        e += entryLength;
        const NtfsU32 count = entry[6], nameAt = entry[7];
        if (Le32(entry) != type || nameAt + count * 2 > entryLength || !SameName(entry + nameAt, count, name))
            continue;
        const NtfsU64 from = Le64(entry + 8), ref = Le64(entry + 0x10);
        const NtfsU32 id = Le16(entry + 0x18);
        if (!ReadRecord(v, ref, other))
            return LOAD_FAILED;
        bool added = false;
        size_t otherAt = 0;
        while ((a = NextAttribute(other, &otherAt, &length)) != NULL)
        {
            if (!IsAttribute(a, length, type, name) || Le16(a + 14) != id || (a[8] != 0 && Le64(a + 0x10) != from))
                continue;
            if (!AddPiece(v, a, length, out))
                return LOAD_FAILED;
            added = true;
            break;
        }
        if (!added)
            return LOAD_FAILED;
        any = true;
    }
    return any ? LOADED : NOT_THERE;
}

// --- Mounting -----------------------------------------------------------------------

static bool PowerOfTwo(NtfsU32 n) { return n != 0 && (n & (n - 1)) == 0; }

// A record's size, as the boot sector has it: clusters, or for one smaller
// than a cluster, a power of two.
static NtfsU32 RecordSize(NtfsU8 stored, NtfsU32 clusterSize)
{
    if (stored < 0x80)
        return stored * clusterSize;
    const NtfsU32 shift = 256 - stored;
    return shift < 31 ? 1U << shift : 0;
}

static bool MountAt(NtfsVolume *v, NtfsU64 start)
{
    NtfsU8 boot[SECTOR];
    if (!v->read(v->context, start, &v->bounce[0], SECTOR))
        return false;
    memcpy(boot, &v->bounce[0], SECTOR);
    if (memcmp(boot + 3, "NTFS    ", 8) != 0)
        return false;

    const NtfsU32 sector = Le16(boot + 0x0B);
    const NtfsU32 perCluster = boot[0x0D] <= 0x80 ? boot[0x0D] : (256 - boot[0x0D] < 16 ? 1U << (256 - boot[0x0D]) : 0);
    if (!PowerOfTwo(sector) || sector < SECTOR || sector > 4096 || !PowerOfTwo(perCluster) ||
        perCluster > 2U * 1024 * 1024 / sector)
        return false;
    v->start = start;
    v->clusterSize = sector * perCluster;
    v->clusters = Le64(boot + 0x28) / perCluster;
    if (v->clusters == 0 || v->clusters > (1ULL << 63) / v->clusterSize)
        return false;
    v->mftAt = Le64(boot + 0x30);
    v->recordSize = RecordSize(boot[0x40], v->clusterSize);
    v->indexSize = RecordSize(boot[0x44], v->clusterSize);
    if (!PowerOfTwo(v->recordSize) || v->recordSize < SECTOR * 2 || v->recordSize > 64 * 1024 ||
        !PowerOfTwo(v->indexSize) || v->indexSize < SECTOR || v->indexSize > 2 * 1024 * 1024 ||
        v->mftAt >= v->clusters)
        return false;

    // Where the file table is, from its own first record. The records with
    // the rest of a much-fragmented table's places are in the part of it
    // already found, so it can be loaded through itself.
    std::vector<NtfsU8> record;
    return ReadRecord(v, 0, record) && LoadStream(v, record, ATTR_DATA, "", &v->mft) == LOADED && !v->mft.resident;
}

bool NtfsMount(NtfsVolume *v, NtfsReadFn read, void *context)
{
    v->read = read;
    v->context = context;
    v->start = v->clusters = v->mftAt = 0;
    v->clusterSize = v->recordSize = v->indexSize = 0;
    v->mft.Clear();
    v->bounce.resize(BOUNCE_SIZE);

    if (MountAt(v, 0)) // the whole disk, with no partitions
        return true;
    if (!read(context, 0, &v->bounce[0], SECTOR) || v->bounce[510] != 0x55 || v->bounce[511] != 0xAA)
        return false;
    NtfsU8 table[64];
    memcpy(table, &v->bounce[446], 64);
    for (int i = 0; i < 4; ++i)
    {
        const NtfsU8 type = table[i * 16 + 4];
        const NtfsU64 first = Le32(table + i * 16 + 8);
        if (type == 0xEE)
        {
            // GPT: the partitions are in a table of their own.
            if (!read(context, SECTOR, &v->bounce[0], SECTOR) || memcmp(&v->bounce[0], "EFI PART", 8) != 0)
                return false;
            const NtfsU64 at = Le64(&v->bounce[0x48]);
            const NtfsU32 count = Le32(&v->bounce[0x50]), size = Le32(&v->bounce[0x54]);
            if (size != 128 || count == 0 || at > (1ULL << 48))
                return false;
            const NtfsU32 entries = count > 128 ? 128 : count;
            std::vector<NtfsU8> gpt((entries + 3) / 4 * SECTOR);
            if (!read(context, at * SECTOR, &gpt[0], (NtfsU32)gpt.size()))
                return false;
            for (NtfsU32 p = 0; p < entries; ++p)
            {
                const NtfsU64 begins = Le64(&gpt[p * size + 32]);
                if (begins != 0 && begins < (1ULL << 48) && MountAt(v, begins * SECTOR))
                    return true;
            }
            return false;
        }
        if (type != 0 && first != 0 && MountAt(v, first * SECTOR))
            return true;
    }
    return false;
}

// --- Folders ---------------------------------------------------------------------------

static void ToUtf8(const NtfsU8 *from, NtfsU32 count, char *to, size_t room)
{
    size_t at = 0;
    for (NtfsU32 i = 0; i < count; ++i)
    {
        NtfsU32 c = Le16(from + i * 2);
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < count)
        {
            const NtfsU32 low = Le16(from + i * 2 + 2);
            if (low >= 0xDC00 && low < 0xE000)
            {
                c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                ++i;
            }
        }
        char bytes[4];
        int n = 0;
        if (c < 0x80)
            bytes[n++] = (char)c;
        else if (c < 0x800)
        {
            bytes[n++] = (char)(0xC0 | (c >> 6));
            bytes[n++] = (char)(0x80 | (c & 63));
        }
        else if (c < 0x10000)
        {
            bytes[n++] = (char)(0xE0 | (c >> 12));
            bytes[n++] = (char)(0x80 | ((c >> 6) & 63));
            bytes[n++] = (char)(0x80 | (c & 63));
        }
        else
        {
            bytes[n++] = (char)(0xF0 | (c >> 18));
            bytes[n++] = (char)(0x80 | ((c >> 12) & 63));
            bytes[n++] = (char)(0x80 | ((c >> 6) & 63));
            bytes[n++] = (char)(0x80 | (c & 63));
        }
        if (at + n >= room)
            break;
        memcpy(to + at, bytes, n);
        at += n;
    }
    to[at] = '\0';
}

// Sets dir to the entries in its buffer, from the index header at headerAt.
static bool UseEntries(NtfsDir *dir, size_t headerAt)
{
    if (dir->entries.size() < headerAt + 16)
        return false;
    const NtfsU32 first = Le32(&dir->entries[headerAt]), length = Le32(&dir->entries[headerAt + 4]);
    const size_t room = dir->entries.size() - headerAt;
    if (first > length || length > room)
        return false;
    dir->at = headerAt + first;
    dir->end = headerAt + length;
    return true;
}

bool NtfsOpenDir(NtfsVolume *v, NtfsU64 ref, NtfsDir *dir)
{
    dir->volume = v;
    dir->at = dir->end = 0;
    dir->nextBlock = 0;
    dir->failed = false;
    std::vector<NtfsU8> record;
    if (!ReadRecord(v, ref, record) || (Le16(&record[0x16]) & 2) == 0)
        return false;
    // A small folder is all in its record; a bigger one is in blocks too,
    // with a bit for each that's in use.
    NtfsStream root;
    if (LoadStream(v, record, ATTR_INDEX_ROOT, "$I30", &root) != LOADED || !root.resident)
        return false;
    dir->entries.swap(root.value);
    if (!UseEntries(dir, 16))
        return false;
    const Loaded blocks = LoadStream(v, record, ATTR_INDEX, "$I30", &dir->blocks);
    if (blocks == LOAD_FAILED)
        return false;
    return blocks == NOT_THERE || LoadStream(v, record, ATTR_BITMAP, "$I30", &dir->used) == LOADED;
}

// The next block in use, into dir's buffer.
static bool NextBlock(NtfsDir *dir)
{
    NtfsVolume *v = dir->volume;
    while (dir->nextBlock < dir->blocks.size / v->indexSize)
    {
        const NtfsU64 block = dir->nextBlock++;
        NtfsU8 bits = 0;
        if (block / 8 >= dir->used.size)
            return false;
        if (!NtfsRead(v, &dir->used, block / 8, &bits, 1))
        {
            dir->failed = true;
            return false;
        }
        if ((bits & (1 << (block % 8))) == 0)
            continue;
        dir->entries.resize(v->indexSize);
        if (!NtfsRead(v, &dir->blocks, block * v->indexSize, &dir->entries[0], v->indexSize) ||
            !Unprotect(&dir->entries[0], v->indexSize, "INDX") || !UseEntries(dir, 0x18))
        {
            dir->failed = true; // the others may still read
            continue;
        }
        return true;
    }
    return false;
}

bool NtfsNextEntry(NtfsDir *dir, NtfsEntry *out)
{
    for (;;)
    {
        if (dir->end - dir->at < 0x10)
        {
            if (!NextBlock(dir))
                return false;
            continue;
        }
        const NtfsU8 *e = &dir->entries[dir->at];
        const size_t room = dir->end - dir->at;
        const NtfsU32 length = Le16(e + 8), keyLength = Le16(e + 10), flags = Le16(e + 12);
        if ((flags & 2) != 0) // the last: it has no name
        {
            dir->at = dir->end;
            continue;
        }
        if (length < 0x10 || length > room || (length & 7) != 0)
        {
            dir->failed = true;
            dir->at = dir->end;
            continue;
        }
        dir->at += length;
        const NtfsU8 *key = e + 0x10;
        if (keyLength < 0x42 || 0x10 + keyLength > length || 0x42 + key[0x40] * 2U > keyLength)
            continue;
        if (key[0x41] == 2) // the old 8.3 name of one listed by its own name too
            continue;
        const NtfsU32 attributes = Le32(key + 0x38);
        out->ref = Le64(e);
        out->size = Le64(key + 0x30);
        out->folder = (attributes & 0x10000000) != 0;
        // NTFS's own files - $Bitmap, $Boot - are in records kept for them.
        // Windows doesn't mark them hidden in the folder; ntfs-3g does.
        out->hidden = (attributes & 6) != 0 || (out->ref & 0xFFFFFFFFFFFFULL) < FIRST_USER_RECORD;
        out->reparse = (attributes & 0x400) != 0;
        ToUtf8(key + 0x42, key[0x40], out->name, sizeof(out->name));
        if (strcmp(out->name, ".") == 0) // the top folder lists itself
            continue;
        return true;
    }
}

static char Lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

bool NtfsFind(NtfsVolume *v, const char *path, NtfsEntry *out)
{
    memset(out, 0, sizeof(*out));
    out->ref = ROOT_RECORD;
    out->folder = true;
    for (;;)
    {
        while (*path == '/' || *path == '\\')
            ++path;
        if (*path == '\0')
            return true;
        size_t length = 0;
        while (path[length] != '\0' && path[length] != '/' && path[length] != '\\')
            ++length;
        if (!out->folder)
            return false;
        NtfsDir dir;
        if (!NtfsOpenDir(v, out->ref, &dir))
            return false;
        bool found = false;
        while (!found && NtfsNextEntry(&dir, out))
        {
            size_t i = 0;
            while (i < length && out->name[i] != '\0' && Lower(out->name[i]) == Lower(path[i]))
                ++i;
            found = (i == length && out->name[i] == '\0');
        }
        if (!found)
            return false;
        path += length;
    }
}

bool NtfsOpenRef(NtfsVolume *v, NtfsU64 ref, NtfsStream *out)
{
    std::vector<NtfsU8> record;
    if (!ReadRecord(v, ref, record) || (Le16(&record[0x16]) & 2) != 0)
        return false;
    // A link, or a file whose contents are somewhere else: what's here would
    // read as zeros.
    NtfsStream reparse;
    if (LoadStream(v, record, ATTR_REPARSE, "", &reparse) != NOT_THERE)
        return false;
    return LoadStream(v, record, ATTR_DATA, "", out) == LOADED && !out->encrypted;
}

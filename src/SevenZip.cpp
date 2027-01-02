/*
FILE : SevenZip.cpp
PROJECT : Omni360
DESCRIPTION : unpacking .7z archives with 7-Zip's own decoder. See SevenZip.h.
*/

#include "SevenZip.h"
#include "OutputConsole.h" // dprintf

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lzma/7z.h"
#include "lzma/7zCrc.h"
#include "lzma/LzmaDec.h"
#include "lzma/Lzma2Dec.h"

// The decoder's memory, from the CRT heap. Its "temp" allocations are the
// same - it only keeps them apart so a caller could pool them.
static void *SzMalloc(ISzAllocPtr, size_t size)
{
    return size == 0 ? NULL : malloc(size);
}

static void SzFree(ISzAllocPtr, void *address)
{
    free(address);
}

static const ISzAlloc g_alloc = { SzMalloc, SzFree };

// The archive, as the decoder reads it: a file handle, for 64-bit seeks.
struct FileInStream
{
    ISeekInStream vt; // first, so the decoder's pointer to it is a pointer to this
    HANDLE file;
};

static SRes FileRead(ISeekInStreamPtr p, void *buf, size_t *size)
{
    const FileInStream *s = (const FileInStream *)p;
    if (*size == 0)
        return SZ_OK;
    DWORD got = 0;
    if (!ReadFile(s->file, buf, (DWORD)*size, &got, NULL))
    {
        *size = 0;
        return SZ_ERROR_READ;
    }
    *size = got;
    return SZ_OK;
}

static SRes FileSeek(ISeekInStreamPtr p, Int64 *pos, ESzSeek origin)
{
    const FileInStream *s = (const FileInStream *)p;
    const DWORD method = (origin == SZ_SEEK_SET) ? FILE_BEGIN : (origin == SZ_SEEK_CUR) ? FILE_CURRENT : FILE_END;
    LONG high = (LONG)(*pos >> 32);
    // (DWORD)-1 is SetFilePointer's failure value, when GetLastError says so;
    // the XDK lacks INVALID_SET_FILE_POINTER.
    SetLastError(NO_ERROR);
    const DWORD low = SetFilePointer(s->file, (LONG)(*pos & 0xFFFFFFFF), &high, method);
    if (low == (DWORD)-1 && GetLastError() != NO_ERROR)
        return SZ_ERROR_READ;
    *pos = ((Int64)high << 32) | low;
    return SZ_OK;
}

const char *SevenZipResultText(SevenZipResult result)
{
    switch (result)
    {
    case SEVEN_ZIP_OK:           return "unpacked";
    case SEVEN_ZIP_NOT_7Z:       return "not a 7z archive, or a damaged one";
    case SEVEN_ZIP_UNSUPPORTED:  return "packed in a way the console can't unpack";
    case SEVEN_ZIP_TOO_BIG:      return "too big to unpack on the console";
    case SEVEN_ZIP_NO_MEMORY:    return "not enough memory to unpack it";
    case SEVEN_ZIP_CORRUPT:      return "the archive is damaged";
    case SEVEN_ZIP_WRITE_FAILED: return "a file couldn't be written";
    case SEVEN_ZIP_CANCELLED:    return "cancelled";
    default:                     return "failed";
    }
}

static SevenZipResult FromSRes(SRes res)
{
    switch (res)
    {
    case SZ_OK:                return SEVEN_ZIP_OK;
    case SZ_ERROR_UNSUPPORTED: return SEVEN_ZIP_UNSUPPORTED;
    case SZ_ERROR_MEM:         return SEVEN_ZIP_NO_MEMORY;
    case SZ_ERROR_CRC:
    case SZ_ERROR_DATA:        return SEVEN_ZIP_CORRUPT;
    default:                   return SEVEN_ZIP_NOT_7Z;
    }
}

// An entry's name as a path under the folder: UTF-16 to plain ASCII - FATX
// names are - with anything else as '_', and '/' as '\'. False for a name
// that would land outside it: a drive, a leading separator, or "..".
static bool EntryPath(const UInt16 *name, char *out, size_t outSize)
{
    size_t n = 0;
    for (; name[n] != 0; ++n)
    {
        if (n + 1 >= outSize)
            return false;
        UInt16 c = name[n];
        if (c == '/')
            c = '\\';
        out[n] = (c >= 0x20 && c < 0x7F) ? (char)c : '_';
    }
    out[n] = '\0';

    if (n == 0 || out[0] == '\\' || strchr(out, ':') != NULL)
        return false;
    for (const char *part = out; *part != '\0';)
    {
        const char *end = strchr(part, '\\');
        const size_t len = (end != NULL) ? (size_t)(end - part) : strlen(part);
        if (len == 2 && part[0] == '.' && part[1] == '.')
            return false;
        part += len + (end != NULL ? 1 : 0);
    }
    return true;
}

// Every folder down to path, after its drive.
static bool MakeFolders(const char *path)
{
    char partial[MAX_PATH + 1];
    const size_t len = strlen(path);
    if (len >= sizeof(partial))
        return false;
    memcpy(partial, path, len + 1);

    const char *colon = strchr(partial, ':');
    for (char *p = (colon != NULL) ? (char *)colon + 2 : partial; *p != '\0'; ++p)
    {
        if (*p != '\\')
            continue;
        *p = '\0';
        CreateDirectoryA(partial, NULL); // already there is fine
        *p = '\\';
    }
    if (!CreateDirectoryA(partial, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
        return false;
    return true;
}

static bool WriteWholeFile(const char *path, const Byte *data, size_t size)
{
    HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    bool ok = true;
    while (ok && size > 0)
    {
        const DWORD chunk = size > (1u << 20) ? (1u << 20) : (DWORD)size;
        DWORD wrote = 0;
        ok = WriteFile(file, data, chunk, &wrote, NULL) && wrote == chunk;
        data += chunk;
        size -= chunk;
    }
    CloseHandle(file);
    if (!ok)
        DeleteFileA(path);
    return ok;
}

// Whether any entry is inside a top folder named folder - "RetroArch\..." for
// "RetroArch" - so it can be left out. Anything beside it (a port's
// LICENSES.txt and README.txt beside hexen2-xenon) is then left out, as
// ExtractZip leaves out what's outside its stripFolder.
static bool InFolder(const CSzArEx &db, const char *folder)
{
    if (folder == NULL || folder[0] == '\0')
        return false;
    const size_t folderLen = strlen(folder);
    bool any = false;
    UInt16 name[MAX_PATH + 1];
    char path[MAX_PATH + 1];
    for (UInt32 i = 0; i < db.NumFiles; ++i)
    {
        if (SzArEx_GetFileNameUtf16(&db, i, NULL) > MAX_PATH)
            return false;
        SzArEx_GetFileNameUtf16(&db, i, name);
        if (EntryPath(name, path, sizeof(path)) && _strnicmp(path, folder, folderLen) == 0 &&
            path[folderLen] == '\\' && path[folderLen + 1] != '\0')
            any = true;
    }
    return any;
}

// Whether FATX can hold every part of path: 42 characters at most, and none
// of the characters it refuses. Archives made on a PC have names it can't -
// RetroArch 360 V3's sample ROMs are named like "Pcengine Homebrew -
// Tongueman's Logic (FINAL 1.0).zip", 53 characters.
static bool FatxPath(const char *path)
{
    size_t partLen = 0;
    for (const char *p = path;; ++p)
    {
        if (*p == '\\' || *p == '\0')
        {
            if (partLen == 0 || partLen > 42)
                return false;
            if (*p == '\0')
                return true;
            partLen = 0;
            continue;
        }
        if (strchr("\"*+,/:;<=>?|", *p) != NULL)
            return false;
        partLen++;
    }
}

// Where entry i goes: destDir, then its name less strip's folder (strip is
// NULL to keep names as they are; an entry outside it is *skip). False for a name that would leave destDir, or one too long;
// *skip for the stripped folder itself, which has nowhere of its own to go,
// and for a name FATX can't hold, which is left out (*unwritable).
static bool TargetPath(const CSzArEx &db, UInt32 i, const char *destDir, const char *strip, char *out, size_t outSize,
                       bool *skip, bool *unwritable = NULL)
{
    UInt16 name[MAX_PATH + 1];
    char entry[MAX_PATH + 1];
    *skip = false;
    if (unwritable != NULL)
        *unwritable = false;
    if (SzArEx_GetFileNameUtf16(&db, i, NULL) > MAX_PATH)
        return false;
    SzArEx_GetFileNameUtf16(&db, i, name);
    if (!EntryPath(name, entry, sizeof(entry)))
    {
        dprintf("[7z] refusing an entry whose name leaves the folder\n");
        return false;
    }
    const size_t stripLen = strip != NULL ? strlen(strip) : 0;
    const bool inStrip = stripLen > 0 && _strnicmp(entry, strip, stripLen) == 0 && entry[stripLen] == '\\';
    if (stripLen > 0 && !inStrip)
    {
        *skip = true; // the folder itself, or beside it
        return true;
    }
    const char *relative = inStrip ? entry + stripLen + 1 : entry;
    if (relative[0] == '\0')
    {
        *skip = true;
        return true;
    }
    _snprintf(out, outSize, "%s\\%s", destDir, relative);
    out[outSize - 1] = '\0';
    if (!FatxPath(relative))
    {
        dprintf("[7z] left out - the drive can't hold its name: %s\n", relative);
        *skip = true;
        if (unwritable != NULL)
            *unwritable = true;
    }
    return true;
}

// Its folder, then the file, open for writing.
static HANDLE CreateWithFolders(char *path)
{
    char *slash = strrchr(path, '\\');
    if (slash != NULL)
    {
        *slash = '\0';
        const bool made = MakeFolders(path);
        *slash = '\\';
        if (!made)
            return INVALID_HANDLE_VALUE;
    }
    return CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
}

// ---------------------------------------------------------------------------
// Blocks too big to hold in memory
// ---------------------------------------------------------------------------
//
// SzArEx_Extract decodes a whole solid block into one buffer. A block of more
// than SEVEN_ZIP_WHOLE_BLOCK is decoded here instead, a megabyte at a time,
// each piece written into whichever of its files it belongs to - as long as
// it's a plain LZMA or LZMA2 stream, which is how 7-Zip packs nearly
// everything. One with a filter in front (BCJ for executables, Delta for
// audio) isn't done this way; those blocks are small in practice.
//
// What that takes is the block's dictionary: how far back it may repeat
// itself, 64MB at most at 7-Zip's own levels and as much as the packer likes
// by hand. A 256MB one failed for want of memory with 181MB free (tried
// January 2027). One that won't fit keeps its newest part in memory and all
// of it in a file on the drive, read back from for what's further off.

#define METHOD_LZMA2 0x21
#define METHOD_LZMA  0x30101

static bool ReadFolder(const CSzArEx &db, UInt32 f, CSzFolder *folder, const Byte **coderData)
{
    CSzData sd;
    *coderData = db.db.CodersData + db.db.FoCodersOffsets[f];
    sd.Data = *coderData;
    sd.Size = db.db.FoCodersOffsets[f + 1] - db.db.FoCodersOffsets[f];
    return SzGetNextFolderItem(folder, &sd) == SZ_OK;
}

static bool Streamable(const CSzArEx &db, UInt32 f)
{
    CSzFolder folder;
    const Byte *coderData;
    if (!ReadFolder(db, f, &folder, &coderData) || folder.NumCoders != 1 || folder.NumPackStreams != 1)
        return false;
    const UInt32 method = folder.Coders[0].MethodID;
    return method == METHOD_LZMA2 || method == METHOD_LZMA;
}

#define STREAM_PIECE ((SizeT)1 << 20) // decoded and written this much at a time
#define FAR_PAGE_BITS 16              // the file's read back 64KB at a time
#define FAR_PAGE ((UInt32)1 << FAR_PAGE_BITS)
#ifndef FAR_CACHE_PAGES
#define FAR_CACHE_PAGES 256           // 16MB of what was read back
#endif
#define NO_PAGE 0xFFFFFFFF

// The part of a dictionary that isn't in memory. The file is a ring: each
// byte of the block is at its own position, less whole laps of the ring.
class FarDictionary
{
public:
    FarDictionary()
        : m_file(INVALID_HANDLE_VALUE), m_cache(NULL), m_where(NULL), m_ringPages(0), m_lap(0), m_written(0),
          m_hand(0), m_last(NO_PAGE), m_lastSlot(0), m_failed(false), m_reads(0)
    {
        m_path[0] = '\0';
    }

    ~FarDictionary()
    {
        if (m_file != INVALID_HANDLE_VALUE)
        {
            CloseHandle(m_file);
            DeleteFileA(m_path);
            dprintf("[7z] read %lu pieces of 64KB back from the dictionary's file\n", m_reads);
        }
        free(m_cache);
        free(m_where);
    }

    SevenZipResult Open(const char *path, UInt64 dictionary, UInt64 block)
    {
        // A page over at each end: one is read whole, though only part of it
        // is within the dictionary's reach.
        const UInt64 pages = (dictionary >> FAR_PAGE_BITS) + 3;
        const UInt64 blockPages = (block >> FAR_PAGE_BITS) + 1;
        const UInt64 ring = pages < blockPages ? pages : blockPages;
        if (ring >= ((UInt64)1 << (32 - FAR_PAGE_BITS))) // FATX's largest file
            return SEVEN_ZIP_TOO_BIG;
        m_ringPages = (UInt32)ring;
        m_cache = (Byte *)malloc((size_t)FAR_CACHE_PAGES * FAR_PAGE);
        m_where = (UInt32 *)malloc(m_ringPages * sizeof(UInt32));
        if (m_cache == NULL || m_where == NULL)
            return SEVEN_ZIP_NO_MEMORY;
        memset(m_where, 0xFF, m_ringPages * sizeof(UInt32));
        memset(m_page, 0xFF, sizeof(m_page));
        memset(m_used, 0, sizeof(m_used));
        _snprintf(m_path, sizeof(m_path), "%s", path);
        m_path[sizeof(m_path) - 1] = '\0';
        m_file = CreateFileA(m_path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        // Its full size at once: no room for it is known before the start.
        if (m_file == INVALID_HANDLE_VALUE || !SeekTo(m_ringPages) || !SetEndOfFile(m_file))
        {
            dprintf("[7z] couldn't make %s (error %lu)\n", m_path, GetLastError());
            return SEVEN_ZIP_WRITE_FAILED;
        }
        return SEVEN_ZIP_OK;
    }

    bool Failed() const { return m_failed; }

    // The part in memory has been filled, and starts over.
    void NextLap(SizeT inMemory) { m_lap += inMemory; }

    // Everything decoded, as it is. Nothing to do when it's all in memory.
    bool Keep(const Byte *data, SizeT size)
    {
        if (m_file == INVALID_HANDLE_VALUE)
            return true;
        const UInt64 ringSize = (UInt64)m_ringPages << FAR_PAGE_BITS;
        while (size > 0)
        {
            const UInt64 at = m_written % ringSize;
            const DWORD piece = ringSize - at < size ? (DWORD)(ringSize - at) : (DWORD)size;
            DWORD wrote = 0;
            if (SetFilePointer(m_file, (LONG)(UInt32)at, HighPart(at), FILE_BEGIN) == (DWORD)-1 &&
                GetLastError() != NO_ERROR)
                return false;
            if (!WriteFile(m_file, data, piece, &wrote, NULL) || wrote != piece)
            {
                dprintf("[7z] couldn't write %s (error %lu)\n", m_path, GetLastError());
                return false;
            }
            m_written += piece;
            data += piece;
            size -= piece;
        }
        return true;
    }

    // CLzmaDec's farCopy. What's asked for is further back than all that's in
    // memory, so it has been through Keep: that's many pieces' worth.
    static void Copy(void *self, Byte *dest, SizeT dicPos, UInt32 back, unsigned len)
    {
        ((FarDictionary *)self)->CopyFrom(dest, ((FarDictionary *)self)->m_lap + dicPos - back, len);
    }

private:
    LONG *HighPart(UInt64 at)
    {
        m_high = (LONG)(at >> 32);
        SetLastError(NO_ERROR);
        return &m_high;
    }

    bool SeekTo(UInt32 page)
    {
        const UInt64 at = (UInt64)page << FAR_PAGE_BITS;
        return SetFilePointer(m_file, (LONG)(UInt32)at, HighPart(at), FILE_BEGIN) != (DWORD)-1 ||
               GetLastError() == NO_ERROR;
    }

    void CopyFrom(Byte *dest, UInt64 from, unsigned len)
    {
        while (len > 0)
        {
            const UInt32 page = (UInt32)(from >> FAR_PAGE_BITS);
            const UInt32 offset = (UInt32)from & (FAR_PAGE - 1);
            const unsigned piece = FAR_PAGE - offset < len ? FAR_PAGE - offset : len;
            if (page != m_last)
                Find(page);
            memcpy(dest, m_cache + ((size_t)m_lastSlot << FAR_PAGE_BITS) + offset, piece);
            dest += piece;
            from += piece;
            len -= piece;
        }
    }

    // Has page in m_lastSlot, read from the file if it isn't one of those kept.
    void Find(UInt32 page)
    {
        const UInt32 inRing = page % m_ringPages;
        UInt32 slot = m_where[inRing];
        if (slot == NO_PAGE || m_page[slot] != page)
        {
            if (slot == NO_PAGE) // otherwise an earlier lap's, over with
            {
                // The next that hasn't been used since last passed over.
                while (m_used[m_hand])
                {
                    m_used[m_hand] = false;
                    m_hand = (m_hand + 1) % FAR_CACHE_PAGES;
                }
                slot = m_hand;
                m_hand = (m_hand + 1) % FAR_CACHE_PAGES;
                if (m_page[slot] != NO_PAGE)
                    m_where[m_page[slot] % m_ringPages] = NO_PAGE;
            }
            Byte *to = m_cache + ((size_t)slot << FAR_PAGE_BITS);
            DWORD got = 0;
            if (!SeekTo(inRing) || !ReadFile(m_file, to, FAR_PAGE, &got, NULL) || got != FAR_PAGE)
            {
                if (!m_failed)
                    dprintf("[7z] couldn't read %s back (error %lu)\n", m_path, GetLastError());
                m_failed = true;
                memset(to, 0, FAR_PAGE);
            }
            m_reads++;
            m_page[slot] = page;
            m_where[inRing] = slot;
        }
        m_used[slot] = true;
        m_last = page;
        m_lastSlot = slot;
    }

    HANDLE m_file;
    char m_path[MAX_PATH + 1];
    LONG m_high;
    Byte *m_cache;                   // FAR_CACHE_PAGES pages
    UInt32 m_page[FAR_CACHE_PAGES];  // which page of the block each is, NO_PAGE for none
    bool m_used[FAR_CACHE_PAGES];
    UInt32 *m_where;                 // by page of the ring: the slot it's in
    UInt32 m_ringPages;
    UInt64 m_lap;                    // where in the block the memory's first byte is
    UInt64 m_written;
    UInt32 m_hand;
    UInt32 m_last, m_lastSlot;       // the page last asked for: most are asked for again
    bool m_failed;
    unsigned long m_reads;

    FarDictionary(const FarDictionary &);
    FarDictionary &operator=(const FarDictionary &);
};

// Memory free now, for a dictionary: what there is, less some for the rest
// of Omni360, which goes on downloading and showing covers meanwhile.
static UInt64 MemoryToSpare(UInt64 leave)
{
#ifdef SEVEN_ZIP_TEST_MEMORY
    (void)leave;
    return SEVEN_ZIP_TEST_MEMORY;
#else
    MEMORYSTATUS memory;
    memory.dwLength = sizeof(memory);
    GlobalMemoryStatus(&memory);
    return memory.dwAvailPhys > leave ? memory.dwAvailPhys - leave : 0;
#endif
}

#define DICTIONARY_LEAVES ((UInt64)32 << 20)     // free, beside a dictionary that fits
#define DICTIONARY_PART_LEAVES ((UInt64)64 << 20) // beside part of one: smaller only makes it slower
#define DICTIONARY_LEAST ((SizeT)2 << 20)        // more than a piece and a page, which Copy counts on

// The decoder's memory: its whole dictionary - or the whole block, if that's
// less - or as much as there's room for, and a file for the rest.
static SevenZipResult AllocateDictionary(CLzmaDec &decoder, UInt64 block, const char *windowPath, FarDictionary &rest)
{
    const UInt64 wanted = block < decoder.prop.dicSize ? block : decoder.prop.dicSize;
    if (wanted <= DICTIONARY_LEAST || wanted <= MemoryToSpare(DICTIONARY_LEAVES))
    {
        decoder.dicBufSize = wanted < DICTIONARY_LEAST ? DICTIONARY_LEAST : (SizeT)wanted;
        decoder.dic = (Byte *)malloc(decoder.dicBufSize);
        if (decoder.dic != NULL)
            return SEVEN_ZIP_OK;
    }

    const SevenZipResult opened = rest.Open(windowPath, decoder.prop.dicSize, block);
    if (opened != SEVEN_ZIP_OK)
        return opened;
    const UInt64 spare = MemoryToSpare(DICTIONARY_PART_LEAVES);
    SizeT size = spare < wanted ? (SizeT)spare & ~(STREAM_PIECE - 1) : (SizeT)wanted;
    for (;;)
    {
        if (size < DICTIONARY_LEAST)
            size = DICTIONARY_LEAST;
        decoder.dic = (Byte *)malloc(size);
        if (decoder.dic != NULL)
            break;
        if (size == DICTIONARY_LEAST)
            return SEVEN_ZIP_NO_MEMORY;
        size /= 2;
    }
    decoder.dicBufSize = size;
    decoder.farCopy = FarDictionary::Copy;
    decoder.farFrom = &rest;
    dprintf("[7z] needs %lu MB to unpack: %lu MB in memory, the rest from a file (%lu MB spare)\n",
            (unsigned long)(wanted >> 20), (unsigned long)(size >> 20), (unsigned long)(spare >> 20));
    return SEVEN_ZIP_OK;
}

// The file being written as the stream reaches it.
struct StreamTarget
{
    const CSzArEx *db;
    UInt32 folder;
    UInt32 next;      // the next entry to look at for this folder's files
    bool open;        // a file is under way - in file, or discarded
    bool discard;     // its name won't go on the drive: read past, not written
    int skipped;      // files discarded
    HANDLE file;
    UInt32 index;     // the open file's entry
    UInt64 left;      // its bytes still to come
    UInt32 crc;
    char path[MAX_PATH + 1];
};

static SevenZipResult CloseTarget(StreamTarget &t)
{
    const bool closed = CloseHandle(t.file) != FALSE;
    t.file = INVALID_HANDLE_VALUE;
    if (!closed)
        return SEVEN_ZIP_WRITE_FAILED;
    if (SzBitWithVals_Check(&t.db->CRCs, t.index) && CRC_GET_DIGEST(t.crc) != t.db->CRCs.Vals[t.index])
    {
        dprintf("[7z] %s: checksum doesn't match\n", t.path);
        return SEVEN_ZIP_CORRUPT;
    }
    return SEVEN_ZIP_OK;
}

// Hands decoded bytes to the folder's files in order, opening each as it's
// reached and closing it once it's whole.
static SevenZipResult RouteBytes(StreamTarget &t, const Byte *data, size_t size, const char *destDir, const char *strip)
{
    const CSzArEx &db = *t.db;
    while (size > 0)
    {
        if (!t.open)
        {
            // The folder's next file with something in it. Folders and empty
            // files have no data, so no block; ExtractSevenZip makes those.
            while (t.next < db.NumFiles &&
                   (db.FileToFolder[t.next] != t.folder || db.UnpackPositions[t.next + 1] == db.UnpackPositions[t.next]))
                t.next++;
            if (t.next >= db.NumFiles)
                return SEVEN_ZIP_CORRUPT; // more data than files
            t.index = t.next++;
            bool skip, unwritable;
            if (!TargetPath(db, t.index, destDir, strip, t.path, sizeof(t.path), &skip, &unwritable))
                return SEVEN_ZIP_WRITE_FAILED;
            // Read past, unwritten: a name the drive can't hold (counted, to
            // be told), or a file beside the folder being unpacked.
            t.discard = skip;
            if (unwritable)
                t.skipped++;
            if (!t.discard)
            {
                t.file = CreateWithFolders(t.path);
                if (t.file == INVALID_HANDLE_VALUE)
                {
                    dprintf("[7z] couldn't write %s\n", t.path);
                    return SEVEN_ZIP_WRITE_FAILED;
                }
            }
            t.open = true;
            t.left = db.UnpackPositions[t.index + 1] - db.UnpackPositions[t.index];
            t.crc = CRC_INIT_VAL;
        }

        const size_t chunk = (UInt64)size < t.left ? size : (size_t)t.left;
        if (!t.discard)
        {
            DWORD wrote = 0;
            if (!WriteFile(t.file, data, (DWORD)chunk, &wrote, NULL) || wrote != chunk)
            {
                CloseHandle(t.file);
                t.file = INVALID_HANDLE_VALUE;
                t.open = false;
                dprintf("[7z] couldn't write %s\n", t.path);
                return SEVEN_ZIP_WRITE_FAILED;
            }
            t.crc = CrcUpdate(t.crc, data, chunk);
        }
        t.left -= chunk;
        data += chunk;
        size -= chunk;

        if (t.left == 0)
        {
            t.open = false;
            if (!t.discard)
            {
                const SevenZipResult closed = CloseTarget(t);
                if (closed != SEVEN_ZIP_OK)
                    return closed;
            }
        }
    }
    return SEVEN_ZIP_OK;
}

static SevenZipResult StreamFolder(const CSzArEx &db, UInt32 f, ILookInStreamPtr in, const char *destDir,
                                   const char *strip, const char *windowPath, SevenZipProgressFn progress,
                                   UInt64 total, int *skipped)
{
    CSzFolder folder;
    const Byte *coderData;
    if (!ReadFolder(db, f, &folder, &coderData))
        return SEVEN_ZIP_NOT_7Z;
    const CSzCoderInfo &coder = folder.Coders[0];
    const Byte *props = coderData + coder.PropsOffset;
    const bool lzma2 = (coder.MethodID == METHOD_LZMA2);

    const UInt32 packIndex = db.db.FoStartPackStreamIndex[f];
    UInt64 packLeft = db.db.PackPositions[packIndex + 1] - db.db.PackPositions[packIndex];
    UInt64 outLeft = SzAr_GetFolderUnpackSize(&db.db, f);
    if (LookInStream_SeekTo(in, db.dataPos + db.db.PackPositions[packIndex]) != SZ_OK)
        return SEVEN_ZIP_NOT_7Z;

    CLzmaDec lzma;
    CLzma2Dec lzma2Dec;
    LzmaDec_CONSTRUCT(&lzma);
    Lzma2Dec_CONSTRUCT(&lzma2Dec);
    CLzmaDec &decoder = lzma2 ? lzma2Dec.decoder : lzma;
    SRes res;
    if (lzma2)
        res = coder.PropsSize == 1 ? Lzma2Dec_AllocateProbs(&lzma2Dec, props[0], &g_alloc) : SZ_ERROR_UNSUPPORTED;
    else
        res = LzmaDec_AllocateProbs(&lzma, props, coder.PropsSize, &g_alloc);
    if (res != SZ_OK)
        return FromSRes(res);

    FarDictionary farPart;
    SevenZipResult result = AllocateDictionary(decoder, outLeft, windowPath, farPart);
    if (lzma2)
        Lzma2Dec_Init(&lzma2Dec);
    else
        LzmaDec_Init(&lzma);

    StreamTarget target;
    target.db = &db;
    target.folder = f;
    target.next = db.FolderToFile[f];
    target.open = false;
    target.discard = false;
    target.skipped = 0;
    target.file = INVALID_HANDLE_VALUE;

    UInt64 doneBytes = db.UnpackPositions[target.next];
    while (result == SEVEN_ZIP_OK && outLeft > 0)
    {
        const void *inBuf = NULL;
        size_t look = (1 << 18);
        if (look > packLeft)
            look = (size_t)packLeft;
        res = ILookInStream_Look(in, &inBuf, &look);
        if (res != SZ_OK)
        {
            result = FromSRes(res);
            break;
        }

        // Straight into the dictionary, which starts over once it's full, and
        // out of it into the files.
        if (decoder.dicPos == decoder.dicBufSize)
        {
            decoder.dicPos = 0;
            farPart.NextLap(decoder.dicBufSize);
        }
        const SizeT start = decoder.dicPos;
        SizeT room = decoder.dicBufSize - start;
        if (room > STREAM_PIECE)
            room = STREAM_PIECE;
        if (room > outLeft)
            room = (SizeT)outLeft;
        SizeT inDone = look;
        ELzmaStatus status;
        const Byte *src = (const Byte *)inBuf;
        res = lzma2 ? Lzma2Dec_DecodeToDic(&lzma2Dec, start + room, src, &inDone, LZMA_FINISH_ANY, &status)
                    : LzmaDec_DecodeToDic(&lzma, start + room, src, &inDone, LZMA_FINISH_ANY, &status);
        const SizeT outDone = decoder.dicPos - start;
        if (res != SZ_OK)
        {
            result = FromSRes(res);
            break;
        }
        if (farPart.Failed())
        {
            result = SEVEN_ZIP_WRITE_FAILED;
            break;
        }
        if (inDone == 0 && outDone == 0)
        {
            result = SEVEN_ZIP_CORRUPT; // stuck: the stream ended before the block did
            break;
        }
        ILookInStream_Skip(in, inDone);
        packLeft -= inDone;
        outLeft -= outDone;
        doneBytes += outDone;
        result = RouteBytes(target, decoder.dic + start, outDone, destDir, strip);
        if (result == SEVEN_ZIP_OK && !farPart.Keep(decoder.dic + start, outDone))
            result = SEVEN_ZIP_WRITE_FAILED;
        if (result == SEVEN_ZIP_OK && progress != NULL && !progress(doneBytes, total))
            result = SEVEN_ZIP_CANCELLED;
    }

    if (target.open)
    {
        if (target.file != INVALID_HANDLE_VALUE)
            CloseHandle(target.file);
        if (result == SEVEN_ZIP_OK)
            result = SEVEN_ZIP_CORRUPT; // the block ended partway through a file
    }
    *skipped += target.skipped;
    LzmaDec_Free(&decoder, &g_alloc); // the dictionary too
    return result;
}

bool SevenZipXexFolder(const char *archivePath, char *folder, size_t folderSize)
{
    if (folder == NULL || folderSize == 0)
        return false;
    folder[0] = '\0';
    FileInStream archive;
    archive.vt.Read = FileRead;
    archive.vt.Seek = FileSeek;
    archive.file = CreateFileA(archivePath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                               NULL);
    if (archive.file == INVALID_HANDLE_VALUE)
        return false;
    CLookToRead2 look;
    LookToRead2_CreateVTable(&look, False);
    look.bufSize = 1 << 16;
    look.buf = (Byte *)malloc(look.bufSize);
    look.realStream = &archive.vt;
    LookToRead2_INIT(&look);

    CrcGenerateTable();
    CSzArEx db;
    SzArEx_Init(&db);
    bool found = false, bestIsDefault = false;
    int bestDepth = 0x7fffffff;
    if (look.buf != NULL && SzArEx_Open(&db, &look.vt, &g_alloc, &g_alloc) == SZ_OK)
    {
        for (UInt32 i = 0; i < db.NumFiles; ++i)
        {
            UInt16 wide[MAX_PATH + 1];
            char name[MAX_PATH + 1];
            if (SzArEx_IsDir(&db, i) || SzArEx_GetFileNameUtf16(&db, i, NULL) > MAX_PATH)
                continue;
            SzArEx_GetFileNameUtf16(&db, i, wide);
            const size_t len = EntryPath(wide, name, sizeof(name)) ? strlen(name) : 0;
            if (len < 5 || _stricmp(name + len - 4, ".xex") != 0 ||
                (len > 8 && _stricmp(name + len - 8, ".dll.xex") == 0))
                continue;
            const char *slash = strrchr(name, '\\');
            const bool isDefault = _stricmp(slash != NULL ? slash + 1 : name, "default.xex") == 0;
            int depth = 0;
            for (const char *c = name; *c != '\0'; ++c)
                depth += *c == '\\';
            const size_t pathLen = slash != NULL ? (size_t)(slash - name) : 0;
            // Shallowest first; at the same depth, default.xex.
            if (pathLen < folderSize && (depth < bestDepth || (depth == bestDepth && isDefault && !bestIsDefault)))
            {
                memcpy(folder, name, pathLen);
                folder[pathLen] = '\0';
                bestDepth = depth;
                bestIsDefault = isDefault;
                found = true;
            }
        }
    }
    SzArEx_Free(&db, &g_alloc);
    free(look.buf);
    CloseHandle(archive.file);
    return found;
}

SevenZipResult ExtractSevenZip(const char *archivePath, const char *destDir, const char *stripFolder,
                               SevenZipProgressFn progress, int *skippedNames)
{
    int skipped = 0;
    FileInStream archive;
    archive.vt.Read = FileRead;
    archive.vt.Seek = FileSeek;
    archive.file = CreateFileA(archivePath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                               NULL);
    if (archive.file == INVALID_HANDLE_VALUE)
        return SEVEN_ZIP_NOT_7Z;

    const size_t kInputBufSize = 1 << 18;
    CLookToRead2 look;
    LookToRead2_CreateVTable(&look, False);
    look.buf = (Byte *)malloc(kInputBufSize);
    look.bufSize = kInputBufSize;
    look.realStream = &archive.vt;
    LookToRead2_INIT(&look);
    if (look.buf == NULL)
    {
        CloseHandle(archive.file);
        return SEVEN_ZIP_NO_MEMORY;
    }

    CrcGenerateTable();
    CSzArEx db;
    SzArEx_Init(&db);
    SevenZipResult result = FromSRes(SzArEx_Open(&db, &look.vt, &g_alloc, &g_alloc));

    // Beside the archive, and only while it's needed. One is left behind when
    // the console goes off meanwhile: the next to be unpacked takes it away.
    char windowPath[MAX_PATH + 1];
    _snprintf(windowPath, sizeof(windowPath), "%s", archivePath);
    windowPath[sizeof(windowPath) - 1] = '\0';
    char *windowName = strrchr(windowPath, '\\');
    windowName = windowName != NULL ? windowName + 1 : windowPath;
    _snprintf(windowName, sizeof(windowPath) - (windowName - windowPath), "%s", "Omni360-unpacking.tmp");
    windowPath[sizeof(windowPath) - 1] = '\0';
    DeleteFileA(windowPath);

    // Each block too big to decode whole is streamed instead - refused here,
    // before anything is written, if it can't be.
    Byte *streamed = NULL; // by block: 1 if it's streamed
    if (result == SEVEN_ZIP_OK && db.db.NumFolders > 0)
    {
        streamed = (Byte *)calloc(db.db.NumFolders, 1);
        if (streamed == NULL)
            result = SEVEN_ZIP_NO_MEMORY;
    }
    for (UInt32 f = 0; result == SEVEN_ZIP_OK && f < db.db.NumFolders; ++f)
    {
        const UInt64 size = SzAr_GetFolderUnpackSize(&db.db, f);
        if (size <= SEVEN_ZIP_WHOLE_BLOCK)
            continue;
        if (Streamable(db, f))
        {
            streamed[f] = 1;
            dprintf("[7z] %s: block %u is %llu bytes - unpacking it a piece at a time\n", archivePath, f, size);
        }
        else if (size > SEVEN_ZIP_MAX_BLOCK)
        {
            dprintf("[7z] %s: a block of %llu bytes, not plain LZMA, is more than the console can unpack\n",
                    archivePath, size);
            result = SEVEN_ZIP_TOO_BIG;
        }
    }

    const char *strip = (result == SEVEN_ZIP_OK) && InFolder(db, stripFolder) ? stripFolder : NULL;
    const UInt64 total = (result == SEVEN_ZIP_OK) ? db.UnpackPositions[db.NumFiles] : 0;

    if (result == SEVEN_ZIP_OK && !MakeFolders(destDir))
        result = SEVEN_ZIP_WRITE_FAILED;

    UInt32 blockIndex = 0xFFFFFFFF; // the block in outBuffer - none yet
    Byte *outBuffer = NULL;
    size_t outBufferSize = 0;
    char path[MAX_PATH + 1];

    for (UInt32 i = 0; result == SEVEN_ZIP_OK && i < db.NumFiles; ++i)
    {
        // A streamed block's files are all written when its first is reached.
        const UInt32 folder = db.FileToFolder[i];
        const bool hasData = (folder != (UInt32)-1) && db.UnpackPositions[i + 1] > db.UnpackPositions[i];
        if (hasData && streamed[folder])
        {
            if (streamed[folder] == 1)
            {
                streamed[folder] = 2;
                // The last whole block's memory is better used for this one.
                free(outBuffer);
                outBuffer = NULL;
                outBufferSize = 0;
                blockIndex = 0xFFFFFFFF;
                result = StreamFolder(db, folder, &look.vt, destDir, strip, windowPath, progress, total, &skipped);
            }
            continue;
        }

        bool skip, unwritable;
        if (!TargetPath(db, i, destDir, strip, path, sizeof(path), &skip, &unwritable))
        {
            result = SEVEN_ZIP_WRITE_FAILED;
            break;
        }
        if (skip)
        {
            // The stripped folder itself, or a name the drive can't hold.
            if (unwritable && !SzArEx_IsDir(&db, i))
                skipped++;
            continue;
        }

        if (SzArEx_IsDir(&db, i))
        {
            if (!MakeFolders(path))
                result = SEVEN_ZIP_WRITE_FAILED;
            continue;
        }

        size_t offset = 0, size = 0;
        result = FromSRes(SzArEx_Extract(&db, &look.vt, i, &blockIndex, &outBuffer, &outBufferSize, &offset, &size,
                                         &g_alloc, &g_alloc));
        if (result != SEVEN_ZIP_OK)
            break;

        // Its folder, then the file.
        char *slash = strrchr(path, '\\');
        if (slash != NULL)
        {
            *slash = '\0';
            const bool made = MakeFolders(path);
            *slash = '\\';
            if (!made)
            {
                result = SEVEN_ZIP_WRITE_FAILED;
                break;
            }
        }
        if (!WriteWholeFile(path, outBuffer + offset, size))
        {
            dprintf("[7z] couldn't write %s\n", path);
            result = SEVEN_ZIP_WRITE_FAILED;
            break;
        }

        if (progress != NULL && !progress(db.UnpackPositions[i + 1], total))
            result = SEVEN_ZIP_CANCELLED;
    }

    // Every file left out for its name is nothing installed: a folder around
    // them all whose own name is too long does it.
    int files = 0;
    for (UInt32 i = 0; result == SEVEN_ZIP_OK && skipped > 0 && i < db.NumFiles; ++i)
        files += SzArEx_IsDir(&db, i) ? 0 : 1;
    if (files > 0 && skipped == files)
        result = SEVEN_ZIP_WRITE_FAILED;

    if (result != SEVEN_ZIP_OK)
        dprintf("[7z] %s: %s\n", archivePath, SevenZipResultText(result));
    else if (skipped > 0)
        dprintf("[7z] %s: unpacked, leaving out %d file(s) the drive can't name\n", archivePath, skipped);
    if (skippedNames != NULL)
        *skippedNames = skipped;

    free(streamed);
    free(outBuffer);
    SzArEx_Free(&db, &g_alloc);
    free(look.buf);
    CloseHandle(archive.file);
    return result;
}


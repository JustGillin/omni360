/*
FILE : RarUnpack.cpp
PROJECT : Omni360
DESCRIPTION : Unpacks one file from a RAR on the console with dmc_unrar. See
              RarUnpack.h.

dmc_unrar is compiled here, as C++ (the Xbox 360 SDK's C compiler has no
stdbool.h), with only the parts this needs: no stdio or Win32 file access of
its own - it reads through a RarUnpackInput.
*/

#define DMC_UNRAR_DISABLE_STDIO 1
#define DMC_UNRAR_DISABLE_WIN32 1
#define DMC_UNRAR_DISABLE_BE32TOH_BE64TOH 1

// Files of 2GB and more - a disc image is 7-8GB. dmc_unrar decides this from
// whether its own stdio or Win32 file access handles 64-bit offsets, and with
// both turned off it assumes not, refusing Deadpool's image as "Unsupported
// large file". Our RarUnpackInput reads at 64-bit offsets, and dmc_unrar's
// own sizes are 64-bit (it checks, when this is on).
#define DMC_HAS_LARGE_FILE_SUPPORT 1

// RAR4 never asks for more than 4MB. RAR5 can ask for gigabytes, and the
// default cap of 256MB is half the console's memory.
#define DMC_UNRAR_MAX_DICT_SIZE (64u * 1024u * 1024u)

// A file packed tighter than 1000:1 is refused as a zip bomb by default. Some
// games pad their disc with blank files, and those pack to just over 2000:1
// (Shooting Love. 200X's 2GB n_2048.bin is 1MB) - as tight as RAR 4 goes, a
// bit for each 260 bytes.
#define DMC_UNRAR_MAX_COMPRESSION_RATIO (10000u)

// How much compressed data dmc_unrar asks for at a time; 4KB by default. Not
// much bigger: its RAR4 filter parser keeps one of these on the stack. The
// chunks RarUnpackMember's SplicedInput reads keep the drive's reads large.
#define DMC_UNRAR_BS_BUFFER_SIZE (16 * 1024)

#include "../dmc_unrar/dmc_unrar.c"

#include "RarUnpack.h"
#include "RarHeaders.h"
#include "GodConvert.h" // DriveTurn

#ifdef _XBOX
#include <xtl.h>
#else
#include <windows.h> // the PC test harness
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

// ---------------------------------------------------------------------------
// A RarUnpackInput as dmc_unrar's io
// ---------------------------------------------------------------------------

struct InputStream
{
    RarUnpackInput *in;
    unsigned long long size;
    unsigned long long at;
};

static dmc_unrar_size_t StreamRead(void *opaque, void *buffer, dmc_unrar_size_t n)
{
    InputStream *s = (InputStream *)opaque;
    if (s->at >= s->size)
        return 0;
    if (n > s->size - s->at)
        n = s->size - s->at;

    // In reads the interface can take; dmc_unrar's are small anyway.
    unsigned char *out = (unsigned char *)buffer;
    dmc_unrar_size_t done = 0;
    while (done < n)
    {
        unsigned long take = (n - done > 0x40000000) ? 0x40000000 : (unsigned long)(n - done);
        unsigned long got = s->in->Read(s->at, out + done, take);
        s->at += got;
        done += got;
        if (got < take)
            break;
    }
    return done;
}

static bool StreamSeek(void *opaque, dmc_unrar_offset_t offset, int origin)
{
    InputStream *s = (InputStream *)opaque;
    dmc_unrar_offset_t to;

    if (origin == DMC_UNRAR_SEEK_SET)
        to = offset;
    else if (origin == DMC_UNRAR_SEEK_CUR)
        to = (dmc_unrar_offset_t)s->at + offset;
    else if (origin == DMC_UNRAR_SEEK_END)
        to = (dmc_unrar_offset_t)s->size + offset;
    else
        return false;

    if (to < 0 || (unsigned long long)to > s->size)
        return false;
    s->at = (unsigned long long)to;
    return true;
}

static dmc_unrar_offset_t StreamTell(void *opaque)
{
    return (dmc_unrar_offset_t)((InputStream *)opaque)->at;
}

// dmc_unrar calls this when the archive closes, or fails to open. The input is
// the caller's to close, so there's nothing to do - but it must exist.
static void StreamClose(void *opaque)
{
}

static dmc_unrar_io_handler g_streamFuncs = { NULL, StreamClose, StreamRead, StreamSeek, StreamTell };

// ---------------------------------------------------------------------------
// Unpacking
// ---------------------------------------------------------------------------

struct UnpackSink
{
    RarUnpackOutput *out;
    unsigned long long written;
    unsigned long long total;
    RarUnpackProgressFn progressFn;
    bool writeFailed;
    bool cancelled;
};

static bool WriteChunk(void *opaque, void **buffer, dmc_unrar_size_t *bufferSize,
                       dmc_unrar_size_t uncompressedSize, dmc_unrar_return *err)
{
    UnpackSink *o = (UnpackSink *)opaque;

    if (uncompressedSize > 0 && !o->out->Write(*buffer, (unsigned long)uncompressedSize))
    {
        o->writeFailed = true;
        *err = DMC_UNRAR_WRITE_FAIL;
        return false;
    }
    o->written += uncompressedSize;

    if (o->progressFn != NULL && !o->progressFn(o->written, o->total))
    {
        o->cancelled = true;
        *err = DMC_UNRAR_USER_CANCEL;
        return false;
    }
    return true;
}

// Same path, ignoring which separator each side uses.
static bool SamePath(const char *a, const char *b)
{
    for (;; ++a, ++b)
    {
        char ca = (*a == '\\') ? '/' : *a;
        char cb = (*b == '\\') ? '/' : *b;
        if (ca != cb)
            return false;
        if (ca == '\0')
            return true;
    }
}

// A name whose folders hold letters the RAR's plain name couldn't: RAR4
// stores each name twice, a plain one - '?' for every letter outside the
// packer's code page - and a Unicode one. The header walk reads the plain
// one ("??????!\\584E07D2\\...", from a Japanese pack); dmc_unrar the
// Unicode one, as UTF-8. Past the first folder with a '?' in it, the two
// are the same, so those are compared: the title ID folders below.
static const char *PastGarbledFolders(const char *name)
{
    const char *after = NULL;
    bool garbled = false;
    for (const char *c = name; *c != '\0'; ++c)
    {
        if (*c == '?')
            garbled = true;
        else if ((*c == '\\' || *c == '/') && garbled)
        {
            after = c + 1;
            garbled = false;
        }
    }
    return after;
}

static const char *PastFolders(const char *name, int folders)
{
    for (; folders > 0 && name != NULL; --folders)
    {
        const char *b = strchr(name, '\\');
        const char *f = strchr(name, '/');
        const char *at = b == NULL ? f : (f == NULL || b < f ? b : f);
        name = at != NULL ? at + 1 : NULL;
    }
    return name;
}

static int FolderDepth(const char *from, const char *to)
{
    int n = 0;
    for (; from < to; ++from)
        n += (*from == '\\' || *from == '/') ? 1 : 0;
    return n;
}

// The archive's file called memberName. False if it isn't there.
static bool FindFile(dmc_unrar_archive *archive, const char *memberName, dmc_unrar_size_t *outIndex)
{
    // dmc_unrar names files with '/'; the header walk with '\'.
    char name[512];
    const dmc_unrar_size_t count = dmc_unrar_get_file_count(archive);
    for (dmc_unrar_size_t i = 0; i < count; ++i)
    {
        if (dmc_unrar_file_is_directory(archive, i))
            continue;
        if (dmc_unrar_get_filename(archive, i, name, sizeof(name)) == 0)
            continue;
        if (SamePath(name, memberName))
        {
            *outIndex = i;
            return true;
        }
    }

    // A plain name with '?' for letters it couldn't hold: the one file whose
    // name matches below those folders (see PastGarbledFolders).
    const char *rest = PastGarbledFolders(memberName);
    if (rest == NULL)
        return false;
    const int depth = FolderDepth(memberName, rest);
    int matches = 0;
    for (dmc_unrar_size_t i = 0; i < count; ++i)
    {
        if (dmc_unrar_file_is_directory(archive, i))
            continue;
        if (dmc_unrar_get_filename(archive, i, name, sizeof(name)) == 0)
            continue;
        const char *tail = PastFolders(name, depth);
        if (tail != NULL && SamePath(tail, rest))
        {
            *outIndex = i;
            ++matches;
        }
    }
    return matches == 1;
}

// RarUnpackFrom, with the size of the chunks handed to out - and so how much
// is decoded before the first one arrives - and whether running out of data
// is worth a line in the log (not for a peek, which expects to).
static RarUnpackResult UnpackWith(RarUnpackInput *in, const char *memberName, RarUnpackOutput *out,
                                  RarUnpackProgressFn progressFn, void printFunction(const char *_format, ...),
                                  size_t chunkSize, bool quiet);

RarUnpackResult RarUnpackFrom(RarUnpackInput *in, const char *memberName, RarUnpackOutput *out,
                              RarUnpackProgressFn progressFn, void printFunction(const char *_format, ...))
{
    // Big writes suit FATX; the same 4MB the HTTPS downloads use.
    return UnpackWith(in, memberName, out, progressFn, printFunction, 4 * 1024 * 1024, false);
}

// Collects the first `want` bytes, then says stop.
class PeekOutput : public RarUnpackOutput
{
public:
    PeekOutput(unsigned char *out, unsigned long want) : m_out(out), m_want(want), m_have(0) {}
    virtual bool Write(const void *data, unsigned long len)
    {
        const unsigned long take = (len < m_want - m_have) ? len : m_want - m_have;
        memcpy(m_out + m_have, data, take);
        m_have += take;
        return m_have < m_want;
    }
    unsigned long Have() const { return m_have; }

private:
    unsigned char *m_out;
    unsigned long m_want;
    unsigned long m_have;
};

unsigned long RarUnpackPeek(RarUnpackInput *in, const char *memberName, unsigned char *out, unsigned long want,
                            void printFunction(const char *_format, ...))
{
    if (want == 0)
        return 0;
    PeekOutput peek(out, want);
    // Small chunks, so what decodes before the data runs out is handed over.
    UnpackWith(in, memberName, &peek, NULL, printFunction, 8 * 1024, true);
    return peek.Have();
}

static RarUnpackResult UnpackWith(RarUnpackInput *in, const char *memberName, RarUnpackOutput *out,
                                  RarUnpackProgressFn progressFn, void printFunction(const char *_format, ...),
                                  size_t chunkSize, bool quiet)
{
    InputStream stream;
    stream.in = in;
    stream.size = in->Size();
    stream.at = 0;

    dmc_unrar_archive archive;
    dmc_unrar_return r = dmc_unrar_archive_init(&archive);
    if (r != DMC_UNRAR_OK)
    {
        printFunction("ERROR: couldn't set up the unpacker: %s\n", dmc_unrar_strerror(r));
        return RAR_UNPACK_BAD_DATA;
    }
    archive.io.funcs = &g_streamFuncs;
    archive.io.opaque = &stream;
    archive.io.size = stream.size;

    r = dmc_unrar_archive_open(&archive);
    if (r != DMC_UNRAR_OK)
    {
        printFunction("ERROR: couldn't read the RAR's headers: %s\n", dmc_unrar_strerror(r));
        return RAR_UNPACK_BAD_DATA;
    }

    dmc_unrar_size_t index = 0;
    if (!FindFile(&archive, memberName, &index))
    {
        const unsigned count = (unsigned)dmc_unrar_get_file_count(&archive);
        dmc_unrar_archive_close(&archive);
        printFunction("ERROR: %s isn't in the downloaded part of the RAR (%u files there)\n", memberName, count);
        return RAR_UNPACK_NOT_FOUND;
    }

    r = dmc_unrar_file_is_supported(&archive, index);
    if (r != DMC_UNRAR_OK)
    {
        dmc_unrar_archive_close(&archive);
        printFunction("ERROR: can't unpack %s: %s\n", memberName, dmc_unrar_strerror(r));
        return RAR_UNPACK_UNSUPPORTED;
    }

    const size_t CHUNK = chunkSize;
    void *chunk = malloc(CHUNK);
    if (chunk == NULL)
    {
        dmc_unrar_archive_close(&archive);
        printFunction("ERROR: out of memory for unpacking\n");
        return RAR_UNPACK_WRITE_FAILED;
    }

    UnpackSink sink;
    sink.out = out;
    sink.written = 0;
    sink.total = dmc_unrar_get_file_stat(&archive, index)->uncompressed_size;
    sink.progressFn = progressFn;
    sink.writeFailed = false;
    sink.cancelled = false;

    dmc_unrar_size_t produced = 0;
    r = dmc_unrar_extract_file_with_callback(&archive, index, chunk, CHUNK, &produced, true, &sink, WriteChunk);

    free(chunk);
    dmc_unrar_archive_close(&archive);

    RarUnpackResult result = RAR_UNPACK_OK;
    if (sink.cancelled)
        result = RAR_UNPACK_CANCELLED;
    else if (sink.writeFailed)
        result = RAR_UNPACK_WRITE_FAILED;
    else if (r != DMC_UNRAR_OK || sink.written != sink.total)
        result = RAR_UNPACK_BAD_DATA;

    if (result != RAR_UNPACK_OK && result != RAR_UNPACK_CANCELLED && !quiet)
        printFunction("ERROR: unpacking %s stopped at %I64u of %I64u bytes: %s\n", memberName, sink.written,
                      sink.total, sink.writeFailed ? "couldn't write the file" : dmc_unrar_strerror(r));

    return result;
}

// ---------------------------------------------------------------------------
// DLC: the head in memory, then packedPath, read as one stream
// ---------------------------------------------------------------------------

// The size path has reached, from a handle of its own - the download is
// appending to it through another.
static bool PolledSize(const char *path, unsigned long long *outSize)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return false;
    bool ok = (_fseeki64(f, 0, SEEK_END) == 0);
    __int64 size = ok ? _ftelli64(f) : -1;
    fclose(f);
    if (size < 0)
        return false;
    *outSize = (unsigned long long)size;
    return true;
}

class SplicedInput : public RarUnpackInput
{
public:
    SplicedInput(const unsigned char *head_, unsigned long headLen_, const char *packedPath_, RarUnpackFeed *feed_)
        : head(head_), headLen(headLen_), packedPath(packedPath_), feed(feed_), packed(NULL), chunk(NULL),
          chunkAt(0), chunkLen(0), size(0), filePos(0), available(0)
    {
    }

    ~SplicedInput()
    {
        if (packed != NULL)
            fclose(packed);
        free(chunk);
    }

    bool Open()
    {
        chunk = (unsigned char *)malloc(CHUNK);
        packed = fopen(packedPath, "rb");
        if (packed == NULL || chunk == NULL)
            return false;
        setvbuf(packed, NULL, _IONBF, 0); // Fill reads a chunk at once

        _fseeki64(packed, 0, SEEK_END);
        available = (unsigned long long)_ftelli64(packed);
        size = headLen + (feed != NULL ? feed->finalSize : available);
        _fseeki64(packed, 0, SEEK_SET);
        filePos = 0;
        return true;
    }

    unsigned long long Size() { return size; }

    unsigned long Read(unsigned long long offset, void *buffer, unsigned long len)
    {
        unsigned char *out = (unsigned char *)buffer;
        unsigned long done = 0;

        if (offset < headLen && len > 0)
        {
            unsigned long take = (unsigned long)(headLen - offset);
            if (take > len)
                take = len;
            memcpy(out, head + offset, take);
            offset += take;
            done += take;
        }

        while (done < len && offset < size)
        {
            const unsigned long long want = offset - headLen;
            if ((want < chunkAt || want >= chunkAt + chunkLen) && !Fill(want))
                break;
            unsigned long take = (unsigned long)(chunkAt + chunkLen - want);
            if (take > len - done)
                take = len - done;
            memcpy(out + done, chunk + (want - chunkAt), take);
            offset += take;
            done += take;
        }

        return done;
    }

private:
    enum { CHUNK = 4 * 1024 * 1024 };

    // The chunk from `want` on. While it's still downloading, waits for
    // something to be there, and takes what is. False if nothing is coming.
    // Read 1 MB at a time, whenever the download wasn't writing, it was most of
    // the unpacking's time: Lego Rock Band's took 3:01, not 2:23.
    bool Fill(unsigned long long want)
    {
        const unsigned long long have = feed != NULL ? WaitForBytes(want + 1) : available;
        if (have <= want)
            return false;
        const size_t take = have - want < CHUNK ? (size_t)(have - want) : CHUNK;

        DriveTurn turn;
        chunkLen = 0;
        if (want != filePos && _fseeki64(packed, (__int64)want, SEEK_SET) != 0)
            return false;
        chunkAt = want;
        chunkLen = fread(chunk, 1, take, packed);
        filePos = want + chunkLen;
        return chunkLen > 0;
    }

    // Waits until packedPath holds `need` bytes, or the download has stopped.
    // Returns how many it holds.
    unsigned long long WaitForBytes(unsigned long long need)
    {
        while (available < need)
        {
            // Read the flag before the size: a download that has just finished
            // has every byte on disk by the time it says so.
            const long state = InterlockedCompareExchange(&feed->state, 0, 0);

            unsigned long long polled = 0;
            if (PolledSize(packedPath, &polled) && polled > available)
            {
                available = polled;
                filePos = (unsigned long long)-1; // reseek: clears the end-of-file the last read hit
                continue;
            }

            if (state != RAR_FEED_DOWNLOADING)
                break; // no more is coming

            Sleep(100);
        }
        return available;
    }

    const unsigned char *head;
    unsigned long long headLen;
    const char *packedPath;
    RarUnpackFeed *feed;
    FILE *packed;
    unsigned char *chunk;
    unsigned long long chunkAt;  // where in packedPath it's from
    size_t chunkLen;
    unsigned long long size;      // headLen + packedPath's size (its final size, when fed)
    unsigned long long filePos;   // where `packed` is, so it's only moved when it has to be
    unsigned long long available; // how much of packedPath is known to be on disk
};

// Writes what's unpacked, a chunk behind the unpacking: on a thread of its own, so
// that the drive and the decoding work at the same time, and past the
// console's file cache, which hands the drive a big write in small ones. With
// one thread doing all of it through the cache, PocketBike Racer's 0.7 GB took
// 1:38 to unpack with nothing else going on (2026-12-30).
class FileWriter
{
public:
    enum
    {
        CHUNK = 4 * 1024 * 1024,
        ALIGN = 4096,          // of what goes past the cache
        DIRECT_FROM = 1024 * 1024 // smaller files aren't worth it
    };

    FileWriter()
        : filling(0), busy(false), ok(true), quit(false), file(INVALID_HANDLE_VALUE), direct(false), out(NULL), len(0),
          work(CreateEvent(NULL, FALSE, FALSE, NULL)), done(CreateEvent(NULL, FALSE, FALSE, NULL)), thread(NULL)
    {
        for (int i = 0; i < 2; ++i)
            buffers[i] = (unsigned char *)VirtualAlloc(NULL, CHUNK, MEM_COMMIT, PAGE_READWRITE);
        path[0] = '\0';
        if (buffers[0] == NULL || buffers[1] == NULL || work == NULL || done == NULL)
            return;
        thread = CreateThread(NULL, 64 * 1024, Entry, this, CREATE_SUSPENDED, NULL);
        if (thread == NULL)
            return;
#ifdef _XBOX
        XSetThreadProcessor(thread, 2); // where a disc game's package is written from
#endif
        ResumeThread(thread);
    }

    ~FileWriter()
    {
        Close();
        if (thread != NULL)
        {
            quit = true;
            SetEvent(work);
            WaitForSingleObject(thread, INFINITE);
            CloseHandle(thread);
        }
        if (work != NULL)
            CloseHandle(work);
        if (done != NULL)
            CloseHandle(done);
        for (int i = 0; i < 2; ++i)
            if (buffers[i] != NULL)
                VirtualFree(buffers[i], 0, MEM_RELEASE);
    }

    bool Ready() const { return thread != NULL; }

    bool Open(const char *name, unsigned long long size)
    {
        _snprintf(path, sizeof(path), "%s", name);
        path[sizeof(path) - 1] = '\0';
        direct = size >= DIRECT_FROM;
        ok = true;
        file = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, direct ? FILE_FLAG_NO_BUFFERING : 0, NULL);
        return file != INVALID_HANDLE_VALUE;
    }

    // CHUNK bytes to unpack into, until Write.
    void *Buffer() { return buffers[filling]; }

    // The file's next bytes, from the start of Buffer(). False if any before
    // them couldn't be written.
    bool Write(unsigned long bytes)
    {
        if (!Wait())
            return false;
        out = buffers[filling];
        len = bytes;
        filling = 1 - filling;
        busy = true;
        SetEvent(work);
        return true;
    }

    // False if any of it couldn't be written.
    bool Close()
    {
        bool written = Wait();
        if (file != INVALID_HANDLE_VALUE)
            written = CloseHandle(file) != 0 && written;
        file = INVALID_HANDLE_VALUE;
        return written;
    }

private:
    static DWORD WINAPI Entry(LPVOID self)
    {
        ((FileWriter *)self)->Loop();
        return 0;
    }

    void Loop()
    {
        for (;;)
        {
            WaitForSingleObject(work, INFINITE);
            if (quit)
                return;
            ok = WriteOut();
            SetEvent(done);
        }
    }

    bool Wait()
    {
        if (busy)
            WaitForSingleObject(done, INFINITE);
        busy = false;
        return ok;
    }

    // The file, the path and what's to be written are this thread's between
    // Write and Wait.
    bool WriteOut()
    {
        DriveTurn turn;
        const unsigned long past = direct ? len - len % ALIGN : 0;
        if (past > 0 && !WriteBytes(out, past))
            return false;
        if (past == len)
            return true;
        if (direct)
        {
            // Its end, which isn't a whole number of sectors.
            const bool closed = CloseHandle(file) != 0;
            file = CreateFileA(path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
            direct = false;
            if (!closed || file == INVALID_HANDLE_VALUE)
                return false;
            LONG high = 0;
            if (SetFilePointer(file, 0, &high, FILE_END) == INVALID_SET_FILE_POINTER && GetLastError() != NO_ERROR)
                return false;
        }
        return WriteBytes(out + past, len - past);
    }

    bool WriteBytes(const unsigned char *from, unsigned long bytes)
    {
        DWORD wrote = 0;
        return WriteFile(file, from, bytes, &wrote, NULL) && wrote == bytes;
    }

    FileWriter(const FileWriter &);
    FileWriter &operator=(const FileWriter &);

    unsigned char *buffers[2];
    int filling;  // the one being unpacked into; the other's being written
    bool busy;    // a chunk is with the thread
    volatile bool ok, quit;
    HANDLE file;
    char path[600];
    bool direct;
    const unsigned char *out;
    unsigned long len;
    HANDLE work, done, thread;
};

class FileOutput : public RarUnpackOutput
{
public:
    FileOutput() : filled(0) {}

    // How big it'll be isn't known, but a DLC package is no small file.
    bool Open(const char *path) { return file.Ready() && file.Open(path, FileWriter::DIRECT_FROM); }

    bool Write(const void *data, unsigned long len)
    {
        const unsigned char *from = (const unsigned char *)data;
        while (len > 0)
        {
            const unsigned long room = FileWriter::CHUNK - filled;
            const unsigned long take = len < room ? len : room;
            memcpy((unsigned char *)file.Buffer() + filled, from, take);
            filled += take;
            from += take;
            len -= take;
            if (filled == FileWriter::CHUNK && !Flush())
                return false;
        }
        return true;
    }

    bool Close()
    {
        const bool flushed = filled == 0 || Flush();
        return file.Close() && flushed;
    }

private:
    bool Flush()
    {
        const unsigned long bytes = filled;
        filled = 0;
        return file.Write(bytes);
    }

    FileWriter file;
    unsigned long filled; // of its Buffer()
};

RarUnpackResult RarUnpackMember(const unsigned char *head, unsigned long headLen, const char *packedPath,
                                const char *memberName, const char *outPath, RarUnpackProgressFn progressFn,
                                void printFunction(const char *_format, ...), RarUnpackFeed *feed)
{
    SplicedInput in(head, headLen, packedPath, feed);
    if (!in.Open())
    {
        printFunction("ERROR: couldn't open %s to unpack it\n", packedPath);
        return RAR_UNPACK_READ_FAILED;
    }

    FileOutput out;
    if (!out.Open(outPath))
    {
        printFunction("ERROR: couldn't create %s\n", outPath);
        return RAR_UNPACK_WRITE_FAILED;
    }

    RarUnpackResult result = RarUnpackFrom(&in, memberName, &out, progressFn, printFunction);
    if (!out.Close() && result == RAR_UNPACK_OK)
    {
        printFunction("ERROR: couldn't finish writing %s\n", outPath);
        result = RAR_UNPACK_WRITE_FAILED;
    }

    if (result != RAR_UNPACK_OK)
        remove(outPath);
    return result;
}

// ---------------------------------------------------------------------------
// Folder games: every file, into a folder
// ---------------------------------------------------------------------------

#define FATX_NAME_MAX 42

struct FolderSink
{
    FileWriter *file;
    RarUnpackAllInput *in;
    unsigned long long done;
    unsigned long long total;
    bool writeFailed;
    bool cancelled;

    FolderSink(FileWriter *file_, RarUnpackAllInput *in_, unsigned long long total_)
        : file(file_), in(in_), done(0), total(total_), writeFailed(false), cancelled(false)
    {
    }
};

static bool WriteFolderChunk(void *opaque, void **buffer, dmc_unrar_size_t *bufferSize,
                             dmc_unrar_size_t uncompressedSize, dmc_unrar_return *err)
{
    FolderSink *s = (FolderSink *)opaque;
    if (uncompressedSize > 0)
    {
        if (!s->file->Write((unsigned long)uncompressedSize)) // *buffer is its Buffer()
        {
            s->writeFailed = true;
            *err = DMC_UNRAR_WRITE_FAIL;
            return false;
        }
        *buffer = s->file->Buffer();
    }
    s->done += uncompressedSize;
    if (!s->in->Unpacked(s->done, s->total))
    {
        s->cancelled = true;
        *err = DMC_UNRAR_USER_CANCEL;
        return false;
    }
    return true;
}

// name ('/' separated) less `skip` leading characters, as a path under
// destDir with '\' - or false for one that's empty, climbs out with "..",
// names a drive, or has a part too long for FATX.
static bool FolderPathOf(const char *destDir, const char *name, size_t skip, char *out, size_t outSize)
{
    const char *rel = name + skip;
    if (*rel == '\0' || *rel == '/' || strchr(rel, ':') != NULL)
        return false;

    int n = _snprintf(out, outSize, "%s\\", destDir);
    if (n < 0 || (size_t)n >= outSize)
        return false;
    size_t at = (size_t)n;

    const char *part = rel;
    for (;;)
    {
        const char *end = strchr(part, '/');
        size_t len = (end != NULL) ? (size_t)(end - part) : strlen(part);
        if (len == 0 || len > FATX_NAME_MAX || (len == 1 && part[0] == '.') ||
            (len == 2 && part[0] == '.' && part[1] == '.'))
            return false;
        if (at + len + 2 > outSize)
            return false;
        memcpy(out + at, part, len);
        at += len;
        if (end == NULL || end[1] == '\0')
            break;
        out[at++] = '\\';
        part = end + 1;
    }
    out[at] = '\0';
    return true;
}

// Every folder along path past its first `from` characters - destDir's own
// already exist - and the last part too when lastToo, for a directory entry.
static void MakeFoldersAlong(const char *path, size_t from, bool lastToo)
{
    char dir[600];
    size_t len = strlen(path);
    if (len >= sizeof(dir))
        return;
    memcpy(dir, path, len + 1);
    for (size_t i = from; i < len; ++i)
    {
        if (dir[i] == '\\')
        {
            dir[i] = '\0';
            CreateDirectoryA(dir, NULL);
            dir[i] = '\\';
        }
    }
    if (lastToo)
        CreateDirectoryA(dir, NULL);
}

// Whether name is under the same top folder as every name before it: "Crysis"
// for all of "Crysis\default.xex" and the rest. The first one sets it.
struct SharedTop
{
    char name[256];
    size_t len;
};

static bool UnderTop(SharedTop *top, const char *name, bool isDir)
{
    const char *slash = strchr(name, '/');
    const size_t first = (slash != NULL) ? (size_t)(slash - name) : strlen(name);
    if (first == 0 || (slash == NULL && !isDir))
        return false; // a file at the top
    if (top->len == 0 && first < sizeof(top->name))
    {
        memcpy(top->name, name, first);
        top->name[first] = '\0';
        top->len = first;
        return true;
    }
    return first == top->len && strncmp(name, top->name, first) == 0;
}

;

// Unpacks the archive's file `index`, or makes it if it's a folder, in destDir
// - as its name less the first `skip` characters.
static RarUnpackResult UnpackInto(dmc_unrar_archive *archive, dmc_unrar_size_t index, const char *name,
                                  const char *destDir, size_t skip, FolderSink *sink,
                                  void printFunction(const char *_format, ...))
{
    const bool isDir = dmc_unrar_file_is_directory(archive, index) ? true : false;
    if (isDir && strlen(name) <= skip)
        return RAR_UNPACK_OK; // the top folder itself

    char path[600];
    if (!FolderPathOf(destDir, name, skip, path, sizeof(path)))
    {
        printFunction("ERROR: can't unpack \"%s\" - not a name the drive can hold\n", name);
        return RAR_UNPACK_UNSUPPORTED;
    }
    MakeFoldersAlong(path, strlen(destDir) + 1, isDir);
    if (isDir)
        return RAR_UNPACK_OK;

    dmc_unrar_return r = dmc_unrar_file_is_supported(archive, index);
    if (r != DMC_UNRAR_OK)
    {
        printFunction("ERROR: can't unpack %s: %s\n", name, dmc_unrar_strerror(r));
        return RAR_UNPACK_UNSUPPORTED;
    }

    const unsigned long long size = dmc_unrar_get_file_stat(archive, index)->uncompressed_size;
    if (!sink->file->Open(path, size))
    {
        printFunction("ERROR: couldn't create %s\n", path);
        return RAR_UNPACK_WRITE_FAILED;
    }

    const unsigned long long before = sink->done;
    dmc_unrar_size_t produced = 0;
    r = dmc_unrar_extract_file_with_callback(archive, index, sink->file->Buffer(), FileWriter::CHUNK, &produced, true,
                                             sink, WriteFolderChunk);
    const bool closed = sink->file->Close();

    if (sink->cancelled)
        return RAR_UNPACK_CANCELLED;

    RarUnpackResult result = RAR_UNPACK_OK;
    if (sink->writeFailed || !closed)
        result = RAR_UNPACK_WRITE_FAILED;
    else if (r != DMC_UNRAR_OK || sink->done - before != size)
        result = RAR_UNPACK_BAD_DATA;
    if (result != RAR_UNPACK_OK)
        printFunction("ERROR: unpacking %s stopped at %I64u of %I64u bytes: %s\n", name, sink->done - before, size,
                      result == RAR_UNPACK_WRITE_FAILED ? "couldn't write the file" : dmc_unrar_strerror(r));
    return result;
}

static bool OpenArchive(dmc_unrar_archive *archive, InputStream *stream, RarUnpackInput *in,
                        void printFunction(const char *_format, ...))
{
    stream->in = in;
    stream->size = in->Size();
    stream->at = 0;

    dmc_unrar_return r = dmc_unrar_archive_init(archive);
    if (r != DMC_UNRAR_OK)
    {
        printFunction("ERROR: couldn't set up the unpacker: %s\n", dmc_unrar_strerror(r));
        return false;
    }
    archive->io.funcs = &g_streamFuncs;
    archive->io.opaque = stream;
    archive->io.size = stream->size;

    r = dmc_unrar_archive_open(archive);
    if (r != DMC_UNRAR_OK)
        printFunction("ERROR: couldn't read the RAR's headers: %s\n", dmc_unrar_strerror(r));
    return r == DMC_UNRAR_OK;
}

// A solid RAR, whose files each carry on from the one before: every header is
// read first, from one end of the archive to the other.
static RarUnpackResult UnpackSolid(RarUnpackAllInput *in, const char *destDir,
                                   void printFunction(const char *_format, ...))
{
    in->ReadTwice();

    InputStream stream;
    dmc_unrar_archive archive;
    if (!OpenArchive(&archive, &stream, in, printFunction))
        return RAR_UNPACK_BAD_DATA;

    const dmc_unrar_size_t count = dmc_unrar_get_file_count(&archive);
    static char name[1024]; // one install at a time

    // The top folder they all share, if they do, and the total to unpack.
    SharedTop top;
    top.len = 0;
    bool shared = true;
    unsigned long long total = 0;
    for (dmc_unrar_size_t i = 0; i < count; ++i)
    {
        if (dmc_unrar_get_filename(&archive, i, name, sizeof(name)) == 0)
        {
            dmc_unrar_archive_close(&archive);
            printFunction("ERROR: file %u in the RAR has no readable name\n", (unsigned)i);
            return RAR_UNPACK_BAD_DATA;
        }
        const bool isDir = dmc_unrar_file_is_directory(&archive, i) ? true : false;
        if (!isDir)
            total += dmc_unrar_get_file_stat(&archive, i)->uncompressed_size;
        if (!UnderTop(&top, name, isDir))
            shared = false;
    }
    const size_t skip = (shared && top.len > 0) ? top.len + 1 : 0;
    printFunction("[rar] solid: %u entries, %I64u bytes to unpack%s%s\n", (unsigned)count, total,
                  skip ? ", from under " : "", skip ? top.name : "");
    in->HeadersRead(total);

    FileWriter file;
    if (!file.Ready())
    {
        dmc_unrar_archive_close(&archive);
        printFunction("ERROR: out of memory for unpacking\n");
        return RAR_UNPACK_WRITE_FAILED;
    }

    FolderSink sink(&file, in, total);
    RarUnpackResult result = RAR_UNPACK_OK;
    for (dmc_unrar_size_t i = 0; i < count && result == RAR_UNPACK_OK; ++i)
    {
        dmc_unrar_get_filename(&archive, i, name, sizeof(name)); // read from its header

        // Its solid block's start is the earliest this reads now; the archive
        // before that is done with.
        dmc_unrar_file_block *block = dmc_unrar_get_file(&archive, i);
        if (block != NULL)
            in->Behind((block->solid_start != NULL ? block->solid_start : block)->start_pos);

        result = UnpackInto(&archive, i, name, destDir, skip, &sink, printFunction);
    }
    dmc_unrar_archive_close(&archive);
    return result;
}

// One file of a RAR, as a RAR of its own: the real one's start, then just this
// file's header and data.
class OneFileInput : public RarUnpackInput
{
public:
    OneFileInput(RarUnpackInput *in_, const unsigned char *head_, unsigned long headLen_, unsigned long long at_,
                 unsigned long long len_)
        : in(in_), head(head_), headLen(headLen_), at(at_), len(len_)
    {
    }

    unsigned long long Size() { return headLen + len; }

    unsigned long Read(unsigned long long offset, void *buffer, unsigned long want)
    {
        unsigned char *out = (unsigned char *)buffer;
        unsigned long done = 0;
        if (offset < headLen)
        {
            done = (unsigned long)(headLen - offset);
            if (done > want)
                done = want;
            memcpy(out, head + offset, done);
            offset += done;
        }
        if (offset < headLen || offset - headLen >= len)
            return done;
        unsigned long take = want - done;
        if (take > len - (offset - headLen))
            take = (unsigned long)(len - (offset - headLen));
        return take > 0 ? done + in->Read(at + (offset - headLen), out + done, take) : done;
    }

private:
    RarUnpackInput *in;
    const unsigned char *head;
    unsigned long headLen;
    unsigned long long at, len;
};

// Everything in dir moves into a folder of its own there, called top: it
// turned out not to be the one every file is under.
static bool PutBackTop(const char *dir, const char *top)
{
    if (strlen(top) > FATX_NAME_MAX)
        return false;

    // Its own name could be one of theirs, so not that name until they're in.
    static const char *const ASIDE = "omni360.top";
    char path[600], to[600];
    _snprintf(to, sizeof(to), "%s\\%s", dir, ASIDE);
    to[sizeof(to) - 1] = '\0';
    if (!CreateDirectoryA(to, NULL))
        return false;

    std::vector<std::string> names;
    _snprintf(path, sizeof(path), "%s\\*", dir);
    path[sizeof(path) - 1] = '\0';
    WIN32_FIND_DATAA found;
    HANDLE find = FindFirstFileA(path, &found);
    if (find != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (strcmp(found.cFileName, ".") != 0 && strcmp(found.cFileName, "..") != 0 &&
                strcmp(found.cFileName, ASIDE) != 0)
                names.push_back(found.cFileName);
        } while (FindNextFileA(find, &found));
        FindClose(find);
    }
    for (size_t i = 0; i < names.size(); ++i)
    {
        _snprintf(path, sizeof(path), "%s\\%s", dir, names[i].c_str());
        path[sizeof(path) - 1] = '\0';
        _snprintf(to, sizeof(to), "%s\\%s\\%s", dir, ASIDE, names[i].c_str());
        to[sizeof(to) - 1] = '\0';
        if (!MoveFileA(path, to))
            return false;
    }

    _snprintf(path, sizeof(path), "%s\\%s", dir, ASIDE);
    path[sizeof(path) - 1] = '\0';
    _snprintf(to, sizeof(to), "%s\\%s", dir, top);
    to[sizeof(to) - 1] = '\0';
    return MoveFileA(path, to) != FALSE;
}

RarUnpackResult RarUnpackAll(RarUnpackAllInput *in, const char *destDir, void printFunction(const char *_format, ...))
{
    // The archive's own start: its signature and main header, which say
    // whether it's solid. They go in front of each file below.
    enum { HEADER_MOST = 64 * 1024, HEADER_FIRST = 4 * 1024 };
    std::vector<unsigned char> header(HEADER_MOST), head;
    RarEntry entry;
    unsigned long long next = 0;

    unsigned long have = in->Read(0, &header[0], HEADER_FIRST);
    if (have == 0)
        return RAR_UNPACK_READ_FAILED;
    unsigned long signature = 0;
    const RarFormat format = RarDetectFormat(&header[0], have, &signature);
    if (format == RAR_FORMAT_UNKNOWN || have <= signature ||
        RarParseHeader(format, &header[signature], have - signature, &entry, &next) != RAR_HEADER_OK ||
        entry.name[0] != '\0' || signature + next > have)
    {
        printFunction("ERROR: this doesn't start as a RAR does\n");
        return RAR_UNPACK_BAD_DATA;
    }
    if (RarMainHeaderSolid(format, &header[signature], have - signature))
        return UnpackSolid(in, destDir, printFunction);
    head.assign(header.begin(), header.begin() + (size_t)(signature + next));

    FileWriter file;
    if (!file.Ready())
    {
        printFunction("ERROR: out of memory for unpacking\n");
        return RAR_UNPACK_WRITE_FAILED;
    }

    // Each file as its header comes by. What's left out of their names is the
    // top folder they've all been under so far; it's put back if one isn't.
    FolderSink sink(&file, in, 0);
    SharedTop top;
    top.len = 0;
    bool shared = true;
    static char name[1024]; // one install at a time
    unsigned entries = 0;
    unsigned long long at = head.size();
    RarUnpackResult result = RAR_UNPACK_OK;
    while (result == RAR_UNPACK_OK && at < in->Size())
    {
        have = in->Read(at, &header[0], HEADER_FIRST);
        int parsed = RarParseHeader(format, &header[0], have, &entry, &next);
        if (parsed == RAR_HEADER_NEED_MORE && have == HEADER_FIRST)
        {
            have = in->Read(at, &header[0], HEADER_MOST);
            parsed = RarParseHeader(format, &header[0], have, &entry, &next);
        }
        if (parsed == RAR_HEADER_END)
            break;
        if (parsed != RAR_HEADER_OK)
        {
            printFunction("ERROR: the RAR's header at %I64u can't be read (%d, %lu bytes)\n", at, parsed, have);
            result = (have == 0) ? RAR_UNPACK_READ_FAILED : RAR_UNPACK_BAD_DATA;
            break;
        }
        if (next > in->Size() - at)
        {
            printFunction("ERROR: the RAR ends before what its header at %I64u says\n", at);
            result = RAR_UNPACK_BAD_DATA;
            break;
        }
        if (entry.solid)
        {
            printFunction("ERROR: %s carries on from the file before it, but the RAR isn't marked solid\n", entry.name);
            result = RAR_UNPACK_UNSUPPORTED;
            break;
        }

        in->Behind(at);
        OneFileInput one(in, &head[0], (unsigned long)head.size(), at, next);
        InputStream stream;
        dmc_unrar_archive archive;
        if (!OpenArchive(&archive, &stream, &one, printFunction))
        {
            result = RAR_UNPACK_BAD_DATA;
            break;
        }
        if (entry.name[0] == '\0')
        {
            // A comment or a recovery record: opening it has checked its
            // header, which says where the next one is.
            --entries;
        }
        else if (dmc_unrar_get_file_count(&archive) != 1 ||
                 dmc_unrar_get_filename(&archive, 0, name, sizeof(name)) == 0)
        {
            printFunction("ERROR: file %u in the RAR has no readable name\n", entries);
            result = RAR_UNPACK_BAD_DATA;
        }
        else
        {
            const bool isDir = dmc_unrar_file_is_directory(&archive, 0) ? true : false;
            if (shared && !UnderTop(&top, name, isDir))
            {
                shared = false;
                if (top.len > 0 && !PutBackTop(destDir, top.name))
                {
                    printFunction("ERROR: couldn't move what's unpacked back under %s\n", top.name);
                    result = RAR_UNPACK_WRITE_FAILED;
                }
            }
            if (result == RAR_UNPACK_OK)
                result = UnpackInto(&archive, 0, name, destDir, shared ? top.len + 1 : 0, &sink, printFunction);
        }
        dmc_unrar_archive_close(&archive);
        ++entries;
        at += next;
    }

    printFunction("[rar] %u entries, %I64u bytes unpacked%s%s\n", entries, sink.done, shared && top.len ? ", from under " : "",
                  shared && top.len ? top.name : "");
    return result;
}

// ---------------------------------------------------------------------------
// DLC out of a solid RAR: several files, in one go
// ---------------------------------------------------------------------------

void RarPiecePath(const RarPieces &pieces, int piece, char *out, size_t outSize)
{
    _snprintf(out, outSize, "%s-%02d", pieces.path, piece);
    out[outSize - 1] = '\0';
}

// The RAR as dmc_unrar sees it, by its own offsets: the headers from their
// copies, the rest from the pieces as they land. Nothing else of it is there,
// or asked for.
class PiecesInput : public RarUnpackInput
{
public:
    PiecesInput(const RarPieces *pieces_)
        : pieces(pieces_), chunk((unsigned char *)malloc(CHUNK)), chunkAt(0), chunkLen(0), file(NULL), open(-1), have(0),
          filePos(0)
    {
    }

    ~PiecesInput()
    {
        if (file != NULL)
            fclose(file);
        free(chunk);
    }

    bool Ready() const { return chunk != NULL; }

    unsigned long long Size() { return pieces->to; }

    unsigned long Read(unsigned long long offset, void *buffer, unsigned long len)
    {
        unsigned char *out = (unsigned char *)buffer;
        unsigned long done = 0;
        while (done < len && offset < pieces->to)
        {
            const unsigned char *from;
            unsigned long long here;
            const RarHeaderCopy *header = HeaderAt(offset);
            if (header != NULL)
            {
                from = &header->bytes[(size_t)(offset - header->offset)];
                here = header->offset + header->bytes.size() - offset;
            }
            else
            {
                if ((offset < chunkAt || offset >= chunkAt + chunkLen) && !Fill(offset))
                    break;
                from = chunk + (offset - chunkAt);
                here = chunkAt + chunkLen - offset;
            }
            const unsigned long take = here < len - done ? (unsigned long)here : len - done;
            memcpy(out + done, from, take);
            offset += take;
            done += take;
        }
        return done;
    }

private:
    enum { CHUNK = 4 * 1024 * 1024 };

    const RarHeaderCopy *HeaderAt(unsigned long long offset) const
    {
        for (size_t i = 0; i < pieces->headers->size(); ++i)
        {
            const RarHeaderCopy &h = (*pieces->headers)[i];
            if (offset >= h.offset && offset < h.offset + h.bytes.size())
                return &h;
        }
        return NULL;
    }

    // The chunk from `want` on, or as much as is there of the piece it's in,
    // waiting for some of it. False if nothing is coming.
    bool Fill(unsigned long long want)
    {
        if (want < pieces->from)
            return false;
        const int piece = (int)((want - pieces->from) / pieces->pieceSize);
        const unsigned long long at = (want - pieces->from) % pieces->pieceSize;
        char path[600];
        RarPiecePath(*pieces, piece, path, sizeof(path));

        if (piece != open)
        {
            if (file != NULL)
                fclose(file);
            file = NULL;
            open = piece;
            have = 0;
        }
        while (have <= at)
        {
            // Read before the size: a download that has just finished has
            // every byte on the drive by the time it says so.
            const long state = InterlockedCompareExchange((volatile long *)&pieces->state, 0, 0);
            unsigned long long size = 0;
            if (PolledSize(path, &size) && size > have)
            {
                have = size;
                filePos = (unsigned long long)-1; // reseek: clears the end-of-file the last read hit
                continue;
            }
            if (state != RAR_FEED_DOWNLOADING)
                return false;
            Sleep(100);
        }
        if (file == NULL)
        {
            file = fopen(path, "rb");
            if (file == NULL)
                return false;
            setvbuf(file, NULL, _IONBF, 0); // a chunk at once
            filePos = 0;
        }

        const size_t take = have - at < CHUNK ? (size_t)(have - at) : CHUNK;
        DriveTurn turn;
        chunkLen = 0;
        if (at != filePos && _fseeki64(file, (__int64)at, SEEK_SET) != 0)
            return false;
        chunkAt = want;
        chunkLen = fread(chunk, 1, take, file);
        filePos = at + chunkLen;
        return chunkLen > 0;
    }

    const RarPieces *pieces;
    unsigned char *chunk;
    unsigned long long chunkAt; // where in the RAR it's from
    size_t chunkLen;
    FILE *file;
    int open;                   // the piece it's of
    unsigned long long have;    // how much of that piece is known to be on the drive
    unsigned long long filePos; // where `file` is, so it's only moved when it has to be
};

struct BlockSink
{
    FileWriter *file;
    bool keep; // one of the files wanted, not one in between
    unsigned long long done, total;
    RarUnpackProgressFn progressFn;
    bool writeFailed, cancelled;
};

static bool WriteBlockChunk(void *opaque, void **buffer, dmc_unrar_size_t *bufferSize,
                            dmc_unrar_size_t uncompressedSize, dmc_unrar_return *err)
{
    BlockSink *s = (BlockSink *)opaque;
    if (s->keep && uncompressedSize > 0)
    {
        if (!s->file->Write((unsigned long)uncompressedSize)) // *buffer is its Buffer()
        {
            s->writeFailed = true;
            *err = DMC_UNRAR_WRITE_FAIL;
            return false;
        }
        *buffer = s->file->Buffer();
    }
    s->done += uncompressedSize;
    if (s->progressFn != NULL && !s->progressFn(s->done, s->total))
    {
        s->cancelled = true;
        *err = DMC_UNRAR_USER_CANCEL;
        return false;
    }
    return true;
}

// files' places in the archive, and every one that has to be decoded to get to
// them: order[i] is the number of the wanted file at i, -1 for one in between,
// -2 for one that isn't needed.
static RarUnpackResult PlanBlock(dmc_unrar_archive *archive, const RarBlockFile *files, int count,
                                 std::vector<int> *order, unsigned long long *total,
                                 void printFunction(const char *_format, ...))
{
    order->assign((size_t)dmc_unrar_get_file_count(archive), -2);
    for (int n = 0; n < count; ++n)
    {
        dmc_unrar_size_t index = 0;
        if (!FindFile(archive, files[n].name, &index))
        {
            printFunction("ERROR: %s isn't in the RAR's headers (%u files there)\n", files[n].name, (unsigned)order->size());
            return RAR_UNPACK_NOT_FOUND;
        }
        const dmc_unrar_file_block *block = dmc_unrar_get_file(archive, index);
        for (dmc_unrar_size_t i = block->solid_start != NULL ? block->solid_start->index : index; i < index; ++i)
            if ((*order)[(size_t)i] == -2)
                (*order)[(size_t)i] = -1;
        (*order)[(size_t)index] = n;
    }

    *total = 0;
    for (size_t i = 0; i < order->size(); ++i)
    {
        if ((*order)[i] == -2)
            continue;
        const dmc_unrar_return r = dmc_unrar_file_is_supported(archive, i);
        if (r != DMC_UNRAR_OK)
        {
            printFunction("ERROR: can't unpack the RAR's file %u: %s\n", (unsigned)i, dmc_unrar_strerror(r));
            return RAR_UNPACK_UNSUPPORTED;
        }
        *total += dmc_unrar_get_file_stat(archive, i)->uncompressed_size;
    }
    return RAR_UNPACK_OK;
}

RarUnpackResult RarUnpackBlock(const RarPieces *pieces, const RarBlockFile *files, int count,
                               RarUnpackProgressFn progressFn, RarFileDoneFn doneFn,
                               void printFunction(const char *_format, ...))
{
    PiecesInput in(pieces);
    FileWriter file;
    if (!in.Ready() || !file.Ready())
    {
        printFunction("ERROR: out of memory for unpacking\n");
        return RAR_UNPACK_WRITE_FAILED;
    }

    InputStream stream;
    dmc_unrar_archive archive;
    if (!OpenArchive(&archive, &stream, &in, printFunction))
        return RAR_UNPACK_BAD_DATA;

    BlockSink sink;
    sink.file = &file;
    sink.done = sink.total = 0;
    sink.progressFn = progressFn;
    sink.writeFailed = sink.cancelled = false;

    std::vector<int> order;
    RarUnpackResult result = PlanBlock(&archive, files, count, &order, &sink.total, printFunction);

    // Each one in turn, the ones in between too: dmc_unrar carries on from the
    // file before, and only from that one - anything else starts the whole
    // stretch over.
    for (size_t i = 0; i < order.size() && result == RAR_UNPACK_OK; ++i)
    {
        if (order[i] == -2)
            continue;
        const unsigned long long size = dmc_unrar_get_file_stat(&archive, i)->uncompressed_size;
        const RarBlockFile *wanted = order[i] >= 0 ? &files[order[i]] : NULL;
        sink.keep = wanted != NULL;
        if (wanted != NULL && !file.Open(wanted->outPath, size))
        {
            printFunction("ERROR: couldn't create %s\n", wanted->outPath);
            result = RAR_UNPACK_WRITE_FAILED;
            break;
        }

        const unsigned long long before = sink.done;
        dmc_unrar_size_t produced = 0;
        const dmc_unrar_return r = dmc_unrar_extract_file_with_callback(&archive, i, file.Buffer(), FileWriter::CHUNK,
                                                                        &produced, true, &sink, WriteBlockChunk);
        const bool closed = wanted == NULL || file.Close();

        if (sink.cancelled)
            result = RAR_UNPACK_CANCELLED;
        else if (sink.writeFailed || !closed)
            result = RAR_UNPACK_WRITE_FAILED;
        else if (r != DMC_UNRAR_OK || sink.done - before != size)
            result = RAR_UNPACK_BAD_DATA;

        if (result != RAR_UNPACK_OK && result != RAR_UNPACK_CANCELLED)
            printFunction("ERROR: unpacking the RAR's file %u stopped at %I64u of %I64u bytes: %s\n", (unsigned)i,
                          sink.done - before, size,
                          result == RAR_UNPACK_WRITE_FAILED ? "couldn't write the file" : dmc_unrar_strerror(r));
        if (wanted == NULL)
            continue;
        if (result != RAR_UNPACK_OK)
            remove(wanted->outPath);
        else if (!doneFn(order[i]))
            result = RAR_UNPACK_WRITE_FAILED;
    }
    dmc_unrar_archive_close(&archive);
    return result;
}

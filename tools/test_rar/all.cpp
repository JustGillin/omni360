// Unpacks a folder game's RAR into a folder with RarUnpackAll, as an install
// does, and says how it went and whether it was read as a download can be:
// from start to end, never going back past the header it was at.
//
//   all file.rar folder [how much of it there is, in bytes]
//
// Or unpacks one file of it with RarUnpackMember, as DLC is: what's before the
// file in one piece, and the rest in a file of its own.
//
//   all file.rar out.bin member name-in-the-rar bytes-before-it rest.bin
//
// Or several files of a solid one with RarUnpackBlock, as a solid pack's DLC
// is - see Block below.
//
//   all file.rar folder block piece-size - stop-at bytes-there-before name...
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <string>
#include <vector>

#include "../../src/RarHeaders.h"
#include "../../src/RarUnpack.h"
#include "../../src/Strings.h"

// GodConvert.cpp is here for its DriveTurn; these are for the rest of it.
const char *Tr(StringId) { return ""; }
extern "C" void dprintf(const char *, ...) {}

static void Print(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
}

class FileInput : public RarUnpackAllInput
{
public:
    FILE *f;
    unsigned long long size, here, furthest, furthestBack, behind;
    bool twice;

    unsigned long long Size() { return size; }

    unsigned long Read(unsigned long long offset, void *buffer, unsigned long len)
    {
        if (offset >= size || offset >= here)
            return 0;
        if (offset < behind)
            printf("READ BEHIND: %I64u, after saying %I64u was done with\n", offset, behind);
        if (len > here - offset)
            len = (unsigned long)(here - offset);
        if (offset < furthest && furthest - offset > furthestBack)
            furthestBack = furthest - offset;
        if (offset + len > furthest)
            furthest = offset + len;
        _fseeki64(f, offset, SEEK_SET);
        return (unsigned long)fread(buffer, 1, len, f);
    }

    void ReadTwice() { twice = true; }
    void Behind(unsigned long long offset) { behind = offset; }
};

static const char *const RESULTS[] = {"OK", "CANCELLED", "NOT_FOUND", "UNSUPPORTED", "BAD_DATA", "READ_FAILED", "WRITE_FAILED"};

// The files out of a solid RAR, as its DLC is unpacked: its headers as the
// console's walk reads them, and the stretch they're in put down a piece at a
// time while it's being unpacked. The data stops after stop-at bytes of the
// stretch, unless that's 0. bytes-there-before of it are there already, as when
// a download is picked up again.
struct BlockFeed
{
    RarPieces pieces;
    FILE *rar;
    unsigned long long before, cut;
};

static bool PutDown(BlockFeed *f, unsigned long long at, unsigned long long end)
{
    std::vector<char> buffer(300000);
    while (at < end)
    {
        const int piece = (int)((at - f->pieces.from) / f->pieces.pieceSize);
        unsigned long long take = f->pieces.from + (piece + 1) * f->pieces.pieceSize - at;
        if (take > end - at)
            take = end - at;
        if (take > buffer.size())
            take = buffer.size();
        char path[600];
        RarPiecePath(f->pieces, piece, path, sizeof(path));
        _fseeki64(f->rar, at, SEEK_SET);
        if (fread(&buffer[0], 1, (size_t)take, f->rar) != take)
            return false;
        FILE *out = fopen(path, "ab");
        if (out == NULL)
            return false;
        fwrite(&buffer[0], 1, (size_t)take, out);
        fclose(out);
        at += take;
    }
    return true;
}

static DWORD WINAPI FeedEntry(LPVOID with)
{
    BlockFeed *f = (BlockFeed *)with;
    const unsigned long long end = f->cut != 0 ? f->pieces.from + f->cut : f->pieces.to;
    const bool ok = PutDown(f, f->pieces.from + f->before, end);
    InterlockedExchange(&f->pieces.state, ok && f->cut == 0 ? RAR_FEED_COMPLETE : RAR_FEED_STOPPED);
    return 0;
}

static std::vector<int> g_filesDone;
static bool FileDone(int n)
{
    g_filesDone.push_back(n);
    return true;
}

static int Block(int argc, char **argv)
{
    BlockFeed feed;
    feed.rar = fopen(argv[1], "rb");
    _fseeki64(feed.rar, 0, SEEK_END);
    const unsigned long long size = _ftelli64(feed.rar);
    feed.pieces.pieceSize = _strtoui64(argv[4], NULL, 10);
    feed.pieces.from = 0;
    feed.pieces.to = 0;
    feed.cut = _strtoui64(argv[6], NULL, 10);
    feed.before = _strtoui64(argv[7], NULL, 10);
    std::vector<std::string> names, outs;
    for (int i = 8; i < argc; ++i)
        names.push_back(argv[i]);

    std::vector<RarHeaderCopy> headers;
    unsigned long long at = 0, solidStart = 0;
    RarFormat format = RAR_FORMAT_UNKNOWN;
    while (at < size)
    {
        unsigned char chunk[1023];
        _fseeki64(feed.rar, at, SEEK_SET);
        const unsigned long got = (unsigned long)fread(chunk, 1, sizeof(chunk), feed.rar);
        unsigned long start = 0;
        if (at == 0)
            format = RarDetectFormat(chunk, got, &start);
        RarEntry entry;
        unsigned long long next = 0;
        if (RarParseHeader(format, chunk + start, got - start, &entry, &next) != RAR_HEADER_OK)
            break;
        RarHeaderCopy copy;
        copy.offset = at;
        copy.bytes.assign(chunk, chunk + start + (size_t)entry.dataOffset);
        headers.push_back(copy);
        if (entry.isFile && !entry.solid)
            solidStart = at + start;
        for (size_t i = 0; i < names.size(); ++i)
            if (names[i] == entry.name)
            {
                if (feed.pieces.from == 0)
                    feed.pieces.from = solidStart;
                feed.pieces.to = at + start + entry.dataOffset + entry.packSize;
            }
        at += start + next;
    }

    std::vector<RarBlockFile> files(names.size());
    for (size_t i = 0; i < names.size(); ++i)
    {
        char out[600];
        _snprintf(out, sizeof(out), "%s\\%u.bin", argv[2], (unsigned)i);
        outs.push_back(out);
    }
    for (size_t i = 0; i < names.size(); ++i)
    {
        files[i].name = names[i].c_str();
        files[i].outPath = outs[i].c_str();
    }
    const std::string path = std::string(argv[2]) + "\\piece";
    feed.pieces.path = path.c_str();
    feed.pieces.headers = &headers;
    feed.pieces.state = RAR_FEED_DOWNLOADING;
    if (feed.before > feed.pieces.to - feed.pieces.from)
        feed.before = feed.pieces.to - feed.pieces.from;
    PutDown(&feed, feed.pieces.from, feed.pieces.from + feed.before);

    HANDLE thread = CreateThread(NULL, 0, FeedEntry, &feed, 0, NULL);
    const RarUnpackResult r = RarUnpackBlock(&feed.pieces, &files[0], (int)files.size(), NULL, FileDone, Print);
    WaitForSingleObject(thread, INFINITE);
    printf("result %s from %I64u to %I64u done", RESULTS[r], feed.pieces.from, feed.pieces.to);
    for (size_t i = 0; i < g_filesDone.size(); ++i)
        printf(" %d", g_filesDone[i]);
    printf("\n");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 8 && strcmp(argv[3], "block") == 0)
        return Block(argc, argv);
    if (argc > 6 && strcmp(argv[3], "member") == 0)
    {
        unsigned char head[4096];
        const unsigned long headLen = strtoul(argv[5], NULL, 10);
        FILE *f = fopen(argv[1], "rb");
        const bool got = headLen <= sizeof(head) && fread(head, 1, headLen, f) == headLen;
        fclose(f);
        printf("result %s\n", got ? RESULTS[RarUnpackMember(head, headLen, argv[6], argv[4], argv[2], NULL, Print, NULL)] : "?");
        return 0;
    }

    FileInput in;
    in.f = fopen(argv[1], "rb");
    _fseeki64(in.f, 0, SEEK_END);
    in.size = _ftelli64(in.f);
    in.here = argc > 3 ? _strtoui64(argv[3], NULL, 10) : in.size;
    in.furthest = in.furthestBack = in.behind = 0;
    in.twice = false;
    const RarUnpackResult r = RarUnpackAll(&in, argv[2], Print);
    printf("result %s%s back %I64u\n", RESULTS[r], in.twice ? " twice" : "", in.furthestBack);
    fclose(in.f);
    return 0;
}

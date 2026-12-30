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
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

int main(int argc, char **argv)
{
    static const char *const RESULTS[] = {"OK", "CANCELLED", "NOT_FOUND", "UNSUPPORTED", "BAD_DATA", "READ_FAILED", "WRITE_FAILED"};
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

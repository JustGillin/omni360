// PC test for GodStreamWriter (GodConvert.cpp): makes a disc image's package
// both ways - GodConvert, with the whole image to read, and GodStreamWriter,
// fed it from the start in pieces of random sizes - and compares every byte of
// every file. Then it reads the package back as its disc (GodPackageSource) and
// compares that with the image. With no image named it makes up small discs of
// its own, laid out to be awkward.
//
//   build_and_run.bat <a folder to work in> [image.iso ...]
//
// Room for two packages of the largest image is needed in the folder.

#include "../../src/GodConvert.h"
#include "../../src/Strings.h"

#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

// What GodConvert.cpp has from the rest of the app.
const char *Tr(StringId) { return "?"; }
extern "C" void __cdecl dprintf(const char *, ...) {}

static int g_failures = 0;
static void Fail(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    printf("    FAIL: ");
    vprintf(format, args);
    printf("\n");
    va_end(args);
    g_failures++;
}

static unsigned long g_seed = 360;
static unsigned long Random() // rand() stops at 32767
{
    g_seed = g_seed * 1664525UL + 1013904223UL;
    return g_seed >> 8;
}

// ---------------------------------------------------------------------------
// Images: a file, or one made up as it's read
// ---------------------------------------------------------------------------

class FileImage : public GodSource
{
public:
    explicit FileImage(const char *path) : size(0)
    {
        file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
        LARGE_INTEGER n;
        if (file != INVALID_HANDLE_VALUE && GetFileSizeEx(file, &n))
            size = n.QuadPart;
    }
    ~FileImage() { CloseHandle(file); }
    bool ReadAt(unsigned long long offset, void *buffer, unsigned long len)
    {
        LARGE_INTEGER to;
        to.QuadPart = offset;
        DWORD got = 0;
        return offset + len <= size && SetFilePointerEx(file, to, NULL, FILE_BEGIN) &&
               ReadFile(file, buffer, len, &got, NULL) && got == len;
    }
    unsigned long long Size() { return size; }

private:
    HANDLE file;
    unsigned long long size;
};

// A disc of noise with a real file system in it. Only the sectors that mean
// something are kept; the rest are worked out from where they are.
class MadeUpDisc : public GodSource
{
public:
    MadeUpDisc(unsigned long long root_, unsigned long long partition_) : root(root_), partition(partition_)
    {
        unsigned char v[2048];
        memset(v, 0, sizeof(v));
        memcpy(v, "MICROSOFT*XBOX*MEDIA", 20);
        Put(0x20, v);
    }

    void Volume(unsigned long sector, unsigned long size)
    {
        LE(At(0x20) + 20, sector);
        LE(At(0x20) + 24, size);
    }

    // A directory of one sector.
    struct Entry { const char *name; unsigned long sector, size; bool directory; };
    void Directory(unsigned long sector, const Entry *entries, int count)
    {
        unsigned char d[2048];
        memset(d, 0xFF, sizeof(d));
        unsigned long pos = 0;
        for (int i = 0; i < count; ++i)
        {
            const unsigned long n = (unsigned long)strlen(entries[i].name);
            memset(d + pos, 0, 4);
            LE(d + pos + 4, entries[i].sector);
            LE(d + pos + 8, entries[i].size);
            d[pos + 12] = entries[i].directory ? 0x10 : 0x80;
            d[pos + 13] = (unsigned char)n;
            memcpy(d + pos + 14, entries[i].name, n);
            pos = (pos + 14 + n + 3) & ~3UL;
        }
        Put(sector, d);
    }

    void Xex(unsigned long sector, unsigned long titleId, unsigned long mediaId)
    {
        unsigned char x[2048];
        memset(x, 0, sizeof(x));
        memcpy(x, "XEX2", 4);
        BE(x + 16, 0x200);
        BE(x + 20, 1);
        BE(x + 24, 0x00040006UL);
        BE(x + 28, 0x100);
        BE(x + 0x100, mediaId);
        BE(x + 0x10C, titleId);
        x[0x112] = x[0x113] = 1;
        BE(x + 0x378, 0x00FFFFFFUL);
        Put(sector, x);
    }

    bool ReadAt(unsigned long long offset, void *buffer, unsigned long len)
    {
        if (offset + len > Size())
            return false;
        unsigned char *out = (unsigned char *)buffer;
        unsigned char s[2048];
        while (len > 0)
        {
            const unsigned long within = (unsigned long)(offset % 2048);
            const unsigned long take = 2048 - within < len ? 2048 - within : len;
            Sector(offset / 2048, s);
            memcpy(out, s + within, take);
            out += take;
            offset += take;
            len -= take;
        }
        return true;
    }
    unsigned long long Size() { return root + partition; }

private:
    void Put(unsigned long sector, const unsigned char *data)
    {
        sectors.push_back(sector);
        kept.push_back(std::string((const char *)data, 2048));
    }
    unsigned char *At(unsigned long sector)
    {
        for (size_t i = 0; i < sectors.size(); ++i)
            if (sectors[i] == sector)
                return (unsigned char *)&kept[i][0];
        return NULL;
    }
    void Sector(unsigned long long n, unsigned char *out)
    {
        if (n * 2048 >= root)
        {
            const unsigned char *have = At((unsigned long)(n - root / 2048));
            if (have != NULL)
            {
                memcpy(out, have, 2048);
                return;
            }
        }
        unsigned long x = (unsigned long)n * 2654435761UL + 1;
        for (int i = 0; i < 512; ++i)
        {
            x = x * 1664525UL + 1013904223UL;
            ((unsigned long *)out)[i] = x;
        }
    }
    static void LE(unsigned char *p, unsigned long v) { memcpy(p, &v, 4); }
    static void BE(unsigned char *p, unsigned long v)
    {
        p[0] = (unsigned char)(v >> 24);
        p[1] = (unsigned char)(v >> 16);
        p[2] = (unsigned char)(v >> 8);
        p[3] = (unsigned char)v;
    }

    unsigned long long root, partition;
    std::vector<unsigned long> sectors;
    std::vector<std::string> kept;
};

// ---------------------------------------------------------------------------
// Comparing
// ---------------------------------------------------------------------------

static void Files(const std::string &dir, const std::string &under, std::vector<std::string> *out)
{
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + under + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        const std::string name = under + "\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            Files(dir, name, out);
        else
            out->push_back(name);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static bool SameFile(const std::string &a, const std::string &b)
{
    static char x[1024 * 1024], y[1024 * 1024];
    FILE *f = fopen(a.c_str(), "rb"), *g = fopen(b.c_str(), "rb");
    bool same = f != NULL && g != NULL;
    while (same)
    {
        const size_t n = fread(x, 1, sizeof(x), f), m = fread(y, 1, sizeof(y), g);
        same = n == m && memcmp(x, y, n) == 0;
        if (n == 0)
            break;
    }
    if (f != NULL) fclose(f);
    if (g != NULL) fclose(g);
    return same;
}

static void Remove(const std::string &dir) // only ever the folders made below
{
    std::vector<std::string> files;
    Files(dir, "", &files);
    for (size_t i = 0; i < files.size(); ++i)
        DeleteFileA((dir + files[i]).c_str());
    // Four deep at most: root, title, type, data.
    for (int pass = 0; pass < 5; ++pass)
    {
        std::vector<std::string> dirs(1, dir);
        for (size_t i = 0; i < dirs.size(); ++i)
        {
            WIN32_FIND_DATAA fd;
            HANDLE h = FindFirstFileA((dirs[i] + "\\*").c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE)
                continue;
            do
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != '.')
                    dirs.push_back(dirs[i] + "\\" + fd.cFileName);
            while (FindNextFileA(h, &fd));
            FindClose(h);
        }
        for (size_t i = dirs.size(); i > 0; --i)
            RemoveDirectoryA(dirs[i - 1].c_str());
    }
}

struct Asked
{
    int times;
    bool answer;
    GodImageInfo info;
};
static bool WantIt(const GodImageInfo &info, void *context)
{
    Asked *a = (Asked *)context;
    a->times++;
    a->info = info;
    return a->answer;
}

// The image in pieces of 1 byte to most of a megabyte.
static void FeedAll(GodStreamWriter *w, GodSource *image, unsigned long long upTo)
{
    static unsigned char buffer[1000000];
    unsigned long long at = 0;
    while (at < upTo)
    {
        unsigned long n = Random() % 8 == 0 ? 1 + Random() % 5000 : 1 + Random() % sizeof(buffer);
        if (n > upTo - at)
            n = (unsigned long)(upTo - at);
        if (!image->ReadAt(at, buffer, n))
        {
            Fail("couldn't read the image at %I64u", at);
            return;
        }
        w->Feed(buffer, n);
        at += n;
    }
}

// The package, read as the disc it was made from: the same bytes as the image's
// game partition, from its start to the end of what was kept, in reads that
// cross hash blocks and Data files; and the same content folder.
static void ReadBackAs(const char *packagePath, GodSource *image, const GodImageInfo &info)
{
    static unsigned char x[1000000], y[1000000];
    GodPackageSource package;
    if (!package.Open(packagePath))
    {
        Fail("couldn't open the package as a disc");
        return;
    }
    if (package.Size() != (unsigned long long)info.blockCount * 0x1000)
        Fail("read back it's %I64u bytes, not %I64u", package.Size(), (unsigned long long)info.blockCount * 0x1000);
    // Past the image's own end a block is padded with zeros: compared up to there.
    unsigned long long end = image->Size() - info.rootOffset;
    if (end > package.Size())
        end = package.Size();
    for (unsigned long long at = 0; at < end;)
    {
        unsigned long n = 1 + Random() % sizeof(x);
        if (n > end - at)
            n = (unsigned long)(end - at);
        if (!package.ReadAt(at, x, n) || !image->ReadAt(info.rootOffset + at, y, n) || memcmp(x, y, n) != 0)
        {
            Fail("read back, it differs in the %lu bytes at %I64u", n, at);
            return;
        }
        at += n;
    }
    for (int i = 0; i < 200; ++i) // and out of order
    {
        const unsigned long long at = ((unsigned long long)Random() * 4096 + Random() % 4096) % end;
        unsigned long n = 1 + Random() % 5000;
        if (n > end - at)
            n = (unsigned long)(end - at);
        if (!package.ReadAt(at, x, n) || !image->ReadAt(info.rootOffset + at, y, n) || memcmp(x, y, n) != 0)
        {
            Fail("read back out of order, it differs at %I64u", at);
            return;
        }
    }
    if (package.ReadAt(package.Size() - 1, x, 2))
        Fail("read past the end");

    static GodDiscFile a[64], b[64];
    const int m = GodListFolder(image, info.rootOffset, "content", a, 64);
    const int n = GodListFolder(&package, 0, "CONTENT", b, 64);
    bool same = m == n && m >= 0;
    unsigned long long bytes = 0;
    for (int i = 0; i < n && same; ++i)
    {
        same = strcmp(a[i].path, b[i].path) == 0 && a[i].offset == info.rootOffset + b[i].offset && a[i].size == b[i].size;
        bytes += b[i].size;
    }
    if (!same || (n < 64 && bytes != info.contentBytes))
        Fail("the content folder: %d files, and %d read back", m, n);
    printf("    read back the same, %d files in its content folder\n", n);
    if (GodListFolder(&package, 0, "no such folder", b, 64) != 0)
        Fail("found files in a folder that isn't there");
    MadeUpDisc elsewhere(0x1000, 0x100000); // a file system, but not where one of these has it
    if (GodListFolder(&elsewhere, 0, "content", b, 64) != -1)
        Fail("took a disc laid out another way for one of these");
}

static void Compare(const std::string &work, const char *name, GodSource *image)
{
    printf("%s\n", name);
    const std::string a = work + "\\whole", b = work + "\\stream", staging = work + "\\staging";
    CreateDirectoryA(a.c_str(), NULL);
    CreateDirectoryA(b.c_str(), NULL);
    const unsigned char icon[] = "an icon";

    GodImageInfo info, streamed;
    GodResult r = GodInspect(image, &info);
    if (r != GOD_OK)
    {
        Fail("GodInspect: %d", (int)r);
        return;
    }
    char pathA[600] = "", pathB[600] = "";
    r = GodConvert(image, info, a.c_str(), "A Game", icon, sizeof(icon), NULL, NULL, pathA, sizeof(pathA));
    if (r != GOD_OK)
        Fail("GodConvert: %d", (int)r);

    Asked asked = { 0, true };
    {
        GodStreamWriter w(staging.c_str(), image->Size(), WantIt, &asked);
        if (!w.Start())
            Fail("Start");
        FeedAll(&w, image, image->Size());
        r = w.Complete(&streamed);
        if (r != GOD_OK)
            Fail("Complete: %d", (int)r);
        r = w.Install(b.c_str(), "A Game", icon, sizeof(icon), pathB, sizeof(pathB));
        if (r != GOD_OK)
            Fail("Install: %d", (int)r);
    }
    if (asked.times != 1)
        Fail("asked %d times", asked.times);
    if (streamed.blockCount != info.blockCount || streamed.outputSize != info.outputSize ||
        streamed.fileBytes != info.fileBytes || streamed.contentBytes != info.contentBytes ||
        streamed.contentTitleId != info.contentTitleId || streamed.title.titleId != info.title.titleId ||
        streamed.title.mediaId != info.title.mediaId || streamed.title.regions != info.title.regions)
        Fail("the disc's details differ");

    std::vector<std::string> filesA, filesB;
    Files(a, "", &filesA);
    Files(b, "", &filesB);
    if (filesA != filesB || filesA.size() != info.partCount + 1)
        Fail("%u files, and %u", (unsigned)filesA.size(), (unsigned)filesB.size());
    else
        for (size_t i = 0; i < filesA.size(); ++i)
            if (!SameFile(a + filesA[i], b + filesB[i]))
                Fail("%s differs", filesA[i].c_str());
    if (GetFileAttributesA(staging.c_str()) != INVALID_FILE_ATTRIBUTES)
        Fail("the staging folder is still there");
    printf("    %s, %lu blocks in %lu files, %.1f MB\n", info.imageType, info.blockCount, info.partCount,
           info.outputSize / 1048576.0);
    ReadBackAs(pathA, image, info);
    Remove(a);
    Remove(b);
}

// Stopped part way, not wanted, or not a disc: nothing is left behind.
static void Stops(const std::string &work, GodSource *image)
{
    const std::string staging = work + "\\staging", b = work + "\\stream";
    GodImageInfo info;
    printf("stopping early\n");
    {
        GodStreamWriter w(staging.c_str(), image->Size());
        w.Start();
        FeedAll(&w, image, image->Size() / 2);
    }
    if (GetFileAttributesA(staging.c_str()) != INVALID_FILE_ATTRIBUTES)
        Fail("left something after stopping");

    printf("not wanted\n");
    Asked asked = { 0, false };
    {
        GodStreamWriter w(staging.c_str(), image->Size(), WantIt, &asked);
        w.Start();
        FeedAll(&w, image, image->Size());
        const GodResult r = w.Complete(&info);
        if (r != GOD_CANCELLED || asked.times != 1)
            Fail("Complete said %d, asked %d times", (int)r, asked.times);
        if (GetFileAttributesA(staging.c_str()) != INVALID_FILE_ATTRIBUTES)
            Fail("left something of a disc that wasn't wanted");
        if (w.Install(b.c_str(), "x", NULL, 0, NULL, 0) == GOD_OK)
            Fail("installed a disc that wasn't wanted");
    }

    printf("an image cut short\n");
    {
        GodStreamWriter w(staging.c_str(), image->Size());
        w.Start();
        FeedAll(&w, image, image->Size() / 2);
        if (w.Complete(&info) != GOD_READ_FAILED)
            Fail("Complete took half an image");
    }

    printf("not a disc\n");
    MadeUpDisc noise(0x100000, 0x30000000);
    {
        GodStreamWriter w(staging.c_str(), noise.Size());
        w.Start();
        FeedAll(&w, &noise, noise.Size());
        if (w.Complete(&info) != GOD_NOT_A_DISC_IMAGE)
            Fail("Complete took noise for a disc");
    }
    if (GetFileAttributesA(staging.c_str()) != INVALID_FILE_ATTRIBUTES)
        Fail("left something behind");
}

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        printf("test_god <a folder to work in> [image.iso ...]\n");
        return 1;
    }
    const std::string work = argv[1];
    CreateDirectoryA(work.c_str(), NULL);
    if (argc > 2)
    {
        for (int i = 2; i < argc; ++i)
        {
            FileImage image(argv[i]);
            Compare(work, argv[i], &image);
        }
    }
    else
    {
        const unsigned long GROUP = 0xCC * 2, PART = 0xCC * 0xCB * 2; // in sectors
        // Where the last file ends, in sectors: inside a block, on a group's
        // end and either side, on a Data file's end and either side.
        const unsigned long ends[] = { 5001, GROUP * 9, GROUP * 9 + 1, GROUP * 9 - 1, PART, PART + 1, PART - 2,
                                       PART + GROUP * 8, PART * 2 + 77 };
        const unsigned long long roots[] = { 0, 0x2080000ULL, 0xFD90000ULL, 0x18300000ULL };
        for (int i = 0; i < (int)(sizeof(ends) / sizeof(ends[0])); ++i)
        {
            for (int late = 0; late < 2; ++late)
            {
                const unsigned long end = ends[i];
                // Up to 100 MB of padding after the last file, and an image
                // that needn't end on a block.
                const unsigned long pad = (i % 3) * 25000 + i;
                MadeUpDisc disc(roots[(i + late) % 4], (unsigned long long)(end + pad) * 2048);
                // The tables near the start, or a chain of them right
                // through the disc with default.xex the last thing on it -
                // when the size is only known after writing past it.
                const unsigned long rootDir = late ? end / 3 : 0x108, sub = late ? end / 2 : 0x10A;
                const unsigned long xex = late ? end - 1 : 0x200;
                const unsigned long last = late ? end - 2 : end - 100;
                const MadeUpDisc::Entry top[] = { { "content", sub, 2048, true }, { "default.xex", xex, 2048, false },
                                                  { "nothing.bin", 0, 0, false } };
                const MadeUpDisc::Entry under[] = { { "game.bin", last, late ? 700 : 100 * 2048 - (i % 2) * 5, false } };
                disc.Volume(rootDir, 2048);
                disc.Directory(rootDir, top, 3);
                disc.Directory(sub, under, 1);
                disc.Xex(xex, 0x4D530000UL + i, 0x11110000UL + late);
                char name[120];
                _snprintf(name, sizeof(name), "made up: files end at sector %lu, %lu of padding, tables %s", end, pad,
                          late ? "late" : "early");
                Compare(work, name, &disc);
            }
        }
        MadeUpDisc disc(0x2080000ULL, 300ULL * 1024 * 1024);
        const MadeUpDisc::Entry top[] = { { "default.xex", 0x200, 2048, false }, { "big", 0x300, 250000000, false } };
        disc.Volume(0x108, 2048);
        disc.Directory(0x108, top, 2);
        disc.Xex(0x200, 0x4D530001UL, 0x22220000UL);
        Stops(work, &disc);
    }
    RemoveDirectoryA(work.c_str());
    printf(g_failures == 0 ? "ALL OK\n" : "%d FAILURES\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}

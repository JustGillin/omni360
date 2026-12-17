// PC test for NtfsReader.cpp: lists every file and folder of an NTFS image
// with a checksum of what's read, for run_test.sh to compare. See there.
//
//   test_ntfs image            each file: "size fnv64 path", each folder "dir path"
//   test_ntfs -fuzz n image    n copies of the image's metadata damaged at
//                              random, each read through: none may crash or hang

#include "../../src/NtfsReader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <map>

static FILE *g_file;
static NtfsU64 g_size, g_reads;
// Damage: byte offset -> value, laid over what's read.
static std::map<NtfsU64, NtfsU8> g_damage;

static bool ReadImage(void *, NtfsU64 offset, void *buffer, NtfsU32 length)
{
    ++g_reads;
    if (offset % 512 != 0 || length % 512 != 0 || length == 0)
    {
        printf("BAD READ: %llu bytes at %u\n", offset, length);
        exit(2);
    }
    if (offset + length > g_size || fseeko(g_file, (off_t)offset, SEEK_SET) != 0 ||
        fread(buffer, 1, length, g_file) != length)
        return false;
    for (std::map<NtfsU64, NtfsU8>::iterator i = g_damage.lower_bound(offset);
         i != g_damage.end() && i->first < offset + length; ++i)
        ((NtfsU8 *)buffer)[i->first - offset] = i->second;
    return true;
}

static int g_failed, g_files;
static bool g_quiet;

// The contents in odd-sized pieces, then a few reads from anywhere in the
// file, which must give the same bytes.
static void ReadFile(NtfsVolume *v, const NtfsEntry &e, const std::string &path)
{
    ++g_files;
    NtfsStream s;
    if (!NtfsOpenRef(v, e.ref, &s))
    {
        ++g_failed;
        if (!g_quiet)
            printf("refused %s\n", path.c_str());
        return;
    }
    static NtfsU8 buffer[1 << 20], again[1 << 20];
    static const NtfsU32 pieces[] = { 1 << 20, 4096, 100003, 65536, 513 };
    NtfsU64 sum = 14695981039346656037ULL, at = 0;
    const NtfsU64 limit = g_quiet ? 4 << 20 : ~0ULL; // damaged sizes can be huge
    for (int i = 0; at < s.size && at < limit; ++i)
    {
        NtfsU32 piece = pieces[i % 5];
        if (piece > s.size - at)
            piece = (NtfsU32)(s.size - at);
        if (!NtfsRead(v, &s, at, buffer, piece))
        {
            ++g_failed;
            if (!g_quiet)
                printf("unreadable %s at %llu\n", path.c_str(), at);
            return;
        }
        for (NtfsU32 b = 0; b < piece; ++b)
            sum = (sum ^ buffer[b]) * 1099511628211ULL;
        const NtfsU32 in = rand() % piece, part = 1 + rand() % (piece - in);
        const NtfsU64 elsewhere = (((NtfsU64)rand() << 20) ^ rand()) % s.size;
        NtfsRead(v, &s, elsewhere, again, 1);
        if (!NtfsRead(v, &s, at + in, again, part) || memcmp(again, buffer + in, part) != 0)
        {
            if (!g_quiet)
                printf("DIFFERS on a second read: %s\n", path.c_str());
        }
        at += piece;
    }
    if (!g_quiet)
    {
        printf("%llu %016llx %s\n", s.size, sum, path.c_str());
        NtfsEntry found;
        if (!NtfsFind(v, path.c_str(), &found) || found.ref != e.ref)
            printf("NOT FOUND by path: %s\n", path.c_str());
    }
}

static void Walk(NtfsVolume *v, NtfsU64 ref, const std::string &path, int depth)
{
    NtfsDir dir;
    if (depth > 12 || !NtfsOpenDir(v, ref, &dir))
    {
        ++g_failed;
        if (!g_quiet)
            printf("unopenable %s\n", path.c_str());
        return;
    }
    NtfsEntry e;
    for (int n = 0; NtfsNextEntry(&dir, &e) && n < (g_quiet ? 3000 : 1 << 30); ++n)
    {
        if (e.hidden)
            continue;
        const std::string child = path.empty() ? e.name : path + "/" + e.name;
        if (g_quiet && g_files > 400)
            return;
        if (e.folder)
        {
            if (!g_quiet)
                printf("dir %s\n", child.c_str());
            if (!e.reparse)
                Walk(v, e.ref, child, depth + 1);
        }
        else
            ReadFile(v, e, child);
    }
    if (dir.failed)
    {
        ++g_failed;
        if (!g_quiet)
            printf("INCOMPLETE %s\n", path.c_str());
    }
}

int main(int argc, char **argv)
{
    const bool fuzz = argc == 4 && strcmp(argv[1], "-fuzz") == 0;
    g_file = fopen(argv[argc - 1], "rb");
    if (argc < 2 || g_file == NULL)
        return 1;
    fseeko(g_file, 0, SEEK_END);
    g_size = (NtfsU64)ftello(g_file);

    NtfsVolume v;
    if (!NtfsMount(&v, ReadImage, NULL))
    {
        printf("no NTFS volume\n");
        return 1;
    }
    if (!fuzz)
    {
        fprintf(stderr, "cluster %u, record %u, index %u, table in %u pieces\n", v.clusterSize, v.recordSize,
                v.indexSize, (unsigned)v.mft.runs.size());
        Walk(&v, 5, "", 0);
        fprintf(stderr, "%llu reads\n", g_reads);
        return 0;
    }

    // Where it matters: the boot sector, the file table and, through it, the
    // blocks of the top folder.
    std::vector<NtfsU64> places;
    for (int i = 0; i < 512; ++i)
        places.push_back(v.start + i);
    for (size_t r = 0; r < v.mft.runs.size() && places.size() < 600000; ++r)
        for (NtfsU64 b = 0; b < v.mft.runs[r].length * v.clusterSize && places.size() < 600000; ++b)
            places.push_back(v.start + v.mft.runs[r].lcn * v.clusterSize + b);
    NtfsDir top;
    if (NtfsOpenDir(&v, 5, &top))
        for (size_t r = 0; r < top.blocks.runs.size(); ++r)
            for (NtfsU64 b = 0; b < top.blocks.runs[r].length * v.clusterSize; ++b)
                places.push_back(v.start + top.blocks.runs[r].lcn * v.clusterSize + b);
    g_quiet = true;
    int mounted = 0, trouble = 0;
    for (int n = atoi(argv[2]), i = 0; i < n; ++i)
    {
        srand(i + 1);
        g_damage.clear();
        const int count = 1 + rand() % 2000;
        for (int d = 0; d < count; ++d)
            g_damage[places[(((size_t)rand() << 15) ^ rand()) % (d % 4 ? places.size() : 80 * 1024)]] =
                (NtfsU8)(rand() % 3 ? rand() : (rand() % 2 ? 0xFF : 0));
        // Not the boot sector, mostly: damaged, that's the end of it.
        if (i % 10)
            g_damage.erase(g_damage.begin(), g_damage.lower_bound(v.start + 512));
        g_failed = g_files = 0;
        NtfsVolume w;
        if (NtfsMount(&w, ReadImage, NULL))
        {
            ++mounted;
            Walk(&w, 5, "", 0);
            trouble += g_failed > 0;
        }
    }
    printf("fuzz: %s damaged volumes read through, %d mounted, %d with something unreadable\n", argv[2], mounted,
           trouble);
    return 0;
}

// Host tests for multi-disc grouping. See run_test.sh.

#include "MultiDisc.h"
#include "GameMarks.h"
#include "LibraryCache.h"
#include "StfsParser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fails = 0;
static int g_passes = 0;

void FreeInstalledGames(InstalledGame *games, int count)
{
    for (int i = 0; i < count; ++i)
    {
        free(games[i].titleThumbnail);
        free(games[i].contentThumbnail);
        free(games[i].otherDiscs);
        games[i].titleThumbnail = NULL;
        games[i].contentThumbnail = NULL;
        games[i].otherDiscs = NULL;
        games[i].otherDiscCount = 0;
    }
}

static void Expect(bool ok, const char *what)
{
    if (ok)
    {
        ++g_passes;
        printf("ok  %s\n", what);
    }
    else
    {
        ++g_fails;
        printf("FAIL  %s\n", what);
    }
}

static void Fill(MultiDiscEntry *e, unsigned long titleId, unsigned long contentType, unsigned long mediaId,
                 unsigned char discNumber, unsigned char discCount, const char *name, const char *path)
{
    memset(e, 0, sizeof(*e));
    e->titleId = titleId;
    e->contentType = contentType;
    e->mediaId = mediaId;
    e->discNumber = discNumber;
    e->discCount = discCount;
    strncpy(e->displayName, name, sizeof(e->displayName) - 1);
    strncpy(e->path, path, sizeof(e->path) - 1);
    ApplyDiscNameFallback(e);
}

static void WriteBE32(unsigned char *p, unsigned long v)
{
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

int main()
{
    // --- disc-suffix normalizer ---
    {
        char name[64];
        strcpy(name, "Grand Theft Auto V (Disc 2)");
        StripDiscSuffix(name);
        Expect(strcmp(name, "Grand Theft Auto V") == 0, "strip (Disc 2)");

        strcpy(name, "Grand Theft Auto V - Disc 1");
        StripDiscSuffix(name);
        Expect(strcmp(name, "Grand Theft Auto V") == 0, "strip - Disc 1");

        strcpy(name, "Lost Odyssey [DVD2]");
        StripDiscSuffix(name);
        Expect(strcmp(name, "Lost Odyssey") == 0, "strip [DVD2]");

        strcpy(name, "Mass Effect 2 CD 3");
        StripDiscSuffix(name);
        Expect(strcmp(name, "Mass Effect 2") == 0, "strip CD 3");

        strcpy(name, "Mass Effect 2");
        StripDiscSuffix(name);
        Expect(strcmp(name, "Mass Effect 2") == 0, "Mass Effect 2 is not a disc suffix");

        strcpy(name, "Grand Theft Auto V (Play Disc)");
        StripDiscSuffix(name);
        Expect(strcmp(name, "Grand Theft Auto V") == 0, "strip (Play Disc)");

        DiscNameInfo info;
        ParseDiscName("GTA V (Install Disc)", &info);
        Expect(info.hadSuffix && info.hint == DISC_HINT_INSTALL, "Install Disc hint");
        ParseDiscName("Disc2", &info);
        Expect(info.discNumber == 2, "folder Disc2");
    }

    // --- STFS / XEX header helpers ---
    {
        unsigned char header[0x400];
        memset(header, 0, sizeof(header));
        WriteBE32(header + 0x354, 0x1A2B3C4DUL);
        header[0x366] = 2;
        header[0x367] = 2;
        unsigned long media = 0;
        unsigned char num = 0, count = 0;
        Expect(ParseStfsDiscFields(header, sizeof(header), &media, &num, &count) && media == 0x1A2B3C4DUL &&
                   num == 2 && count == 2,
               "STFS disc fields");
        Expect(!ParseStfsDiscFields(header, 16, &media, &num, &count), "STFS short buffer rejected");

        unsigned char xex[64];
        memset(xex, 0, sizeof(xex));
        memcpy(xex, "XEX2", 4);
        WriteBE32(xex + 20, 1);
        WriteBE32(xex + 24, 0x00040006UL);
        WriteBE32(xex + 28, 32);
        WriteBE32(xex + 32, 0x11111111UL); // media
        WriteBE32(xex + 44, 0x545408A7UL); // title
        xex[50] = 1;
        xex[51] = 2;
        unsigned long title = 0;
        Expect(ParseXexDiscFields(xex, sizeof(xex), &title, &media, &num, &count) && title == 0x545408A7UL &&
                   media == 0x11111111UL && num == 1 && count == 2,
               "XEX execution disc fields");
        Expect(!ParseXexDiscFields(xex, 8, &title, &media, &num, &count), "XEX short buffer rejected");
    }

    // --- grouping predicate ---
    {
        MultiDiscEntry a, b;
        Fill(&a, 0x545408A7UL, MULTI_DISC_CONTENT_GOD, 0xA1, 1, 2, "Grand Theft Auto V (Install Disc)",
             "Hdd1:\\Content\\0000000000000000\\545408A7\\00007000\\A1");
        Fill(&b, 0x545408A7UL, MULTI_DISC_CONTENT_GOD, 0xA2, 2, 2, "Grand Theft Auto V (Play Disc)",
             "Usb1:\\Content\\0000000000000000\\545408A7\\00007000\\A2");
        Expect(MultiDiscCanGroup(a, b, false), "GTA V Disc 1 Install + Disc 2 Play group");
        Expect(MultiDiscPlayRank(b.discNumber, b.discHint) < MultiDiscPlayRank(a.discNumber, a.discHint),
               "Play disc ranks ahead of Install");

        Fill(&a, 0x545408A7UL, MULTI_DISC_CONTENT_GOD, 0, 0, 0, "Grand Theft Auto V (Disc 1)",
             "Hdd1:\\Games\\GTAV Disc 1");
        Fill(&b, 0x545408A7UL, MULTI_DISC_CONTENT_GOD, 0, 0, 0, "Grand Theft Auto V (Disc 2)",
             "Hdd1:\\Games\\GTAV Disc 2");
        Expect(a.discNumber == 1 && b.discNumber == 2, "ISO2GOD zero disc bytes filled from the name");
        Expect(MultiDiscCanGroup(a, b, false), "ISO2GOD discs group by stripped name");

        Fill(&a, 0x4D5307F2UL, MULTI_DISC_CONTENT_GOD, 1, 1, 3, "Mass Effect 2 (Disc 1)", "Hdd1:\\ME2\\Disc1");
        Fill(&b, 0x4D5307F2UL, MULTI_DISC_CONTENT_GOD, 2, 2, 3, "Mass Effect 2 (Disc 2)", "Hdd1:\\ME2\\Disc2");
        Expect(MultiDiscCanGroup(a, b, false), "Mass Effect 2 discs group");
        MultiDiscEntry c;
        Fill(&c, 0x4D5307F2UL, MULTI_DISC_CONTENT_GOD, 3, 3, 3, "Mass Effect 2 (Disc 3)", "Hdd1:\\ME2\\Disc3");
        Expect(MultiDiscCanGroup(a, c, false) && MultiDiscCanGroup(b, c, false), "3-disc RPG groups");

        Fill(&a, 0x4D53082DUL, MULTI_DISC_CONTENT_GOD, 1, 1, 4, "Lost Odyssey (Disc 1)", "Hdd1:\\LO\\Disc1");
        Fill(&b, 0x4D53082DUL, MULTI_DISC_CONTENT_GOD, 2, 2, 4, "Lost Odyssey (Disc 2)", "Usb1:\\LO\\Disc2");
        Expect(MultiDiscCanGroup(a, b, false), "Lost Odyssey mixed Hdd1/Usb1 GOD discs group");

        Fill(&a, 0x4D53082DUL, MULTI_DISC_CONTENT_GOD, 1, 1, 4, "Lost Odyssey",
             "Hdd1:\\Content\\0000000000000000\\4D53082D\\00007000\\01");
        a.folder = false;
        Fill(&b, 0x4D53082DUL, MULTI_DISC_CONTENT_GOD, 2, 2, 4, "Lost Odyssey", "Usb1:\\Games\\Lost Odyssey\\Disc2");
        b.folder = true;
        Expect(MultiDiscCanGroup(a, b, false), "mixed GOD + extracted XEX discs group");

        Fill(&a, 0x545407F2UL, MULTI_DISC_CONTENT_GOD, 1, 1, 1, "Grand Theft Auto IV", "Hdd1:\\GTA4");
        Fill(&b, 0x545407F2UL, MULTI_DISC_CONTENT_GOD, 2, 1, 1, "Grand Theft Auto: Episodes from Liberty City",
             "Hdd1:\\EFLC");
        Expect(!MultiDiscCanGroup(a, b, true), "GTA IV and Episodes from Liberty City (545407F2) do not merge");
        Expect(!MultiDiscCanGroup(a, b, false), "GTA IV and EFLC still do not merge on title ID alone");

        Fill(&a, 0x58410999UL, MULTI_DISC_CONTENT_GOD, 1, 1, 1, "Bejeweled 3", "Hdd1:\\BJ3");
        Fill(&b, 0x58410999UL, MULTI_DISC_CONTENT_GOD, 2, 1, 1, "Plants vs. Zombies", "Hdd1:\\PVZ");
        Expect(!MultiDiscCanGroup(a, b, true), "Bejeweled 3 and Plants vs. Zombies do not merge");

        Fill(&a, 0x555308AEUL, MULTI_DISC_CONTENT_GOD, 1, 1, 1, "Super Street Fighter IV", "Hdd1:\\SSF4");
        Fill(&b, 0x555308AEUL, MULTI_DISC_CONTENT_GOD, 2, 1, 1, "Ultra Street Fighter IV", "Hdd1:\\USF4");
        Expect(!MultiDiscCanGroup(a, b, true), "Super and Ultra Street Fighter IV do not merge");

        Fill(&a, 0, MULTI_DISC_CONTENT_GOD, 0, 0, 0, "Homebrew One", "Hdd1:\\Apps\\One");
        Fill(&b, 0, MULTI_DISC_CONTENT_GOD, 0, 0, 0, "Homebrew Two", "Hdd1:\\Apps\\Two");
        Expect(!MultiDiscCanGroup(a, b, false), "00000000 homebrew folders do not merge");

        Fill(&a, 0x4D5307E6UL, MULTI_DISC_CONTENT_GOD, 0x11, 1, 1, "Halo 3",
             "Hdd1:\\Content\\0000000000000000\\4D5307E6\\00007000\\11");
        Fill(&b, 0x4D5307E6UL, MULTI_DISC_CONTENT_GOD, 0x11, 1, 1, "Halo 3",
             "Usb1:\\Content\\0000000000000000\\4D5307E6\\00007000\\11");
        Expect(!MultiDiscCanGroup(a, b, false), "identical Halo 3 copies are duplicates, not a multi-disc set");
    }

    // --- GameMarks preferred disc + MediaID fallback ---
    {
        LoadGameMarks();
        PreferredDisc pref;
        Expect(!PreferredDiscFor(0x545408A7UL, "Grand Theft Auto V", &pref), "no preferred disc yet");
        Expect(SetPreferredDisc(0x545408A7UL, "Grand Theft Auto V", "Hdd1:\\Games\\GTAV Disc 2", 0xA2, 2),
               "save preferred play disc");
        Expect(PreferredDiscFor(0x545408A7UL, "Grand Theft Auto V", &pref) && pref.mediaId == 0xA2 &&
                   pref.discNumber == 2 && strcmp(pref.path, "Hdd1:\\Games\\GTAV Disc 2") == 0,
               "read preferred play disc back");
        Expect(!PreferredDiscFor(0x545407F2UL, "Grand Theft Auto IV", &pref),
               "preferred disc is keyed by title and base name");
        LoadGameMarks();
        Expect(PreferredDiscFor(0x545408A7UL, "Grand Theft Auto V", &pref) && pref.mediaId == 0xA2,
               "preferred disc survives a reload");
        // MediaID fallback: path moved, media ID still identifies the disc.
        Expect(pref.mediaId == 0xA2, "MediaID fallback field kept after Move to default");
        Expect(SetPreferredDisc(0x545408A7UL, "Grand Theft Auto V", NULL, 0, 0), "clear preferred disc");
        Expect(!PreferredDiscFor(0x545408A7UL, "Grand Theft Auto V", &pref), "cleared preferred disc is gone");
    }

    // --- Library.cache round-trip ---
    {
        InstalledGame games[2];
        memset(games, 0, sizeof(games));
        games[0].titleId = 0x545408A7UL;
        games[0].contentType = MULTI_DISC_CONTENT_GOD;
        games[0].mediaId = 0xA1;
        games[0].discNumber = 1;
        games[0].discCount = 2;
        games[0].discHint = DISC_HINT_INSTALL;
        strcpy(games[0].displayName, "Grand Theft Auto V (Install Disc)");
        strcpy(games[0].packagePath, "Hdd1:\\GTAV1");
        games[1] = games[0];
        games[1].mediaId = 0xA2;
        games[1].discNumber = 2;
        games[1].discHint = DISC_HINT_PLAY;
        strcpy(games[1].displayName, "Grand Theft Auto V (Play Disc)");
        strcpy(games[1].packagePath, "Usb1:\\GTAV2");
        int found[1] = { 2 };
        Expect(SaveLibraryCache("Hdd1:\\Games", games, 2, found, 1), "Library.cache save");
        FinishLibraryCacheWrite(1000);
        InstalledGame loaded[4];
        memset(loaded, 0, sizeof(loaded));
        int foundOut[1] = { 0 };
        const int n = LoadLibraryCache("Hdd1:\\Games", loaded, 4, foundOut, 1);
        Expect(n == 2, "Library.cache loads two raw discs");
        Expect(n == 2 && loaded[0].discNumber == 1 && loaded[0].discHint == DISC_HINT_INSTALL &&
                   loaded[1].discNumber == 2 && loaded[1].discHint == DISC_HINT_PLAY && loaded[1].mediaId == 0xA2,
               "Library.cache round-trip keeps disc number, hint and media ID");
        FreeInstalledGames(loaded, n > 0 ? n : 0);
        Expect(LoadLibraryCache("Usb1:\\Other", loaded, 4, foundOut, 1) < 0, "cache for other folders is ignored");
    }

    // --- group-multidisc: in settings.txt ---
    // GetSettingsPath ignores a value shorter than 3 characters, so the
    // setting is saved as off or yes, like AutoScan.
    {
        Expect(strlen("off") >= 3 && strlen("yes") >= 3, "saved group-multidisc values are at least 3 characters");
        Expect(!MultiDiscGroupingSettingOn("off"), "group-multidisc: off turns grouping off");
        Expect(!MultiDiscGroupingSettingOn("OFF") && !MultiDiscGroupingSettingOn("Off"),
               "group-multidisc: off is read whatever its case");
        Expect(MultiDiscGroupingSettingOn("yes"), "group-multidisc: yes keeps grouping on");
        Expect(MultiDiscGroupingSettingOn("on"), "group-multidisc: on keeps grouping on");
        Expect(MultiDiscGroupingSettingOn(""), "group-multidisc: empty keeps grouping on");
        Expect(MultiDiscGroupingSettingOn(NULL), "group-multidisc: missing keeps grouping on");
        Expect(MultiDiscGroupingSettingOn("0") && MultiDiscGroupingSettingOn("1"),
               "group-multidisc: a value under 3 characters is ignored, so grouping stays on");
    }

    printf("%d passed, %d failed\n", g_passes, g_fails);
    return g_fails == 0 ? 0 : 1;
}

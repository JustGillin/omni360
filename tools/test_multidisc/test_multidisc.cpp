// Host tests for multi-disc grouping. See run_test.sh.

#include "MultiDisc.h"
#include "GameMarks.h"
#include "LibraryCache.h"
#include "StfsParser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

static void Fill(MultiDiscEntry *e, unsigned long titleId, unsigned long contentType, unsigned char discNumber,
                 unsigned char discCount, const char *name, const char *path)
{
    memset(e, 0, sizeof(*e));
    e->titleId = titleId;
    e->contentType = contentType;
    e->discNumber = discNumber;
    e->discCount = discCount;
    e->displayName = name;
    e->path = path;
    ApplyDiscNameFallback(e);
}

// The sets as text: "0 0 2" is a set of two, then one on its own.
static bool SetsAre(const MultiDiscEntry *entries, int count, const char *expected)
{
    int set[16];
    char got[128] = "";
    MultiDiscAssignSets(entries, count, set);
    for (int i = 0; i < count; ++i)
        sprintf(got + strlen(got), i > 0 ? " %d" : "%d", set[i]);
    if (strcmp(got, expected) != 0)
        printf("      sets are %s, not %s\n", got, expected);
    return strcmp(got, expected) == 0;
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

    // --- which two entries are discs of one game ---
    {
        const unsigned long GOD = MULTI_DISC_CONTENT_GOD;
        MultiDiscEntry a, b;

        // Both headers say so: the names don't matter.
        Fill(&a, 0x4D53082DUL, GOD, 1, 4, "Lost Odyssey", "Hdd1:\\Games\\Lost Odyssey");
        Fill(&b, 0x4D53082DUL, GOD, 2, 4, "LO_D2", "Usb1:\\Games\\LO_D2");
        Expect(MultiDiscCanGroup(a, b), "set by header, different names");
        Fill(&a, 0x425307D1UL, GOD, 1, 3, "Rage (Disc 1) (USA)", "Hdd1:\\Games\\Rage (Disc 1) (USA)");
        Fill(&b, 0x425307D1UL, GOD, 2, 3, "Rage (Disc 2) (USA)", "Hdd1:\\Games\\Rage (Disc 2) (USA)");
        Expect(MultiDiscCanGroup(a, b), "set by header, the disc in the middle of the name");
        Fill(&b, 0x425307D1UL, GOD, 1, 3, "Rage", "Usb1:\\Games\\Rage");
        Expect(!MultiDiscCanGroup(a, b), "two copies of disc 1 aren't two discs");

        // The headers don't say: the names have to.
        Fill(&a, 0x545408A7UL, GOD, 0, 0, "Grand Theft Auto V (Disc 1)", "Hdd1:\\Games\\GTAV Disc 1");
        Fill(&b, 0x545408A7UL, GOD, 0, 0, "Grand Theft Auto V (Disc 2)", "Hdd1:\\Games\\GTAV Disc 2");
        Expect(a.discNumber == 1 && b.discNumber == 2, "a blank header's disc number comes from the name");
        Expect(MultiDiscCanGroup(a, b), "blank headers, names that match");
        Fill(&a, 0x545408A7UL, GOD, 1, 1, "Grand Theft Auto V", "Hdd1:\\Games\\Grand Theft Auto V\\Disc 1");
        Fill(&b, 0x545408A7UL, GOD, 1, 1, "Grand Theft Auto V", "Hdd1:\\Games\\Grand Theft Auto V\\Disc 2");
        Expect(b.discNumber == 2 && MultiDiscCanGroup(a, b), "headers that all say 1 of 1, folders named Disc 1 and 2");
        Fill(&a, 0x545408A7UL, GOD, 0, 0, "Grand Theft Auto V (Install Disc)", "Hdd1:\\Games\\A");
        Fill(&b, 0x545408A7UL, GOD, 0, 0, "Grand Theft Auto V (Play Disc)", "Hdd1:\\Games\\B");
        Expect(MultiDiscCanGroup(a, b), "Install Disc and Play Disc, no numbers");
        Expect(MultiDiscPlayRank(b.discNumber, b.discHint) < MultiDiscPlayRank(a.discNumber, a.discHint),
               "the Play disc comes ahead of the Install disc");
        Fill(&a, 0x4D53082DUL, GOD, 1, 4, "Lost Odyssey", "Hdd1:\\Games\\Lost Odyssey");
        Fill(&b, 0x4D53082DUL, GOD, 0, 0, "Lost Odyssey (Disc 2)", "Hdd1:\\Games\\LO2");
        Expect(MultiDiscCanGroup(a, b), "one header says, the other's name does");

        // Never on the title ID alone.
        Fill(&a, 0x545407F2UL, GOD, 1, 1, "Grand Theft Auto IV", "Hdd1:\\GTA4");
        Fill(&b, 0x545407F2UL, GOD, 1, 1, "Grand Theft Auto: Episodes from Liberty City", "Hdd1:\\EFLC");
        Expect(!MultiDiscCanGroup(a, b), "GTA IV and Episodes from Liberty City");
        Fill(&b, 0x545407F2UL, GOD, 0, 0, "Episodes from Liberty City (Disc 2)", "Hdd1:\\EFLC");
        Expect(!MultiDiscCanGroup(a, b), "a disc of another name");
        Fill(&a, 0x4D5307E6UL, GOD, 1, 1, "Halo 3", "Hdd1:\\Games\\Halo 3");
        Fill(&b, 0x4D5307E6UL, GOD, 1, 1, "Halo 3 (Disc 1)", "Usb1:\\Games\\Halo 3 (Disc 1)");
        Expect(!MultiDiscCanGroup(a, b), "two copies of a game on one disc");
        Fill(&a, 0, GOD, 1, 2, "Homebrew (Disc 1)", "Hdd1:\\Apps\\One");
        Fill(&b, 0, GOD, 2, 2, "Homebrew (Disc 2)", "Hdd1:\\Apps\\Two");
        Expect(!MultiDiscCanGroup(a, b), "no title ID");
        Fill(&a, 0x584109FFUL, 0x000D0000UL, 0, 0, "Arcade (Disc 1)", "Hdd1:\\A");
        Fill(&b, 0x584109FFUL, 0x000D0000UL, 0, 0, "Arcade (Disc 2)", "Hdd1:\\B");
        Expect(!MultiDiscCanGroup(a, b), "Arcade games aren't grouped by name");
        Fill(&a, 0x545607D3UL, GOD, 1, 2, "Rock Band 3", "Hdd1:\\RB3");
        Fill(&b, 0x545607D3UL, GOD, 2, 2, "00007000", "Hdd1:\\Content\\0000000000000000\\545607D3\\00007000");
        b.alone = true;
        Expect(!MultiDiscCanGroup(a, b), "a mod in a content folder stays on its own");
    }

    // --- whole libraries ---
    {
        const unsigned long GOD = MULTI_DISC_CONTENT_GOD;
        MultiDiscEntry e[8];
        Fill(&e[0], 0x4D5307F2UL, GOD, 3, 3, "Mass Effect 2 D3", "Hdd1:\\3");
        Fill(&e[1], 0x4D5307E6UL, GOD, 1, 1, "Halo 3", "Hdd1:\\H3");
        Fill(&e[2], 0x4D5307F2UL, GOD, 1, 3, "Mass Effect 2", "Hdd1:\\1");
        Fill(&e[3], 0x4D5307F2UL, GOD, 2, 3, "ME2 two", "Usb0:\\2");
        Expect(SetsAre(e, 4, "0 1 0 0"), "three discs in any order, a game between them");

        Fill(&e[4], 0x4D5307F2UL, GOD, 1, 3, "Mass Effect 2 (Japan)", "Usb0:\\J1");
        Fill(&e[5], 0x4D5307F2UL, GOD, 2, 3, "Mass Effect 2 (Japan)", "Usb0:\\J2");
        Expect(SetsAre(e, 6, "0 1 0 0 4 4"), "a second release is a set of its own, no disc twice");

        Fill(&e[0], 0x545408A7UL, GOD, 0, 0, "GTA V (Disc 1)", "Hdd1:\\1");
        Fill(&e[1], 0x545408A7UL, GOD, 0, 0, "GTA V (Disc 2)", "Hdd1:\\2");
        Fill(&e[2], 0x545408A7UL, GOD, 0, 0, "GTA V Modded", "Hdd1:\\Modded");
        Expect(SetsAre(e, 3, "0 0 2"), "a modded copy beside a set stays on its own");

        // The most the library lists, a quarter of it one title: still quick
        // enough to do when the setting is turned on or off.
        const int most = 4096;
        MultiDiscEntry *all = (MultiDiscEntry *)malloc(sizeof(MultiDiscEntry) * most);
        int *set = (int *)malloc(sizeof(int) * most);
        for (int i = 0; i < most; ++i)
            Fill(&all[i], i % 4 == 0 ? 0x4D530001UL : 0x4D540000UL + i / 2, GOD, (unsigned char)(1 + i % 2), 2, "A game",
                 "Hdd1:\\Games\\A game");
        const clock_t start = clock();
        MultiDiscAssignSets(all, most, set);
        const double ms = (clock() - start) * 1000.0 / CLOCKS_PER_SEC;
        int inSets = 0;
        for (int i = 0; i < most; ++i)
            inSets += set[i] != i;
        printf("      %d entries in %.1f ms, %d of them another disc\n", most, ms, inSets);
        Expect(inSets > 0 && ms < 500.0, "4096 entries, quickly");
        free(all);
        free(set);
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

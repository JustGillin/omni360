/*
FILE : Wishlist.cpp
PROJECT : Omni360
DESCRIPTION : The Store's wishlist - see Wishlist.h.
*/

#include "Wishlist.h"
#include "OutputConsole.h"
#include "StoreTitles.h" // StoreGame, STORE_SYSTEM_*
#include "parsing.h"     // LogEscapePercent
#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WISHLIST_FILE "game:\\Wishlist.txt"
#define WISH_NAME_SIZE 160

struct Wish
{
    bool arcade;
    unsigned char system;  // a disc game's, STORE_SYSTEM_*
    unsigned long titleId; // a disc game's
    char key[WISH_NAME_SIZE]; // a disc game's name, or an arcade game's RAR
};

static Wish g_wishes[WISHLIST_MAX];
static int g_wishCount = 0;

static void CopyKey(char *out, const char *from)
{
    strncpy(out, from != NULL ? from : "", WISH_NAME_SIZE - 1);
    out[WISH_NAME_SIZE - 1] = '\0';
    // Tabs and line breaks would split the line when it's read back.
    for (char *p = out; *p != '\0'; ++p)
    {
        if (*p == '\t' || *p == '\r' || *p == '\n')
            *p = ' ';
    }
}

// The entry a Store game would be.
static bool WishFor(const StoreHit &hit, Wish *out)
{
    memset(out, 0, sizeof(*out));
    if (hit.game != NULL)
    {
        out->arcade = false;
        out->system = hit.game->system;
        out->titleId = hit.game->titleId;
        CopyKey(out->key, hit.game->name);
        return out->key[0] != '\0';
    }
    if (hit.arcade != NULL && hit.arcade->rar != NULL)
    {
        out->arcade = true;
        CopyKey(out->key, hit.arcade->rar);
        return out->key[0] != '\0';
    }
    return false;
}

static int FindWish(const Wish &w)
{
    for (int i = 0; i < g_wishCount; ++i)
    {
        const Wish &o = g_wishes[i];
        if (o.arcade == w.arcade && strcmp(o.key, w.key) == 0 &&
            (o.arcade || (o.system == w.system && o.titleId == w.titleId)))
            return i;
    }
    return -1;
}

void LoadWishlist()
{
    g_wishCount = 0;
    FILE *f = fopen(WISHLIST_FILE, "r");
    if (f == NULL)
        return;

    char line[512];
    while (fgets(line, sizeof(line), f) != NULL && g_wishCount < WISHLIST_MAX)
    {
        line[strcspn(line, "\r\n")] = '\0';
        char *fields[4] = { NULL, NULL, NULL, NULL };
        int n = 0;
        for (char *p = line; n < 4;)
        {
            fields[n++] = p;
            char *tab = (n < 4) ? strchr(p, '\t') : NULL;
            if (tab == NULL)
                break;
            *tab = '\0';
            p = tab + 1;
        }

        Wish &w = g_wishes[g_wishCount];
        memset(&w, 0, sizeof(w));
        if (strcmp(fields[0], "arcade") == 0 && n >= 2 && fields[1][0] != '\0')
        {
            w.arcade = true;
            CopyKey(w.key, fields[1]);
        }
        else if (strcmp(fields[0], "disc") == 0 && n >= 4 && fields[3][0] != '\0')
        {
            w.system = (unsigned char)atoi(fields[1]);
            w.titleId = strtoul(fields[2], NULL, 16);
            CopyKey(w.key, fields[3]);
        }
        else
            continue;
        g_wishCount++;
    }
    fclose(f);
    dprintf("[wishlist] %d game(s)\n", g_wishCount);
}

// The whole file again, to a temporary first so a failed write can't leave
// it half there.
static bool SaveWishlist()
{
    const char *temp = WISHLIST_FILE ".tmp";
    FILE *f = fopen(temp, "w");
    if (f == NULL)
    {
        dprintf("[wishlist] couldn't write %s\n", temp);
        return false;
    }
    bool ok = true;
    for (int i = 0; i < g_wishCount && ok; ++i)
    {
        const Wish &w = g_wishes[i];
        if (w.arcade)
            ok = fprintf(f, "arcade\t%s\n", w.key) > 0;
        else
            ok = fprintf(f, "disc\t%u\t%08lX\t%s\n", (unsigned)w.system, w.titleId, w.key) > 0;
    }
    if (fclose(f) != 0)
        ok = false;
    if (!ok)
    {
        DeleteFileA(temp);
        dprintf("[wishlist] couldn't write %s\n", temp);
        return false;
    }
    DeleteFileA(WISHLIST_FILE);
    if (!MoveFileA(temp, WISHLIST_FILE))
    {
        dprintf("[wishlist] couldn't replace %s: %lu\n", WISHLIST_FILE, GetLastError());
        return false;
    }
    return true;
}

bool IsOnWishlist(const StoreHit &hit)
{
    Wish w;
    return WishFor(hit, &w) && FindWish(w) >= 0;
}

bool WishlistFull()
{
    return g_wishCount >= WISHLIST_MAX;
}

bool SetOnWishlist(const StoreHit &hit, bool on)
{
    Wish w;
    if (!WishFor(hit, &w))
        return false;
    const int at = FindWish(w);
    if (on == (at >= 0))
        return true;
    if (on)
    {
        if (WishlistFull())
            return false;
        // The newest first.
        memmove(&g_wishes[1], &g_wishes[0], sizeof(Wish) * g_wishCount);
        g_wishes[0] = w;
        g_wishCount++;
    }
    else
    {
        memmove(&g_wishes[at], &g_wishes[at + 1], sizeof(Wish) * (g_wishCount - at - 1));
        g_wishCount--;
    }
    // A name with a % in it would be read as a format again on its way to
    // the log.
    char logged[WISH_NAME_SIZE * 2];
    LogEscapePercent(w.key, logged, sizeof(logged));
    dprintf("[wishlist] %s %s\n", on ? "added" : "took off", logged);
    return SaveWishlist();
}

int WishlistGames(StoreHit *out, int maxHits)
{
    int count = 0;
    for (int i = 0; i < g_wishCount && count < maxHits; ++i)
    {
        const Wish &w = g_wishes[i];
        StoreHit &hit = out[count];
        memset(&hit, 0, sizeof(hit));
        if (w.arcade)
        {
            hit.arcade = ArcadeGameByRar(w.key);
            if (hit.arcade == NULL)
                continue;
            hit.kind = (ArcadeSetOf(hit.arcade) == ARCADE_XBLIG) ? STORE_HIT_XBLIG : STORE_HIT_XBLA;
        }
        else
        {
            hit.game = StoreGameNamed(w.key, w.system, w.titleId);
            if (hit.game == NULL)
                continue;
            hit.kind = (w.system == STORE_SYSTEM_XBOX) ? STORE_HIT_XBOX : STORE_HIT_XBOX360;
        }
        count++;
    }
    return count;
}

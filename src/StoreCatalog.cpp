#define STORE_TITLES_DATA
#define XBOX_TITLES_DATA
#define XBLA_TITLES_DATA
#define XBLIG_TITLES_DATA
#define STORE_ROWS_DATA
#define STORE_COLLECTIONS_DATA
#define CATALOG_TITLES_DATA
#define XBOX_INFO_DATA
#define INDIE_INFO_DATA
#define RELEASE_DATES_DATA
#include "StoreCatalog.h"
#include "Strings.h" // Tr() - every string the UI shows
#include "StoreRows.h"
#include "StoreCollections.h"
#include "XboxInfo.h"       // the Original Xbox games' details, from LaunchBox
#include "IndieInfo.h"      // the indie games', the same way
#include "ReleaseDates.h"   // when each came out, the same way

#include "Behind.h" // SayDone, IsDone

#include <xtl.h>
#include <stdlib.h>
#include <string.h>

#define COUNT_OF(a) ((int)(sizeof(a) / sizeof((a)[0])))

bool StoreDiscIsXbox(const StoreDisc *disc)
{
    return disc >= kXboxDiscs && disc < kXboxDiscs + COUNT_OF(kXboxDiscs);
}

bool IsXboxTitleId(unsigned long titleId)
{
    for (int i = 0; titleId != 0 && i < COUNT_OF(kXboxDiscs); ++i)
    {
        if (kXboxDiscs[i].titleId == titleId)
            return true;
    }
    return false;
}

bool IsUnlistedXboxTitleId(unsigned long titleId)
{
    bool found = false;
    for (int i = 0; titleId != 0 && i < COUNT_OF(kXboxDiscs); ++i)
    {
        if (kXboxDiscs[i].titleId != titleId)
            continue;
        if (!(kXboxDiscs[i].flags & STORE_FLAG_UNLISTED))
            return false;
        found = true;
    }
    return found;
}

static bool IsXboxRelease(const StoreRelease *release)
{
    return release >= kXboxReleases && release < kXboxReleases + COUNT_OF(kXboxReleases);
}

const char *StoreItemOf(const StoreDisc *disc)
{
    if (disc == NULL)
        return "";
    if (StoreDiscIsXbox(disc))
        return disc->item < COUNT_OF(kXboxItems) ? kXboxItems[disc->item] : "";
    return disc->item < COUNT_OF(kStoreItems) ? kStoreItems[disc->item] : "";
}

int StoreGamesForLetter(char letter, StoreGame *out, int maxGames)
{
    if (out == NULL || maxGames <= 0)
        return 0;

    // A letter's games are together, as the table is sorted.
    int count = 0;
    for (int i = 0; i < STORE_GAME_COUNT && count < maxGames; ++i)
    {
        if (letter == STORE_LETTER_ALL || kStoreGames[i].letter == letter)
            out[count++] = kStoreGames[i];
        else if (count > 0)
            break;
    }
    return count;
}

int XboxGamesForLetter(char letter, StoreGame *out, int maxGames)
{
    if (out == NULL || maxGames <= 0)
        return 0;

    int count = 0;
    for (int i = 0; i < XBOX_GAME_COUNT && count < maxGames; ++i)
    {
        if (letter == STORE_LETTER_ALL || kXboxGames[i].letter == letter)
            out[count++] = kXboxGames[i];
        else if (count > 0)
            break;
    }
    return count;
}

// Which games have each title ID, their own or a disc's: a table's title IDs
// in order, each with its game's place, worked out the first time one's looked
// up. Going through every game's every disc instead, a few times a frame, was
// most of a game page's work, and half a second for More like this
// (2026-12-31, on a console).
struct TitlePlace
{
    unsigned long titleId;
    int game;
};

struct TitleIndex
{
    CRITICAL_SECTION lock;
    volatile LONG ready;
    TitlePlace *places;
    int count;
    TitleIndex() : ready(0), places(NULL), count(0) { InitializeCriticalSection(&lock); }
};
static TitleIndex g_titleIndex, g_xboxTitleIndex;

static int ComparePlaces(const void *a, const void *b)
{
    const TitlePlace &x = *(const TitlePlace *)a, &y = *(const TitlePlace *)b;
    if (x.titleId != y.titleId)
        return x.titleId < y.titleId ? -1 : 1;
    return x.game - y.game;
}

int StoreGameTitleIds(const StoreGame &game, unsigned long *seen, int max)
{
    int n = 0;
    if (game.titleId != 0 && max > 0)
        seen[n++] = game.titleId;
    for (int v = 0; v < game.versionCount; ++v)
    {
        const StoreRelease *release = StoreReleaseOf(&game, v);
        for (int d = 0; release != NULL && d < release->discCount; ++d)
        {
            const StoreDisc *disc = StoreReleaseDisc(release, d);
            bool known = disc == NULL || disc->titleId == 0;
            for (int s = 0; s < n && !known; ++s)
                known = seen[s] == disc->titleId;
            if (!known && n < max)
                seen[n++] = disc->titleId;
        }
    }
    return n;
}

// Every title ID of games[i], each once, to out (NULL to only count them).
static int TitleIdsOf(const StoreGame &game, int i, TitlePlace *out)
{
    unsigned long seen[STORE_MAX_TITLE_IDS];
    const int n = StoreGameTitleIds(game, seen, STORE_MAX_TITLE_IDS);
    for (int s = 0; out != NULL && s < n; ++s)
    {
        out[s].titleId = seen[s];
        out[s].game = i;
    }
    return n;
}

// The places titleId has in the table, in the table's order: *first is where
// they start; how many, or 0. The UI thread and the workers both look here.
static int PlacesOf(TitleIndex &index, const StoreGame *games, int count, unsigned long titleId,
                    const TitlePlace **first)
{
    if (titleId == 0)
        return 0;
    if (!IsDone(&index.ready))
    {
        EnterCriticalSection(&index.lock);
        if (index.ready == 0)
        {
            int n = 0;
            for (int i = 0; i < count; ++i)
                n += TitleIdsOf(games[i], i, NULL);
            index.places = (TitlePlace *)malloc(n * sizeof(TitlePlace));
            if (index.places != NULL)
            {
                for (int i = 0; i < count; ++i)
                    index.count += TitleIdsOf(games[i], i, index.places + index.count);
                qsort(index.places, index.count, sizeof(TitlePlace), ComparePlaces);
                SayDone(&index.ready);
            }
        }
        LeaveCriticalSection(&index.lock);
        if (index.ready == 0)
            return 0; // no memory for it, and nothing else will work either
    }
    int lo = 0, hi = index.count;
    while (lo < hi)
    {
        const int mid = (lo + hi) / 2;
        if (index.places[mid].titleId < titleId)
            lo = mid + 1;
        else
            hi = mid;
    }
    int n = 0;
    while (lo + n < index.count && index.places[lo + n].titleId == titleId)
        ++n;
    *first = index.places + lo;
    return n;
}

// As StoreGameByTitleId, in one table.
static bool FindByTitleId(TitleIndex &index, const StoreGame *games, int count, unsigned long titleId, StoreGame *out)
{
    // The game it names first - a USA one of several, else a World one: Viva
    // Pinata, not Japan's "Atsumare! Pinata"; Grand Theft Auto IV, not
    // Episodes from Liberty City - else one with a disc that has it.
    const TitlePlace *places = NULL;
    const int n = PlacesOf(index, games, count, titleId, &places);
    int found = -1, foundRank = -1;
    for (int p = 0; p < n; ++p)
    {
        const StoreGame &game = games[places[p].game];
        const int rank = (game.regions & STORE_REGION_USA) ? 2 : (game.regions & STORE_REGION_WORLD) ? 1 : 0;
        if (game.titleId == titleId && rank > foundRank)
        {
            found = places[p].game;
            foundRank = rank;
        }
    }
    if (found < 0 && n > 0)
        found = places[0].game;
    if (found < 0)
        return false;
    *out = games[found];
    return true;
}

static int AllByTitleId(TitleIndex &index, const StoreGame *games, int count, unsigned long titleId, StoreGame *out,
                        int max)
{
    const TitlePlace *places = NULL;
    const int n = PlacesOf(index, games, count, titleId, &places);
    int found = 0;
    for (; found < n && found < max; ++found)
        out[found] = games[places[found].game];
    return found;
}

int StoreGamesByTitleId(unsigned long titleId, StoreGame *out, int max)
{
    if (out == NULL || titleId == 0 || max <= 0)
        return 0;
    const int found = AllByTitleId(g_titleIndex, kStoreGames, STORE_GAME_COUNT, titleId, out, max);
    return found + AllByTitleId(g_xboxTitleIndex, kXboxGames, XBOX_GAME_COUNT, titleId, out + found, max - found);
}

const StoreGame *StoreGameNamed(const char *name, unsigned char system, unsigned long titleId)
{
    if (name == NULL || name[0] == '\0')
        return NULL;
    const StoreGame *games = (system == STORE_SYSTEM_XBOX) ? kXboxGames : kStoreGames;
    const int count = (system == STORE_SYSTEM_XBOX) ? XBOX_GAME_COUNT : STORE_GAME_COUNT;
    const StoreGame *named = NULL;
    for (int i = 0; i < count; ++i)
    {
        if (strcmp(games[i].name, name) != 0)
            continue;
        if (games[i].titleId == titleId)
            return &games[i];
        if (named == NULL)
            named = &games[i];
    }
    return named;
}

bool StoreGameByTitleId(unsigned long titleId, StoreGame *out)
{
    if (out == NULL || titleId == 0)
        return false;
    return FindByTitleId(g_titleIndex, kStoreGames, STORE_GAME_COUNT, titleId, out) ||
           FindByTitleId(g_xboxTitleIndex, kXboxGames, XBOX_GAME_COUNT, titleId, out);
}

const StoreRelease *StoreReleaseOf(const StoreGame *game, int version)
{
    if (game == NULL || version < 0 || version >= game->versionCount)
        return NULL;
    const int at = game->firstVersion + version;
    if (game->system == STORE_SYSTEM_XBOX)
        return (at < COUNT_OF(kXboxReleases)) ? &kXboxReleases[at] : NULL;
    return (at < COUNT_OF(kStoreReleases)) ? &kStoreReleases[at] : NULL;
}

unsigned long long StoreUnpackedSize(const char *item, const char *zip)
{
    for (int i = 0; i < COUNT_OF(kStoreDiscs); ++i)
        if (kStoreDiscs[i].unpackedMB != 0 && strcmp(kStoreDiscs[i].zip, zip) == 0 &&
            strcmp(StoreItemOf(&kStoreDiscs[i]), item) == 0)
            return kStoreDiscs[i].unpackedMB * 1024ULL * 1024;
    return 0;
}

const StoreDisc *StoreReleaseDisc(const StoreRelease *release, int disc)
{
    if (release == NULL || disc < 0 || disc >= release->discCount)
        return NULL;
    const int at = release->firstDisc + disc;
    if (IsXboxRelease(release))
    {
        if (at >= COUNT_OF(kXboxReleaseDiscs))
            return NULL;
        const int index = kXboxReleaseDiscs[at];
        return (index < COUNT_OF(kXboxDiscs)) ? &kXboxDiscs[index] : NULL;
    }
    if (at >= COUNT_OF(kStoreReleaseDiscs))
        return NULL;
    const int index = kStoreReleaseDiscs[at];
    return (index < COUNT_OF(kStoreDiscs)) ? &kStoreDiscs[index] : NULL;
}

bool StoreReleaseIsFolder(const StoreRelease *release)
{
    const StoreDisc *disc = StoreReleaseDisc(release, 0);
    return disc != NULL && (disc->flags & STORE_FLAG_FOLDER) != 0;
}

unsigned short StoreReleaseRegions(const StoreRelease *release)
{
    unsigned short regions = 0;
    for (int d = 0; release != NULL && d < release->discCount; ++d)
    {
        const StoreDisc *disc = StoreReleaseDisc(release, d);
        if (disc != NULL)
            regions |= disc->regions;
    }
    return regions;
}

static bool IsXblig(const XblaGame *game)
{
    return game >= kXbligGames && game < kXbligGames + XBLIG_GAME_COUNT;
}

ArcadeSet ArcadeSetOf(const XblaGame *game)
{
    return IsXblig(game) ? ARCADE_XBLIG : ARCADE_XBLA;
}

const char *ArcadeItemOf(const XblaGame *game)
{
    if (game == NULL)
        return "";
    if (IsXblig(game))
        return game->item < COUNT_OF(kXbligItems) ? kXbligItems[game->item] : "";
    return game->item < COUNT_OF(kXblaItems) ? kXblaItems[game->item] : "";
}

int ArcadeGamesForLetter(ArcadeSet set, char letter, const XblaGame **out, int maxGames)
{
    if (out == NULL || maxGames <= 0)
        return 0;

    // The whole table, not just a run: its order is by name, ignoring case,
    // which keeps a letter's games together - but a few thousand rows is
    // nothing to read.
    const XblaGame *games = (set == ARCADE_XBLIG) ? kXbligGames : kXblaGames;
    const int total = (set == ARCADE_XBLIG) ? XBLIG_GAME_COUNT : XBLA_GAME_COUNT;
    int count = 0;
    for (int i = 0; i < total && count < maxGames; ++i)
    {
        if (letter == STORE_LETTER_ALL || games[i].letter == letter)
            out[count++] = &games[i];
    }
    return count;
}

const XblaGame *XblaGameByTitleId(unsigned long titleId)
{
    for (int i = 0; i < XBLA_GAME_COUNT; ++i)
    {
        if (kXblaGames[i].titleId == titleId)
            return &kXblaGames[i];
    }
    return NULL;
}

const XblaGame *ArcadeGameByRar(const char *rar)
{
    if (rar == NULL)
        return NULL;
    for (int i = 0; i < XBLA_GAME_COUNT; ++i)
    {
        if (strcmp(kXblaGames[i].rar, rar) == 0)
            return &kXblaGames[i];
    }
    for (int i = 0; i < XBLIG_GAME_COUNT; ++i)
    {
        if (strcmp(kXbligGames[i].rar, rar) == 0)
            return &kXbligGames[i];
    }
    return NULL;
}

const XblaGame *ArcadeGameByItemRar(const char *item, const char *rar)
{
    if (item == NULL || rar == NULL)
        return NULL;
    for (int i = 0; i < XBLA_GAME_COUNT; ++i)
    {
        if (strcmp(kXblaGames[i].rar, rar) == 0 && strcmp(ArcadeItemOf(&kXblaGames[i]), item) == 0)
            return &kXblaGames[i];
    }
    for (int i = 0; i < XBLIG_GAME_COUNT; ++i)
    {
        if (strcmp(kXbligGames[i].rar, rar) == 0 && strcmp(ArcadeItemOf(&kXbligGames[i]), item) == 0)
            return &kXbligGames[i];
    }
    return NULL;
}

const XblaGame *IndieGameByName(const char *name)
{
    if (name == NULL)
        return NULL;
    for (int i = 0; i < XBLIG_GAME_COUNT; ++i)
    {
        if (strcmp(kXbligGames[i].name, name) == 0)
            return &kXbligGames[i];
    }
    return NULL;
}

const XblaGame *IndieGameByPackage(const char *fileName)
{
    if (fileName == NULL || fileName[0] == '\0')
        return NULL;
    const size_t n = strlen(fileName);
    for (int i = 0; i < XBLIG_GAME_COUNT; ++i)
    {
        // files is space-separated: match a whole name, in any place.
        for (const char *f = kXbligGames[i].files; (f = strstr(f, fileName)) != NULL; f += n)
        {
            const bool starts = (f == kXbligGames[i].files || f[-1] == ' ');
            const bool ends = (f[n] == '\0' || f[n] == ' ');
            if (starts && ends && _strnicmp(f, fileName, n) == 0)
                return &kXbligGames[i];
        }
    }
    return NULL;
}

// ---------------------------------------------------------------------------
// Search
// ---------------------------------------------------------------------------

#define SEARCH_TEXT_MAX 256

// Lowercase letters and digits with one space between words - "Spider-Man:
// Web of Shadows" is "spider man web of shadows". Bytes past ASCII (UTF-8)
// are kept, so an accented name still matches itself. *compact: the same
// without the spaces.
static void NormaliseForSearch(const char *text, char *spaced, char *compact)
{
    size_t s = 0, c = 0;
    bool gap = false;
    for (const unsigned char *p = (const unsigned char *)text; *p != '\0' && s + 2 < SEARCH_TEXT_MAX; ++p)
    {
        unsigned char ch = *p;
        if (ch >= 'A' && ch <= 'Z')
            ch = (unsigned char)(ch - 'A' + 'a');
        const bool word = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch >= 0x80;
        if (ch == '\'')
            continue; // "Assassin's" and "Assassins" alike
        if (!word)
        {
            gap = (s > 0);
            continue;
        }
        if (gap)
            spaced[s++] = ' ';
        gap = false;
        spaced[s++] = (char)ch;
        compact[c++] = (char)ch;
    }
    spaced[s] = '\0';
    compact[c] = '\0';
}

struct SearchQuery
{
    char spaced[SEARCH_TEXT_MAX];
    char compact[SEARCH_TEXT_MAX];
    const char *words[16];
    int wordCount;
    unsigned long titleId; // non-zero for a query of eight hex digits
};

// How well a name matches: 0 exactly, 1 from its start, 2 each word at a
// word's start, 3 somewhere; -1 not at all.
static int MatchName(const SearchQuery &q, const char *name)
{
    char spaced[SEARCH_TEXT_MAX], compact[SEARCH_TEXT_MAX];
    NormaliseForSearch(name, spaced, compact);
    if (strcmp(compact, q.compact) == 0)
        return 0;
    if (strncmp(compact, q.compact, strlen(q.compact)) == 0)
        return 1;

    bool all = true, allAtStarts = true;
    for (int w = 0; w < q.wordCount && all; ++w)
    {
        bool found = false, atStart = false;
        for (const char *at = strstr(spaced, q.words[w]); at != NULL; at = strstr(at + 1, q.words[w]))
        {
            found = true;
            if (at == spaced || at[-1] == ' ')
            {
                atStart = true;
                break;
            }
        }
        all = found;
        allAtStarts = allAtStarts && atStart;
    }
    if (all)
        return allAtStarts ? 2 : 3;

    // Typed without its spaces - "halo3", "callofduty" - whole words of the
    // name, so "gears" doesn't find Metal Gear Solid ("gear s...").
    for (const char *start = spaced; *start != '\0'; ++start)
    {
        if (start != spaced && start[-1] != ' ')
            continue;
        const char *want = q.compact;
        const char *p = start;
        for (; *p != '\0' && *want != '\0'; ++p)
        {
            if (*p == ' ')
                continue;
            if (*p != *want)
                break;
            want++;
        }
        if (*want == '\0' && (*p == '\0' || *p == ' '))
            return 3;
    }
    return -1;
}

struct RankedHit
{
    StoreHit hit;
    int rank;
    int order; // its place in the lists, for ties
};

static int CompareRankedHits(const void *a, const void *b)
{
    const RankedHit *x = (const RankedHit *)a;
    const RankedHit *y = (const RankedHit *)b;
    if (x->rank != y->rank)
        return x->rank - y->rank;
    return x->order - y->order;
}

#define SEARCH_MAX_MATCHES (STORE_GAME_COUNT + XBOX_GAME_COUNT + XBLA_GAME_COUNT + XBLIG_GAME_COUNT)
static RankedHit g_matches[SEARCH_MAX_MATCHES];

int SearchStore(const char *query, StoreHit *out, int maxHits, int *outTotal)
{
    if (outTotal != NULL)
        *outTotal = 0;
    if (query == NULL || out == NULL || maxHits <= 0)
        return 0;

    static SearchQuery q;
    memset(&q, 0, sizeof(q));
    NormaliseForSearch(query, q.spaced, q.compact);
    if (q.compact[0] == '\0')
        return 0;
    for (char *p = q.spaced; *p != '\0' && q.wordCount < 16;)
    {
        q.words[q.wordCount] = p;
        char *space = strchr(p, ' ');
        q.wordCount++;
        if (space == NULL)
            break;
        *space = '\0'; // the words are read as strings from here on
        p = space + 1;
    }
    if (strlen(q.compact) == 8)
    {
        char *end = NULL;
        const unsigned long id = strtoul(q.compact, &end, 16);
        if (end != NULL && *end == '\0')
            q.titleId = id;
    }

    int n = 0, order = 0;
    for (int i = 0; i < STORE_GAME_COUNT; ++i, ++order)
    {
        const int rank = (q.titleId != 0 && kStoreGames[i].titleId == q.titleId) ? 0 : MatchName(q, kStoreGames[i].name);
        if (rank < 0)
            continue;
        RankedHit &m = g_matches[n++];
        m.hit.kind = STORE_HIT_XBOX360;
        m.hit.game = &kStoreGames[i];
        m.hit.arcade = NULL;
        m.rank = rank;
        m.order = order;
    }
    for (int i = 0; i < XBOX_GAME_COUNT; ++i, ++order)
    {
        const int rank = (q.titleId != 0 && kXboxGames[i].titleId == q.titleId) ? 0 : MatchName(q, kXboxGames[i].name);
        if (rank < 0)
            continue;
        RankedHit &m = g_matches[n++];
        m.hit.kind = STORE_HIT_XBOX;
        m.hit.game = &kXboxGames[i];
        m.hit.arcade = NULL;
        m.rank = rank;
        m.order = order;
    }
    for (int set = 0; set < 2; ++set)
    {
        const XblaGame *games = (set == 1) ? kXbligGames : kXblaGames;
        const int total = (set == 1) ? XBLIG_GAME_COUNT : XBLA_GAME_COUNT;
        for (int i = 0; i < total; ++i, ++order)
        {
            // Indie games share one title ID, so it finds none of them.
            const bool byId = (q.titleId != 0 && set == 0 && games[i].titleId == q.titleId);
            const int rank = byId ? 0 : MatchName(q, games[i].name);
            if (rank < 0)
                continue;
            RankedHit &m = g_matches[n++];
            m.hit.kind = (set == 1) ? STORE_HIT_XBLIG : STORE_HIT_XBLA;
            m.hit.game = NULL;
            m.hit.arcade = &games[i];
            m.rank = rank;
            m.order = order;
        }
    }

    qsort(g_matches, n, sizeof(RankedHit), CompareRankedHits);
    if (outTotal != NULL)
        *outTotal = n;
    const int written = n < maxHits ? n : maxHits;
    for (int i = 0; i < written; ++i)
        out[i] = g_matches[i].hit;
    return written;
}

// ---------------------------------------------------------------------------
// The front page's rows
// ---------------------------------------------------------------------------
// The letter pages' filters
// ---------------------------------------------------------------------------

int CatalogTitlesForLetter(char letter, StoreGame *out, int maxGames)
{
    if (out == NULL || maxGames <= 0)
        return 0;

    // A letter's are together, as the table is sorted the way the Store is.
    int count = 0;
    for (int i = 0; i < CATALOG_TITLE_COUNT && count < maxGames; ++i)
    {
        if (letter != STORE_LETTER_ALL && kCatalogTitles[i].letter != letter)
        {
            if (count > 0)
                break;
            continue;
        }
        StoreGame &game = out[count++];
        game.name = kCatalogTitles[i].name;
        game.titleId = kCatalogTitles[i].titleId;
        game.regions = STORE_REGION_WORLD; // it has no region of its own
        game.firstVersion = 0;
        game.versionCount = 0;             // nothing to download
        game.letter = kCatalogTitles[i].letter;
        game.system = STORE_SYSTEM_XBOX360;
    }
    return count;
}

bool StoreGameMissing(const StoreGame &game)
{
    // Every game the Store can download has at least one version.
    return game.versionCount == 0;
}

bool CatalogInfoOf(unsigned long titleId, StoreGameInfo *out)
{
    // Sorted by name, not by title ID, so there's no binary search to do -
    // but it's a few hundred rows, asked about only for a letter's games.
    for (int i = 0; titleId != 0 && i < CATALOG_TITLE_COUNT; ++i)
    {
        if (kCatalogTitles[i].titleId != titleId)
            continue;
        out->titleId = titleId;
        out->ratings = kCatalogTitles[i].ratings;
        out->stars = kCatalogTitles[i].stars;
        out->genre = kCatalogTitles[i].genre;
        out->tags = kCatalogTitles[i].tags;
        return true;
    }
    return false;
}

static char LowerAscii(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

// How long the article a name starts with is, in the generator's order -
// "an apple" isn't "a ".
static int ArticleLen(const char *s)
{
    static const char *const kArticles[] = { "the ", "a ", "an " };
    for (int i = 0; i < COUNT_OF(kArticles); ++i)
    {
        int n = 0;
        while (kArticles[i][n] != '\0' && LowerAscii(s[n]) == kArticles[i][n])
            ++n;
        if (kArticles[i][n] == '\0')
            return n;
    }
    return 0;
}

// A name boiled down the way make_store_titles.py's sort_key does. A name
// longer than the buffer is cut, which only ever reorders two that agree
// that far.
static void StoreSortKey(const char *name, char *out, int outSize)
{
    if (name == NULL)
        name = "";
    name += ArticleLen(name);
    int n = 0;
    for (const char *p = name; *p != '\0' && n < outSize - 1; ++p)
    {
        const char c = LowerAscii(*p);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (c == ' ' && n > 0))
            out[n++] = c;
    }
    while (n > 0 && out[n - 1] == ' ')
        --n;
    out[n] = '\0';
}

int CompareStoreNames(const char *a, const char *b)
{
    char keyA[128], keyB[128];
    StoreSortKey(a, keyA, sizeof(keyA));
    StoreSortKey(b, keyB, sizeof(keyB));
    return strcmp(keyA, keyB);
}

bool StoreGameInfoOf(unsigned long titleId, StoreGameInfo *out)
{
    int lo = 0, hi = STORE_INFO_COUNT - 1;
    while (titleId != 0 && lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (kStoreGameInfo[mid].titleId == titleId)
        {
            *out = kStoreGameInfo[mid];
            return true;
        }
        if (kStoreGameInfo[mid].titleId < titleId)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return false;
}

const char *StoreGenreName(int genre)
{
    return (genre >= 1 && genre <= STORE_GENRE_COUNT) ? TrEnglish(kStoreGenres[genre - 1]) : "";
}

// Redump's codes for them, and the regions whose releases have that one
// language when they list none.
static const struct { const char *code; StringId name; unsigned short regions; } kLanguages[STORE_LANGUAGE_COUNT] =
{
    { "En", STR_LANG_ENGLISH,    STORE_REGION_USA | STORE_REGION_WORLD | STORE_REGION_EUROPE | STORE_REGION_UK |
                          STORE_REGION_AUSTRALIA },
    { "Fr", STR_LANG_FRENCH,     STORE_REGION_FRANCE },
    { "De", STR_LANG_GERMAN,     STORE_REGION_GERMANY },
    { "Es", STR_LANG_SPANISH,    STORE_REGION_SPAIN },
    { "It", STR_LANG_ITALIAN,    STORE_REGION_ITALY },
    { "Ja", STR_LANG_JAPANESE,   STORE_REGION_JAPAN },
    { "Pt", STR_LANG_PORTUGUESE, 0 },
    { "Ru", STR_LANG_RUSSIAN,    STORE_REGION_RUSSIA },
    { "Pl", STR_LANG_POLISH,     0 },
    { "Ko", STR_LANG_KOREAN,     STORE_REGION_KOREA },
    { "Nl", STR_LANG_DUTCH,      0 },
    { "Zh", STR_LANG_CHINESE,    STORE_REGION_CHINA | STORE_REGION_TAIWAN },
};

const char *StoreLanguageName(int language)
{
    return (language >= 0 && language < STORE_LANGUAGE_COUNT) ? Tr(kLanguages[language].name) : "";
}

// One part of a detail, len long: if it's a list of languages - "En, Fr, De"
// - their bits, with LISTED; else 0. Codes not filtered by count toward a
// list but add no bit.
#define LANGUAGES_LISTED 0x80000000UL

static unsigned long LanguagesIn(const char *s, int len)
{
    unsigned long bits = LANGUAGES_LISTED;
    int i = 0;
    for (;;)
    {
        if (i + 2 > len || s[i] < 'A' || s[i] > 'Z' || s[i + 1] < 'a' || s[i + 1] > 'z')
            return 0;
        for (int l = 0; l < STORE_LANGUAGE_COUNT; ++l)
        {
            if (s[i] == kLanguages[l].code[0] && s[i + 1] == kLanguages[l].code[1])
                bits |= 1UL << l;
        }
        i += 2;
        if (i == len)
            return bits;
        if (i + 2 > len || s[i] != ',' || s[i + 1] != ' ')
            return 0;
        i += 2;
    }
}

unsigned long StoreReleaseLanguages(const StoreRelease *release)
{
    if (release == NULL)
        return 0;

    // The detail's parts are joined as make_store_titles.py's MIDDOT.
    static const char kMiddot[] = "  \xC2\xB7  ";
    const int middotLen = (int)sizeof(kMiddot) - 1;

    const char *part = release->detail != NULL ? release->detail : "";
    while (*part != '\0')
    {
        const char *end = strstr(part, kMiddot);
        const int len = end != NULL ? (int)(end - part) : (int)strlen(part);
        const unsigned long listed = LanguagesIn(part, len);
        if (listed != 0)
            return listed & ~LANGUAGES_LISTED;
        part = end != NULL ? end + middotLen : part + len;
    }

    unsigned long bits = 0;
    const unsigned short regions = StoreReleaseRegions(release);
    for (int l = 0; l < STORE_LANGUAGE_COUNT; ++l)
    {
        if (regions & kLanguages[l].regions)
            bits |= 1UL << l;
    }
    return bits;
}

unsigned long StoreGameLanguages(const StoreGame *game)
{
    unsigned long bits = 0;
    const bool folders = StoreReleaseIsFolder(StoreReleaseOf(game, 0)); // first only where it's all there is
    for (int v = 0; game != NULL && v < game->versionCount; ++v)
    {
        const StoreRelease *release = StoreReleaseOf(game, v);
        if (folders || !StoreReleaseIsFolder(release))
            bits |= StoreReleaseLanguages(release);
    }
    return bits;
}

// ---------------------------------------------------------------------------

int StoreRowCount()
{
    return STORE_ROW_COUNT;
}

const char *StoreRowName(int row)
{
    return (row >= 0 && row < STORE_ROW_COUNT) ? TrEnglish(kStoreRows[row].name) : "";
}

int XblaRowCount()
{
    return XBLA_ROW_COUNT;
}

const char *XblaRowName(int row)
{
    return (row >= 0 && row < XBLA_ROW_COUNT) ? TrEnglish(kXblaRows[row].name) : "";
}

int XblaRowGames(int row, const XblaGame **out, int maxGames)
{
    if (row < 0 || row >= XBLA_ROW_COUNT || out == NULL)
        return 0;
    int n = 0;
    for (int i = 0; i < kXblaRows[row].count && n < maxGames; ++i)
    {
        const XblaGame *game = XblaGameByTitleId(kXblaRowGames[kXblaRows[row].first + i]);
        if (game != NULL)
            out[n++] = game;
    }
    return n;
}

int XboxRowCount()
{
    return XBOX_ROW_COUNT;
}

const char *XboxRowName(int row)
{
    return (row >= 0 && row < XBOX_ROW_COUNT) ? TrEnglish(kXboxRows[row].name) : "";
}

int XboxRowGames(int row, StoreGame *out, int maxGames)
{
    if (row < 0 || row >= XBOX_ROW_COUNT || out == NULL)
        return 0;
    int n = 0;
    for (int i = 0; i < kXboxRows[row].count && n < maxGames; ++i)
    {
        if (StoreGameByTitleId(kXboxRowGames[kXboxRows[row].first + i], &out[n]))
            n++;
    }
    return n;
}

const XboxInfo *XboxInfoOf(unsigned long titleId)
{
    int lo = 0, hi = XBOX_INFO_COUNT - 1;
    while (titleId != 0 && lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (kXboxInfo[mid].titleId == titleId)
            return &kXboxInfo[mid];
        if (kXboxInfo[mid].titleId < titleId)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

const IndieInfo *IndieInfoOf(unsigned long key)
{
    int lo = 0, hi = INDIE_INFO_COUNT - 1;
    while (key != 0 && lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (kIndieInfo[mid].key == key)
            return &kIndieInfo[mid];
        if (kIndieInfo[mid].key < key)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

unsigned long ReleaseDateOf(unsigned long key)
{
    int lo = 0, hi = RELEASE_DATE_COUNT - 1;
    while (key != 0 && lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (kReleaseDates[mid].key == key)
            return kReleaseDates[mid].date;
        if (kReleaseDates[mid].key < key)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return 0;
}

int StoreRowGames(int row, StoreGame *out, int maxGames)
{
    if (row < 0 || row >= STORE_ROW_COUNT || out == NULL)
        return 0;
    int n = 0;
    for (int i = 0; i < kStoreRows[row].count && n < maxGames; ++i)
    {
        if (StoreGameByTitleId(kStoreRowGames[kStoreRows[row].first + i], &out[n]))
            n++;
    }
    return n;
}

int StoreCollectionCount()
{
    return STORE_COLLECTION_COUNT;
}

// kStoreCollections is the Collections, then the publishers, then the
// spotlight when there is one: STORE_COLLECTION_ENTRIES counts them all.
int StorePublisherCount()
{
    return STORE_PUBLISHER_COUNT;
}

int StorePublisherCollection(int publisher)
{
    return (publisher >= 0 && publisher < STORE_PUBLISHER_COUNT) ? STORE_COLLECTION_COUNT + publisher : -1;
}

bool StorePublisherStyleOf(int publisher, unsigned long *tint, unsigned long *shade, int logos[2])
{
    if (publisher < 0 || publisher >= STORE_PUBLISHER_COUNT)
        return false;
    const StorePublisherStyle &s = kStorePublisherStyles[publisher];
    *tint = s.tint;
    *shade = s.shade;
    logos[0] = s.logos[0];
    logos[1] = s.logos[1];
    return true;
}

int StoreSpotlightCollection()
{
    const int at = STORE_COLLECTION_COUNT + STORE_PUBLISHER_COUNT;
    return STORE_COLLECTION_ENTRIES > at ? at : -1;
}

const char *StoreCollectionName(int collection)
{
    return (collection >= 0 && collection < STORE_COLLECTION_ENTRIES) ? TrEnglish(kStoreCollections[collection].name) : "";
}

unsigned long StoreCollectionArt(int collection)
{
    return (collection >= 0 && collection < STORE_COLLECTION_ENTRIES) ? kStoreCollections[collection].art : 0;
}

int StoreCollectionGames(int collection, StoreGame *out, int maxGames)
{
    if (collection < 0 || collection >= STORE_COLLECTION_ENTRIES || out == NULL)
        return 0;
    const StoreCollection &c = kStoreCollections[collection];
    int n = 0;
    for (int i = 0; i < c.count && n < maxGames; ++i)
    {
        if (StoreGameByTitleId(kStoreCollectionGames[c.first + i], &out[n]))
            n++;
    }
    return n;
}

// "More like this": of its publisher's games, this many go ahead of the
// rest - and a game rated under three stars isn't much of a suggestion.
#define SIMILAR_SAME_PUBLISHER 4
#define SIMILAR_MIN_STARS      30 // tenths

static bool HasTitle(const StoreGame *games, int count, unsigned long titleId)
{
    for (int i = 0; i < count; ++i)
    {
        if (games[i].titleId == titleId)
            return true;
    }
    return false;
}

// Whether a game is named for Kinect - "Kinect Adventures!", "Kinect Star
// Wars": made for it, where one only tagged Kinect may just support it, as
// Skyrim's voice commands do.
static bool NamedForKinect(unsigned long titleId)
{
    StoreGame game;
    return StoreGameByTitleId(titleId, &game) && game.name != NULL && strstr(game.name, "Kinect") != NULL;
}

// The most rated game like `me` that isn't in out yet - of its publisher's
// alone, with samePublisher - as an index into kStoreGameInfo; -1 for none.
// Like it: the same genre; a Kinect game only for a Kinect game, and one
// made for Kinect only for another; and for a family game, one for the
// family too.
// Which list each kStoreGameInfo entry's game is in - the table holds the
// 360's, the Arcade's and the Original Xbox's, whose ratings aren't
// counted the same way (Xbox Live's against LaunchBox's), and More like
// this keeps to the game's own. Worked out the first time it's asked.
enum InfoKind { INFO_KIND_NONE, INFO_KIND_360, INFO_KIND_XBOX, INFO_KIND_ARCADE };

static int InfoKindOf(unsigned long titleId)
{
    // An indie game's name key (IndieGameKey, 0xED......) is no title ID:
    // not worth two whole lists' search each, for thousands of them.
    if ((titleId & 0xFF000000UL) == 0xED000000UL)
        return INFO_KIND_NONE;
    StoreGame game;
    if (StoreGameByTitleId(titleId, &game))
        return game.system == STORE_SYSTEM_XBOX ? INFO_KIND_XBOX : INFO_KIND_360;
    return XblaGameByTitleId(titleId) != NULL ? INFO_KIND_ARCADE : INFO_KIND_NONE;
}

static unsigned char g_infoKinds[STORE_INFO_COUNT];
static volatile LONG g_infoKindsKnown = 0;

// Half a second on hardware, so the startup thread does it (StoreCatalog.h).
// Asked for before that's done, it's worked out here as well: the same
// answers written twice.
void StorePrepareSimilar()
{
    if (g_infoKindsKnown != 0)
        return;
    for (int k = 0; k < STORE_INFO_COUNT; ++k)
        g_infoKinds[k] = (unsigned char)InfoKindOf(kStoreGameInfo[k].titleId);
    InterlockedExchange(&g_infoKindsKnown, 1);
}

static int InfoKindAt(int i)
{
    StorePrepareSimilar();
    return g_infoKinds[i];
}

static int MostRatedLike(const StoreGameInfo &me, bool meForKinect, bool samePublisher, const StoreGame *out,
                         int count)
{
    const int myKind = InfoKindOf(me.titleId);
    int best = -1;
    for (int i = 0; i < STORE_INFO_COUNT; ++i)
    {
        const StoreGameInfo &g = kStoreGameInfo[i];
        if (g.titleId == me.titleId || g.genre != me.genre || g.stars < SIMILAR_MIN_STARS)
            continue;
        if (InfoKindAt(i) != myKind)
            continue;
        if ((g.tags & STORE_TAG_KINECT) && !(me.tags & STORE_TAG_KINECT))
            continue;
        if ((me.tags & STORE_TAG_FAMILY) && !(g.tags & STORE_TAG_FAMILY))
            continue;
        // A title ID's first half is its publisher's.
        if (samePublisher && (g.titleId >> 16) != (me.titleId >> 16))
            continue;
        if (best >= 0 && g.ratings <= kStoreGameInfo[best].ratings)
            continue;
        if (HasTitle(out, count, g.titleId))
            continue;
        // Last, as it's a lookup: only for one that would do otherwise.
        if ((g.tags & STORE_TAG_KINECT) && !meForKinect && NamedForKinect(g.titleId))
            continue;
        best = i;
    }
    return best;
}

int StoreSimilarGames(unsigned long titleId, StoreGame *out, int maxGames)
{
    if (out == NULL || titleId == 0)
        return 0;

    // The rest of its series - of each collection it's in. Not a
    // publisher's or the spotlight's: those aren't a series.
    int n = 0;
    for (int c = 0; c < STORE_COLLECTION_COUNT; ++c)
    {
        const StoreCollection &col = kStoreCollections[c];
        bool in = false;
        for (int i = 0; i < col.count && !in; ++i)
            in = (kStoreCollectionGames[col.first + i] == titleId);
        for (int i = 0; in && i < col.count && n < maxGames; ++i)
        {
            const unsigned long id = kStoreCollectionGames[col.first + i];
            if (id != titleId && !HasTitle(out, n, id) && StoreGameByTitleId(id, &out[n]))
                n++;
        }
    }

    // Then its genre's, its publisher's few first.
    StoreGameInfo me;
    if (!StoreGameInfoOf(titleId, &me) || me.genre == 0)
        return n;
    const bool meForKinect = NamedForKinect(titleId);
    for (int pass = 0; pass < 2; ++pass)
    {
        const int limit = (pass == 0) ? n + SIMILAR_SAME_PUBLISHER : maxGames;
        while (n < limit && n < maxGames)
        {
            const int best = MostRatedLike(me, meForKinect, pass == 0, out, n);
            if (best < 0 || !StoreGameByTitleId(kStoreGameInfo[best].titleId, &out[n]))
                break;
            n++;
        }
    }
    return n;
}

#ifndef STORE_CATALOG_H
#define STORE_CATALOG_H

// The Store's list of games: the discs in archive.org's Redump collection,
// and some it lacks from another set, compiled in from StoreTitles.h
// (tools/make_store_titles.py). The generator has already gathered the discs
// into games, and each game's discs into versions - a region's Disc 1 and
// Disc 2, which install together - with their labels and sizes, and sorted
// the games by the name shown. This only reads its tables.

#include "StoreTitles.h" // StoreDisc, StoreRelease, StoreGame, STORE_REGION_*, STORE_MAX_*
#include "XboxTitles.h"  // the Original Xbox's, in the same shapes: XBOX_MAX_*

// The archive.org item a disc is in, e.g. "microsoft_xbox360_b_part2".
const char *StoreItemOf(const StoreDisc *disc);

// The A to Z tile that lists every game, for the ...ForLetter calls below.
#define STORE_LETTER_ALL '*'

// The games under one letter tile ('A' to 'Z', or '#'; STORE_LETTER_ALL for
// every one), in the order shown. Only retail games - demos, betas, magazine
// discs and the like aren't listed. Returns how many were written.
int StoreGamesForLetter(char letter, StoreGame *out, int maxGames);

// The same for the Original Xbox games the 360 runs, from XboxTitles.h
// (make_store_titles.py --system xbox). Their StoreGames say
// STORE_SYSTEM_XBOX, and everything below finds their versions and discs
// in that file's tables from it.
int XboxGamesForLetter(char letter, StoreGame *out, int maxGames);

// Whether a disc is an Original Xbox one - installed as one, content type
// 00005000 rather than Games on Demand's 00007000.
bool StoreDiscIsXbox(const StoreDisc *disc);

// Whether a title ID is an Original Xbox game's - one of XboxTitles.h's
// discs. For its tile's banner.
bool IsXboxTitleId(unsigned long titleId);

// Whether an Original Xbox title ID is off Microsoft's backwards
// compatibility list - every disc of it flagged STORE_FLAG_UNLISTED - so
// only the hacked emulators will try it. False for one XboxTitles.h hasn't
// got: a disc or install the Store doesn't know is given the benefit.
bool IsUnlistedXboxTitleId(unsigned long titleId);

// One game by its title ID, any of its discs' - for the featured tiles, and
// a library game's page: the 360's, then the Original Xbox's; of several
// with it, a USA one first, then a World one. False if no game has it.
bool StoreGameByTitleId(unsigned long titleId, StoreGame *out);

// Every game with a title ID - its own, or one of its discs' - up to max,
// the 360's then the Original Xbox's. Usually one: two where one title ID is
// two games (GTA IV and Episodes from Liberty City, 545407F2), split by
// tools/data/store-splits.txt.
int StoreGamesByTitleId(unsigned long titleId, StoreGame *out, int max);

// A game's title IDs, its own first, then any others its discs have: a
// region's or an edition's can be different. Up to max; returns how many.
#define STORE_MAX_TITLE_IDS 16 // seven is the most any has
int StoreGameTitleIds(const StoreGame &game, unsigned long *out, int max);

// The game in the Store's own table with this name and system
// (STORE_SYSTEM_*) - and title ID, where two share a name, as regional
// copies can - or NULL. For the wishlist, which keeps games by name.
const StoreGame *StoreGameNamed(const char *name, unsigned char system, unsigned long titleId);

// The Store front page's rows under its A to Z - Popular, Top rated, a genre
// each - from StoreRows.h (tools/make_store_rows.py).
int StoreRowCount();
const char *StoreRowName(int row);

// A row's games, in order, as StoreGameByTitleId finds them. Returns how
// many were written.
int StoreRowGames(int row, StoreGame *out, int maxGames);

// The Arcade page's rows under its A to Z, the same way.
int XblaRowCount();
const char *XblaRowName(int row);
int XblaRowGames(int row, const struct XblaGame **out, int maxGames);

// The Original Xbox page's, from LaunchBox's ratings and genres
// (tools/make_xbox_info.py), as StoreGameByTitleId finds them.
int XboxRowCount();
const char *XboxRowName(int row);
int XboxRowGames(int row, StoreGame *out, int maxGames);

// An Original Xbox game's details for its page, from the LaunchBox Games
// Database (XboxInfo.h): NULL if it has none.
const struct XboxInfo *XboxInfoOf(unsigned long titleId);

// An indie game's, by its IndieGameKey (CoverArt.h), from the same database
// (IndieInfo.h): NULL if it has none.
const struct IndieInfo *IndieInfoOf(unsigned long key);

// When a game came out, as 20070925 - a year alone as 20070000 - by title ID,
// or an indie game's IndieGameKey; 0 if ReleaseDates.h doesn't know. For the
// Games page's Release date sort.
unsigned long ReleaseDateOf(unsigned long key);

// The front page's Collections - a series each, from StoreCollections.h
// (tools/make_collections.py): its name, the game whose wallpaper is its
// card, and its games oldest first, as StoreGameByTitleId finds them.
int StoreCollectionCount();
const char *StoreCollectionName(int collection);
unsigned long StoreCollectionArt(int collection);
int StoreCollectionGames(int collection, StoreGame *out, int maxGames);

// The publishers, a row of cards under the Collections: publisher's
// collection, for the calls above; -1 out of range.
int StorePublisherCount();
int StorePublisherCollection(int publisher);
// A publisher's card: its colour and its name's, 0xRRGGBB, and the logos of
// PublisherLogos.h on it, -1 for none. False out of range.
bool StorePublisherStyleOf(int publisher, unsigned long *tint, unsigned long *shade, int logos[2]);

// The spotlight over the Collections - "Only on Xbox 360" - as a collection
// the calls above take, though not one of StoreCollectionCount's; -1 for none.
int StoreSpotlightCollection();

// A game page's "More like this": the rest of its series, oldest first, then
// the most rated games of its genre - Kinect ones for a Kinect game and only
// for one, family ones for a family game - with its publisher's few ahead.
// Returns how many were written.
int StoreSimilarGames(unsigned long titleId, StoreGame *out, int maxGames);

// Works out what StoreSimilarGames needs once, ahead of the first call. From
// any thread.
void StorePrepareSimilar();

// One of a game's versions, USA and World first; NULL out of range.
const StoreRelease *StoreReleaseOf(const StoreGame *game, int version);

// A version's discs, in disc order; NULL out of range.
const StoreDisc *StoreReleaseDisc(const StoreRelease *release, int disc);

// The most room a folder game's files take once they're out of its RAR (a ZTM
// one, by its item and file), as measured when the list was made - the RAR
// itself doesn't say before its end. 0 if it isn't known.
unsigned long long StoreUnpackedSize(const char *item, const char *zip);

// Whether a version is the game's files in a RAR (a ZTM archive, see
// make_store_titles.py) rather than its disc: a smaller download, installed
// as a folder game. They're listed after a game's disc versions, and only
// picked by hand - Install and the filters go by the disc versions, unless
// the game has none.
bool StoreReleaseIsFolder(const StoreRelease *release);

// ---------------------------------------------------------------------------
// The letter pages' filters
// ---------------------------------------------------------------------------

#include "StoreRows.h" // StoreGameInfo, STORE_GENRE_COUNT, STORE_TAG_*

// A 360 game's genre, tags and rating, by title ID. False for one the
// catalog hasn't got - and for every Original Xbox game, which it has none
// of.
bool StoreGameInfoOf(unsigned long titleId, StoreGameInfo *out);

// A main genre's shown name: 1 to STORE_GENRE_COUNT, as StoreGameInfo's.
const char *StoreGenreName(int genre);

// The languages filtered by, English first.
#define STORE_LANGUAGE_COUNT 12
const char *StoreLanguageName(int language);

// A version's languages, as bits: 1 << language. What its detail lists -
// "En, Fr, De" - or if it lists none, as Redump leaves them off a release
// with its region's one language, its regions': USA's English, Japan's
// Japanese and so on.
unsigned long StoreReleaseLanguages(const StoreRelease *release);

// Every one of a game's versions' - its disc versions', where it has any, as
// its own regions are: see StoreReleaseIsFolder.
unsigned long StoreGameLanguages(const StoreGame *game);

// A version's regions: every one of its discs', STORE_REGION_*.
unsigned short StoreReleaseRegions(const StoreRelease *release);

// The regions as the Store groups them, for its tiles' tags and its letter
// pages' filter. World is region free: it's tagged USA, and every filter
// lets it through.
#define STORE_REGIONS_USA  (STORE_REGION_USA | STORE_REGION_WORLD)
#define STORE_REGIONS_EUR  (STORE_REGION_EUROPE | STORE_REGION_UK | STORE_REGION_GERMANY | STORE_REGION_FRANCE | \
                            STORE_REGION_SPAIN | STORE_REGION_ITALY | STORE_REGION_AUSTRALIA | STORE_REGION_RUSSIA)
#define STORE_REGIONS_JPN  STORE_REGION_JAPAN
#define STORE_REGIONS_ASIA (STORE_REGION_ASIA | STORE_REGION_KOREA | STORE_REGION_CHINA | STORE_REGION_TAIWAN)

// ---------------------------------------------------------------------------
// The games nobody has uploaded
// ---------------------------------------------------------------------------

#include "CatalogTitles.h" // CatalogTitle, CATALOG_TITLE_COUNT

// A letter's missing games - the retail 360 games the Xbox Live catalog
// lists that no archive.org item has - as StoreGames, so a letter's grid can
// hold them beside the ones it can download. They come out in the same order
// the Store's own do, with no versions (StoreGameMissing) and the regions of
// a region-free game, so no region filter hides them.
int CatalogTitlesForLetter(char letter, StoreGame *out, int maxGames);

// Whether a grid's game is one of those: there's nothing to download.
bool StoreGameMissing(const StoreGame &game);

// A missing game's genre, tags and rating, which come from the catalog
// rather than StoreRows.h. False for a title ID that isn't one.
bool CatalogInfoOf(unsigned long titleId, StoreGameInfo *out);

// Two names in the Store's own order - the generator's sort key: lower
// case, a leading "The", "A" or "An" dropped, punctuation ignored. Negative,
// zero or positive, as strcmp.
int CompareStoreNames(const char *a, const char *b);

// The Xbox Live Arcade and Indie Games lists, from XblaTitles.h and
// XbligTitles.h (tools/make_xbla_titles.py): one RAR a game, in archive.org's
// XBOX_360_XBLA and XBOX_360_XBLIG_1 to _5, sorted by name.
#include "XblaTitles.h"  // XblaGame, XBLA_GAME_COUNT - both lists' games are XblaGames
#include "XbligTitles.h" // XBLIG_GAME_COUNT

enum ArcadeSet
{
    ARCADE_XBLA,
    ARCADE_XBLIG
};

// The most games under one letter of either list.
#define ARCADE_MAX_LETTER_GAMES (XBLIG_MAX_LETTER_GAMES > XBLA_MAX_LETTER_GAMES ? XBLIG_MAX_LETTER_GAMES : XBLA_MAX_LETTER_GAMES)

// Which list a game is from, and the archive.org item its RAR is in.
ArcadeSet ArcadeSetOf(const XblaGame *game);
const char *ArcadeItemOf(const XblaGame *game);

// The games under one letter tile ('A' to 'Z', or '#'; STORE_LETTER_ALL for
// every one), in the order shown. Returns how many were written.
int ArcadeGamesForLetter(ArcadeSet set, char letter, const XblaGame **out, int maxGames);

// The arcade game with this title ID, or NULL - the first, if several share
// it. Not for indie games: they all share one.
const XblaGame *XblaGameByTitleId(unsigned long titleId);

// The game from either list with this RAR name, or NULL.
const XblaGame *ArcadeGameByRar(const char *rar);

// The game from either list with this RAR in this archive.org item, or
// NULL: the PC helper's page names both, and an indie RAR's name can be in
// more than one of the indie items.
const XblaGame *ArcadeGameByItemRar(const char *item, const char *rar);

// The indie game whose package has this file name - its content ID - or
// NULL.
const XblaGame *IndieGameByPackage(const char *fileName);

// The indie game of this name, exactly as listed, or NULL.
const XblaGame *IndieGameByName(const char *name);

// ---------------------------------------------------------------------------
// Search
// ---------------------------------------------------------------------------

enum StoreHitKind
{
    STORE_HIT_XBOX360, // a disc game: game
    STORE_HIT_XBOX,    // an Original Xbox one: game
    STORE_HIT_XBLA,    // arcade
    STORE_HIT_XBLIG    // arcade, an indie game
};

struct StoreHit
{
    StoreHitKind kind;
    const StoreGame *game;  // for the disc games
    const XblaGame *arcade; // for the others
};

// Every list's games whose names have each of the query's words in them -
// ignoring case, spaces and punctuation, so "spiderman" finds Spider-Man and
// "halo3" Halo 3 - or, for eight hex digits, whose title ID it is. Best
// first: the name exactly, then names that start with it, then those with
// each word at a word's start, then the rest; within each, 360 discs,
// Original Xbox, arcade, then indie games, in their lists' order. Returns
// how many were written, at most maxHits; *outTotal, if given, how many
// matched.
int SearchStore(const char *query, StoreHit *out, int maxHits, int *outTotal);

#endif

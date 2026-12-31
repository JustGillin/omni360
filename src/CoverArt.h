#ifndef COVER_ART_H
#define COVER_ART_H

#include <xtl.h> // DWORD

// ---------------------------------------------------------------------------
// Box art for the library and the Store, from Xbox Live or xboxunity.net,
// cached on the hard drive
// ---------------------------------------------------------------------------
//
// Each game's tile is the front of its case art beside one fixed banner - the
// green XBOX 360 strip down the left edge, from Media/Banners/BoxArtBanner.png - which
// makes a square. An Xbox Live Arcade game has its own, from
// Media/Banners/BoxArtBannerXbla.png. The banner is the same on every tile of a kind;
// each cover's own header strip changed design over the console's life, so it
// isn't used.
//
// First choice is Xbox Live's box art, over plain HTTP:
//
//   download.xbox.com/content/images/66acd000-77fe-1000-9115-d802XXXXXXXX/1033/boxartlg.jpg
//       the front alone, 219x300 under a header strip, about 60KB.
//
// It used to be the fallback; it's first because it's a fraction of the work
// to decode and cut - xboxunity's insert is four times the pixels. At the
// size tiles are drawn it's about as sharp; only a game page's big box is a
// touch softer. For a game Xbox Live has no box art for - often a Japan-only
// disc - xboxunity, which needs no account:
//
//   Resources/Lib/CoverInfo.php?titleid=XXXXXXXX
//       a game's covers, as JSON. Each one's CoverID is what the next URL
//       wants; the first one marked Official is used, else the first listed.
//   Resources/Lib/Cover.php?size=large&cid=N
//       the cover itself: the whole case insert - back, spine, front - as a
//       900x600 JPEG of about half a megabyte.
//
// Both are cut to the front the same way. Covers already cached stay as they
// were fetched.
//
// Three worker threads, side by side, look covers up, download them, decode
// and cut them (ImageDecode, not D3DX, so they need no device), and read the
// ones already cached - then put the banner beside each and hand over the
// finished tile, so the UI thread only copies it into a texture:
//
//   game:\Covers\XXXXXXXX.bin   the front of the case, 418x512 ARGB pixels
//   game:\Covers\XXXXXXXX.none2 neither had anything; asked again after a week
//
// Only the front is cached, and the banner put beside it as each cover
// loads, so a new banner never means downloading the covers again.
//
// So the first launch downloads about 60KB a game (half a megabyte where it
// takes xboxunity), and every launch after reads only the cache. A game with no cover, or one that
// couldn't be fetched, keeps its icon tile.

#define COVER_SIZE     512                           // the tile's square, in pixels
#define COVER_BANNER_W 94                            // the banner down its left
#define COVER_FRONT_W  (COVER_SIZE - COVER_BANNER_W) // the front of the case, beside it

// Which case a game's cover comes in - the banner its tile was given - so a
// 3D case can be the right plastic.
#define COVER_CASE_360      0
#define COVER_CASE_ARCADE   1
#define COVER_CASE_XBOX     2
#define COVER_CASE_HOMEBREW 3
#define COVER_CASE_INDIE    4
int CoverCaseKind(unsigned long titleId);

// False if the thread couldn't be created; covers then never arrive.
bool StartCoverArt();

// Waits up to timeoutMs for a download in progress. See StopDownloadQueue.
bool StopCoverArt(DWORD timeoutMs);

// The games to find covers for, in the order to get them - the library's
// order, so the first screenful arrives first. Replaces any earlier list;
// covers already handed over aren't asked for again. The first drawn of them
// are covers a tile was drawn without: those an earlier list had and that
// haven't been started stay, straight after this one's, as a tile asks only
// every so often.
void RequestCoverArt(const unsigned long *titleIds, int count, int drawn = 0);

// A library cover the UI has let go of - its cache keeps only so many - so
// a later RequestCoverArt listing it hands it over again.
void ForgetCoverArt(unsigned long titleId);

// Whether a library cover asked for is still to come: waiting its turn, being
// fetched, or ready to be taken.
bool CoverArtPending(unsigned long titleId);

// How far it is through the last RequestCoverArt list: done of total.
void CoverArtProgress(int *done, int *total);

// ---------------------------------------------------------------------------
// Your own covers
// ---------------------------------------------------------------------------
//
// game:\CustomCovers is yours: Omni360 reads it ahead of any download and
// never clears it, as it may game:\Covers. A file named for a game's cover
// key - its title ID, or a homebrew or indie game's key - is its cover:
//
//   XXXXXXXX.jpg / .png  a picture, up to 2048 pixels a side, cut to the
//                        front as a download is
//   XXXXXXXX.bin         a front already cut, in game:\Covers' format - what
//                        Omni360-cover-maker writes
//
// Change cover (Y on a library game) writes the .bin, from one of
// xboxunity's other covers or a picture of any name put in the folder.
#define CUSTOM_COVER_DIR "game:\\CustomCovers"

// Answered from a list of the folder, so it can be asked for a whole library
// at once; the folder itself only before ReadCustomCovers has been.
bool HasCustomCover(unsigned long key);

// Reads the folder's list, behind the page (Behind.h): at the start, and
// again with each pass over the library, for covers put there over FTP. Asked
// file by file, a library's ~280 lookups took 339 ms on the UI thread with
// the drive busy (b878, 2026-12-22), and one read of the folder there still
// took up to 270 ms (2026-12-31). What Omni360 puts there or takes away
// itself is in the list straight away.
void ReadCustomCovers();

// Waits for the first read, which is a moment at the start and nothing after.
void WaitForCustomCovers();

// Whether a read found the folder different from the list, since last asked:
// which cover each game is drawn by is to be worked out again.
bool CustomCoversChanged();

// Deletes key's files from the folder - the downloaded cover is used again.
// False if one couldn't be deleted.
bool RemoveCustomCover(unsigned long key);

// One of xboxunity's covers for a game, for Change cover's list.
struct CoverChoice
{
    char id[16];       // CoverID, digits only
    bool official;
    int rating;        // 0-5
    char uploader[32];
    char year[8];
};

// Up to max of xboxunity's covers for titleId, best rated first (official
// first among equals); -1 if xboxunity couldn't be asked. Blocks on the
// network.
int ListXboxUnityCovers(unsigned long titleId, CoverChoice *out, int max);

// A cover's front, COVER_FRONT_W x COVER_SIZE ARGB pixels, malloc'd (free
// it), for Change cover to show before it's picked - or NULL:
//  - xboxunity's cover coverId for titleId (blocks on the network);
//  - fileName, a picture in CUSTOM_COVER_DIR;
//  - the one Omni360 downloaded for key, from its cache - what Automatic
//    goes back to. NULL if it hasn't one (yet).
unsigned long *XboxUnityCoverFront(unsigned long titleId, const char *coverId);
unsigned long *CustomPictureFront(const char *fileName);
unsigned long *PictureFileFront(const char *path); // a JPG or PNG anywhere - one picked on a USB drive
unsigned long *PictureBytesFront(const unsigned char *bytes, unsigned long size); // one downloaded, as it came
unsigned long *DownloadedCoverFront(unsigned long key);

// Change cover's other sources, as fronts like those above - NULL where the
// source has no cover for key. The Fronts block on the network.
//  - Xbox Live's box art, for a 360 game's title ID;
//  - MobCat's, for an Original Xbox game (HasMobCatCover says first);
//  - LaunchBox's, for any game in LaunchBoxFronts.h or LaunchBoxCovers.h.
unsigned long *XboxLiveCoverFront(unsigned long key);
bool HasMobCatCover(unsigned long key);
unsigned long *MobCatCoverFront(unsigned long key);
bool HasLaunchBoxCover(unsigned long key);
unsigned long *LaunchBoxCoverFront(unsigned long key);

// xboxunity's number for a homebrew's name, as its search finds it - which
// ListXboxUnityCovers takes as a title ID. 0 if it hasn't the name. Blocks.
unsigned long HomebrewXboxUnityId(const char *name);

// Box art banners (Media/Banners, compiled in by tools/make_box_banner.py):
// the strip down the left of each tile. Each kind of game - COVER_BANNER_KIND_*
// - has a default, the kind's own unless Settings -> Personalize -> Box art banners
// says another; a game can have its own (Y -> Change banner), kept in
// CustomCovers\Banners.txt as "<key> <word>" lines. A banner is a number,
// 0 .. CoverBannerCount() - 1; CoverBannerBuiltIn says each kind's to begin
// with. -1 is "none chosen": the built-in default, or for a game, its kind's.
// UI thread only, but the cover workers read the choices under a lock.
//
// Apps, homebrew, emulators and ports all have homebrew cover keys, made from
// their names; which of the four one is comes from SetCoverBannerKinds, told
// by the shelves it was found on. A key it wasn't told of is homebrew.
#define COVER_BANNER_KIND_360      0
#define COVER_BANNER_KIND_ARCADE   1
#define COVER_BANNER_KIND_XBOX     2
#define COVER_BANNER_KIND_HOMEBREW 3 // the Homebrew page's, and the Store's
#define COVER_BANNER_KIND_INDIE    4
#define COVER_BANNER_KIND_APP      5
#define COVER_BANNER_KIND_EMULATOR 6
#define COVER_BANNER_KIND_PORT     7
#define COVER_BANNER_KIND_COUNT    8
int CoverBannerBuiltIn(int kind); // the banner a kind has until Settings says another
// Which of the homebrew kinds each homebrew key is: the shelves' items. Replaces
// the last list; any thread.
void SetCoverBannerKinds(const unsigned long *keys, const int *kinds, int count);
// Library games drawn by another key than their own - a name's LaunchBox
// cover, or a shared title ID's entry: drawn[i]'s tile takes the banner
// kept by own[i] (its title ID, or its own entry key) and the kind of
// kindOf[i] (its title ID). Replaces the last list; any thread.
void SetCoverBannerAliases(const unsigned long *drawn, const unsigned long *own, const unsigned long *kindOf,
                           int count);
int CoverBannerCount();
const char *CoverBannerWord(int banner); // its word in settings.txt
int CoverBannerByWord(const char *word); // -1 if no banner has it
int CoverBannerMadeFor(int banner);      // the COVER_BANNER_KIND_* it was made for
int CoverBannerKind(unsigned long key);  // which kind a game's tile is
// A banner's upright pixels, COVER_BANNER_W x COVER_SIZE - the disc banner's
// for one that isn't there. malloc'd; NULL if none would decode.
unsigned long *CoverBannerPixels(int banner);

// The bold banners (BoldBanner.h), after the pictures: their words, in the
// language shown, and where they sit (BOLD_ALIGN_*). At start and whenever
// either changes; the tiles need ReloadAllBoxArt after.
#define COVER_BOLD_360      0
#define COVER_BOLD_XBOX     1
#define COVER_BOLD_KINECT   2
#define COVER_BOLD_ARCADE   3
#define COVER_BOLD_INDIE    4
#define COVER_BOLD_HOMEBREW 5
#define COVER_BOLD_APP      6
#define COVER_BOLD_PORT     7
#define COVER_BOLD_EMULATOR 8
#define COVER_BOLD_COUNT    9
void SetCoverBoldBanners(const char *const *words, int align);
// A kind's default, from settings.txt at start and whenever it changes.
void SetCoverBannerDefault(int kind, int banner);
int CoverBannerDefault(int kind); // the banner it shows: never -1
// A game's own, by its cover key; -1 back to its kind's. Saved straight away;
// false if Banners.txt couldn't be written.
bool SetGameCoverBanner(unsigned long key, int banner);
int GameCoverBanner(unsigned long key); // -1 for none of its own
// A tile as it would look - banner beside front (a cover front, or NULL for
// a plain one) - for the pickers' preview. malloc'd COVER_SIZE square.
unsigned long *CoverBannerPreview(int banner, const unsigned long *front);
// The front a game's tile shows: its custom cover, else the one downloaded.
// malloc'd, or NULL.
unsigned long *ShownCoverFront(unsigned long key);

// Change cover's adjusting. A picture that isn't a cover front's shape - a
// SteamGridDB cover at 600x900, a photo - is cut from its middle, which can
// lose a title at its top or foot. While KeepCoverSources is on, the fronts
// cut on this thread (the UI thread, as Change cover loads its rows) keep
// such a picture, shrunk to no more than the front needs, for
// TakeCoverSource to hand over (malloc'd pixels, free them; false when the
// last front cut was a cover's shape already, or a known layout - an insert
// or Xbox Live's box art). AdjustedCoverFront cuts it again: filled, the
// part at position (0 the top or left, 1 the foot or right), or whole, the
// entire picture over a blurred, darker copy of itself, at position along
// the room it leaves. Covers being fetched on other threads are untouched.
struct CoverSource
{
    unsigned long *pixels;
    int w, h;
};
void KeepCoverSources(bool keep);
bool TakeCoverSource(CoverSource *out);
unsigned long *AdjustedCoverFront(const CoverSource &source, bool whole, float position);

// front as key's custom cover: written to CUSTOM_COVER_DIR as <key>.bin.
// False if it couldn't be written.
bool SetCustomCoverFront(unsigned long key, const unsigned long *front);

// The pictures in CUSTOM_COVER_DIR that aren't named for a key - the ones
// to pick from - by file name, sorted. How many.
#define CUSTOM_PICTURE_NAME 64
int ListCustomPictures(char (*names)[CUSTOM_PICTURE_NAME], int max);

// Homebrew - the Apps, Homebrew and Emulators pages' - has no title ID to
// find a cover by: most homebrew executables carry none, and xboxunity files
// homebrew under numbers of its own. So each is asked for by a key made from
// its name, in a range no title ID uses, and the worker searches xboxunity
// for the name. Its tile gets the homebrew banner. HomebrewCoverKey is the
// same for the same name, whatever its case.
unsigned long HomebrewCoverKey(const char *name);
bool IsHomebrewCoverKey(unsigned long key);

// Omni360's own homebrew art, in this repository's art/homebrew folder -
// a folder an app, named by its name's letters and digits in lower case
// ("GamePad 36ster" is gamepad36ster), holding cover.jpg (a case front,
// asked for before xboxunity) and wallpaper.jpg (1280x720, the Store's
// featured tiles). tools/homebrew_art.py makes them. The address of `file`
// for a homebrew key whose name is known; false otherwise.
#define HOMEBREW_ART_URL "https://raw.githubusercontent.com/JustGillin/omni360/master/art/homebrew/%s/%s"
bool HomebrewArtUrl(unsigned long key, const char *file, char *out, size_t outSize);

// What a Store game's cover is asked for by: its title ID, or for one with
// none - or one sharing its title ID with another game, such as GTA IV and
// Episodes from Liberty City (#53) - a key made from its name, in a range no
// title ID uses, which the worker looks for in LaunchBoxCovers.h alone.
unsigned long StoreCoverKey(unsigned long titleId, const char *name);

// The name key of a game LaunchBoxCovers.h lists by name, or 0: what a
// library game that shares its title ID is drawn by, by its own name.
unsigned long ListedNameCoverKey(const char *name);

// An indie game's: every indie game shares XNA's title ID, so each is asked
// for by a key made from its name, which LaunchBoxCovers.h is looked up by.
// 0 when LaunchBox has no cover for that name - the tile is then the indie
// banner with its name on it.
unsigned long IndieCoverKey(const char *name);

// An installed indie game's key in the library, in place of the title ID it
// shares with every other: the same as IndieCoverKey, but never 0, so each
// game is told apart - in Recents, favourites and the like - cover or not.
unsigned long IndieGameKey(const char *name);
bool IsIndieGameKey(unsigned long key);

// A library entry's own cover's key, made from where it is, for an entry
// that shares its title ID with another and has a cover picked for it alone
// (issue #53). Only ever a custom cover: nothing is downloaded for one.
unsigned long EntryCoverKey(const char *packagePath);
// One of those: never a title ID, so nothing is downloaded by it - its
// cover, wallpaper and logo are only the ones you give it.
bool IsEntryCoverKey(unsigned long key);

// The names behind the homebrew keys in the next RequestCoverArt list.
// Replaces any earlier names.
void SetHomebrewCoverNames(const char *const *names, int count);

// The Store's covers, for the tiles on screen: fetched ahead of the
// library's. Replaces any earlier Store list. Unlike the library's, a cover
// asked for again is read again - the Store keeps only the covers it's
// showing, so it may have let one go.
void RequestStoreCoverArt(const unsigned long *titleIds, int count);

// A cover's blurred copy, square: Blurred art tiles stretch it. Made here on
// the workers: on the drawing thread it was 3 ms of every cover's 4.6.
#define COVER_BLUR_SIZE 32

// The Store's tiles are half size: a long letter can't then fill memory.
#define COVER_STORE_SIZE (COVER_SIZE / 2)

struct CoverData
{
    unsigned long titleId;
    unsigned long *pixels; // the tile, side x side ARGB pixels, malloc'd; the caller frees it
    const unsigned long *blurred; // COVER_BLUR_SIZE square, of the front; part of pixels. NULL for the Store's
    int side;              // COVER_SIZE, or COVER_STORE_SIZE for the Store
    bool forStore;         // asked for by RequestStoreCoverArt
};

// The next tile ready to draw, if there is one. The UI thread calls this.
bool TakeCoverData(CoverData *out);

// ---------------------------------------------------------------------------
// Spines
// ---------------------------------------------------------------------------
//
// The real spine of a game's case, for the side of a 3D case: a 360 disc's
// or an Original Xbox game's - Arcade, indie games and homebrew never came in
// one. Its own worker, asked only for the cases drawn turned, so nobody who
// never sees a spine downloads one:
//
//   LaunchBox's Box - Spine, from LaunchBoxSpines.h, first: the spine alone,
//       usually 50-100 KB.
//   Else, for a 360 game, cut from xboxunity's case insert - the same one a
//       cover falls back to - between the back and the front.
//
//   game:\Covers\XXXXXXXX.spine    SPINE_W x SPINE_H ARGB pixels, the cap at
//                                  the top, the side by the front at the right
//   game:\Covers\XXXXXXXX.nospine  neither had one; asked again after a week
#define SPINE_W 32
#define SPINE_H 512

// Whether a game could have a real spine: a 360 disc's or an Original Xbox
// game's title ID.
bool CouldHaveSpine(unsigned long titleId);

// A spine wanted now. The UI thread calls this as it draws; asking again
// while it's being fetched does nothing.
void RequestSpineArt(unsigned long titleId);

struct SpineData
{
    unsigned long titleId;
    unsigned long *pixels; // SPINE_W x SPINE_H ARGB, malloc'd - or NULL: it has none
};

// The next spine finished, if there is one. The UI thread calls this.
bool TakeSpineData(SpineData *out);

// A whole case insert - back, spine and front, about 3:2, as xboxunity's
// and Aurora's covers are - put in the cache as if it had been downloaded:
// its front as the game's cover, and for a 360 disc game its spine. Only
// where there's no cover cached yet, unless replace. Takes image (malloc'd ARGB) and frees
// it. True if the cover was written.
bool ImportCoverInsert(unsigned long key, unsigned long *image, int w, int h, bool replace);
bool HasCachedCover(unsigned long key);

#endif

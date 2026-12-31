#ifndef STORE_ART_H
#define STORE_ART_H

#include <xtl.h> // DWORD

// ---------------------------------------------------------------------------
// The Store's artwork and details, from Xbox Live, cached on the drive
// ---------------------------------------------------------------------------
//
// The marketplace still serves every game's images by title ID, over plain
// HTTP only:
//
//   http://download.xbox.com/content/images/66acd000-77fe-1000-9115-d802XXXXXXXX/1033/
//       background.jpg   1280x720, the dashboard's wallpaper for the game
//       screenlgN.jpg    1000x562 screenshots, numbered as the catalog lists them
//
// and the catalog its details - synopsis, developer, genre, rating - from
// catalog.xboxlive.com's FindGames query, also over HTTP (HTTPS there needs
// a root the app doesn't carry).
//
// A worker thread fetches what the Store asks for and keeps each file as it
// came, in game:\Store - XXXXXXXX.bg.jpg, XXXXXXXX.s1.jpg, XXXXXXXX.cat.xml.
// Images are decoded here too (ImageDecode, which needs no device) - a
// screenshot to half size - so the UI thread (GameListUI's PumpStoreArt)
// only copies the pixels into a texture; details are parsed here. A game
// the marketplace has nothing for gets a .none marker, asked again after a
// week, like the covers.

// Which image. Screenshots are STORE_ART_SCREEN + the number the catalog
// gives them, 1 up.
typedef int StoreArtKind;
#define STORE_ART_BACKGROUND 0
#define STORE_ART_SCREEN     100
// The same screenshot at its own size, for the full-screen viewer - the page's
// are halved. Read from the same saved file.
#define STORE_ART_SCREEN_FULL 200
// A game's wallpaper at a library tile's size, for the Wide tiles: the same
// file as STORE_ART_BACKGROUND, scaled down to just cover this - a grid of
// them costs what one wallpaper does.
#define STORE_ART_TILE   300
#define STORE_TILE_ART_W 384
#define STORE_TILE_ART_H 216
// A game's logo on nothing, from LaunchBox (LaunchBoxLogos.h), for the Card
// tiles to lay over their wallpaper: kept with its alpha, scaled to fit this.
#define STORE_ART_LOGO   400
#define STORE_LOGO_W     400
#define STORE_LOGO_H     200

// Whether LaunchBox has a logo for a title.
bool HasLaunchBoxLogo(unsigned long titleId);
#define STORE_MAX_SCREENSHOTS 4

// False if the thread couldn't be created; art then never arrives.
bool StartStoreArt();

// Waits up to timeoutMs for a download in progress.
bool StopStoreArt(DWORD timeoutMs);

// Asks for one image. Asking again for one handed over already reads it
// again, from the cache - the UI lets images go when it has too many - so
// ask once each time a page opens, not every frame.
void RequestStoreArt(unsigned long titleId, StoreArtKind kind);

// A picture's colours, for behind a page: shrunk to this and blurred, its
// bright parts brought down so text reads over any of it.
#define SOFT_ART_W 64
#define SOFT_ART_H 36
void SoftenArt(const unsigned long *pixels, int width, int height, unsigned long *out);

struct StoreArtData
{
    unsigned long titleId;
    StoreArtKind kind;
    unsigned long *pixels; // width x height ARGB pixels, malloc'd; the caller frees it
    int width, height;
    unsigned long soft[SOFT_ART_W * SOFT_ART_H]; // a wallpaper's (STORE_ART_BACKGROUND), SoftenArt's
};

// The next image ready, if there is one. The UI thread calls this.
bool TakeStoreArt(StoreArtData *out);

// True while an image asked for is still on its way - waiting its turn,
// being fetched or decoded, or ready to take. False once it's been taken,
// or the worker gave up on it: the marketplace has nothing, or it couldn't
// be reached.
bool StoreArtPending(unsigned long titleId, StoreArtKind kind);

// Whether a title is known to have none of a kind of art: the marketplace
// said so lately, or it's a kind of game with nowhere to get it from. False
// for one never asked for. Reads a file's attributes or two.
bool StoreArtMissing(unsigned long titleId, StoreArtKind kind);

// Whether LaunchBox has a wallpaper picked for a title - the only wallpaper
// an Original Xbox game can have, as the marketplace has none of theirs.
bool HasLaunchBoxBackground(unsigned long titleId);

// ---------------------------------------------------------------------------
// Your own wallpaper and logo - Change background and Change logo (#45)
// ---------------------------------------------------------------------------
//
// game:\CustomArt is yours, as game:\CustomCovers is: a game's wallpaper is
// XXXXXXXX.bg.jpg (or .png) and its logo XXXXXXXX.logo.png (or .jpg), named
// for its cover key - its title ID, or a homebrew or indie game's key. Read
// ahead of anything downloaded, wherever that art is shown: Home, the game
// page, the Wide and Card tiles. A logo keeps its transparency.
#define CUSTOM_ART_DIR "game:\\CustomArt"
#define CUSTOM_ART_MAX_BYTES (8 * 1024 * 1024)

// Whether key has its own wallpaper (logo false) or logo. From a list read
// once and kept by SetCustomArt, so it's cheap enough to ask every frame.
// The UI thread's.
bool HasCustomArt(unsigned long key, bool logo);

// A library entry's own key (CoverArt.h's EntryCoverKey) for one sharing
// its title ID with another (#77): its wallpaper and logo are yours if you
// gave it some, else its title's - which this says. Set by the library each
// time it assigns its keys; ArtFallbackFor gives key itself when it has none.
void ClearArtFallbacks();
void SetArtFallback(unsigned long entryKey, unsigned long titleId);
unsigned long ArtFallbackFor(unsigned long key);

// bytes - a JPG or PNG as it is - as key's own wallpaper or logo; NULL
// removes it, and the downloaded one is used again. False if it couldn't be
// written or removed.
bool SetCustomArt(unsigned long key, bool logo, const unsigned char *bytes, unsigned long size);

// A picture already decoded, as ARGB, as key's own wallpaper. Takes pixels.
bool SetCustomWallpaper(unsigned long key, unsigned long *pixels, int w, int h);

// The pickers' choices, as the file's bytes, malloc'd (free them), or NULL
// where there's none:
//  - what was downloaded for it, from the cache - what Automatic goes back to;
//  - Xbox Live's wallpaper, for a 360 game's title ID (blocks on the network);
//  - LaunchBox's wallpaper or logo, where it has one (blocks on the network);
//  - a picture anywhere - one picked on a USB drive.
unsigned char *DownloadedArtBytes(unsigned long key, bool logo, unsigned long *outSize);
unsigned char *XboxLiveBackgroundBytes(unsigned long key, unsigned long *outSize);
unsigned char *LaunchBoxArtBytes(unsigned long key, bool logo, unsigned long *outSize);

// Change background's LaunchBox choices for key: its fanart, then its
// gameplay screenshots (LaunchBoxArt.h, up to four of each) - or, for a game
// that table hasn't got, the wallpaper and screenshots the Store shows for
// it - as file names on images.launchbox-app.com, *screenshot saying which
// each is. How many were written.
#define LAUNCHBOX_FILE_NAME 64
int LaunchBoxBackgroundChoices(unsigned long key, char (*files)[LAUNCHBOX_FILE_NAME], bool *screenshot, int max);

// One of those, as the file's bytes (blocks on the network); NULL if it
// can't be had.
unsigned char *LaunchBoxImageBytes(const char *file, unsigned long *outSize);

// Change background's Wallhaven choices: wallhaven.cc searched for query (a
// game's name), among pictures tagged "video games" - else, with none, for
// its series (before a subtitle, without a sequel's number) - safe for work
// only, screen-shaped and at least 1280x720, most relevant first, none too
// big to keep - as each picture's address,
// written to urls (blocks on the network; no key needed). How many.
// WallhavenImageBytes fetches one of them, as LaunchBoxImageBytes does.
#define WALLHAVEN_URL_LEN 96
int WallhavenSearch(const char *query, char (*urls)[WALLHAVEN_URL_LEN], int max);
unsigned char *WallhavenImageBytes(const char *url, unsigned long *outSize);

// SteamGridDB (steamgriddb.com): community covers ("grids", 600x900 only:
// 660x930 would be cut as Xbox Live's box art is, its top taken off), wide
// banners ("heroes", for a background) and logos, for anyone who has
// given Omni360 a key of their own - its API takes nothing without one. A
// game is found by name, its pictures by the game's number there: static
// ones only, none marked adult or as a joke, none too big to keep.
// SteamGridSearch writes each picture's address to urls, most liked first,
// and says how many (blocks on the network). SteamGridCheckKey asks it
// whether apiKey is good: 1 it is, 0 it was refused, -1 it couldn't be
// asked. SteamGridImageBytes fetches a picture, as LaunchBoxImageBytes does.
#define STEAMGRID_URL_LEN 112
#define STEAMGRID_KEY_LEN 64
enum SteamGridArt
{
    STEAMGRID_COVER,
    STEAMGRID_BACKGROUND,
    STEAMGRID_LOGO
};
int SteamGridSearch(const char *apiKey, const char *name, SteamGridArt art, char (*urls)[STEAMGRID_URL_LEN], int max);
int SteamGridCheckKey(const char *apiKey);
unsigned char *SteamGridImageBytes(const char *url, unsigned long *outSize);
unsigned char *PictureFileBytes(const char *path, unsigned long *outSize);

// A picture from anywhere - a USB stick, say - copied into destDir, for
// Edit Home's pictures: as it is if Home can open it (a JPG or PNG up to
// 2560 a side), else shrunk to fit 1024 and saved as a PNG, see-through
// kept. Named as it was, with " (2)" and so on if that's taken. outName is
// its name in destDir. False if it won't decode or can't be written.
bool ImportPicture(const char *srcPath, const char *destDir, char *outName, size_t outSize);

// A profile's own picture for Who's playing today? and Home, kept in
// game:\Avatars\<offline XUID>.png, cropped square and scaled to 256x256 so
// it stays sharp at that size. Save crops and writes one; Remove goes back
// to the Xbox gamer picture; HasCustomAvatar is cheap enough per frame's
// builder; Load hands back malloc'd 0xAARRGGBB pixels (free them).
#define AVATARS_DIR "game:\\Avatars"
#define AVATAR_PICTURE_SIZE 256
bool HasCustomAvatar(unsigned long long xuid);
bool LoadCustomAvatar(unsigned long long xuid, unsigned long **pixels, int *w, int *h);
bool SaveAvatarPicture(unsigned long long xuid, const char *srcPath);
// Writes a ready 256x256 PNG (a stock avatar from BuiltInAvatars.h) as the
// profile's custom avatar without re-encoding it.
bool SaveAvatarPng(unsigned long long xuid, const unsigned char *png, unsigned long size);
bool RemoveAvatarPicture(unsigned long long xuid);

// A game's catalog entry, as the game page shows it. Strings are UTF-8 and
// may be empty.
struct StoreDetails
{
    unsigned long titleId;
    char developer[64];
    char publisher[64];
    char genre[96];          // "Shooter", or "Action & Adventure, Shooter"
    char description[1200];  // the catalog's short one
    char players[96];        // "1-4 players  ·  online 2-16  ·  system link 2-8"
    float rating;            // 0..5; 0 for none
    unsigned long ratings;   // how many
    int screenshots[STORE_MAX_SCREENSHOTS]; // their numbers, for STORE_ART_SCREEN + n
    int screenshotCount;
};

enum StoreDetailsState
{
    STORE_DETAILS_UNKNOWN,  // not asked for
    STORE_DETAILS_LOADING,
    STORE_DETAILS_READY,
    STORE_DETAILS_NONE      // the catalog has no entry, or couldn't be reached
};

// Asks for a game's details, ahead of any images waiting.
void RequestStoreDetails(unsigned long titleId);

// The language game pages' details are asked for in, as an Xbox Live locale
// ("fr-FR"); see XboxLocaleForLanguage in Strings.h. Details already fetched
// are forgotten, and each language is cached on its own.
void SetStoreLocale(const char *locale);

// Where a game's details have got to; out is filled in when they're ready.
StoreDetailsState GetStoreDetails(unsigned long titleId, StoreDetails *out);

// The Xbox Live catalog's name is blocked this session - DashLaunch's
// livestrong - so a game without a cached entry has no details to wait for.
bool StoreCatalogBlocked();

// The game's own 64x64 icon, as a PNG, from Xbox Live's title image service
// (image.xboxlive.com, plain HTTP) - for a Games on Demand package's
// thumbnail, which the dashboard and Aurora show. Blocks, so only from a
// worker. False if there's none, it's over capacity, or it isn't a PNG.
bool FetchTitleIcon(unsigned long titleId, unsigned char *out, unsigned long capacity, unsigned long *outSize);

#endif

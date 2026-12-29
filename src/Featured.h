#ifndef FEATURED_H
#define FEATURED_H

#include <stddef.h> // size_t

// ---------------------------------------------------------------------------
// The Store's featured games
// ---------------------------------------------------------------------------
//
// (The featured homebrew is further down.)
//
// Chosen by featured.json in the repository, so they change without a new
// release - and mostly without anyone changing that either:
//
//   {
//     "events": [
//       { "from": "2026-10-05", "to": "2026-10-12", "label": "Gears of War: E-Day is out",
//         "games": ["4D5307D5", "4D53082D", "4D5308AB"] }
//     ],
//     "rotation": [
//       ["4D5307E6", "545407D8", "4D530AA4"],
//       ...
//     ]
//   }
//
// An event's games - one to five - are featured from its first day to its last,
// inclusive; otherwise the week picks the next set from the rotation, so it
// changes by itself every Monday. Only games the Store has count - a set
// with a title ID it doesn't know is passed over - and with nothing usable,
// the built-in three stand.
//
// Today is GitHub's date, from its reply, so a console clock that's wrong
// can't start an event early. The file is kept in game:\Store, so offline
// the last one fetched is used, with the console's clock.

// The same file can carry a notice, shown on the Queue page while it runs:
//
//   "notice": { "from": "2026-11-06", "to": "2026-11-13",
//               "text": "archive.org is slow for everyone today." }
//
// For what isn't any one download's fault and isn't worth a release -
// archive.org having a bad day, most of all, which otherwise reads as the
// app being broken. from and to are optional and inclusive; without them
// the notice stands until it's taken out of the file. A dated one says
// nothing while the day isn't known, rather than guess.
#define NOTICE_MAX 200

#define FEATURED_MAX_GAMES 5

struct FeaturedSet
{
    unsigned long titleIds[FEATURED_MAX_GAMES];
    int count;      // 1 to FEATURED_MAX_GAMES
    char label[64]; // over the tiles; "Featured" unless an event names itself
};

// Reads the kept file, then asks GitHub for the latest on a thread of its own.
// Returns at once.
void StartFeatured();

// Today's set. changeCount goes up each time it changes - the fetch finishing
// - so the Store can ask for the new games' wallpapers.
void GetFeatured(FeaturedSet *out, unsigned long *changeCount);

// Today's notice, or "" if there is none. Safe before StartFeatured.
void GetServiceNotice(char *out, size_t outSize);

// ---------------------------------------------------------------------------
// The Store's featured homebrew
// ---------------------------------------------------------------------------
//
// The Homebrew page's Featured row: homebrew from creators who said yes to
// it, published as GitHub Releases rather than in the ConsoleMods repo. The
// same file lists them, so one can be added without a release:
//
//   "homebrew": [
//     { "name": "Tube360", "repo": "revive360/tube360", "asset": "-xbox360.zip",
//       "folder": "Tube360", "kind": "app", "author": "revive360",
//       "description": "YouTube on the Xbox 360..." }
//   ]
//
// Each installs from its repo's latest release - so it's never a version
// behind - the file attached to it whose name ends with "asset": a .zip or a
// .7z with everything in it, in one folder or none. It unpacks into "folder"
// under its kind's folder ("app", "homebrew" or "emulator"), as the
// ConsoleMods repo's do. Only release files on github.com are taken.
//
// The releases are asked for when the Homebrew page first opens, not at
// start, so a console that never opens it never asks.
// A third list, "pc_ports", is ports made on a PC from your own copy of the
// game (God of War Collection's installer, Isaac's converter): no Install,
// only "pc_steps", what to do, and they're installed once their folder is in
// Ports - or with "installs": true, Install for the release's console part
// (GTA 2's default.xex) and the steps for the game's files to add to it.
// A fourth, "listed_ports", is every port with nothing to install yet (only
// its source, or a build its maker hasn't posted): shown with a NO RELEASE
// pill, its description and its maker's page - never a repost's - so the
// Ports page lists every port there is. 0.45.0 and older don't read it, so never offer one's converter as
// if it were the port.
// A listed port may have a "copy": a build someone other than its maker
// shares (Tokyo Games' site), behind link shorteners only a person can get
// through. Its "by", "post" (their page for it), "unpack" (the zip's folder
// that is the port) and "note" (its language, say). Get it from them shows
// a QR code for a phone page that opens the post, and takes the MediaFire
// address the shortener ends on; the console reads the file's link from
// that page itself and installs it as any port (downloadFile.h). Nothing of
// it is hosted, and the page says it isn't an official release. Older apps
// ignore "copy" and show the port as listed.
#define FEATURED_HOMEBREW_MAX 160 // the homebrew and the ports together; about 5 KB each (0.45.0 and older: 64)

enum FeaturedRelease
{
    FEATURED_RELEASE_NOT_ASKED,
    FEATURED_RELEASE_ASKING,
    FEATURED_RELEASE_FOUND,
    FEATURED_RELEASE_FAILED,  // GitHub couldn't be asked - worth asking again
    FEATURED_RELEASE_NO_FILE  // the latest release has no file that matches "asset"
};

// One file of a port's game. Most games are one; Killer Instinct's two
// arcade boards are four (a zip and a disc each), and Ridge Racer
// Collection's three games and two chips are six MAME zips. 0.45.0 and
// older read four, and leave a port with more out.
#define PORT_GAME_FILES_MAX 8

struct PortGameFile
{
    char url[300];    // the zip of it, or the file itself, under https://archive.org/download/
    char types[24];   // which of its files: ".z64", ".iso", ".bin;.cue"
    char saveAs[48];  // the first type's file under this name; its own if empty. A bare
                      // file's may be in one folder of the port's: "roms\vf.zip"
    unsigned long size; // the first type's file's size, or 0 for any
    unsigned long crc;  // its CRC-32, or 0 for any: the version the port needs
    unsigned long long zipSize; // the download's, for the details and the space it needs; 0 if not known
};

// A port released as several loose files rather than one archive (Plants
// vs. Zombies 2: its .xex and three .pak files): "files" names them, in the
// order they're fetched, and each is taken from the newest release that has
// it - such a maker puts only what changed in each release, as its own
// updater expects. Each is saved as it is. One with "files" has no "asset",
// so 0.45.0 and older leave it out. As many as HOMEBREW_MAX_URLS.
#define PORT_FILES_MAX 4

struct FeaturedHomebrew
{
    char name[64];
    char author[64];
    char description[600];
    char repo[96];   // "owner/name"
    char asset[48];  // how the file's name ends
    char folder[64];
    int kind;        // HomebrewKind

    // A port's (kind HOMEBREW_KIND_PORT, the file's "ports" list), empty for
    // the rest. A port plays a game it doesn't come with: the game is
    // fetched from Internet Archive with it and unzipped beside it.
    char unpack[48];      // the release zip's folder that is the port; folder's own name if empty
    char xex[48];         // "xex": the .xex to start when it has several; empty for the usual choice
    char gameName[96];    // "Ocarina of Time (USA) (Rev 2)", as the details name it
    union
    {
        PortGameFile games[PORT_GAME_FILES_MAX]; // the game's files, in the order they're fetched;
                                                 // a listed port's copy's too ("copy": {"game"})
        // A PC port's instead: it has no game to fetch, so it shares its
        // room rather than make every entry bigger.
        struct
        {
            char steps[1000]; // a PC port's "pc_steps": what to do, a line a step
        } pc;
    };
    char page[200];       // a listed port's "page": its maker's, where to follow it
    int gameCount;        // 0 for a port that brings its own
    bool pcRequired;      // from "pc_ports": made on a PC, so pc.steps instead of Install...
    bool pcInstalls;      // ...or "installs": Install brings the console's part (its asset, as
                          // any port's), and pc.steps say what to add from the game on a PC
    bool listed;          // from "listed_ports": no release to install yet, only page
    char copyBy[32];      // a listed port's "copy": who built it ("Tokyo Games"); empty for none...
    char copyPost[200];   // ...their page for it, which the phone opens
    char copyNote[120];   // ...and what to know first ("Its text is in Brazilian Portuguese."); may be empty
    bool pcUsb;           // a PC port's "usb": it plays from the USB drive its steps make, not Ports
    char files[PORT_FILES_MAX][32];     // "files": its release's loose files; none for one asset
    int fileCount;
    char fileTags[PORT_FILES_MAX][32];  // the release each comes from, once asked...
    unsigned long long fileSizes[PORT_FILES_MAX]; // ...and its size

    // From the latest release, once asked.
    int release;     // FeaturedRelease
    char version[48];
    char published[12]; // "2026-12-05"
    char url[256];
    unsigned long long size;
    // A port on Internet Archive (its "url", with no repo) has these from
    // the file itself, and is FEATURED_RELEASE_FOUND from the start.
};

// The featured homebrew, in the file's order. How many. changeCount goes up
// each time the list or a release changes.
int GetFeaturedHomebrew(FeaturedHomebrew *out, int max, unsigned long *changeCount);

// Asks GitHub for each one's latest release, on a thread of its own, after
// the file's fetch is done. Once a session - again only if GitHub couldn't be
// reached. Returns at once.
void LookUpFeaturedHomebrew();

// A port's game, noted in its folder (Omni360-game.txt) once it's in: the
// URL it came from. Some ports turn the game into files of their own on
// their first start and delete it - Crash Team Racing's .bin and .cue become
// an assets folder - so the note, not the file, says it's there. A port
// that later wants another version (another URL) takes the game again.
// A game of several files is noted by its first file's URL, once they're
// all in.
void NotePortGame(const char *folder, const char *gameUrl);
bool PortGameNoted(const char *folder, const char *gameUrl);

#endif

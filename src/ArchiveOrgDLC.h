#ifndef ARCHIVE_ORG_DLC_H
#define ARCHIVE_ORG_DLC_H

#include <string>
#include <vector>

#include "downloadFile.h" // DownloadProgressFn, for DownloadDlcMember's progress callback
#include "RarUnpack.h"    // RarHeaderCopy

// Every file in msx360gcdlc is marked "private":"true" in its own metadata,
// and a real, fully anonymous (no cookies at all) request to its /download/
// URL confirmed this: a bare "401 Authorization Required" straight from
// nginx at the storage node, before any archive.org application code even
// runs - so SOME form of real authentication is genuinely required here,
// this isn't optional.
//
// This originally drove a from-scratch email/password login (POST
// /account/login, scrape the Set-Cookie session out of the response). That
// turned out to be built on the wrong endpoint entirely - archive.org's
// actual login is a JS SPA hitting a JSON API (/services/account/login/)
// with a CSRF token fetched from /services/csrf-token, whose exact request
// shape lives in a lazily-loaded JS chunk that was never worth fully
// reverse-engineering - and its login page's Content-Security-Policy
// references Google reCAPTCHA, so a scripted login could get bot-gated in a
// way a console app has no way to solve anyway.
//
// IAS3 (archive.org's official S3-like API, documented at
// archive.org/services/docs/api/ias3.html) sidesteps all of that: a
// permanent access key + secret key pair (fetched once, by the user, in a
// real logged-in browser at archive.org/account/s3.php - the exact
// mechanism archive.org's own "ia" CLI tool uses) sent as a single
// "Authorization: LOW <access>:<secret>" request header. No cookies, no
// CSRF, no session expiry, nothing to reverse-engineer further, and it
// authenticates the same private-item downloads a logged-in browser session
// does.
#define IAS3_AUTH_HEADER_MAX 160

// The two archive.org items DLC packs and title updates live in. Named here so
// the PC helper's /fetch (PcHelper.h, issue #40) asks for the same files the
// downloader reads.
#define AO_DLC_ITEM "msx360gcdlc"
#define AO_TITLE_UPDATE_ITEM "microsoft_xbox360_title-updates"

// Formats "Authorization: LOW <access>:<secret>\r\n" into outHeader (at
// least IAS3_AUTH_HEADER_MAX bytes). Returns false if the keys don't fit.
bool BuildIas3AuthHeader(const std::string &accessKey, const std::string &secretKey,
                        char *outHeader, unsigned long long outHeaderSize);

// Whether the most recent keyed call - ListDlcMembers, DownloadDlcMember or
// DownloadTitleUpdate - failed because archive.org refused the keys (HTTP 401
// or 403), as opposed to a network error, a missing file or anything else.
// Each of those calls clears it on entry.
//
// This exists because the search itself doesn't use the keys - metadata is
// public - so wrong keys only surface once a download starts, and until
// this they surfaced as "could not read pack" or "archive.org may not serve
// this file", neither of which points at the keys.
bool ArchiveOrgKeysRejected();

// Free space on the drive holding `path` (anything starting "Hdd1:", "Usb0:"
// ...). False if it can't be found out, in which case callers shouldn't block
// a download over it.
bool DriveFreeSpace(const std::string &path, unsigned long long *outFree);

// Whether the most recent DownloadDlcMember / DownloadTitleUpdate failed for
// lack of disk space - refused up front, or run out of mid-transfer - and if
// so, how much the file needed and how much the drive had. Cleared on entry to
// each. A full drive used to surface only as a disk write error in the log,
// under a generic "download failed" on screen.
//
// Threading: both of these are plain module state, not per-call results. That
// is safe only because ListDlcMembers, DownloadDlcMember and
// DownloadTitleUpdate are all called from ONE thread - the one doing the
// downloads - and that thread reads the answer straight after its own call.
// The searches (FindDlcRarFilenames, FindTitleUpdates) and CheckArchiveOrgKeys
// never touch either, so they're fine to run on another thread. Calling any of
// the three keyed functions from a second thread would break this.
//
// In practice that one thread is the download worker (DownloadQueue.cpp).
//
// The searches have a rule of their own: they share a session cache of each
// collection's listing (see ItemListingJson), unlocked, so FindDlcRarFilenames
// and FindTitleUpdates must also stay on one thread - the search worker
// (SearchWorker.cpp).
bool ArchiveOrgDiskFull(unsigned long long *outNeeded, unsigned long long *outFree);

// Whether the most recent DownloadDlcMember refused its file as too big:
// compressed in its RAR and over 1 GiB, which archive.org's extraction never
// delivers whole to a console (see EXTRACTED_SIZE_LIMIT in ArchiveOrgDLC.cpp).
// Cleared on entry; same one-thread rule as ArchiveOrgDiskFull.
bool ArchiveOrgDlcTooLarge();

enum KeyCheckResult
{
    KEYS_ACCEPTED,  // archive.org says these keys are valid
    KEYS_REJECTED,  // archive.org says they are not
    KEYS_UNCHECKED  // no usable answer - offline, TLS failure, unexpected reply
};

// Asks archive.org whether authHeader's keys are valid, via its S3 service's
// check_auth endpoint - the same check archive.org's own "ia" tool makes. One
// small request, answered with {"authorized": true|false, ...}.
//
// On KEYS_REJECTED, outReason (if non-NULL) receives archive.org's own
// explanation, e.g. "The AWS Access Key Id you provided does not exist in our
// records." - worth showing, since it can say which of the two keys is wrong.
KeyCheckResult CheckArchiveOrgKeys(const char *authHeader, char *outReason, size_t outReasonSize,
                                   void printFunction(const char *_format, ...));

// STFS content types, from the Free60 wiki's STFS page. A DLC pack's members
// are laid out as {TitleID}\{ContentType}\{ContentID}, so the middle path
// segment says what each member actually is - and the same values name the
// folders content sits in on the console itself.
//
// Confirmed against a real pack: Sonic Generations' DLC archive holds twelve
// members, eleven of which are avatar items rather than game content.
#define STFS_CONTENT_MARKETPLACE  0x00000002UL // Marketplace Content - real DLC
#define STFS_CONTENT_AVATAR_ITEM  0x00009000UL // Avatar Item - clothing/props, not game content
#define STFS_CONTENT_TITLE_UPDATE 0x000B0000UL // Title Update - the folder lowercase "tu..." updates install to

// One matched DLC file discovered inside an archive.org item's RAR, with the
// internal member path we want to fetch (see FindDlcMemberPaths).
//
// Some archives keep the TitleID\ContentType\ContentID folders under one of
// their own - every Xbox Live Arcade RAR does, the game's name - so where a
// member installs is the path from its TitleID folder on: see
// DlcMemberDestination.
struct DlcMember
{
    char internalPath[512]; // e.g. "415607FF/00000002/66632C72BEC2A85B643F365E76BA3B2D68F7D0AF41"
    char contentPath[96];   // where it installs, under the content folder: "415607FF\00000002\66632C72..."
    unsigned long packSize;  // RAR-compressed size (informational only - we never decompress it ourselves)
    unsigned long unpSize;   // real, uncompressed size - this is what we actually download via the virtual-path URL

    // Kept without compression ("store", -m0), whole in this one volume and
    // not encrypted: its bytes are the file, starting dataStart bytes into
    // the RAR. Those are read straight from the RAR with Range requests, so a
    // dropped download picks up where it stopped. See DownloadDlcMember.
    bool stored;
    unsigned long long dataStart;

    // For unpacking it on the console instead (see RarUnpack.h): where its
    // header starts in the RAR, and where its data ends. headLen is how much
    // of the RAR comes before the first entry - its signature and main header.
    // A solid member is decoded carrying on from the ones before it, back to
    // the one at solidStart - its own headerStart for a member that isn't
    // solid. Those go together: see DlcBlock. canUnpack is false for encrypted
    // members and ones split across volumes.
    bool canUnpack;
    bool solid;
    unsigned long long solidStart;
    unsigned long long headerStart;
    unsigned long long dataEnd;
    unsigned long headLen;

    // A member of a ZIP rather than a RAR (an Arcade game kept as a ZIP): the
    // whole ZIP is downloaded, resuming as anything else does, and the member
    // taken out of it here with zlib - see DownloadDlcMember. Its method (0
    // stored, 8 deflate) and CRC-32 are the ZIP's; headerStart is where its
    // local header sits.
    bool inZip;
    unsigned short zipMethod;
    unsigned long zipCrc;
};

#define MAX_DLC_RAR_MATCHES 16
#define DLC_RAR_FILENAME_LEN 256

// The most members of one pack listed - and so the most that can be picked.
#define MAX_DLC_MEMBERS 128

struct DlcRarMatch
{
    char item[32];                        // the archive.org item it's in; empty for the DLC collection
    char only[64];                        // install only the member with this file name; empty for all
    char filename[DLC_RAR_FILENAME_LEN]; // e.g. "007.Legends.DLC.RF.X360-ZTM.rar"
    unsigned long long size;              // whole-archive size in bytes, from the metadata listing
    int score;                            // 0-100 name-match confidence; results come back sorted by this, best first

    // Which members to install, picked from the list ListDlcMembers gave:
    // bit i of picks is its member i. pickOf is how many it listed then, so a
    // list that comes back different installs the whole pack rather than the
    // wrong ones. pickOf 0: the whole pack.
    unsigned long picks[MAX_DLC_MEMBERS / 32];
    int pickOf;
};

inline bool DlcPackPicked(const DlcRarMatch &pack, int member)
{
    return pack.pickOf == 0 ||
           (member >= 0 && member < MAX_DLC_MEMBERS && (pack.picks[member / 32] & (1UL << (member % 32))) != 0);
}

// Soft-matches gameName against the msx360gcdlc item's file listing (via the
// public /metadata/ endpoint - no login required for this part). A game can
// have more than one separate DLC pack in this collection (e.g. "Call of
// Duty 2" has three: Bonus/Invasion/Skirmish Pack), so this fills
// outMatches (caller-allocated, up to maxMatches entries) and returns how
// many were found, or -1 on a request/parse failure (0 just means no match).
//
// editionName is a second name to match on, empty for none: the Store's entry
// is named after a title ID, and one title ID is sometimes two games - Grand
// Theft Auto IV and Episodes from Liberty City are both 545407F2 - so the
// edition shown on the version chosen finds DLC the entry's own name can't.
// A candidate keeps the better of the two scores.
int FindDlcRarFilenames(const std::string &gameName, const std::string &editionName, DlcRarMatch *outMatches,
                        int maxMatches, void printFunction(const char *_format, ...));

// Walks the pack's header chain (RAR4 or RAR5 - see RarHeaders.h) one entry at a time, each via a small,
// precisely-targeted Range request (RAR stores headers interleaved with each
// file's compressed data, not in one central directory, so this is a series
// of small requests rather than one big peek) - never downloads or
// decompresses real archive content. archiveSize (from DlcRarMatch::size)
// tells it where the archive ends. Fills outMembers (caller-allocated array)
// and returns the number of entries found, or -1 on failure.
//
// That walk is one network round trip per header, and a large pack has
// dozens - long enough that it needs to visibly move. progressFn, if
// non-NULL, is called once before the first request and again after every
// header, with:
//   bytesScanned / archiveSize - how far through the archive the walk is.
//                  It advances in uneven jumps, since each step skips a whole
//                  member's data, so it shows position rather than time left.
//   filesToInstall - files found so far that will be downloaded
//   avatarItemsSkipped - files found so far that are avatar items (clothing
//                  and props for an Xbox avatar, not game content) and so
//                  won't be, unless the pack holds nothing else
//
// Return true to carry on, false to cancel - ListDlcMembers then returns -1.
// It is only asked between headers, so a cancel lands once the request in
// flight has come back.
//
// outHeaders, if given, gets a copy of every header read, for DownloadDlcBlock.
typedef bool (*ListMembersProgressFn)(unsigned long long bytesScanned, unsigned long long archiveSize,
                                      int filesToInstall, int avatarItemsSkipped);

// Whether a file is an avatar item. A list has them all or none.
bool DlcMemberIsAvatarItem(const DlcMember &member);

int ListDlcMembers(const DlcRarMatch &pack,
                   DlcMember *outMembers, int maxMembers,
                   const char *authHeader, void printFunction(const char *_format, ...),
                   ListMembersProgressFn progressFn = NULL, std::vector<RarHeaderCopy> *outHeaders = NULL);

// Downloads one already-identified DLC member and writes it to
// contentBasePath + "\" + member's own internal path from its TitleID folder
// on (which mirrors the
// Content\0000000000000000\{TitleID}\{ContentType}\{ContentID} layout).
//
// Its bytes come straight out of the RAR with Range requests, so a dropped
// download picks up where it stopped. A stored member's bytes are the file. A
// compressed one is unpacked on the console (RarUnpack.h) as it downloads, on
// a thread of its own. If the unpacking is still going when the download
// ends, progressFn carries on with the unpacked bytes. Only what
// the console can't unpack goes through archive.org's own extraction - the
// /download/{item}/{rarfile}/{urlencoded internal path} virtual-path URL -
// which can't resume and gives out at 1 GiB (see ArchiveOrgDlcTooLarge).
//
// progressFn, if non-NULL, is forwarded down to the HTTP layer and called
// periodically with live byte counts for this one member, so the caller can
// draw a progress bar. See DownloadProgressFn in downloadFile.h.
bool DownloadDlcMember(const DlcRarMatch &pack, const DlcMember &member,
                       const std::string &contentBasePath, const char *authHeader,
                       void printFunction(const char *_format, ...),
                       DownloadProgressFn progressFn = NULL);

// Not for a solid member, whose own bytes aren't enough: DownloadDlcBlock.

// The members of a solid RAR still to install that are unpacked in one go -
// see RarUnpackBlock for why.
struct DlcBlock
{
    int members[MAX_DLC_MEMBERS]; // their places in the list, in the RAR's order
    int count;
    unsigned long long from, to;  // the stretch of the RAR that's downloaded for them
    unsigned long long staged;    // how much of that is on the drive already
};

// The block members[member] is in, of those not in done[]. False if it can be
// installed by itself, by DownloadDlcMember.
bool DlcBlockOf(const DlcRarMatch &pack, const DlcMember *members, const bool *done, int count, int member,
                const std::string &contentBasePath, DlcBlock *out);

enum DlcBlockResult
{
    DLC_BLOCK_OK,
    DLC_BLOCK_STOPPED,     // cancelled, or the download failed - what's here stays for the next try
    DLC_BLOCK_UNSUPPORTED  // not in a way dmc_unrar can unpack; archive.org may still be able to
};

// Downloads the block's stretch of the RAR, unpacking its members as it lands,
// and sets installed[] for each that is. headers are ListDlcMembers'.
// progressFn is given the bytes of the whole stretch, with those that were on
// the drive already counted in; then, once it's all here, of what's left to
// unpack (ArchiveOrgUnpacking).
DlcBlockResult DownloadDlcBlock(const DlcRarMatch &pack, const DlcMember *members, const DlcBlock &block,
                                const std::vector<RarHeaderCopy> &headers, const std::string &contentBasePath,
                                const char *authHeader, void printFunction(const char *_format, ...),
                                DownloadProgressFn progressFn, bool *installed);

// What downloading pack has left on the drive: for a download that was
// cancelled, rather than paused or cut off. `member` is the one it was on, or
// NULL for only what belongs to the pack as a whole.
void ForgetDlcDownload(const DlcRarMatch &pack, const DlcMember *member, const std::string &contentBasePath);

// Whether DownloadDlcMember unpacks this member on the console - compressed,
// not encrypted, in one volume. Its download then sits on the drive beside the
// unpacked copy until it's done.
bool DlcMemberUnpackedHere(const DlcMember &member);

// What DownloadDlcMember fetches for it: the compressed range when it's
// unpacked here, else the file.
unsigned long long DlcMemberDownloadSize(const DlcMember &member);

// True if this member is already sitting at its destination at the expected
// size. Purely local - no network - so it is cheap enough to call for every
// member of a pack before downloading anything.
//
// Checks the SIZE as well as existence, because a transfer cancelled partway
// leaves a short file behind and treating that as installed would skip it
// permanently while the content stayed broken.
bool DlcMemberIsInstalled(const DlcMember &member, const std::string &contentBasePath);

// What a member is, from its own package: its name and picture, as the
// dashboard shows them. Members are named by a hash in the RAR, so this is
// read from the package itself - its first few KB, unpacked from a Range of
// the RAR just past the member's header, without downloading the rest.
struct DlcMemberPeek
{
    char name[128];         // the package's display name, UTF-8; empty if it couldn't be read
    unsigned char *png;     // its own picture (the game's, failing that), malloc'd; NULL for none
    unsigned long pngSize;
};

// Called before each member is read (done of total); false stops - the
// members not reached are left unnamed.
typedef bool (*PeekMembersProgressFn)(int done, int total);

// Fills out[0..count) for members[0..count), from ListDlcMembers. A member of
// a solid archive can't be read on its own - only after every one before it
// - so only the first of those is named. Returns how many were named. Free
// with FreeDlcMemberPeeks.
//
// Threading: like ListDlcMembers it records refused keys for
// ArchiveOrgKeysRejected - see that note. The picker calls the two from the
// UI thread, while the worker may be downloading; the flag is read straight
// after each call, so the window for one thread to clear the other's is a
// few instructions wide, and wrong keys would show on both anyway.
int PeekDlcMembers(const DlcRarMatch &pack, const DlcMember *members, int count, const char *authHeader,
                   DlcMemberPeek *out, void printFunction(const char *_format, ...),
                   PeekMembersProgressFn progressFn);

void FreeDlcMemberPeeks(DlcMemberPeek *peeks, int count);

// ---------------------------------------------------------------------------
// Title updates (a SEPARATE archive.org item from the DLC collection)
// ---------------------------------------------------------------------------
//
// Item: microsoft_xbox360_title-updates. Confirmed from its public metadata:
//
//   - Files are named by GAME NAME, region and version, not Title ID, e.g.
//     "Ace Combat 6 (Europe) (v2).zip", "Aliens Vs. Predator (World) (v3).zip".
//     So this needs the same fuzzy scoring as the DLC side - though these are
//     tidier names than scene releases, so it should do better here.
//   - They are .zip, NOT .rar, so none of the RAR header-walk above applies.
//     Zip is easier: the central directory sits at the END of the file, so one
//     Range request for the last few KB describes the whole archive instead of
//     a chain of requests.
//   - Each zip reports "filecount": "1" - exactly one member, so there is no
//     member list to enumerate or choose between.
//   - Marked "private": "true", same as the DLC item, so the same IAS3 auth
//     header is required.
//
// A game can have several versions (v1/v2/v3) and several regions in this
// item, which is exactly why these are offered in a picker rather than
// installed automatically - "install everything that matched" would mean
// three conflicting title updates.

#define MAX_TITLE_UPDATE_MATCHES 12
#define TITLE_UPDATE_FILENAME_LEN 256

struct TitleUpdateMatch
{
    char filename[TITLE_UPDATE_FILENAME_LEN]; // e.g. "Halo 3 (World) (v3).zip"
    unsigned long long size;
    int score;                                 // 0-100, same scale as DlcRarMatch
    int version;                               // parsed from the trailing "(vN)"; 0 if absent
    char region[40];                           // parsed from the "(Region)" group; empty if absent
};

// Soft-matches gameName against the title-update item's file listing. Fills
// outMatches (caller-allocated) sorted best-first - by score, then by version
// descending, so the newest update for the best-matching name comes first.
// Returns how many were found, or -1 on a request/parse failure. editionName
// is the second name to match on, as FindDlcRarFilenames takes it.
int FindTitleUpdates(const std::string &gameName, const std::string &editionName, TitleUpdateMatch *outMatches,
                     int maxMatches, void printFunction(const char *_format, ...));

// Reads the zip's single member: its name, and its uncompressed size (which
// also serves as the progress/ETA hint for the download). One Range request in
// the normal case - the central directory of a one-member zip falls inside the
// tail this already fetches.
//
// The member NAME is the interesting part: it decides where the update
// installs, and the two forms go to completely different places (see
// DownloadTitleUpdate). The rest is what it takes to unpack the member from
// the zip on the console rather than asking archive.org to do it.
struct TitleUpdateMember
{
    char name[512];
    unsigned short method; // 0 stored, 8 deflate; anything else this can't unpack
    unsigned long crc;     // CRC-32 of the unpacked member, to check against
    unsigned long long packed;
    unsigned long long unpacked;
    unsigned long long localHeader; // where the member's local header sits in the zip
};

bool ReadTitleUpdateMember(const TitleUpdateMatch &update, const char *authHeader, TitleUpdateMember *out,
                           void printFunction(const char *_format, ...));

// Whether the worker is unpacking a downloaded archive rather than
// downloading one - for the phase the Queue page shows. Only meaningful from
// inside a DownloadProgressFn the worker is being called through, and like
// ArchiveOrgDiskFull it belongs to that one thread.
bool ArchiveOrgUnpacking();

// Downloads and installs one title update.
//
// Destination depends on the member's filename, and both forms really do occur
// in this archive depending on the update's vintage:
//
//   tu00000002_00000000  (lowercase) -> {contentBase}\{TitleID}\000B0000\
//   TU_19KA228_00000...  (uppercase) -> {device}\Cache\
//
// Any folder structure inside the zip is dropped - only the file itself is
// installed.
//
// Like the DLC path, this relies on archive.org serving the member
// pre-extracted, so nothing here needs to understand deflate. If that turns
// out not to hold for zip, the request fails and this returns false rather
// than writing a corrupt file - the log then says so explicitly.
bool DownloadTitleUpdate(const TitleUpdateMatch &update, unsigned long titleId,
                         const std::string &contentBasePath, const char *authHeader,
                         void printFunction(const char *_format, ...),
                         DownloadProgressFn progressFn = NULL);

#endif

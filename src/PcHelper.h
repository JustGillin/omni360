#ifndef PC_HELPER_H
#define PC_HELPER_H

// ---------------------------------------------------------------------------
// The PC helper: downloads Store games on a PC on the console's behalf
// ---------------------------------------------------------------------------
//
// helper/ in the repository is a small PC program. It broadcasts
// "OMNI360-HELPER <protocol> <port> <id> <name>" on UDP port 36060 every few seconds,
// and a thread here listens for that. Once the user has paired with it
// (Settings > General > PC helper - a code the helper shows), a Store download
// reads the archive.org file from the helper instead of archive.org
// (http://<pc>:<port>/file/<item>/<zip>?t=<token>). The helper downloads with
// many connections and answers the console's byte ranges as they arrive.
//
// Why it's faster: the 360 gives every connection a 255 KB receive window, so
// from archive.org, tens of milliseconds away, each connection tops out near
// 3.5 MB/s. On the LAN the round trip is about a millisecond, and two
// connections fill the console's 100 Mbps port (about 10 MB/s, measured).
//
// Nothing else about the install changes. With no paired helper running, the
// console downloads by itself as before.

// Starts the listening thread. Call once at startup, after SetPcHelperPairing.
void StartPcHelperListener();

// The pairing settings.txt holds: the helper's id and token (empty when not
// paired), whether to use it, and where it was last (may be NULL or empty).
// main.cpp sets them at startup and after a change in Settings.
void SetPcHelperPairing(const char *id, const char *token, bool enabled, const char *url);

// Settings' Scan: tries every address on the console's /24 for a helper, for
// when its announcements don't reach the console. Blocks for up to about ten
// seconds; progress, if not NULL, is called between batches with how many
// addresses have been tried of how many. A helper found counts as heard -
// the status, pairing and downloads all use it - and the check-in keeps it
// so while it answers.
enum PcHelperScanResult
{
    SCAN_FOUND,
    SCAN_NOT_FOUND,
    SCAN_NO_NETWORK
};
typedef void (*PcHelperScanProgress)(int done, int total);
PcHelperScanResult PcHelperScan(char *id, unsigned int idSize, char *name, unsigned int nameSize,
                                PcHelperScanProgress progress);

// Where the helper heard most recently is ("http://192.168.1.20:36061"),
// running or not - what main.cpp saves so the next start can find it.
bool PcHelperKnownUrl(char *url, unsigned int urlSize);

enum PcHelperStatus
{
    PC_HELPER_NONE,           // nothing heard, and not paired
    PC_HELPER_FOUND,          // a helper is running, but not the one paired with (or none is)
    PC_HELPER_PAIRED_ONLINE,  // paired, and it's running
    PC_HELPER_PAIRED_OFFLINE, // paired, but it isn't running
    // Running (the paired one, or any when not paired), but speaking another
    // protocol than this Omni360 - see helper/version.go. Not used until the
    // older side is updated.
    PC_HELPER_UPDATE_HELPER,  // the helper is older
    PC_HELPER_UPDATE_APP      // Omni360 is older
};

// What Settings shows. name gets the PC's name, when one was heard.
PcHelperStatus GetPcHelperStatus(char *name, unsigned int nameSize);

// Whether this console is paired with a helper, running or not, whatever its
// protocol.
bool PcHelperIsPaired();

// The paired helper's base URL ("http://192.168.1.20:36061") and token, if
// it's running and turned on; false otherwise.
bool PcHelperUrl(char *url, unsigned int urlSize, char *token, unsigned int tokenSize,
                 char *name, unsigned int nameSize);

// True for the first seconds after StartPcHelperListener, while a paired
// helper that's turned on hasn't been heard yet. What was left in the Queue
// starts straight away, and without waiting for this it went to archive.org
// for a game the PC had fetched while the console was off (2026-12-30).
bool PcHelperStillLooking();

// Pairing is a request the user allows on the PC. RequestPair asks the helper
// heard most recently and gets a request id and the 4-digit code both screens
// show. WaitPair then waits up to about 20 seconds for the answer:
// PAIR_ALLOWED fills token and id with what to save; PAIR_WAITING means ask
// again; PAIR_FAILED puts why in message, in a line for a popup.
enum PcHelperPairResult
{
    PAIR_ALLOWED,
    PAIR_WAITING,
    PAIR_FAILED
};
bool PcHelperRequestPair(char *requestId, unsigned int requestIdSize, char *code, unsigned int codeSize,
                         char *message, unsigned int messageSize);
PcHelperPairResult PcHelperWaitPair(const char *requestId, char *token, unsigned int tokenSize, char *id,
                                    unsigned int idSize, char *message, unsigned int messageSize);

// Arcade games, DLC and title updates (downloadFile.cpp): an archive.org file
// URL - archive.org/download/<item>/<file>, or a storage server's
// .../items/<item>/<file> - as the paired helper's, if it's running and in use
// and hasn't just failed. Not a file inside an archive (<file>/<path>), which
// archive.org extracts itself and can't be read in ranges.
bool PcHelperRoute(const char *archiveUrl, char *helperUrl, unsigned int helperUrlSize);

// A routed request failed (HTTP status, or 0): archive.org takes the next
// minute's requests, so a helper that's gone doesn't cost every one a timeout.
void PcHelperRouteFailed(int status);

// Whether archiveUrl would go through the helper now - for a transfer from
// archive.org to stop and resume through it once the helper is back.
bool PcHelperWouldRoute(const char *archiveUrl);


// A queued game was cancelled: the helper stops fetching item/file and drops
// what it had. Returns at once.
void PcHelperForget(const char *item, const char *file);

// The games queued on the helper's local "Download games on this PC" page
// that are already downloaded and ready for this paired console. Fetches
// /pc/queue into json (NUL-terminated) and returns the HTTP status, or 0 when
// no paired helper is running / the request failed.
int PcHelperFetchQueue(char *json, unsigned int jsonSize);

// A game that was installed on the console: tells the helper to remove it
// from the PC page and delete the cached file, if it came from that queue.
// Returns at once, on a thread of its own; does nothing when no helper is
// paired and running.
void PcHelperGameDone(const char *item, const char *file);

// Local games prepared on the helper's page (an ISO converted to GOD, or a
// GOD / folder / XBLA package). New endpoints: an older helper answers 404
// and this console leaves them alone; an older console never asks.
int PcHelperFetchLocalQueue(char *json, unsigned int jsonSize);
int PcHelperFetchLocalFiles(const char *id, int offset, int limit, char *json, unsigned int jsonSize);
// Tells the PC how one ended: "done" (it deletes its copy), "stopped", "space"
// or "failed" (the page says so and offers to send it again). True once it has
// answered. Waits for it, and deleting a game takes it a while.
bool PcHelperLocalEnded(const char *id, const char *how);
bool PcHelperLocalFileUrl(const char *id, const char *relPath, char *url, unsigned int urlSize);

// Asks the PC to fetch item/file into its cache now, ahead of the console
// reaching it - a download queued behind another, or started later, so even
// after the console is switched off the PC keeps going and the console reads
// the finished copy when it returns (issue #40). The helper parks these while
// the console is reading another download, so the active one keeps the link.
// Returns at once, on a thread of its own; does nothing when no helper is
// paired and running. auth is the archive.org "Authorization: ..." line, or
// NULL for a public item.
void PcHelperPrefetch(const char *item, const char *file, const char *auth);

// How much of item/file the PC has fetched ahead, from the last time it was
// asked (every few seconds, on a thread of its own, while something keeps
// asking). False if it isn't known, or the PC isn't fetching it.
bool PcHelperAheadPercent(const char *item, const char *file, int *percent);

// Around a request routed through the helper (downloadFile.cpp), so the Queue
// can say a download is coming through the PC.
void PcHelperTransferBegin();
void PcHelperTransferEnd(bool ok);
bool PcHelperTransferActive();

// For the calling thread only: never route. The game installer's threads set
// it - a disc game picks the helper or archive.org itself, and its archive.org
// fallback has to reach archive.org.
void PcHelperSetThreadBypass(bool bypass);

#endif

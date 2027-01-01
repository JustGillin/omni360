#ifndef LOCAL_TRANSFER_H
#define LOCAL_TRANSFER_H

#include "DownloadQueue.h"
#include "downloadFile.h" // DownloadProgressFn

// Local games prepared on the PC helper's page (an ISO converted to GOD, or a
// GOD / folder / XBLA package). The poller watches GET /pc/local/queue and
// hands each ready job to DownloadQueue, which runs it through the Queue with
// progress, pause/cancel, bounded retries, surfaced errors, and Night Mode /
// self-update protection.
void StartLocalTransfer(const char *gamesPath, const char *ogPath, const char *contentPath);
void SetLocalTransferPaths(const char *gamesPath, const char *ogPath, const char *contentPath);
void GetLocalTransferPaths(char *games, unsigned int gamesSize, char *og, unsigned int ogSize,
                           char *content, unsigned int contentSize);

enum LocalRunStatus
{
    LOCAL_RUN_OK,
    LOCAL_RUN_CANCELLED,
    LOCAL_RUN_NO_SPACE,
    LOCAL_RUN_LOST, // the PC went away: it's picked up again when it's back
    LOCAL_RUN_FAILED
};

typedef bool (*LocalStopFn)();
// bytesDone is across the whole game, for what's on the drive so far. found:
// the last of it was there already, and wasn't copied just now.
typedef void (*LocalPhaseFn)(const char *phase, int fileIndex, int fileCount, unsigned long long bytesDone,
                             bool found);

// Called on DownloadQueue's worker thread to pull one local job's files from
// the PC helper, paging through /pc/local/files so folders with thousands of
// files never exceed the console's HTTP buffer.
LocalRunStatus RunLocalTransferJob(const LocalTransferRequest &req,
                                   DownloadProgressFn progressFn,
                                   LocalStopFn stopFn,
                                   LocalPhaseFn phaseFn,
                                   unsigned long long *progressBase,
                                   char *destOut, unsigned int destOutSize,
                                   char *errorOut, unsigned int errorOutSize,
                                   unsigned long long *spaceNeeded,
                                   unsigned long long *spaceFree);

// How a job ended, for the PC's page - and for this console, which keeps a
// record of what it copied (game:\PcTransfer-<id>.txt). None wait for the PC.
//   Done: the PC deletes its copy and the game leaves its page.
//   Stopped: by the user, so what was copied is deleted. The page offers to
//   send it again; until then it isn't.
//   Failed: what was copied stays, for when it's sent again. why is "space"
//   or "failed".
//   Lost: nothing to tell, and it starts again by itself when the PC is back.
void LocalTransferDone(const char *id);
void LocalTransferStopped(const char *id);
void LocalTransferFailed(const char *id, const char *why);
void LocalTransferLost(const char *id);

#endif

#ifndef FILE_JOBS_H
#define FILE_JOBS_H

// ---------------------------------------------------------------------------
// Copying, moving and deleting files, in the background
// ---------------------------------------------------------------------------
//
// The file manager's work, on a thread of its own so a game's worth of
// gigabytes doesn't hold the screen: each copy, move or delete is a job on
// the Queue page beside the downloads and installs, with its progress, its
// speed and a popup when it's done.
//
// One job runs at a time, in the order they were asked for - two copies at
// once to the same drive would only each go at half the speed.
//
// A copy or move never overwrites. A folder copied or moved into a folder
// that already has one of the same name is merged with it: new entries go in
// and anything already at its path stays, with the result saying some files
// were kept. A file whose name is taken fails instead, and a move leaves the
// originals that lost to an existing file in the source folder. A copy that's
// cancelled or fails partway removes what it had added; a move only removes
// the original once the copy is all there (or straight away, as a rename, on
// the same drive, when there's no folder to merge with).

#include "DiscAddOns.h"    // DiscAddOn
#include "DownloadQueue.h" // QueueJobSnapshot

#define FILE_JOB_ID_BASE 500000 // apart from the other queues' ids - see IsDiscJobId
inline bool IsFileJobId(int id) { return id >= FILE_JOB_ID_BASE && id < 1000000; }

enum FileJobKind
{
    FILE_JOB_COPY,
    FILE_JOB_MOVE,
    FILE_JOB_MOVE_GAME,   // a library game (and any sibling .data folder) to its default folder
    FILE_JOB_DELETE,
    FILE_JOB_TITLE_UPDATE, // a title update from XboxUnity - see EnqueueTitleUpdateDownload
    FILE_JOB_DISC_ADD_ON  // an add-on out of an installed game's disc - see EnqueueDiscAddOn
};

bool StartFileJobs();
// Cancels everything and waits up to timeoutMs. A copy cut off this way is
// removed, as a cancelled one is.
void StopFileJobs(unsigned long timeoutMs);

// source is a file or folder ("Hdd1:\Games\Halo 3"); destFolder the folder
// it goes into ("Usb0:\Games") - unused for a delete. False if the queue is
// full or the worker isn't running. idOut, if given, gets the job's id, as
// the Queue's rows carry it.
bool EnqueueFileJob(FileJobKind kind, const char *source, const char *destFolder, int *idOut = NULL);

// Moves a library game (an extracted folder, or an STFS/GOD package with
// any sibling "<package>.data" folder) into destFolder, creating parent
// folders along destFolder as needed and cleaning up empty Content
// title/type folders left behind on the source drive when cleanContentParents
// is true. label names it on the Queue, and titleId gives it its cover art.
// Returns the job's id, or 0 if the queue is full or the worker isn't running.
int EnqueueGameMoveJob(const char *source, const char *destFolder, bool cleanContentParents,
                       unsigned long titleId, const char *label);

// Whether source already has a waiting or active file job.
bool HasPendingFileJobFor(const char *source);

// Copies a file off a USB drive Omni360 reads itself (UsbVolumes.h) into
// destFolder on the hard drive, right away on this thread - for a picture, a
// font or a trainer that's been picked. Its name is made one the drive can
// hold; out gets the whole path. Nothing is left behind if it fails.
bool CopyFromUsbVolume(const char *source, const char *destFolder, char *out, size_t outSize);

// A title update from XboxUnity (XboxUnity.h): downloaded from url to a
// staging file on destFolder's drive (resuming with a Range if it's cut off),
// checked against md5 (hex; empty to skip) and size, which must be exact,
// moved to destFolder\fileName - replacing one of that name - and
// turned on, the title's others set aside (TitleUpdates.h). label names it on
// the Queue.
// Returns the job's id, or 0 if the queue is full or the worker isn't running.
int EnqueueTitleUpdateDownload(const char *url, const char *destFolder, const char *fileName, const char *md5,
                               unsigned long long size, unsigned long titleId, const char *label);

// Copies an add-on out of the installed game whose disc it came on
// (DiscAddOns.h) to destFolder, making the folder if it isn't there. Written
// beside it first and then moved into place, so the console never sees half of
// one. Returns the job's id, or 0 if the queue is full or the worker isn't
// running.
int EnqueueDiscAddOn(const DiscAddOn &addOn, const char *destFolder, unsigned long titleId);

// Whether one of the title's is waiting or being copied: fileName's, or any
// with NULL.
bool HasDiscAddOnJob(unsigned long titleId, const char *fileName);

// A finished job whose result was shown already - in the progress dialog
// that followed it - so it doesn't pop up again as well.
void MarkFileJobSeen(int id);

// For the Queue page, as the other queues have them.
int SnapshotFileJobs(QueueJobSnapshot *out, int maxJobs);
int PendingFileJobCount();
void CancelFileJob(int id);
void RemoveFileJob(int id);

// What a finished job was: its files, for whoever lists them.
struct FinishedFileJob
{
    FileJobKind kind;
    char source[512];
    char destFolder[512]; // empty for a delete
};
bool TakeFinishedFileJob(QueueJobSnapshot *out, FinishedFileJob *job);

#endif

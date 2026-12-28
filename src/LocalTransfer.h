#ifndef LOCAL_TRANSFER_H
#define LOCAL_TRANSFER_H

// Pulls games the PC helper prepared on its local page: an ISO converted to
// GOD there, or a GOD package, extracted folder or XBLA/indie STFS staged
// as-is. The console asks /pc/local/queue beside /pc/queue, copies the files
// over HTTP, and puts each title in the folder Settings names for that kind.

void StartLocalTransfer(const char *gamesPath, const char *ogPath, const char *contentPath);
void SetLocalTransferPaths(const char *gamesPath, const char *ogPath, const char *contentPath);

// True once after a local job finished installing, so the library can rescan.
// name, if not NULL, gets the title that landed.
bool TakeLocalTransferFinished(char *name, unsigned int nameSize);

#endif

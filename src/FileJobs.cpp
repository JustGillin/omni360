/*
FILE : FileJobs.cpp
PROJECT : Omni360
DESCRIPTION : The file manager's copies, moves and deletes - see FileJobs.h.
*/

#include "FileJobs.h"
#include "DiscWorker.h"   // SpinDiscForCopy, for copies off the disc
#include "FolderBrowse.h" // IsDiscPath
#include "GodConvert.h"   // GodPackageSource, for an add-on on an installed game's disc
#include "UsbVolumes.h"   // an exFAT USB drive, read by Omni360 itself
#include "HttpPlain.h"    // HttpGetToFilePlain, for title updates from XboxUnity
#include "TitleUpdates.h" // TurnOnTitleUpdateAt
#include "TransferMeter.h" // the speed and time left on the Queue
#include "inc\bearssl_hash.h"
#include "Strings.h"
#include "OutputConsole.h"
#include "parsing.h" // LogEscapePercent
#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <string>
#include <vector>

#define MAX_FILE_JOBS     64           // waiting, running and finished together - a ticked folder's worth
#define FILE_COPY_CHUNK   (1024 * 1024)
#define FILE_PATH_SIZE    MAX_PATH

// Fixed slots, never shuffled: the worker holds a reference to the job it's
// running while the Queue page removes finished ones around it.
struct FileJob
{
    bool used;
    int id;
    FileJobKind kind;
    QueueJobState state;
    QueueOutcome outcome;
    char source[FILE_PATH_SIZE];
    char destFolder[FILE_PATH_SIZE];
    char name[128];                 // the last part of source, which is what it's called
    char phase[64];
    unsigned long long done, total; // bytes for a copy or move, items for a delete
    TransferMeter meter;            // its speed and time left
    char resultText[64];
    char resultDetail[160];
    bool cancel;
    bool handedOver;                // its popup has been taken

    // A title update download's: where from, what it should hash to, whose.
    char url[300];
    char md5[48];
    unsigned long titleId;
    char label[128];
    bool cleanParents; // remove empty Content\<TitleID>\<Type> folders after moving a package
    unsigned long long offset; // a disc add-on's: where it starts on the disc, source being the game's package
};

static CRITICAL_SECTION g_lock;
static bool g_lockReady = false;
static FileJob g_jobs[MAX_FILE_JOBS];
static int g_nextId = FILE_JOB_ID_BASE;
static HANDLE g_thread = NULL;
static HANDLE g_wake = NULL;
static volatile LONG g_stop = 0;
static char *g_buffer = NULL;

static void Lock() { EnterCriticalSection(&g_lock); }
static void Unlock() { LeaveCriticalSection(&g_lock); }

static FileJob *FindJob(int id)
{
    for (int i = 0; i < MAX_FILE_JOBS; ++i)
    {
        if (g_jobs[i].used && g_jobs[i].id == id)
            return &g_jobs[i];
    }
    return NULL;
}

// The used slots in the order the jobs were asked for.
static int JobsInOrder(int *order)
{
    int n = 0;
    for (int i = 0; i < MAX_FILE_JOBS; ++i)
    {
        if (!g_jobs[i].used)
            continue;
        int at = n++;
        while (at > 0 && g_jobs[order[at - 1]].id > g_jobs[i].id)
        {
            order[at] = order[at - 1];
            at--;
        }
        order[at] = i;
    }
    return n;
}

static void LogPath(const char *what, const char *path)
{
    char escaped[FILE_PATH_SIZE * 2];
    dprintf("[files] %s %s\n", what, LogEscapePercent(path, escaped, sizeof(escaped)) ? escaped : "(long path)");
}

// ---------------------------------------------------------------------------
// The filesystem
// ---------------------------------------------------------------------------

static DWORD Attributes(const char *path)
{
    if (IsUsbVolumePath(path))
        return UsbVolumeAttributes(path);
    char probe[FILE_PATH_SIZE + 2];
    const size_t length = strlen(path);
    _snprintf(probe, sizeof(probe), (length > 0 && path[length - 1] == ':') ? "%s\\" : "%s", path);
    probe[sizeof(probe) - 1] = '\0';
    return GetFileAttributesA(probe);
}

static bool Exists(const char *path) { return Attributes(path) != (DWORD)-1; }

static bool IsFolder(const char *path)
{
    const DWORD a = Attributes(path);
    return a != (DWORD)-1 && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static bool Join(const char *folder, const char *name, char *out)
{
    const int n = _snprintf(out, FILE_PATH_SIZE, "%s\\%s", folder, name);
    out[FILE_PATH_SIZE - 1] = '\0';
    return n > 0 && n < FILE_PATH_SIZE;
}

// A folder's entries, one at a time, from the kernel or - on a drive the
// console won't mount - from UsbVolumes. "." and ".." are left out.
struct Walk
{
    UsbDir *usb;
    HANDLE find;
    WIN32_FIND_DATAA found;
    bool pending; // found holds an entry not handed out yet
    char name[FILE_PATH_SIZE];
    bool folder;
    unsigned long long size;
};

static bool WalkOpen(Walk &w, const char *folder)
{
    memset(&w, 0, sizeof(w));
    w.find = INVALID_HANDLE_VALUE;
    if (IsUsbVolumePath(folder))
    {
        w.usb = UsbOpenDir(folder);
        return w.usb != NULL;
    }
    char pattern[FILE_PATH_SIZE];
    if (!Join(folder, "*", pattern))
        return false;
    w.find = FindFirstFileA(pattern, &w.found);
    w.pending = w.find != INVALID_HANDLE_VALUE;
    return w.pending;
}

static bool WalkNext(Walk &w)
{
    if (w.usb != NULL)
        return UsbNextEntry(w.usb, w.name, sizeof(w.name), &w.folder, &w.size);
    while (w.find != INVALID_HANDLE_VALUE)
    {
        if (!w.pending && !FindNextFileA(w.find, &w.found))
            return false;
        w.pending = false;
        if (strcmp(w.found.cFileName, ".") == 0 || strcmp(w.found.cFileName, "..") == 0)
            continue;
        _snprintf(w.name, sizeof(w.name), "%s", w.found.cFileName);
        w.name[sizeof(w.name) - 1] = '\0';
        w.folder = (w.found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        w.size = w.folder ? 0 : (((unsigned long long)w.found.nFileSizeHigh << 32) | w.found.nFileSizeLow);
        return true;
    }
    return false;
}

static void WalkClose(Walk &w)
{
    if (w.usb != NULL)
        UsbCloseDir(w.usb);
    if (w.find != INVALID_HANDLE_VALUE)
        FindClose(w.find);
    w.usb = NULL;
    w.find = INVALID_HANDLE_VALUE;
}

// A file's size, wherever it is.
static unsigned long long SizeOfFile(const char *path)
{
    unsigned long long size = 0;
    if (IsUsbVolumePath(path))
    {
        UsbFile *f = UsbOpenFile(path, &size);
        UsbCloseFile(f);
        return f != NULL ? size : 0;
    }
    WIN32_FIND_DATAA found;
    HANDLE h = FindFirstFileA(path, &found);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    FindClose(h);
    return ((unsigned long long)found.nFileSizeHigh << 32) | found.nFileSizeLow;
}

// A name as the drive in folder can hold it. FATX refuses some characters a
// PC allows - the comma in "Game (En,Ja).iso" is one - so on the hard drive
// they become '_', as a disc's do (GodConvert.cpp). Names stop at 42
// characters, where an exFAT drive's can run longer: a long one is cut there,
// keeping its extension. One that had to change is given ~2, ~3... if that's
// taken in folder already. utf8: the name came from UsbVolumes, whose accented
// letters are UTF-8, and each becomes one '_'.
#define FATX_NAME_MAX 42
static void FatxName(const char *folder, const char *original, bool utf8, char *out)
{
    const bool fatx = _strnicmp(folder, "Usb", 3) != 0; // a USB drive is FAT32
    char name[FILE_PATH_SIZE];
    size_t len = 0;
    for (const unsigned char *p = (const unsigned char *)original; *p != '\0' && len < sizeof(name) - 1; ++p)
    {
        if (utf8 && (*p & 0xC0) == 0x80)
            continue; // the rest of a letter already replaced
        const bool refused = (utf8 && *p >= 0x80) || (fatx && strchr("\"*+,/:;<=>?|", *p) != NULL);
        name[len++] = refused ? '_' : (char)*p;
    }
    name[len] = '\0';
    if (len <= FATX_NAME_MAX && strcmp(name, original) == 0)
    {
        strcpy(out, name);
        return;
    }
    const char *dot = strrchr(name, '.');
    size_t ext = (dot != NULL && dot != name) ? strlen(dot) : 0;
    if (ext > 10)
        ext = 0; // not an extension worth keeping whole
    for (int n = 1; n < 100; ++n)
    {
        char tag[8] = "";
        if (n > 1)
            _snprintf(tag, sizeof(tag), "~%d", n);
        const size_t room = FATX_NAME_MAX - ext - strlen(tag);
        const size_t keep = len - ext < room ? len - ext : room;
        _snprintf(out, FATX_NAME_MAX + 1, "%.*s%s%s", (int)keep, name, tag, ext > 0 ? dot : "");
        out[FATX_NAME_MAX] = '\0';
        char probe[FILE_PATH_SIZE];
        if (!Join(folder, out, probe) || !Exists(probe))
            return;
    }
}

// The last part of a path, for a message.
static const char *LastPart(const char *path)
{
    const char *slash = strrchr(path, '\\');
    return slash != NULL ? slash + 1 : path;
}

bool CopyFromUsbVolume(const char *source, const char *destFolder, char *out, size_t outSize)
{
    const DWORD chunk = 256 * 1024;
    char name[FATX_NAME_MAX + 1], dest[FILE_PATH_SIZE];
    FatxName(destFolder, LastPart(source), true, name);
    if (!Join(destFolder, name, dest) || strlen(dest) >= outSize)
        return false;
    LogPath("copying", source);
    LogPath("  to", dest);
    char *buffer = (char *)malloc(chunk);
    UsbFile *in = UsbOpenFile(source, NULL);
    HANDLE to = INVALID_HANDLE_VALUE;
    if (buffer != NULL && in != NULL)
        to = CreateFileA(dest, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    bool ok = to != INVALID_HANDLE_VALUE;
    while (ok)
    {
        DWORD got = 0, written = 0;
        ok = UsbReadFile(in, buffer, chunk, &got);
        if (!ok || got == 0)
            break;
        ok = WriteFile(to, buffer, got, &written, NULL) && written == got;
    }
    if (to != INVALID_HANDLE_VALUE)
    {
        CloseHandle(to);
        if (!ok)
            DeleteFileA(dest);
    }
    if (in != NULL)
        UsbCloseFile(in);
    free(buffer);
    if (!ok)
    {
        dprintf("[files]   failed\n");
        return false;
    }
    strcpy(out, dest);
    return true;
}

// FATX and FAT32 both stop a file just short of 4 GB. exFAT doesn't.
#define LARGEST_FILE 0xFFFFFFFFULL

// What a tree holds: its bytes and how many files and folders. tooBig, if
// wanted (FILE_PATH_SIZE), gets the name of a file no drive here can hold.
static void Measure(const char *path, unsigned long long *bytes, unsigned long long *items, char *tooBig = NULL)
{
    (*items)++;
    if (!IsFolder(path))
    {
        const unsigned long long size = SizeOfFile(path);
        *bytes += size;
        if (tooBig != NULL && size > LARGEST_FILE)
            _snprintf(tooBig, FILE_PATH_SIZE - 1, "%s", LastPart(path));
        return;
    }
    Walk w;
    if (!WalkOpen(w, path))
        return;
    while (WalkNext(w))
    {
        char child[FILE_PATH_SIZE];
        if (!Join(path, w.name, child))
            continue;
        if (w.folder)
            Measure(child, bytes, items, tooBig);
        else
        {
            *bytes += w.size;
            (*items)++;
            if (tooBig != NULL && w.size > LARGEST_FILE)
                _snprintf(tooBig, FILE_PATH_SIZE - 1, "%s", w.name);
        }
    }
    WalkClose(w);
}

// What a merge would actually add to dest: only the files and folders whose
// path isn't already there. Bytes already in the destination don't need
// space or copying, and a big one over the drive's limit is no obstacle if
// it's being kept rather than copied.
static void MeasureMergeNeeded(const char *source, const char *dest, unsigned long long *bytes, char *tooBig)
{
    if (!Exists(dest))
    {
        unsigned long long items = 0;
        Measure(source, bytes, &items, tooBig);
        return;
    }
    if (!IsFolder(source) || !IsFolder(dest))
        return; // this entry is skipped; what is there stays
    Walk w;
    if (!WalkOpen(w, source))
        return;
    while (WalkNext(w))
    {
        char from[FILE_PATH_SIZE], to[FILE_PATH_SIZE], name[FATX_NAME_MAX + 1];
        FatxName(dest, w.name, IsUsbVolumePath(source), name);
        if (Join(source, w.name, from) && Join(dest, name, to))
            MeasureMergeNeeded(from, to, bytes, tooBig);
    }
    WalkClose(w);
}

// Progress, under the lock, at most a few times a second.
static void Report(FileJob &job, unsigned long long done)
{
    static DWORD lastAt = 0;
    const DWORD now = GetTickCount();
    if (done != job.total && now - lastAt < 250)
        return;
    lastAt = now;
    Lock();
    job.done = done;
    if (job.kind != FILE_JOB_DELETE)
        MeterNote(job.meter, now, 1, done, job.total);
    Unlock();
}

static bool Cancelled(const FileJob &job)
{
    Lock();
    const bool c = job.cancel || InterlockedCompareExchange(&g_stop, 0, 0) != 0;
    Unlock();
    return c;
}

enum StepResult
{
    STEP_OK,
    STEP_READ_FAILED,
    STEP_WRITE_FAILED,
    STEP_CANCELLED
};

// A copy or move into a folder that already has a folder of the same name.
// New entries go in beside what's there and anything already at its path is
// kept, never overwritten. created lists the destinations this job made, so
// a stop or failure takes back only its own work; skipped lists the source
// entries left at the source because the destination already had them. moved
// is what a move on one drive renamed, from and to, to be put back.
struct MergeState
{
    std::vector<std::string> created;
    std::vector<std::string> skipped;
    std::vector<std::pair<std::string, std::string> > moved;
};

static bool PathLessNoCase(const std::string &a, const std::string &b)
{
    return _stricmp(a.c_str(), b.c_str()) < 0;
}

// Removes a file or a whole folder. done counts the items as they go, for a
// delete's bar; NULL when it's tidying up after a failed copy.
static bool RemoveTree(FileJob *job, const char *path, unsigned long long *done)
{
    if (!IsFolder(path))
    {
        SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
        const bool ok = DeleteFileA(path) != 0;
        if (done != NULL)
        {
            (*done)++;
            Report(*job, *done);
        }
        return ok;
    }
    bool ok = true;
    char pattern[FILE_PATH_SIZE];
    if (Join(path, "*", pattern))
    {
        WIN32_FIND_DATAA found;
        HANDLE h = FindFirstFileA(pattern, &found);
        if (h != INVALID_HANDLE_VALUE)
        {
            do
            {
                if (strcmp(found.cFileName, ".") == 0 || strcmp(found.cFileName, "..") == 0)
                    continue;
                char child[FILE_PATH_SIZE];
                if (Join(path, found.cFileName, child) && !RemoveTree(job, child, done))
                    ok = false;
                if (done != NULL && Cancelled(*job))
                {
                    FindClose(h);
                    return false;
                }
            } while (FindNextFileA(h, &found));
            FindClose(h);
        }
    }
    if (!RemoveDirectoryA(path))
        ok = false;
    if (done != NULL)
    {
        (*done)++;
        Report(*job, *done);
    }
    return ok;
}

// Copies a file or a folder's whole tree to dest, which mustn't exist yet.
static StepResult CopyTree(FileJob &job, const char *source, const char *dest, unsigned long long *done,
                           char *failedName)
{
    if (IsFolder(source))
    {
        if (!CreateDirectoryA(dest, NULL))
        {
            _snprintf(failedName, FILE_PATH_SIZE, "%s", dest);
            return STEP_WRITE_FAILED;
        }
        Walk w;
        if (!WalkOpen(w, source))
            return STEP_OK; // an empty folder
        StepResult result = STEP_OK;
        while (result == STEP_OK && WalkNext(w))
        {
            char from[FILE_PATH_SIZE], to[FILE_PATH_SIZE], name[FATX_NAME_MAX + 1];
            FatxName(dest, w.name, IsUsbVolumePath(source), name);
            if (!Join(source, w.name, from) || !Join(dest, name, to))
            {
                _snprintf(failedName, FILE_PATH_SIZE, "%s", w.name);
                result = STEP_WRITE_FAILED;
                break;
            }
            result = CopyTree(job, from, to, done, failedName);
        }
        WalkClose(w);
        return result;
    }

    // From a drive the console won't mount, through UsbVolumes; from
    // anywhere else, the kernel.
    UsbFile *usbIn = NULL;
    HANDLE in = INVALID_HANDLE_VALUE;
    if (IsUsbVolumePath(source))
        usbIn = UsbOpenFile(source, NULL);
    else
        in = CreateFileA(source, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (in == INVALID_HANDLE_VALUE && usbIn == NULL)
    {
        _snprintf(failedName, FILE_PATH_SIZE, "%s", source);
        return STEP_READ_FAILED;
    }
    HANDLE out = CreateFileA(dest, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE)
    {
        if (usbIn != NULL)
            UsbCloseFile(usbIn);
        else
            CloseHandle(in);
        _snprintf(failedName, FILE_PATH_SIZE, "%s", dest);
        return STEP_WRITE_FAILED;
    }

    StepResult result = STEP_OK;
    for (;;)
    {
        if (Cancelled(job))
        {
            result = STEP_CANCELLED;
            break;
        }
        DWORD got = 0;
        const bool read = usbIn != NULL ? UsbReadFile(usbIn, g_buffer, FILE_COPY_CHUNK, &got)
                                        : ReadFile(in, g_buffer, FILE_COPY_CHUNK, &got, NULL) != FALSE;
        if (!read)
        {
            _snprintf(failedName, FILE_PATH_SIZE, "%s", source);
            result = STEP_READ_FAILED;
            break;
        }
        if (got == 0)
            break;
        DWORD written = 0;
        if (!WriteFile(out, g_buffer, got, &written, NULL) || written != got)
        {
            _snprintf(failedName, FILE_PATH_SIZE, "%s", dest);
            result = STEP_WRITE_FAILED;
            break;
        }
        *done += got;
        Report(job, *done);
    }
    if (usbIn != NULL)
        UsbCloseFile(usbIn);
    else
        CloseHandle(in);
    CloseHandle(out);
    return result;
}

// Merges source into dest, which already exists. Subfolders in both are
// merged too; a file - or a folder where a file is in the way - whose name
// is already in dest is skipped and noted in state.skipped. New paths are
// noted in state.created so a rollback removes only what this job added.
static StepResult MergeTree(FileJob &job, const char *source, const char *dest, unsigned long long *done,
                            char *failedName, MergeState &state)
{
    if (Cancelled(job))
        return STEP_CANCELLED;
    if (IsFolder(source))
    {
        if (!Exists(dest))
        {
            // Nothing there yet: the whole folder is new, so one rollback
            // entry for its top removes everything this job put there.
            state.created.push_back(std::string(dest));
            return CopyTree(job, source, dest, done, failedName);
        }
        if (!IsFolder(dest))
        {
            state.skipped.push_back(std::string(source));
            return STEP_OK;
        }
        Walk w;
        if (!WalkOpen(w, source))
            return STEP_OK; // an empty folder
        StepResult result = STEP_OK;
        while (result == STEP_OK && WalkNext(w))
        {
            char from[FILE_PATH_SIZE], to[FILE_PATH_SIZE], name[FATX_NAME_MAX + 1];
            FatxName(dest, w.name, IsUsbVolumePath(source), name);
            if (!Join(source, w.name, from) || !Join(dest, name, to))
            {
                _snprintf(failedName, FILE_PATH_SIZE, "%s", w.name);
                failedName[FILE_PATH_SIZE - 1] = '\0';
                result = STEP_WRITE_FAILED;
                break;
            }
            result = MergeTree(job, from, to, done, failedName, state);
        }
        WalkClose(w);
        return result;
    }
    if (Exists(dest))
    {
        state.skipped.push_back(std::string(source));
        return STEP_OK;
    }
    state.created.push_back(std::string(dest));
    return CopyTree(job, source, dest, done, failedName);
}

// Takes back only what a merge put in the destination, newest first. Folders
// this job created are removed whole; anything that was there before stays.
static void RollbackMerge(FileJob &job, MergeState &state)
{
    for (size_t i = state.created.size(); i > 0; --i)
        RemoveTree(&job, state.created[i - 1].c_str(), NULL);
    state.created.clear();
}

// Takes away the source of a merge that moved files, leaving any entry that
// was skipped because the destination already had it. kept says whether
// anything was left in the source on purpose.
static bool RemoveMovedTree(FileJob &job, const char *path, const MergeState &state, unsigned long long *done,
                            bool &kept)
{
    kept = false;
    const std::string key(path);
    if (std::binary_search(state.skipped.begin(), state.skipped.end(), key, PathLessNoCase))
    {
        kept = true;
        return true;
    }
    if (!IsFolder(path))
    {
        SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
        const bool ok = DeleteFileA(path) != 0;
        if (done != NULL)
        {
            (*done)++;
            Report(job, *done);
        }
        return ok;
    }
    bool ok = true, subtreeKept = false;
    Walk w;
    if (WalkOpen(w, path))
    {
        while (WalkNext(w))
        {
            char child[FILE_PATH_SIZE];
            if (!Join(path, w.name, child))
            {
                ok = false;
                continue;
            }
            bool childKept = false;
            if (!RemoveMovedTree(job, child, state, done, childKept))
                ok = false;
            if (childKept)
                subtreeKept = true;
            if (Cancelled(job))
            {
                WalkClose(w);
                kept = subtreeKept;
                return false;
            }
        }
        WalkClose(w);
    }
    if (!subtreeKept)
    {
        if (!RemoveDirectoryA(path))
            ok = false;
        if (done != NULL)
        {
            (*done)++;
            Report(job, *done);
        }
    }
    kept = subtreeKept;
    return ok;
}

// A folder's entries, listed before any is touched: taking entries out of a
// folder that's being walked could pass some over.
static void ListNames(const char *folder, std::vector<std::string> &names)
{
    Walk w;
    if (!WalkOpen(w, folder))
        return; // an empty folder
    while (WalkNext(w))
        names.push_back(std::string(w.name));
    WalkClose(w);
}

// MergeTree for a move on one drive: each entry dest doesn't have goes over
// whole, by a rename, so it's instant whatever the size (issue #208). Folders
// in both are gone into, and a name dest already has is left where it is and
// noted in state.skipped. Names stay as they are: the drive holds them now.
static StepResult MergeByRename(FileJob &job, const char *source, const char *dest, char *failedName,
                                MergeState &state)
{
    if (Cancelled(job))
        return STEP_CANCELLED;
    if (!Exists(dest))
    {
        if (!MoveFileA(source, dest))
        {
            dprintf("[files] a rename in a merge failed (error %lu)\n", GetLastError());
            _snprintf(failedName, FILE_PATH_SIZE, "%s", dest);
            failedName[FILE_PATH_SIZE - 1] = '\0';
            return STEP_WRITE_FAILED;
        }
        state.moved.push_back(std::make_pair(std::string(source), std::string(dest)));
        return STEP_OK;
    }
    if (!IsFolder(source) || !IsFolder(dest))
    {
        state.skipped.push_back(std::string(source));
        return STEP_OK;
    }
    std::vector<std::string> names;
    ListNames(source, names);
    for (size_t i = 0; i < names.size(); ++i)
    {
        char from[FILE_PATH_SIZE], to[FILE_PATH_SIZE];
        if (!Join(source, names[i].c_str(), from) || !Join(dest, names[i].c_str(), to))
        {
            _snprintf(failedName, FILE_PATH_SIZE, "%s", names[i].c_str());
            failedName[FILE_PATH_SIZE - 1] = '\0';
            return STEP_WRITE_FAILED;
        }
        const StepResult result = MergeByRename(job, from, to, failedName, state);
        if (result != STEP_OK)
            return result;
    }
    return STEP_OK;
}

// Puts back what MergeByRename moved, newest first. False if some of it
// couldn't be, which leaves it in the destination rather than lost.
static bool PutBackMoved(MergeState &state)
{
    bool ok = true;
    for (size_t i = state.moved.size(); i > 0; --i)
    {
        if (!MoveFileA(state.moved[i - 1].second.c_str(), state.moved[i - 1].first.c_str()))
        {
            LogPath("couldn't put back", state.moved[i - 1].first.c_str());
            ok = false;
        }
    }
    state.moved.clear();
    return ok;
}

// The source's folders MergeByRename emptied. Only ever folders with nothing
// in them: whatever is still there was left on purpose. skipped is sorted.
static void RemoveEmptied(const char *path, const std::vector<std::string> &skipped)
{
    if (!IsFolder(path) || std::binary_search(skipped.begin(), skipped.end(), std::string(path), PathLessNoCase))
        return;
    std::vector<std::string> names;
    ListNames(path, names);
    for (size_t i = 0; i < names.size(); ++i)
    {
        char child[FILE_PATH_SIZE];
        if (Join(path, names[i].c_str(), child))
            RemoveEmptied(child, skipped);
    }
    RemoveDirectoryA(path); // only succeeds when empty
}

// "Hdd1" of "Hdd1:\Games": the same drive, a move is a rename.
static bool SameDrive(const char *a, const char *b)
{
    const char *ca = strchr(a, ':');
    const char *cb = strchr(b, ':');
    return ca != NULL && cb != NULL && (ca - a) == (cb - b) && _strnicmp(a, b, ca - a) == 0;
}

static void Finish(FileJob &job, QueueOutcome outcome, StringId text, const char *detail)
{
    Lock();
    job.state = QUEUE_FINISHED;
    job.outcome = outcome;
    _snprintf(job.resultText, sizeof(job.resultText), "%s", Tr(text));
    _snprintf(job.resultDetail, sizeof(job.resultDetail), "%s", detail != NULL ? detail : "");
    job.resultText[sizeof(job.resultText) - 1] = job.resultDetail[sizeof(job.resultDetail) - 1] = '\0';
    Unlock();
}

static void SetPhase(FileJob &job, StringId phase, unsigned long long total)
{
    Lock();
    _snprintf(job.phase, sizeof(job.phase), "%s", Tr(phase));
    job.phase[sizeof(job.phase) - 1] = '\0';
    job.done = 0;
    job.total = total;
    MeterReset(job.meter);
    Unlock();
}

static void RunDelete(FileJob &job)
{
    LogPath("deleting", job.source);
    unsigned long long bytes = 0, items = 0;
    SetPhase(job, STR_FILES_COUNTING, 0);
    Measure(job.source, &bytes, &items);
    SetPhase(job, STR_FILES_DELETING, items);
    unsigned long long done = 0;
    const bool ok = RemoveTree(&job, job.source, &done);
    if (Cancelled(job))
        Finish(job, QUEUE_OUTCOME_CANCELLED, STR_FILES_CANCELLED, Tr(STR_FILES_SOME_WERE_ALREADY_DELETED));
    else if (!ok)
        Finish(job, QUEUE_OUTCOME_FAILED, STR_FILES_COULDNT_DELETE, Tr(STR_FILES_SOME_COULDNT_BE_REMOVED));
    else
        Finish(job, QUEUE_OUTCOME_INSTALLED, STR_FILES_DELETED, NULL);
}

// Creates dir and every missing folder above it on the same drive.
static bool EnsureDirectoryTree(const char *dir)
{
    if (IsFolder(dir))
        return true;
    char build[FILE_PATH_SIZE];
    if (strlen(dir) >= sizeof(build))
        return false;
    strcpy(build, dir);
    size_t len = strlen(build);
    while (len > 0 && build[len - 1] == '\\')
        build[--len] = '\0';
    char *colon = strchr(build, ':');
    if (colon == NULL || colon[1] != '\\')
        return false;
    for (char *p = colon + 2; *p != '\0'; ++p)
    {
        if (*p == '\\')
        {
            *p = '\0';
            if (!IsFolder(build))
                CreateDirectoryA(build, NULL);
            *p = '\\';
        }
    }
    if (!IsFolder(build))
        CreateDirectoryA(build, NULL);
    return IsFolder(build);
}

// Removes the <ContentType> and <TitleID> folders left behind on the source
// drive after moving a Content package, only if each is now empty (leaving
// saves, DLC, updates or other discs untouched).
static void RemoveEmptyContentParents(const char *sourceFile)
{
    char dir[FILE_PATH_SIZE];
    _snprintf(dir, sizeof(dir), "%s", sourceFile);
    dir[sizeof(dir) - 1] = '\0';
    for (int up = 0; up < 2; ++up)
    {
        char *slash = strrchr(dir, '\\');
        if (slash == NULL)
            break;
        *slash = '\0';
        RemoveDirectoryA(dir); // only succeeds when empty
    }
}

// A move into a folder of the same name on the same drive.
static void RunMergeMove(FileJob &job, const char *dest, StringId failed)
{
    MergeState merge;
    char failedName[FILE_PATH_SIZE] = "";
    LogPath("merging, on one drive, into existing", dest);
    SetPhase(job, STR_FILES_MOVING, 0);
    const StepResult result = MergeByRename(job, job.source, dest, failedName, merge);
    if (result != STEP_OK)
    {
        const bool back = PutBackMoved(merge);
        if (result == STEP_CANCELLED)
        {
            Finish(job, QUEUE_OUTCOME_CANCELLED, STR_FILES_CANCELLED, back ? Tr(STR_FILES_NOTHING_WAS_LEFT) : NULL);
            return;
        }
        char detail[160];
        TrFormat(detail, sizeof(detail), STR_FILES_COULDNT_WRITE, LastPart(failedName));
        detail[sizeof(detail) - 1] = '\0';
        Finish(job, QUEUE_OUTCOME_FAILED, failed, detail);
        return;
    }
    std::sort(merge.skipped.begin(), merge.skipped.end(), PathLessNoCase);
    RemoveEmptied(job.source, merge.skipped);
    dprintf("[files] merge moved %lu item(s) and kept %lu already in the destination\n",
            (unsigned long)merge.moved.size(), (unsigned long)merge.skipped.size());
    if (!merge.skipped.empty())
        Finish(job, QUEUE_OUTCOME_PARTIAL, STR_FILES_MOVED, Tr(STR_FILES_ALREADY_THERE_LEFT));
    else if (Exists(job.source))
        Finish(job, QUEUE_OUTCOME_PARTIAL, STR_FILES_MOVED, Tr(STR_FILES_ORIGINAL_NOT_ALL_REMOVED));
    else
        Finish(job, QUEUE_OUTCOME_INSTALLED, STR_FILES_MOVED, NULL);
}

// Whether the folder's drive has room for bytes - yes when it won't say.
static bool RoomFor(const char *folder, unsigned long long bytes)
{
    char root[8];
    const char *colon = strchr(folder, ':');
    if (colon == NULL || colon - folder >= 5)
        return true;
    _snprintf(root, sizeof(root), "%.*s\\", (int)(colon - folder + 1), folder);
    root[sizeof(root) - 1] = '\0';
    ULARGE_INTEGER freeToCaller;
    return !GetDiskFreeSpaceExA(root, &freeToCaller, NULL, NULL) || freeToCaller.QuadPart >= bytes;
}

static void RunCopyOrMove(FileJob &job)
{
    const bool gameMove = (job.kind == FILE_JOB_MOVE_GAME);
    const bool move = (job.kind == FILE_JOB_MOVE || gameMove);
    const StringId failed = move ? STR_FILES_COULDNT_MOVE : STR_FILES_COULDNT_COPY;
    MergeState merge;
    char dest[FILE_PATH_SIZE], name[FATX_NAME_MAX + 1];
    FatxName(job.destFolder, job.name, IsUsbVolumePath(job.source), name);
    if (!Join(job.destFolder, name, dest))
    {
        Finish(job, QUEUE_OUTCOME_FAILED, failed, Tr(STR_FILES_PATH_TOO_LONG));
        return;
    }
    LogPath(move ? "moving" : "copying", job.source);
    LogPath("  to", dest);

    if (gameMove)
    {
        if (!Exists(job.source))
        {
            Finish(job, QUEUE_OUTCOME_FAILED, failed, NULL);
            return;
        }
        if (!EnsureDirectoryTree(job.destFolder))
        {
            Finish(job, QUEUE_OUTCOME_FAILED, failed, Tr(STR_MOVE_TO_DEFAULT_COULDNT_CREATE));
            return;
        }
    }

    // A Games on Demand / SVOD package keeps its chunks in a "<file>.data"
    // folder beside the header file; move both together as one unit.
    char dataSource[FILE_PATH_SIZE] = "";
    char dataDest[FILE_PATH_SIZE] = "";
    bool hasData = false;
    if (gameMove && !IsFolder(job.source))
    {
        if (strlen(job.source) + 5 >= sizeof(dataSource) || strlen(dest) + 5 >= sizeof(dataDest))
        {
            Finish(job, QUEUE_OUTCOME_FAILED, failed, Tr(STR_FILES_PATH_TOO_LONG));
            return;
        }
        _snprintf(dataSource, sizeof(dataSource), "%s.data", job.source);
        _snprintf(dataDest, sizeof(dataDest), "%s.data", dest);
        dataSource[sizeof(dataSource) - 1] = dataDest[sizeof(dataDest) - 1] = '\0';
        hasData = IsFolder(dataSource);
    }

    const bool destExists = Exists(dest);
    const bool dataExists = hasData && Exists(dataDest);
    // A folder into an existing folder of the same name is merged: new
    // entries go in, anything already there stays. Moving a library game
    // keeps its all-or-nothing check, and a file can't merge into anything.
    const bool canMerge = !gameMove && destExists && IsFolder(job.source) && IsFolder(dest);
    if (dataExists || (destExists && !canMerge))
    {
        Finish(job, QUEUE_OUTCOME_FAILED, failed, Tr(STR_FILES_ALREADY_THERE));
        return;
    }
    // A folder into itself, or one of its own folders, would never end.
    const size_t sourceLength = strlen(job.source);
    if (_strnicmp(dest, job.source, sourceLength) == 0 && (dest[sourceLength] == '\\' || dest[sourceLength] == '\0'))
    {
        Finish(job, QUEUE_OUTCOME_FAILED, failed, Tr(STR_FILES_INTO_ITSELF));
        return;
    }

    // On the same drive a move is a rename: instant, whatever the size.
    // Merging, it's a rename for each entry the destination hasn't got. A
    // drive the console won't mount is only ever read, so never either.
    if (move && canMerge && SameDrive(job.source, dest) && !IsUsbVolumePath(job.source))
    {
        RunMergeMove(job, dest, failed);
        return;
    }
    if (move && SameDrive(job.source, dest) && !canMerge)
    {
        SetPhase(job, STR_FILES_MOVING, 0);
        if (!MoveFileA(job.source, dest))
        {
            Finish(job, QUEUE_OUTCOME_FAILED, failed, NULL);
            return;
        }
        if (hasData && !MoveFileA(dataSource, dataDest))
        {
            // Keep source intact if moving the .data folder failed.
            MoveFileA(dest, job.source);
            Finish(job, QUEUE_OUTCOME_FAILED, failed, NULL);
            return;
        }
        if (job.cleanParents)
            RemoveEmptyContentParents(job.source);
        Finish(job, QUEUE_OUTCOME_INSTALLED, STR_FILES_MOVED, NULL);
        return;
    }

    unsigned long long bytes = 0, items = 0;
    SetPhase(job, STR_FILES_COUNTING, 0);
    char tooBig[FILE_PATH_SIZE] = "";
    Measure(job.source, &bytes, &items, tooBig);
    if (canMerge)
    {
        // Progress and free space count only what the merge adds; bytes
        // already in the destination stay put and need neither.
        bytes = 0;
        tooBig[0] = '\0';
        MeasureMergeNeeded(job.source, dest, &bytes, tooBig);
    }
    if (hasData && tooBig[0] == '\0')
        Measure(dataSource, &bytes, &items, tooBig);
    if (tooBig[0] != '\0')
    {
        char detail[FILE_PATH_SIZE + 128];
        TrFormat(detail, sizeof(detail), STR_FILES_OVER_4GB, tooBig);
        Finish(job, QUEUE_OUTCOME_FAILED, failed, detail);
        return;
    }

    if (!RoomFor(job.destFolder, bytes))
    {
        Finish(job, QUEUE_OUTCOME_NO_SPACE, failed, Tr(STR_FILES_NOT_ENOUGH_SPACE));
        return;
    }

    SetPhase(job, move ? STR_FILES_MOVING : STR_FILES_COPYING, bytes);
    // Off the disc, the drive spins up as it does for a disc install -
    // left alone it reads at about a quarter of the speed - and back down
    // once the copy is done, however it ended.
    const bool fromDisc = IsDiscPath(job.source);
    if (fromDisc)
        SpinDiscForCopy();
    unsigned long long done = 0;
    char failedName[FILE_PATH_SIZE] = "";
    if (canMerge)
        LogPath("merging into existing", dest);
    StepResult result = canMerge ? MergeTree(job, job.source, dest, &done, failedName, merge)
                                : CopyTree(job, job.source, dest, &done, failedName);
    if (result == STEP_OK && hasData)
        result = CopyTree(job, dataSource, dataDest, &done, failedName);
    if (fromDisc)
        QuietDiscAfterCopy();
    if (result != STEP_OK)
    {
        // Whatever got there is removed: half a game is worse than none.
        // In a merge, only what this job made is taken back; what was in
        // the destination before stays.
        if (canMerge)
            RollbackMerge(job, merge);
        else
            RemoveTree(&job, dest, NULL);
        if (hasData)
            RemoveTree(&job, dataDest, NULL);
        char detail[160];
        if (result == STEP_CANCELLED)
        {
            Finish(job, QUEUE_OUTCOME_CANCELLED, STR_FILES_CANCELLED, Tr(STR_FILES_NOTHING_WAS_LEFT));
            return;
        }
        TrFormat(detail, sizeof(detail), result == STEP_READ_FAILED ? STR_FILES_COULDNT_READ : STR_FILES_COULDNT_WRITE,
                 LastPart(failedName));
        detail[sizeof(detail) - 1] = '\0';
        Finish(job, QUEUE_OUTCOME_FAILED, failed, detail);
        return;
    }

    if (canMerge && !merge.skipped.empty())
        dprintf("[files] merge kept %lu existing item(s) in the destination\n", (unsigned long)merge.skipped.size());
    if (move)
    {
        SetPhase(job, STR_FILES_REMOVING_ORIGINAL, items);
        unsigned long long removed = 0;
        bool removedAll = true;
        bool keptOriginals = false;
        if (canMerge && !merge.skipped.empty())
        {
            std::sort(merge.skipped.begin(), merge.skipped.end(), PathLessNoCase);
            removedAll = RemoveMovedTree(job, job.source, merge, &removed, keptOriginals);
        }
        else
        {
            removedAll = RemoveTree(&job, job.source, &removed);
            if (hasData)
                removedAll = RemoveTree(&job, dataSource, &removed) && removedAll;
        }
        if (removedAll && job.cleanParents)
            RemoveEmptyContentParents(job.source);
        if (!removedAll)
        {
            Finish(job, QUEUE_OUTCOME_PARTIAL, STR_FILES_MOVED, Tr(STR_FILES_ORIGINAL_NOT_ALL_REMOVED));
            return;
        }
        if (keptOriginals)
        {
            Finish(job, QUEUE_OUTCOME_PARTIAL, STR_FILES_MOVED, Tr(STR_FILES_ALREADY_THERE_LEFT));
            return;
        }
        Finish(job, QUEUE_OUTCOME_INSTALLED, STR_FILES_MOVED, NULL);
        return;
    }
    if (canMerge && !merge.skipped.empty())
        Finish(job, QUEUE_OUTCOME_INSTALLED, STR_FILES_COPIED, Tr(STR_FILES_ALREADY_THERE_KEPT));
    else
        Finish(job, QUEUE_OUTCOME_INSTALLED, STR_FILES_COPIED, NULL);
}

// ---------------------------------------------------------------------------
// An add-on off an installed game's disc
// ---------------------------------------------------------------------------

// The staging file for something that will end up in job.destFolder, on that
// drive, so it lands with a rename. Makes the staging folder.
static bool StagingFileFor(const FileJob &job, char *staging)
{
    char folder[FILE_PATH_SIZE];
    const char *colon = strchr(job.destFolder, ':');
    const int driveLength = colon != NULL ? (int)(colon - job.destFolder) : 0;
    _snprintf(folder, sizeof(folder), "%.*s:\\Omni360Staging", driveLength, job.destFolder);
    folder[sizeof(folder) - 1] = '\0';
    CreateDirectoryA(folder, NULL);
    return Join(folder, job.name, staging);
}

static void RunDiscAddOn(FileJob &job)
{
    const StringId failed = STR_COULDNT_INSTALL;
    char staging[FILE_PATH_SIZE], dest[FILE_PATH_SIZE], detail[160];
    if (!StagingFileFor(job, staging) || !Join(job.destFolder, job.name, dest))
    {
        Finish(job, QUEUE_OUTCOME_FAILED, failed, Tr(STR_FILES_PATH_TOO_LONG));
        return;
    }
    LogPath("installing an add-on from the disc of", job.source);
    LogPath("  to", dest);
    if (Exists(dest))
    {
        Finish(job, QUEUE_OUTCOME_FAILED, failed, Tr(STR_FILES_ALREADY_THERE));
        return;
    }
    if (!EnsureDirectoryTree(job.destFolder))
    {
        Finish(job, QUEUE_OUTCOME_FAILED, failed, Tr(STR_MOVE_TO_DEFAULT_COULDNT_CREATE));
        return;
    }
    const unsigned long long size = job.total;
    DeleteFileA(staging); // what a power cut left
    if (!RoomFor(job.destFolder, size))
    {
        Finish(job, QUEUE_OUTCOME_NO_SPACE, failed, Tr(STR_FILES_NOT_ENOUGH_SPACE));
        return;
    }

    SetPhase(job, STR_INSTALLING, size);
    const DWORD started = GetTickCount();
    GodPackageSource package;
    StepResult result = package.Open(job.source) ? STEP_OK : STEP_READ_FAILED;
    HANDLE out = INVALID_HANDLE_VALUE;
    if (result == STEP_OK)
    {
        out = CreateFileA(staging, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (out == INVALID_HANDLE_VALUE)
            result = STEP_WRITE_FAILED;
    }
    for (unsigned long long done = 0; result == STEP_OK && done < size;)
    {
        const DWORD n = size - done < FILE_COPY_CHUNK ? (DWORD)(size - done) : FILE_COPY_CHUNK;
        DWORD written = 0;
        if (Cancelled(job))
            result = STEP_CANCELLED;
        else if (!package.ReadAt(job.offset + done, g_buffer, n))
            result = STEP_READ_FAILED;
        else if (!WriteFile(out, g_buffer, n, &written, NULL) || written != n)
            result = STEP_WRITE_FAILED;
        else
        {
            done += n;
            Report(job, done);
        }
    }
    if (out != INVALID_HANDLE_VALUE)
        CloseHandle(out);
    if (result == STEP_OK && !MoveFileA(staging, dest))
        result = STEP_WRITE_FAILED;
    dprintf("[files] the disc's add-on: %I64u bytes, result %d, in %lu s\n", size, (int)result,
            (GetTickCount() - started) / 1000);
    if (result == STEP_OK)
    {
        Finish(job, QUEUE_OUTCOME_INSTALLED, STR_FILES_INSTALLED, NULL);
        return;
    }
    DeleteFileA(staging);
    if (result == STEP_CANCELLED)
    {
        Finish(job, QUEUE_OUTCOME_CANCELLED, STR_FILES_CANCELLED, Tr(STR_FILES_NOTHING_WAS_LEFT));
        return;
    }
    TrFormat(detail, sizeof(detail), result == STEP_READ_FAILED ? STR_FILES_COULDNT_READ : STR_FILES_COULDNT_WRITE,
             job.label);
    detail[sizeof(detail) - 1] = '\0';
    Finish(job, QUEUE_OUTCOME_FAILED, failed, detail);
}

// ---------------------------------------------------------------------------
// Title updates from XboxUnity
// ---------------------------------------------------------------------------

// The download's progress callback has no room for the job, and only one
// job runs at a time.
static FileJob *g_downloading = NULL;

// What earlier tries already brought in, so the bar runs on from it.
static unsigned long long g_downloadBase = 0;

static bool DownloadProgress(unsigned long long done, unsigned long long, unsigned long long, unsigned long long)
{
    FileJob &job = *g_downloading;
    Lock();
    job.done = g_downloadBase + done;
    MeterNote(job.meter, GetTickCount(), 1, job.done, job.total);
    Unlock();
    return !Cancelled(job);
}

static unsigned long long FileSizeOf(const char *path)
{
    WIN32_FIND_DATAA found;
    HANDLE h = FindFirstFileA(path, &found);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    FindClose(h);
    return ((unsigned long long)found.nFileSizeHigh << 32) | found.nFileSizeLow;
}

// The file's MD5 as hex, read through in chunks - what XboxUnity checks a
// title update by (XboxUnity.h).
static bool FileMd5(const char *path, char *hex, size_t hexSize)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    br_md5_context ctx;
    br_md5_init(&ctx);
    bool ok = true;
    for (;;)
    {
        DWORD got = 0;
        if (!ReadFile(h, g_buffer, FILE_COPY_CHUNK, &got, NULL))
        {
            ok = false;
            break;
        }
        if (got == 0)
            break;
        br_md5_update(&ctx, g_buffer, got);
    }
    CloseHandle(h);
    if (!ok || hexSize < 33)
        return false;
    unsigned char digest[16];
    br_md5_out(&ctx, digest);
    for (int i = 0; i < 16; ++i)
        _snprintf(hex + i * 2, 3, "%02X", digest[i]);
    hex[32] = '\0';
    return true;
}

#define TU_DOWNLOAD_TRIES 5

static void RunTitleUpdateDownload(FileJob &job)
{
    // Staged on the drive it's going to, so it lands with a rename.
    char staging[FILE_PATH_SIZE], dest[FILE_PATH_SIZE];
    if (!StagingFileFor(job, staging) || !Join(job.destFolder, job.name, dest))
    {
        Finish(job, QUEUE_OUTCOME_FAILED, STR_FILES_COULDNT_DOWNLOAD, Tr(STR_FILES_PATH_TOO_LONG));
        return;
    }
    LogPath("downloading a title update to", dest);

    // A range each time, so a transfer cut off partway keeps what came and
    // the next try asks for the rest - the first one, to XboxUnity's
    // Cloudflare, stopped 22KB short of a 952KB update. A server that
    // ignores the range sends it all again, which is a fresh start.
    const unsigned long long expected = job.total;
    SetPhase(job, STR_FILES_DOWNLOADING, expected);
    DeleteFileA(staging);
    int status = 0;
    unsigned long long have = 0;
    for (int attempt = 0; attempt < TU_DOWNLOAD_TRIES; ++attempt)
    {
        have = FileSizeOf(staging);
        if (expected > 0 && have >= expected)
            break;
        char range[64];
        _snprintf(range, sizeof(range), "Range: bytes=%I64u-\r\n", have);
        range[sizeof(range) - 1] = '\0';
        g_downloading = &job;
        g_downloadBase = have;
        status = HttpGetToFilePlain(job.url, range, staging, expected > have ? expected - have : 0, 30000,
                                    DownloadProgress, have > 0);
        g_downloading = NULL;
        if (status == HTTP_STATUS_CANCELLED || Cancelled(job))
            break;
        have = FileSizeOf(staging);
        if ((status == 200 || status == 206) && (expected == 0 || have == expected))
            break;
        dprintf("[files] title update download, try %d: HTTP %d, %I64u of %I64u bytes\n", attempt + 1, status,
                have, expected);
    }
    if (status == HTTP_STATUS_CANCELLED || Cancelled(job))
    {
        DeleteFileA(staging);
        Finish(job, QUEUE_OUTCOME_CANCELLED, STR_FILES_CANCELLED, NULL);
        return;
    }
    if ((status != 200 && status != 206) || (expected > 0 && have != expected))
    {
        DeleteFileA(staging);
        Finish(job, QUEUE_OUTCOME_FAILED, STR_FILES_COULDNT_DOWNLOAD, Tr(STR_FILES_UNITY_DIDNT_SEND_IT));
        return;
    }

    if (job.md5[0] != '\0')
    {
        SetPhase(job, STR_FILES_CHECKING, 0);
        char got[48] = "";
        if (!FileMd5(staging, got, sizeof(got)) || _stricmp(got, job.md5) != 0)
        {
            dprintf("[files] title update MD5 %s, expected %s - thrown away\n", got, job.md5);
            DeleteFileA(staging);
            Finish(job, QUEUE_OUTCOME_FAILED, STR_FILES_COULDNT_DOWNLOAD, Tr(STR_FILES_DIDNT_MATCH));
            return;
        }
    }

    // One of the same name is the same update, there already.
    SetFileAttributesA(dest, FILE_ATTRIBUTE_NORMAL);
    DeleteFileA(dest);
    if (!MoveFileA(staging, dest))
    {
        DeleteFileA(staging);
        Finish(job, QUEUE_OUTCOME_FAILED, STR_FILES_COULDNT_DOWNLOAD, Tr(STR_FILES_COULDNT_PUT_IT_IN_PLACE));
        return;
    }
    if (!TurnOnTitleUpdateAt(job.titleId, dest))
        Finish(job, QUEUE_OUTCOME_PARTIAL, STR_FILES_INSTALLED, Tr(STR_FILES_TURN_IT_ON_YOURSELF));
    else
        Finish(job, QUEUE_OUTCOME_INSTALLED, STR_FILES_INSTALLED, NULL);
}

static DWORD WINAPI WorkerThread(LPVOID)
{
    for (;;)
    {
        WaitForSingleObject(g_wake, INFINITE);
        for (;;)
        {
            if (InterlockedCompareExchange(&g_stop, 0, 0) != 0)
                return 0;
            FileJob *job = NULL;
            Lock();
            int order[MAX_FILE_JOBS];
            const int count = JobsInOrder(order);
            for (int i = 0; i < count && job == NULL; ++i)
            {
                if (g_jobs[order[i]].state == QUEUE_WAITING)
                    job = &g_jobs[order[i]];
            }
            if (job != NULL)
                job->state = QUEUE_ACTIVE;
            Unlock();
            if (job == NULL)
                break;
            if (job->kind == FILE_JOB_DELETE)
                RunDelete(*job);
            else if (job->kind == FILE_JOB_TITLE_UPDATE)
                RunTitleUpdateDownload(*job);
            else if (job->kind == FILE_JOB_DISC_ADD_ON)
                RunDiscAddOn(*job);
            else
                RunCopyOrMove(*job);
        }
    }
}

// ---------------------------------------------------------------------------
// The queue
// ---------------------------------------------------------------------------

bool StartFileJobs()
{
    if (!g_lockReady)
    {
        InitializeCriticalSection(&g_lock);
        g_lockReady = true;
    }
    if (g_thread != NULL)
        return true;
    g_buffer = (char *)malloc(FILE_COPY_CHUNK);
    g_wake = CreateEvent(NULL, FALSE, FALSE, NULL);
    if (g_buffer == NULL || g_wake == NULL)
        return false;
    InterlockedExchange(&g_stop, 0);
    g_thread = CreateThread(NULL, 64 * 1024, WorkerThread, NULL, 0, NULL);
    // Copies and moves, clear of the UI's core 0.
    if (g_thread != NULL)
        XSetThreadProcessor(g_thread, 3);
    return g_thread != NULL;
}

void StopFileJobs(unsigned long timeoutMs)
{
    if (g_thread == NULL)
        return;
    InterlockedExchange(&g_stop, 1);
    SetEvent(g_wake);
    WaitForSingleObject(g_thread, timeoutMs);
    CloseHandle(g_thread);
    g_thread = NULL;
}

// A slot for one more: an empty one, or else the oldest finished job whose
// popup has gone. -1 when every slot is a job still to do.
static int FreeSlot()
{
    for (int i = 0; i < MAX_FILE_JOBS; ++i)
    {
        if (!g_jobs[i].used)
            return i;
    }
    int order[MAX_FILE_JOBS];
    const int count = JobsInOrder(order);
    for (int i = 0; i < count; ++i)
    {
        if (g_jobs[order[i]].state == QUEUE_FINISHED && g_jobs[order[i]].handedOver)
            return order[i];
    }
    return -1;
}

bool EnqueueFileJob(FileJobKind kind, const char *source, const char *destFolder, int *idOut)
{
    if (g_thread == NULL || source == NULL || strlen(source) >= FILE_PATH_SIZE ||
        (destFolder != NULL && strlen(destFolder) >= FILE_PATH_SIZE))
        return false;
    Lock();
    const int slot = FreeSlot();
    if (slot < 0)
    {
        Unlock();
        return false;
    }
    FileJob &job = g_jobs[slot];
    memset(&job, 0, sizeof(job));
    job.used = true;
    job.id = g_nextId++;
    if (g_nextId >= 1000000)
        g_nextId = FILE_JOB_ID_BASE;
    job.kind = kind;
    job.state = QUEUE_WAITING;
    strcpy(job.source, source);
    if (destFolder != NULL)
        strcpy(job.destFolder, destFolder);
    _snprintf(job.name, sizeof(job.name), "%s", LastPart(source));
    job.name[sizeof(job.name) - 1] = '\0';
    if (idOut != NULL)
        *idOut = job.id;
    Unlock();
    SetEvent(g_wake);
    return true;
}

int EnqueueGameMoveJob(const char *source, const char *destFolder, bool cleanContentParents,
                       unsigned long titleId, const char *label)
{
    if (g_thread == NULL || source == NULL || destFolder == NULL || strlen(source) >= FILE_PATH_SIZE ||
        strlen(destFolder) >= FILE_PATH_SIZE)
        return 0;
    Lock();
    const int slot = FreeSlot();
    if (slot < 0)
    {
        Unlock();
        return 0;
    }
    FileJob &job = g_jobs[slot];
    memset(&job, 0, sizeof(job));
    job.used = true;
    job.id = g_nextId++;
    if (g_nextId >= 1000000)
        g_nextId = FILE_JOB_ID_BASE;
    job.kind = FILE_JOB_MOVE_GAME;
    job.state = QUEUE_WAITING;
    strcpy(job.source, source);
    strcpy(job.destFolder, destFolder);
    _snprintf(job.name, sizeof(job.name), "%s", LastPart(source));
    _snprintf(job.label, sizeof(job.label), "%s", (label != NULL && label[0] != '\0') ? label : job.name);
    job.name[sizeof(job.name) - 1] = job.label[sizeof(job.label) - 1] = '\0';
    job.titleId = titleId;
    job.cleanParents = cleanContentParents;
    const int id = job.id;
    Unlock();
    SetEvent(g_wake);
    return id;
}

bool HasPendingFileJobFor(const char *source)
{
    if (!g_lockReady || source == NULL || source[0] == '\0')
        return false;
    bool found = false;
    Lock();
    for (int i = 0; i < MAX_FILE_JOBS && !found; ++i)
    {
        if (g_jobs[i].used && (g_jobs[i].state == QUEUE_WAITING || g_jobs[i].state == QUEUE_ACTIVE) &&
            _stricmp(g_jobs[i].source, source) == 0)
            found = true;
    }
    Unlock();
    return found;
}

int EnqueueTitleUpdateDownload(const char *url, const char *destFolder, const char *fileName, const char *md5,
                               unsigned long long size, unsigned long titleId, const char *label)
{
    if (g_thread == NULL || url == NULL || destFolder == NULL || fileName == NULL || strlen(url) >= 300 ||
        strlen(destFolder) >= FILE_PATH_SIZE)
        return 0;
    Lock();
    const int slot = FreeSlot();
    if (slot < 0)
    {
        Unlock();
        return 0;
    }
    FileJob &job = g_jobs[slot];
    memset(&job, 0, sizeof(job));
    job.used = true;
    job.id = g_nextId++;
    if (g_nextId >= 1000000)
        g_nextId = FILE_JOB_ID_BASE;
    job.kind = FILE_JOB_TITLE_UPDATE;
    job.state = QUEUE_WAITING;
    strcpy(job.url, url);
    strcpy(job.destFolder, destFolder);
    _snprintf(job.name, sizeof(job.name), "%s", fileName);
    _snprintf(job.md5, sizeof(job.md5), "%s", md5 != NULL ? md5 : "");
    _snprintf(job.label, sizeof(job.label), "%s", label != NULL ? label : fileName);
    job.name[sizeof(job.name) - 1] = job.md5[sizeof(job.md5) - 1] = job.label[sizeof(job.label) - 1] = '\0';
    job.total = size;
    job.titleId = titleId;
    const int id = job.id;
    Unlock();
    SetEvent(g_wake);
    return id;
}

int EnqueueDiscAddOn(const DiscAddOn &addOn, const char *destFolder, unsigned long titleId)
{
    if (g_thread == NULL || destFolder == NULL || strlen(addOn.packagePath) >= FILE_PATH_SIZE ||
        strlen(destFolder) >= FILE_PATH_SIZE)
        return 0;
    Lock();
    const int slot = FreeSlot();
    if (slot < 0)
    {
        Unlock();
        return 0;
    }
    FileJob &job = g_jobs[slot];
    memset(&job, 0, sizeof(job));
    job.used = true;
    job.id = g_nextId++;
    if (g_nextId >= 1000000)
        g_nextId = FILE_JOB_ID_BASE;
    job.kind = FILE_JOB_DISC_ADD_ON;
    job.state = QUEUE_WAITING;
    strcpy(job.source, addOn.packagePath);
    strcpy(job.destFolder, destFolder);
    _snprintf(job.name, sizeof(job.name), "%s", addOn.fileName);
    _snprintf(job.label, sizeof(job.label), "%s", addOn.name);
    job.name[sizeof(job.name) - 1] = job.label[sizeof(job.label) - 1] = '\0';
    job.offset = addOn.offset;
    job.total = addOn.size;
    job.titleId = titleId;
    const int id = job.id;
    Unlock();
    SetEvent(g_wake);
    return id;
}

bool HasDiscAddOnJob(unsigned long titleId, const char *fileName)
{
    if (!g_lockReady)
        return false;
    bool found = false;
    Lock();
    for (int i = 0; i < MAX_FILE_JOBS && !found; ++i)
    {
        const FileJob &job = g_jobs[i];
        found = job.used && job.kind == FILE_JOB_DISC_ADD_ON && job.titleId == titleId &&
                (job.state == QUEUE_WAITING || job.state == QUEUE_ACTIVE) &&
                (fileName == NULL || _stricmp(job.name, fileName) == 0);
    }
    Unlock();
    return found;
}

void MarkFileJobSeen(int id)
{
    Lock();
    FileJob *job = FindJob(id);
    if (job != NULL && job->state == QUEUE_FINISHED)
        job->handedOver = true;
    Unlock();
}

static void Snapshot(FileJob &job, QueueJobSnapshot &out)
{
    memset(&out, 0, sizeof(out));
    out.id = job.id;
    out.kind = QUEUE_JOB_FILE;
    out.state = job.state;
    out.outcome = job.outcome;
    const bool useLabel = (job.kind == FILE_JOB_TITLE_UPDATE || job.kind == FILE_JOB_MOVE_GAME ||
                           job.kind == FILE_JOB_DISC_ADD_ON);
    _snprintf(out.gameName, sizeof(out.gameName), "%s", useLabel ? job.label : job.name);
    out.titleId = job.titleId; // a title update's or game move's game, for its cover on the Queue
    if (job.kind == FILE_JOB_DISC_ADD_ON)
        _snprintf(out.title, sizeof(out.title), "%s", job.label); // its own name says it all
    else if (job.kind == FILE_JOB_TITLE_UPDATE)
        TrFormat(out.title, sizeof(out.title), STR_FILES_DOWNLOAD_INTO, job.destFolder);
    else if (job.kind == FILE_JOB_DELETE)
        TrFormat(out.title, sizeof(out.title), STR_FILES_DELETE_FROM, job.source);
    else
        TrFormat(out.title, sizeof(out.title),
                 (job.kind == FILE_JOB_MOVE || job.kind == FILE_JOB_MOVE_GAME) ? STR_FILES_MOVE_TO : STR_FILES_COPY_TO,
                 job.destFolder);
    out.gameName[sizeof(out.gameName) - 1] = out.title[sizeof(out.title) - 1] = '\0';
    _snprintf(out.phase, sizeof(out.phase), "%s", job.phase);
    if (job.kind != FILE_JOB_DELETE)
    {
        out.bytesDone = job.done;
        out.bytesTotal = job.total;
        if (job.state == QUEUE_ACTIVE)
            MeterRead(job.meter, GetTickCount(), job.total > job.done ? job.total - job.done : 0, &out.bytesPerSec,
                      &out.secondsLeft);
    }
    out.fraction = job.total > 0 ? (float)((double)job.done / (double)job.total) : -1.0f;
    out.stepFraction = out.fraction;
    _snprintf(out.resultText, sizeof(out.resultText), "%s", job.resultText);
    _snprintf(out.resultDetail, sizeof(out.resultDetail), "%s", job.resultDetail);
    out.notify = job.outcome != QUEUE_OUTCOME_CANCELLED;
}

int SnapshotFileJobs(QueueJobSnapshot *out, int maxJobs)
{
    if (!g_lockReady)
        return 0;
    Lock();
    int order[MAX_FILE_JOBS];
    const int count = JobsInOrder(order);
    int n = 0;
    for (int i = 0; i < count && n < maxJobs; ++i)
        Snapshot(g_jobs[order[i]], out[n++]);
    Unlock();
    return n;
}

int PendingFileJobCount()
{
    if (!g_lockReady)
        return 0;
    Lock();
    int n = 0;
    for (int i = 0; i < MAX_FILE_JOBS; ++i)
    {
        if (g_jobs[i].used && (g_jobs[i].state == QUEUE_WAITING || g_jobs[i].state == QUEUE_ACTIVE))
            n++;
    }
    Unlock();
    return n;
}

void CancelFileJob(int id)
{
    Lock();
    FileJob *job = FindJob(id);
    if (job != NULL)
    {
        if (job->state == QUEUE_WAITING)
        {
            job->state = QUEUE_FINISHED;
            job->outcome = QUEUE_OUTCOME_CANCELLED;
            _snprintf(job->resultText, sizeof(job->resultText), "%s", Tr(STR_FILES_CANCELLED));
            job->resultDetail[0] = '\0';
        }
        else
            job->cancel = true;
    }
    Unlock();
}

void RemoveFileJob(int id)
{
    Lock();
    FileJob *job = FindJob(id);
    if (job != NULL && job->state == QUEUE_FINISHED)
        job->used = false;
    Unlock();
}

bool TakeFinishedFileJob(QueueJobSnapshot *out, bool *movedGame, bool *deleted)
{
    if (movedGame != NULL)
        *movedGame = false;
    if (deleted != NULL)
        *deleted = false;
    if (!g_lockReady)
        return false;
    bool found = false;
    Lock();
    for (int i = 0; i < MAX_FILE_JOBS && !found; ++i)
    {
        if (g_jobs[i].used && g_jobs[i].state == QUEUE_FINISHED && !g_jobs[i].handedOver)
        {
            g_jobs[i].handedOver = true;
            if (movedGame != NULL)
                *movedGame = (g_jobs[i].kind == FILE_JOB_MOVE_GAME);
            if (deleted != NULL)
                *deleted = (g_jobs[i].kind == FILE_JOB_DELETE);
            Snapshot(g_jobs[i], *out);
            found = true;
        }
    }
    Unlock();
    return found;
}

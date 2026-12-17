#ifndef NTFS_READER_H
#define NTFS_READER_H

#include <stddef.h>
#include <vector>

// ---------------------------------------------------------------------------
// Reading NTFS
// ---------------------------------------------------------------------------
//
// Enough of NTFS to list folders and read files, for the USB drives the
// console won't mount (UsbVolumes.h). Nothing here can write: it has no way
// to, as all it's given is a function that reads.
//
// Handles: MBR and GPT disks and bare volumes, any cluster and record size,
// fragmented files and file tables (attribute lists), sparse files and NTFS
// compression. Refuses, rather than handing back the wrong bytes: encrypted
// files, and reparse points - links, and the files Windows keeps compressed
// elsewhere ("compact /exe", deduplication, OneDrive placeholders).
//
// The journal isn't replayed. A drive pulled out of a PC mid-write is read as
// it was left.
//
// Nothing on the drive is trusted: every offset and length is checked, so a
// damaged one fails to read instead of crashing the app.
//
// Free of any Xbox header, and of the machine's byte order, so it's tested on
// a PC against volumes made by Windows' and Linux's own tools - see
// tools/test_ntfs. Not safe for two threads on one volume: the caller locks.

typedef unsigned char NtfsU8;
typedef unsigned short NtfsU16;
typedef unsigned int NtfsU32;
typedef unsigned long long NtfsU64;

// Reads from the disk: offset and length are whole 512-byte sectors.
typedef bool (*NtfsReadFn)(void *context, NtfsU64 offset, void *buffer, NtfsU32 length);

// A stretch of a stream: length clusters from cluster vcn of the stream are
// at cluster lcn of the volume, or nowhere - all zeros - if sparse.
struct NtfsRun
{
    NtfsU64 vcn, lcn, length;
    bool sparse;
};

// One attribute's contents, wherever they are.
struct NtfsStream
{
    bool resident;
    std::vector<NtfsU8> value;   // resident: the bytes themselves
    std::vector<NtfsRun> runs;   // otherwise: where they are, in order
    NtfsU64 size;
    NtfsU64 initialized;         // past this, the bytes are zeros
    NtfsU32 unitClusters;        // clusters in a compression unit; 0 if not compressed
    bool encrypted;

    // The compression unit last unpacked, and which it was.
    std::vector<NtfsU8> unit;
    NtfsU64 unitAt;
    bool unitValid;
    size_t lastRun;              // where the last read was, as the next usually follows

    NtfsStream() { Clear(); }
    void Clear();
};

struct NtfsEntry
{
    char name[768];              // UTF-8; 255 characters at most, up to three bytes each
    NtfsU64 ref;                 // its MFT record, for NtfsOpenRef
    NtfsU64 size;
    bool folder;
    bool hidden;                 // hidden or a system file
    bool reparse;
};

struct NtfsVolume
{
    NtfsReadFn read;
    void *context;
    NtfsU64 start;               // where the volume is on the disk, in bytes
    NtfsU64 clusters;
    NtfsU32 clusterSize, recordSize, indexSize;
    NtfsU64 mftAt;               // the file table's first cluster
    NtfsStream mft;
    std::vector<NtfsU8> bounce;
};

// Finds an NTFS volume on the disk - the first one, if it has several - and
// opens it. False if there isn't one.
bool NtfsMount(NtfsVolume *volume, NtfsReadFn read, void *context);

struct NtfsDir
{
    NtfsVolume *volume;
    std::vector<NtfsU8> entries; // the block being read: the root's entries first
    size_t at, end;
    NtfsStream blocks, used;     // the rest, and which of them are in use
    NtfsU64 nextBlock;
    bool failed;                 // something in the folder couldn't be read
};

// path is "Games/Halo 3", with either slash; "" is the top folder. Names
// match whatever their case, in ASCII.
bool NtfsFind(NtfsVolume *volume, const char *path, NtfsEntry *out);
bool NtfsOpenDir(NtfsVolume *volume, NtfsU64 ref, NtfsDir *out);
bool NtfsNextEntry(NtfsDir *dir, NtfsEntry *out);

// A file's contents. False if they can't be read as they are; see above.
bool NtfsOpenRef(NtfsVolume *volume, NtfsU64 ref, NtfsStream *out);
// Exactly length bytes from offset, all within the file.
bool NtfsRead(NtfsVolume *volume, NtfsStream *stream, NtfsU64 offset, void *buffer, NtfsU32 length);

#endif

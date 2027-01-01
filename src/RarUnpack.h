#ifndef RAR_UNPACK_H
#define RAR_UNPACK_H

// Unpacks one file from a RAR on the console, with dmc_unrar (see
// dmc_unrar/README.md) - for DLC and disc images kept compressed in a RAR.
//
// archive.org will unpack a RAR member itself, but not past about 1 GiB for a
// client as slow as a console, and never from an offset (see
// EXTRACTED_SIZE_LIMIT in ArchiveOrgDLC.cpp). So the member's compressed
// bytes are downloaded as a plain range of the RAR, which can be resumed, and
// unpacked here.
//
// RarUnpackFrom does the unpacking, from any RarUnpackInput into any
// RarUnpackOutput. RarUnpackMember is that for DLC: from a file on the drive
// to a file on the drive. RarUnpackBlock does several DLC files at once, out
// of a solid RAR.

#include <vector>

// Called as the file is written; return false to cancel.
typedef bool (*RarUnpackProgressFn)(unsigned long long bytesWritten, unsigned long long bytesTotal);

enum RarUnpackResult
{
    RAR_UNPACK_OK,
    RAR_UNPACK_CANCELLED,
    RAR_UNPACK_NOT_FOUND,    // no file of that name in what was downloaded
    RAR_UNPACK_UNSUPPORTED,  // encrypted, split across volumes, or a method dmc_unrar can't do
    RAR_UNPACK_BAD_DATA,     // the data didn't decode, or its CRC didn't match - or ran out
    RAR_UNPACK_READ_FAILED,  // couldn't open or read the input
    RAR_UNPACK_WRITE_FAILED  // couldn't write the output - a full drive, usually
};

// The RAR as dmc_unrar reads it: from the start of the archive, or at least
// from a point it reads as one (see RarUnpackMember). dmc_unrar reads the
// headers first, then the file's data from start to end.
class RarUnpackInput
{
public:
    virtual ~RarUnpackInput() {}
    virtual unsigned long long Size() = 0;

    // Up to len bytes at offset. Fewer is the end of what can be had - the
    // unpacking then fails, unless it didn't need them.
    virtual unsigned long Read(unsigned long long offset, void *buffer, unsigned long len) = 0;
};

// Where the unpacked file goes, in order.
class RarUnpackOutput
{
public:
    virtual ~RarUnpackOutput() {}
    virtual bool Write(const void *data, unsigned long len) = 0;
};

// Unpacks memberName (its path inside the RAR, '\' or '/' separated) from in
// to out, checking its CRC.
RarUnpackResult RarUnpackFrom(RarUnpackInput *in, const char *memberName, RarUnpackOutput *out,
                              RarUnpackProgressFn progressFn, void printFunction(const char *_format, ...));

// Just the start of memberName: its first `want` bytes into out, or as many
// as decode before in runs short - in may hold only the member's first few
// KB, with Size() still the whole of it. For reading a package's own header
// out of a RAR without downloading the rest. Returns how many were written.
unsigned long RarUnpackPeek(RarUnpackInput *in, const char *memberName, unsigned char *out, unsigned long want,
                            void printFunction(const char *_format, ...));

// ---------------------------------------------------------------------------
// Folder games: every file in the RAR, into a folder
// ---------------------------------------------------------------------------
//
// The ZTM sets hold games as extracted disc folders - default.xex and the
// rest, hundreds of files under one top folder. A RAR has no list of its
// files: each one's header is in front of its data. So each is unpacked as its
// header comes by, as if it were a RAR of its own, and the archive is read
// once, from start to end - while it's still downloading. dmc_unrar wants
// every header before it unpacks anything, which is the whole of the download.
//
// A solid RAR can't be taken a file at a time, since each carries on from the
// one before, and is still done that way. None of the ZTM sets' are (75 looked
// at, the Store's 15 among them, 2026-12-30).

class RarUnpackAllInput : public RarUnpackInput
{
public:
    // It's a solid RAR, and will be read twice: for its headers, then again
    // to unpack it.
    virtual void ReadTwice() {}

    // A solid RAR's headers are all read, and unpacking starts: `unpacked`
    // bytes in all.
    virtual void HeadersRead(unsigned long long unpacked) {}

    // Nothing before offset will be read again - a downloaded copy of it can
    // go. A RAR that isn't solid never goes back past the header it's at.
    virtual void Behind(unsigned long long offset) {}

    // As the files are written; return false to stop. total is 0 unless the RAR
    // is solid: what's still to come isn't known.
    virtual bool Unpacked(unsigned long long done, unsigned long long total) { return true; }
};

// Unpacks every file into destDir, which must exist, making the folders
// below it. A top folder every name shares ("Crysis.1.USA.X360-ZTM\...") is
// left out, so default.xex lands at destDir's top. Names that would leave
// destDir, or that FATX can't hold, are refused as RAR_UNPACK_UNSUPPORTED.
// What was written is left for the caller to remove on a failure.
RarUnpackResult RarUnpackAll(RarUnpackAllInput *in, const char *destDir, void printFunction(const char *_format, ...));

// ---------------------------------------------------------------------------
// DLC: from a file to a file
// ---------------------------------------------------------------------------
//
// The downloaded part doesn't have to be the whole RAR. dmc_unrar is shown a
// RAR made of two parts back to back:
//
//   head        the start of the real RAR - its signature and main header,
//               held in memory
//   packedPath  a file holding the rest: the member's own header and its
//               compressed data
//
// That is enough for a member that doesn't depend on the ones before it. The
// files of a solid RAR do: see RarUnpackBlock.

// For unpacking while packedPath is still downloading. The unpacker reads the
// file as it grows, waiting whenever it catches up, until the downloading
// thread sets state to say there's no more coming.
#define RAR_FEED_DOWNLOADING 0
#define RAR_FEED_COMPLETE    1 // packedPath is all there
#define RAR_FEED_STOPPED     2 // the download gave up; the unpacking stops where the data does

struct RarUnpackFeed
{
    unsigned long long finalSize; // what packedPath will hold once downloaded
    volatile long state;          // RAR_FEED_*, set with InterlockedExchange
};

// Unpacks memberName to outPath, replacing it. On anything but RAR_UNPACK_OK,
// outPath is deleted. feed is NULL for a packedPath that's already complete.
RarUnpackResult RarUnpackMember(const unsigned char *head, unsigned long headLen, const char *packedPath,
                                const char *memberName, const char *outPath, RarUnpackProgressFn progressFn,
                                void printFunction(const char *_format, ...), RarUnpackFeed *feed = NULL);

// ---------------------------------------------------------------------------
// DLC out of a solid RAR: several files, in one go
// ---------------------------------------------------------------------------
//
// In a solid RAR each file carries on from the one before it, so the last one
// can't be unpacked without decoding them all. Taken a file at a time, each
// fetched everything before it again: Sleeping Dogs' 23 files came to 74 GB
// of downloads from a 6.8 GB RAR (issues #220 and #223). So the stretch of
// the RAR that holds the files wanted is downloaded once, and they're unpacked
// out of it in order, as it lands.
//
// The stretch is kept in pieces, since FATX can't hold a file of 4 GB. They
// stay until everything is out, so that a download that was stopped carries on
// from there.

// A header of the RAR, from the walk that listed it (ListDlcMembers).
// dmc_unrar reads every header before it unpacks anything, and without these
// it would wait for the last file's to be downloaded.
struct RarHeaderCopy
{
    unsigned long long offset; // in the RAR
    std::vector<unsigned char> bytes;
};

struct RarPieces
{
    const char *path;             // piece n is this and "-00", "-01"...
    unsigned long long from, to;  // the stretch of the RAR they hold
    unsigned long long pieceSize; // of each but the last
    const std::vector<RarHeaderCopy> *headers;
    volatile long state;          // RAR_FEED_*, set with InterlockedExchange
};

void RarPiecePath(const RarPieces &pieces, int piece, char *out, size_t outSize);

struct RarBlockFile
{
    const char *name;    // its path inside the RAR
    const char *outPath; // the file it's unpacked to, replacing it
};

// Called with its number once files[n] is whole, and closed; false is a
// failure to write it.
typedef bool (*RarFileDoneFn)(int n);

// Unpacks files[0..count) out of the pieces, checking their CRCs. progressFn's
// bytes are of everything decoded, which the files in between are too. Those
// already done stay, whatever this returns.
RarUnpackResult RarUnpackBlock(const RarPieces *pieces, const RarBlockFile *files, int count,
                               RarUnpackProgressFn progressFn, RarFileDoneFn doneFn,
                               void printFunction(const char *_format, ...));

#endif

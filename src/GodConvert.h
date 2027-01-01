#ifndef GOD_CONVERT_H
#define GOD_CONVERT_H

// Converts an Xbox 360 disc image into a Games on Demand (GOD) package - the
// format the dashboard and Aurora launch installed games from:
//
//   <contentRoot>\<TitleID>\00007000\<MediaID>          the header ("LIVE" package)
//   <contentRoot>\<TitleID>\00007000\<MediaID>.data\    Data0000, Data0001, ...
//
// An Original Xbox disc - default.xbe rather than default.xex - becomes the
// same kind of package, as the 360's backwards compatibility runs them, of
// content type 00005000 and named for its title ID, as iso2god-rs does:
//
//   <contentRoot>\<TitleID>\00005000\<TitleID>          and <TitleID>.data\
//
// Only the disc's game partition is copied, and only up to the last sector
// its files use - the rest of a disc is padding, which is why a GOD install
// is smaller than the ISO it came from.
//
// Each data file is up to 0xA1C4 blocks of 4KB. They are grouped 0xCC to a
// sub-hash block (the SHA-1 of every block after it), and each file opens
// with a master hash block listing its sub-hash blocks' SHA-1s. The master
// blocks are then chained from the last file back to the first - each one
// ends with the SHA-1 of the next file's - and the header carries the first
// file's, so the console can verify the whole package from the header down.
//
// The layout follows the original Iso2God and iso2god-rs
// (https://github.com/iliazeus/iso2god-rs, MIT). Where the two differ, this
// does what the original does: the last data file holds only the blocks the
// game uses, where iso2god-rs fills it out to the end of the ISO.
//
// Where the image comes from is the caller's business - a file on a PC, the
// console's disc drive, or anything else that can read at an offset - so the
// same code is tested on a PC against real ISOs.

// Held around each block of a download as it's written, a big read of it, or a
// big write of the package made from it: they're all on one drive, and taking
// turns keeps it from going back and forth between them all the way through
// each.
class DriveTurn
{
public:
    DriveTurn();
    ~DriveTurn();
};

// A disc image, read at arbitrary offsets. ReadAt reads exactly len bytes;
// reads past Size() are the caller's to avoid (GodConvert never asks for them).
class GodSource
{
public:
    virtual ~GodSource() {}
    virtual bool ReadAt(unsigned long long offset, void *buffer, unsigned long len) = 0;
    virtual unsigned long long Size() = 0;
};

#define GOD_CONTENT_GAMES_ON_DEMAND 0x00007000UL // a 360 disc's package
#define GOD_CONTENT_XBOX_ORIGINAL   0x00005000UL // an Original Xbox disc's

// The execution ID from default.xex - what the header says the package is -
// or for an Original Xbox disc, what default.xbe's certificate says.
struct GodTitleInfo
{
    unsigned long contentType;   // GOD_CONTENT_*
    unsigned long mediaId;       // an Original Xbox disc has none: its title ID, which names the package
    unsigned long version;
    unsigned long baseVersion;
    unsigned long titleId;
    unsigned char platform;
    unsigned char executableType;
    unsigned char discNumber;
    unsigned char discCount;
    unsigned long regions;       // GOD_REGION_* it plays in; 0 if the header didn't say
    char name[96];               // an Original Xbox disc's, from default.xbe's certificate, UTF-8; else empty
};

// The regions a disc's header allows, boiled down from the XEX's or the
// XBE's own flags to the three the 360 sells in.
#define GOD_REGION_NTSC_U 0x1UL
#define GOD_REGION_NTSC_J 0x2UL
#define GOD_REGION_PAL    0x4UL

struct GodImageInfo
{
    GodTitleInfo title;

    const char *imageType;          // "XGD2", "XGD3", ... for logs
    unsigned long long rootOffset;  // where the game partition starts in the image
    unsigned long long usedSize;    // bytes of the partition the game's files reach
    unsigned long long fileBytes;   // every file's size, added up
    unsigned long long contentBytes; // the files under a top-level "content" folder
    unsigned long contentTitleId;   // the game the first package there is for, from its header; 0 if none

    unsigned long blockCount;       // 4KB blocks to copy
    unsigned long partCount;        // Data files
    unsigned long long outputSize;  // every byte the package will take, header included
};

enum GodResult
{
    GOD_OK,
    GOD_NOT_A_DISC_IMAGE,    // no Xbox game partition found
    GOD_BAD_FILESYSTEM,      // the partition's directory tables don't parse
    GOD_NO_DEFAULT_XEX,      // neither \default.xex nor an Original Xbox disc's \default.xbe
    GOD_BAD_XEX,             // default.xex has no readable execution ID, or default.xbe no certificate
    GOD_READ_FAILED,
    GOD_WRITE_FAILED,
    GOD_OUT_OF_MEMORY,
    GOD_CANCELLED
};

const char *GodResultText(GodResult result);

// The title of a default.xex or default.xbe on the drive - an extracted
// game's - from its header, as GodInspect reads a disc's.
GodResult GodReadExecutableFile(const char *path, GodTitleInfo *out);

// Reads the image's filesystem and default.xex, and works out how big the
// package will be - enough to check the free space before starting.
GodResult GodInspect(GodSource *source, GodImageInfo *outInfo);

// An installed Games on Demand package, read as the disc it was made from: the
// game partition from its start, past the hash blocks its Data files have
// between. For the packages made here and the ones PC tools make, which lay
// them out alike. Microsoft's own downloads have the file system somewhere
// else in them, so in one of those GodListFolder finds no disc at all.
class GodPackageSource : public GodSource
{
public:
    GodPackageSource();
    ~GodPackageSource();

    // The package's header file; its Data files are in "<it>.data" beside it.
    bool Open(const char *packagePath);
    void Close();

    bool ReadAt(unsigned long long offset, void *buffer, unsigned long len);
    unsigned long long Size();

private:
    GodPackageSource(const GodPackageSource &);
    GodPackageSource &operator=(const GodPackageSource &);

    char dataDir[560];
    void *file;          // the Data file last read from
    unsigned long part;  // which one it is
    unsigned long blocks; // data blocks, in all of them
};

// A file on a disc: its path under the folder asked for, and where it is in
// the source.
struct GodDiscFile
{
    char path[256];
    unsigned long long offset;
    unsigned long size;
};

// The files under one of a disc's top-level folders (rootOffset: where its
// game partition starts), reading only that folder's own tables - GodInspect
// reads every one on the disc. How many, at most max; 0 for none, or no such
// folder; -1 if there's no disc there, or it couldn't be read.
int GodListFolder(GodSource *source, unsigned long long rootOffset, const char *folder, GodDiscFile *out, int max);

// A disc that is mostly a content folder: packages for the console's Content
// folder, with a small default.xex that copies them there - an install disc
// (Batman: Arkham Origins disc 2) or Microsoft's stock DLC installer
// (Fallout 3 GOTY disc 2, Mass Effect's bonus disc...). Its packages are
// what to install, not a Games on Demand package of the disc.
bool GodIsContentDisc(const GodImageInfo &info);

// Called after every sub-hash group (816KB) with bytes of the image copied so
// far. Returning false cancels the conversion.
typedef bool (*GodProgressFn)(unsigned long long bytesDone, unsigned long long bytesTotal, void *context);

// Where a conversion's time went, in milliseconds - for the log, to see
// whether the source, the hashing or the drive being written to is what
// limits the speed.
struct GodTimings
{
    double readMs;      // waiting for the source
    double hashMs;
    double writeMs;
    double progressMs;  // inside the progress callback (drawing, the cancel prompt)
};

// A disc image read through its filesystem: only the sectors its files and
// directory tables are in are read from the source, and every other byte
// comes back zero. An Original Xbox disc needs it - the 360's drive refuses
// to read its security ranges (status 0xC0000010), stretches no file is ever
// in, so copying the partition straight through stops at the first one.
// It skips the filler between files too, so it's faster.
//
// Build() walks the filesystem once; until it succeeds, reads pass straight
// through. Reading only forward is fine - ReadAheadSource sits on top.
class UsedSectorsSource : public GodSource
{
public:
    UsedSectorsSource(GodSource *inner, unsigned long long rootOffset);
    ~UsedSectorsSource();

    GodResult Build();
    bool ReadAt(unsigned long long offset, void *buffer, unsigned long len);
    unsigned long long Size() { return inner->Size(); }

    unsigned long long UsedBytes() const { return usedBytes; } // for the log
    unsigned long Extents() const { return count; }

private:
    GodSource *inner;
    unsigned long long rootOffset;
    unsigned long long *starts; // partition-relative byte ranges, sorted and merged
    unsigned long long *ends;
    unsigned long count;
    unsigned long long usedBytes;
};

// Largest icon the header has room for (metadata version 2 thumbnails).
#define GOD_ICON_MAX 0x3D00

// Writes the package under contentRoot (e.g. "Hdd1:\Content\0000000000000000").
// titleName is UTF-8 and goes in the header for the dashboard to show.
// iconPng, if non-NULL, is the title's icon as a PNG of at most GOD_ICON_MAX
// bytes (a larger one is left out) - what the dashboard, Aurora and our own
// library show for the game.
//
// The header is written last, so a package is only ever visible once it is
// whole. On any failure, what was written is removed again. outPackagePath,
// if non-NULL, gets the header's path, and outTimings where the time went.
GodResult GodConvert(GodSource *source, const GodImageInfo &info, const char *contentRoot,
                     const char *titleName, const unsigned char *iconPng, unsigned long iconPngSize,
                     GodProgressFn progress, void *progressContext,
                     char *outPackagePath, unsigned long outPackagePathSize,
                     GodTimings *outTimings = 0);

// Whether a disc that has turned out to be this one should go on being
// written as a package - or isn't one to install that way.
typedef bool (*GodWantPackageFn)(const GodImageInfo &info, void *context);

// The same package GodConvert writes, made while the image is still arriving:
// a game installs as it downloads, where GodConvert has to wait for all of it.
//
// The image is fed in from its start, in pieces of any size. A package's Data
// files are the game partition in order, so they can be written as it passes.
// What GodConvert knows from the start - which game it is, and how far into
// the partition its files reach - is in the disc's file system, and that can
// be anywhere: it's read back out of the Data files once they hold it. The
// size matters only at the end, and the name not until Install().
//
// The files go in a folder of their own, on the drive the package is for, and
// nothing outside it is touched until Install() moves them into place. So a
// download that stops, or fails its checksum, leaves nothing to clean up
// after but that folder, and deleting this does that.
//
// Hashing, writing and reading back are on a thread of its own; Feed only
// copies, and waits when that thread is behind.
class GodStreamWriter
{
public:
    // want, if given, is asked once, on this class's own thread, as soon as
    // the disc is known. On false the writing stops there and what was
    // written is deleted.
    GodStreamWriter(const char *dir, unsigned long long imageSize, GodWantPackageFn want = 0, void *wantContext = 0);
    ~GodStreamWriter();

    bool Start(); // false if there's no memory or no folder for it

    // The image's next len bytes. Once it has stopped - the disc isn't
    // wanted, or a write failed - this does nothing, and Complete says why.
    void Feed(const unsigned char *data, unsigned long len);

    // After the last Feed: waits for everything to be written. GOD_CANCELLED
    // if the disc wasn't wanted.
    GodResult Complete(GodImageInfo *outInfo);

    // After Complete: puts the package in place under contentRoot, replacing
    // any there, as GodConvert would have written it. The header goes last.
    GodResult Install(const char *contentRoot, const char *titleName, const unsigned char *iconPng,
                      unsigned long iconPngSize, char *outPackagePath, unsigned long outPackagePathSize);

    // For the log: readMs is the time Feed's caller waited for the drive.
    // Only once Complete has returned.
    const GodTimings &Timings() const { return timings; }

    void WorkerLoop(); // for the thread's entry point

private:
    struct Batch; // hash blocks and data blocks, laid out as they go on disk
    class WrittenImage;
    friend class WrittenImage;

    bool Claim();
    void Push();
    void Copy(const unsigned char *data, unsigned long len);
    unsigned char *DataAt(Batch &b, unsigned long at) const;
    GodResult WriteBatch(Batch &b);
    bool ReadBack(unsigned long long partitionOffset, unsigned char *out, unsigned long len);
    void Inspect(bool everythingWritten);
    GodResult TrimTo(const GodImageInfo &info);
    void StopWith(GodResult result);
    void CloseParts();
    void DeleteStaged();
    void StagedPart(unsigned long part, char *out, unsigned long outSize) const;

    GodStreamWriter(const GodStreamWriter &);
    GodStreamWriter &operator=(const GodStreamWriter &);

    char dir[320];
    unsigned long long imageSize;
    GodWantPackageFn want;
    void *wantContext;

    enum { BATCHES = 2 };
    Batch *batches;
    unsigned char *masters;       // a master hash block for each Data file there could be
    unsigned char *readBuffer;    // a block, aligned, for ReadBack

    // Feed's side.
    unsigned long long imagePos;
    int candidate;                // which of the places a partition can start is being tried
    bool rooted;                  // it was the right one
    int fillAt;                   // the batch being filled, or -1
    unsigned long fillBytes;      // data bytes in it
    unsigned long fillCapacity;
    unsigned long nextBlock;      // the partition's block after the last batch's
    bool ended;                   // Complete has been called

    // The thread's.
    void *file;                   // the Data file being written
    unsigned long filePart;
    void *readFile;               // an earlier one, being read back
    unsigned long readPart;
    unsigned long writtenBlocks;
    unsigned long partsMade;
    unsigned long long inspectAt; // how much of the partition to have before trying again
    unsigned long long inspectStep;

    // Shared, under the lock. rootOffset is set before the first batch is
    // handed over and never changes.
    void *lock;
    void *batchReady;             // auto-reset: a batch was handed over, or no more are coming
    void *batchFree;              // auto-reset: a batch was written, or the writing stopped
    void *thread;
    int head, count;
    bool noMore;
    bool stopped;
    GodResult result;
    bool inspected;
    GodImageInfo info;
    unsigned long long rootOffset;

    bool complete;
    GodTimings timings;
    double msPerTick;
};

// Copies the disc's files out to destDir as a folder game - default.xex at
// its top, launched as it is rather than through a package. destDir must
// already exist. Files are written in the order they sit on the disc, so the
// source is read front to back. progress gets bytes of file data written of
// the total. On failure what was written is left for the caller to remove.
// FATX holds names of at most 42 characters; a longer one fails as
// GOD_WRITE_FAILED. With onlyUnder, just that top-level folder (and what's
// in it) is copied out - a content disc's "content" folder, say; several
// are "a|b".
GodResult GodExtract(GodSource *source, const GodImageInfo &info, const char *destDir,
                     GodProgressFn progress, void *progressContext, GodTimings *outTimings = 0,
                     const char *onlyUnder = 0);

// Patches an already-written package header to add an icon if it has none.
// Reads the header, writes the icon into both thumbnail slots, recomputes the
// SHA-1, and writes the header back. Returns true only when the icon was
// written; false if the package already has one, the icon is too large, or
// the file can't be read or written.
bool GodPatchIcon(const char *headerPath, const unsigned char *iconPng, unsigned long iconPngSize);

// For an install that ended too abruptly to clean up after itself - the
// console switched off, or the Guide button back to the dashboard. GodConvert
// removes its own partial output on every failure it sees; these are for the
// ones it can't.
//
// GodPackageSizeOnDisk is what the package's files take now, header included,
// or 0 if it has no header - compare it with GodImageInfo::outputSize to tell
// a finished install from a partial one. GodRemovePackage removes whatever of
// the package exists, header first; the title's other content (DLC, title
// updates) is left alone. A media ID equal to the title ID means an Original
// Xbox package, in 00005000 - a 360 disc's media ID never is its title ID.
unsigned long long GodPackageSizeOnDisk(const char *contentRoot, unsigned long titleId, unsigned long mediaId);
void GodRemovePackage(const char *contentRoot, unsigned long titleId, unsigned long mediaId);

#endif

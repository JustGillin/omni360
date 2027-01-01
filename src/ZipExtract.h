#ifndef ZIP_EXTRACT_H
#define ZIP_EXTRACT_H

// ---------------------------------------------------------------------------
// Unpacking .zip archives - the ConsoleMods wiki's xefu packs
// ---------------------------------------------------------------------------
//
// Stored and deflated members only, which is what every zip made on a PC
// holds, and no zip64: the archives this is for are tens of megabytes. Each
// member is inflated 64KB at a time straight into its file, so a 19MB font
// never sits in memory whole, and checked against its CRC-32.

enum ZipResult
{
    ZIP_OK,
    ZIP_NOT_ZIP,        // no end-of-central-directory record - not a zip, or cut short
    ZIP_UNSUPPORTED,    // a method other than stored or deflate, encryption, or zip64
    ZIP_NO_MEMORY,
    ZIP_CORRUPT,        // a header out of place, bad deflate data, or a CRC that didn't match
    ZIP_WRITE_FAILED,   // a file or folder couldn't be made - a full drive
    ZIP_CANCELLED,
    ZIP_EMPTY,          // nothing in it was unpacked - every file outside stripFolder, or none at all
    ZIP_WRONG_FILE,     // ExtractZipPicked: the file is there, but not the size or CRC-32 asked for
    ZIP_BAD_READ_BACK   // ExtractZip with readBack: a file on the drive isn't what was written to it
};

const char *ZipResultText(ZipResult result);

// Called after each file with how far through the archive's unpacked bytes
// it is. Return false to stop.
typedef bool (*ZipProgressFn)(unsigned long long bytesDone, unsigned long long bytesTotal);

// Unpacks the archive under destDir, which is made if it isn't there,
// keeping its folders. With a stripFolder, only what's inside a folder of
// that name (case aside) is unpacked, and every folder down to and including
// it is left out of the path - so "Hacked_Xefu_Pack/Compatibility/xefu.xex"
// with stripFolder "Compatibility" lands as destDir\xefu.xex, whatever the
// pack's top folder happens to be called. A zip with no such folder at all
// is unpacked as it is. stripFolder may be NULL. Folders may be separated by
// '\' as Windows tools write them, as well as '/'. ZIP_EMPTY if nothing was
// unpacked. A stripFolder with a '/' in it is a path from the zip's root
// instead ("Pack/Game/"), as ZipXexFolder gives: only what's under exactly
// that is unpacked.
//
// Names with ".." or a drive in them are refused rather than written
// outside destDir. A name FATX can't hold - over 42 characters - is left
// out rather than failing the lot; *skippedNames (may be NULL) is how many.
//
// With readBack, every file is read off the drive again once they're all
// written, and checked against the zip's CRC-32: for a partition that may be
// damaged, where one file's clusters can turn out to be another's too.
ZipResult ExtractZip(const char *archivePath, const char *destDir, const char *stripFolder, ZipProgressFn progress,
                     int *skippedNames = 0, bool readBack = false);

// Files picked out by their type, wherever they are in the zip, rather than
// by their folder: a game's disc image or ROM, out of Internet Archive's zip
// of it, for a port to play from (see Featured.h's ports). Each lands
// straight in destDir. The first type's file can be held to a size and a
// CRC-32 - the zip's own record of it, so the version a port needs is told
// apart without reading the file twice - and given another name. Progress
// is reported within a file too, a megabyte at a time: a disc image is one
// file of 1.4 GB.
struct ZipPick
{
    const char *types;  // ".iso", or ".bin;.cue": a file whose name ends in one of them
    const char *saveAs; // the first type's file under this name; NULL or "" keeps its own
    unsigned long size; // the first type's file's size, or 0 for any
    unsigned long crc;  // its CRC-32, or 0 for any
};

ZipResult ExtractZipPicked(const char *archivePath, const char *destDir, const ZipPick &pick, ZipProgressFn progress);

// The folder a game is in, for a zip someone other than its maker packed
// (a port copy's, Featured.h), with their readme and links around it: the
// folder of the shallowest default.xex - or, with none, of the shallowest
// .xex that isn't a .dll.xex - as a path from the zip's root ending in '/'
// ("Hollow Knight v1.6 (tokyogamesrgh)/Hollow Knight PT-BR (v1.6)/"), for
// ExtractZip's stripFolder. Empty when it's at the root. False if the zip
// can't be read or has no .xex.
bool ZipXexFolder(const char *archivePath, char *folder, size_t folderSize);

#endif

#ifndef FOLDER_BROWSE_H
#define FOLDER_BROWSE_H

// ---------------------------------------------------------------------------
// What's on the console's drives, a folder at a time
// ---------------------------------------------------------------------------
//
// The listing half of browsing - which drives are there, what a folder
// holds - with nothing about how it's shown. Settings' folder picker uses
// it for Add Folder; a file manager would list the same way, with files.
//
// Paths are the app's usual form: a drive alias and backslashes, no
// trailing separator - "Hdd1:", "Hdd1:\Games\Halo 3". "" is the top level:
// the list of drives.

#define FOLDER_ENTRY_NAME_SIZE 128 // FATX names stop at 42 characters; an exFAT drive's can be longer

struct FolderEntry
{
    char name[FOLDER_ENTRY_NAME_SIZE]; // a drive's alias ("Usb0:") or a folder's or file's name
    bool folder;                       // false for a file
    unsigned long long size;           // a file's bytes; 0 for folders and drives
};

// The drives worth browsing that are there right now: the hard drive, each
// USB port with a FAT32 drive in it, a memory unit in either slot (Mu0:,
// Mu1:) and the built-in flash memory (OnBoardMU:). usbRead adds the exFAT and NTFS ones Omni360 reads itself
// (UsbVolumes.h), for picking a file to copy off: the console can't see them,
// so they're nowhere to keep a library. all adds those, the Original Xbox
// emulator's partition (HddX:) and the disc in the drive (Dvd:), which can be
// read but not written. Returns how many.
int ListDrives(FolderEntry *out, int max, bool all = false, bool usbRead = false);

// The drives a library can be kept on, whether or not they're there: the ith,
// or NULL past the last. ListDrives asks each one, which takes a while.
const char *LibraryDrive(int i);

// Dvd: - the disc, which nothing can be written to.
bool IsDiscPath(const char *path);

// Mu0:, Mu1: or OnBoardMU: - a memory unit in a slot or built into the console.
bool IsMemoryUnitPath(const char *path);

// The disc, or a USB drive Omni360 reads itself (UsbVolumes.h): somewhere
// to copy from, never to.
bool IsReadOnlyPath(const char *path);

// What's in path, folders first and then (with files) files, each A to Z
// ignoring case. Returns how many, or -1 if the folder couldn't be read.
// Past max, the rest are left off.
int ListFolder(const char *path, bool files, FolderEntry *out, int max);

// path with name added ("Hdd1:" + "Games" = "Hdd1:\Games"), or path's
// parent ("Hdd1:\Games" -> "Hdd1:", "Hdd1:" -> ""). False if out is too small.
bool FolderChild(const char *path, const char *name, char *out, size_t outSize);
void FolderParent(const char *path, char *out, size_t outSize);

// "Hard drive", "USB drive", "Memory unit", "Disc" or "Original Xbox
// emulator", for a drive's alias - the words a list puts under it. NULL for
// one it doesn't know.
const char *DriveKind(const char *drive);

#endif

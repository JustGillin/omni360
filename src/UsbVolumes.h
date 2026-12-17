#ifndef USB_VOLUMES_H
#define USB_VOLUMES_H

// ---------------------------------------------------------------------------
// USB drives the console won't mount, read by Omni360 itself (issue #67)
// ---------------------------------------------------------------------------
//
// The kernel mounts FAT32 USB drives as Usb0: to Usb2: and nothing else. An
// exFAT or NTFS drive in a port is still there underneath, as \Device\MassN,
// and its sectors can be read raw (tested on a console, b592) - so this reads
// them, through FatFs (fatfs/) or NtfsReader, and shows the drive as its
// usual UsbN: anyway.
//
// Read only: enough for the file manager to list it and for a copy job to
// copy off it onto the hard drive. Nothing is ever written to the drive.
// Only a port the kernel left unmounted is read this way; a FAT32 drive
// stays the kernel's.
//
// Paths are the app's usual form, "Usb1:\Games\Halo 3". Every function
// here is safe from any thread: one lock is held around each FatFs call.

#include <xtl.h>

#define USB_VOLUME_PORTS 3

// Whether the drive in port (0-2) is one read here, looking again at most
// every couple of seconds: a drive put in is found, one taken out is let go.
bool UsbVolumeHere(int port);

// Whether path is on one of those drives.
bool IsUsbVolumePath(const char *path);

// "exFAT", "NTFS"... for the drive in port; NULL if it isn't one read here.
const char *UsbVolumeFormat(int port);

// As GetFileAttributes: FILE_ATTRIBUTE_DIRECTORY for a folder (and the
// drive itself), FILE_ATTRIBUTE_NORMAL for a file, (DWORD)-1 if it isn't there.
DWORD UsbVolumeAttributes(const char *path);

// A folder's contents, an entry at a time. UsbNextEntry is false at the end.
struct UsbDir;
UsbDir *UsbOpenDir(const char *path);
bool UsbNextEntry(UsbDir *dir, char *name, size_t nameSize, bool *folder, unsigned long long *size);
void UsbCloseDir(UsbDir *dir);

// A file's bytes, from the start. UsbReadFile's got is 0 at the end.
struct UsbFile;
UsbFile *UsbOpenFile(const char *path, unsigned long long *size);
bool UsbReadFile(UsbFile *file, void *buffer, DWORD length, DWORD *got);
// Exactly length bytes from offset, for a disc image, which is read out of
// order.
bool UsbReadFileAt(UsbFile *file, unsigned long long offset, void *buffer, DWORD length);
void UsbCloseFile(UsbFile *file);

#endif

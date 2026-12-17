/*
FILE : UsbVolumes.cpp
PROJECT : Omni360
DESCRIPTION : USB drives the console won't mount, read raw through FatFs
              or NtfsReader.
              See UsbVolumes.h.
*/

#include "UsbVolumes.h"
#include "driveMount.h"    // NtOpenFile, NtClose, RtlInitAnsiString
#include "NtfsReader.h"
#include "OutputConsole.h" // dprintf

#include "../fatfs/ff.h"
#include "../fatfs/diskio.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

extern "C" NTSTATUS NtReadFile(HANDLE FileHandle, HANDLE Event, PIO_APC_ROUTINE ApcRoutine, PVOID ApcContext,
                               PIO_STATUS_BLOCK IoStatusBlock, PVOID Buffer, DWORD Length,
                               PLARGE_INTEGER ByteOffset);

#define SECTOR_SIZE 512                // ffconf.h's FF_MIN_SS and FF_MAX_SS
#define READ_PIECE  (256 * 1024)       // the most asked of the device in one read
#define RECHECK_MS  2000               // how long "there" or "not there" is believed

// One USB port: the raw device under it, and the volume when there's one to
// read - ntfs's or FatFs's. FatFs's volume N is port N.
struct Port
{
    HANDLE device;     // \Device\MassN, open while a drive's mounted here
    bool mounted;
    bool isNtfs;
    FATFS fs;
    NtfsVolume ntfs;
    DWORD mounts;      // goes up each time, so a file opened on the last drive isn't read off this one
    DWORD checkedAt;   // GetTickCount of the last look
    bool checked;
    unsigned char first[SECTOR_SIZE]; // its first sector when mounted: another drive in its place differs
};

static Port g_ports[USB_VOLUME_PORTS];
static CRITICAL_SECTION g_lock;
static volatile LONG g_lockState = 0; // 0 not made, 1 being made, 2 ready

// Made on first use, from whichever thread gets there first.
static void Lock()
{
    if (g_lockState != 2)
    {
        if (InterlockedCompareExchange(&g_lockState, 1, 0) == 0)
        {
            InitializeCriticalSection(&g_lock);
            g_lockState = 2;
        }
        while (g_lockState != 2)
            Sleep(1);
    }
    EnterCriticalSection(&g_lock);
}

static void Unlock() { LeaveCriticalSection(&g_lock); }

static HANDLE OpenMass(int port)
{
    char path[32];
    _snprintf(path, sizeof(path), "\\Device\\Mass%d", port);
    path[sizeof(path) - 1] = '\0';
    STRING name;
    RtlInitAnsiString(&name, path);
    OBJECT_ATTRIBUTES attributes;
    attributes.RootDirectory = NULL;
    attributes.ObjectName = &name;
    attributes.Attributes = 0x40; // OBJ_CASE_INSENSITIVE
    IO_STATUS_BLOCK io;
    HANDLE device = NULL;
    // Opened for reading only: a write to the drive isn't possible from here.
    const NTSTATUS status = NtOpenFile(&device, GENERIC_READ | SYNCHRONIZE, &attributes, &io,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_NONALERT);
    return status < 0 ? NULL : device;
}

static bool ReadSectors(HANDLE device, void *buffer, unsigned long long sector, unsigned long count)
{
    unsigned char *to = (unsigned char *)buffer;
    unsigned long long offset = sector * SECTOR_SIZE;
    unsigned long long left = (unsigned long long)count * SECTOR_SIZE;
    while (left > 0)
    {
        const DWORD piece = left > READ_PIECE ? READ_PIECE : (DWORD)left;
        LARGE_INTEGER at;
        at.QuadPart = (LONGLONG)offset;
        IO_STATUS_BLOCK io;
        if (NtReadFile(device, NULL, NULL, NULL, &io, to, piece, &at) < 0 || io.Information != piece)
            return false;
        to += piece;
        offset += piece;
        left -= piece;
    }
    return true;
}

// --- FatFs's disk functions: the raw device, read only ----------------------

extern "C" DSTATUS disk_status(BYTE pdrv)
{
    return (pdrv < USB_VOLUME_PORTS && g_ports[pdrv].device != NULL) ? 0 : STA_NOINIT;
}

extern "C" DSTATUS disk_initialize(BYTE pdrv)
{
    return disk_status(pdrv); // opened by Check, before FatFs is asked
}

extern "C" DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    if (disk_status(pdrv) != 0)
        return RES_NOTRDY;
    return ReadSectors(g_ports[pdrv].device, buff, sector, count) ? RES_OK : RES_ERROR;
}

extern "C" DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    (void)pdrv; (void)buff; (void)sector; (void)count;
    return RES_WRPRT;
}

extern "C" DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    (void)buff;
    if (disk_status(pdrv) != 0)
        return RES_NOTRDY;
    return cmd == CTRL_SYNC ? RES_OK : RES_PARERR;
}

// And NtfsReader's. context is the port.
static bool ReadForNtfs(void *context, NtfsU64 offset, void *buffer, NtfsU32 length)
{
    const Port &p = *(const Port *)context;
    return p.device != NULL && ReadSectors(p.device, buffer, offset / SECTOR_SIZE, length / SECTOR_SIZE);
}

// --- Finding the drives -----------------------------------------------------

static void Release(Port &p, int port)
{
    if (p.mounted)
    {
        if (!p.isNtfs)
        {
            char drive[4] = { (char)('0' + port), ':', '\0', '\0' };
            f_mount(NULL, drive, 0);
        }
        p.mounted = false;
        p.isNtfs = false;
        dprintf("[usb] Usb%d: let go\n", port);
    }
    if (p.device != NULL)
    {
        NtClose(p.device);
        p.device = NULL;
    }
}

// Under the lock. A drive that's mounted stays mounted while its first
// sector still reads the same - mounting again would cut off a copy reading
// from it.
static void Check(int port)
{
    Port &p = g_ports[port];
    const DWORD now = GetTickCount();
    if (p.checked && now - p.checkedAt < RECHECK_MS)
        return;
    p.checked = true;
    p.checkedAt = now;

    static unsigned char sector[SECTOR_SIZE];
    if (p.mounted)
    {
        if (ReadSectors(p.device, sector, 0, 1) && memcmp(sector, p.first, SECTOR_SIZE) == 0)
            return;
        Release(p, port); // taken out, or another drive in its place - looked at afresh below
        p.checked = true;
    }

    // The kernel has it, as FAT32: nothing to do here.
    char root[8];
    _snprintf(root, sizeof(root), "Usb%d:\\", port);
    root[sizeof(root) - 1] = '\0';
    const DWORD attributes = GetFileAttributesA(root);
    if (attributes != (DWORD)-1 && (attributes & FILE_ATTRIBUTE_DIRECTORY))
        return;

    if (p.device == NULL)
        p.device = OpenMass(port);
    if (p.device == NULL)
        return;
    if (!ReadSectors(p.device, sector, 0, 1))
    {
        Release(p, port); // an empty port opens, but won't read
        return;
    }
    char drive[4] = { (char)('0' + port), ':', '\0', '\0' };
    p.isNtfs = NtfsMount(&p.ntfs, ReadForNtfs, &p);
    const FRESULT result = p.isNtfs ? FR_OK : f_mount(&p.fs, drive, 1);
    if (result != FR_OK)
    {
        // Nothing either knows: logged once a drive, while it stays in.
        static unsigned char loggedType[USB_VOLUME_PORTS];
        const unsigned char type = sector[0x1C2];
        if (loggedType[port] != type + 1)
        {
            loggedType[port] = (unsigned char)(type + 1);
            dprintf("[usb] Usb%d: a drive Omni360 can't read (partition type %02X, FatFs %d)\n", port, type,
                    (int)result);
        }
        f_mount(NULL, drive, 0);
        Release(p, port);
        return;
    }
    p.mounted = true;
    p.mounts++;
    memcpy(p.first, sector, SECTOR_SIZE);
    dprintf("[usb] Usb%d: %s drive, read by Omni360\n", port, UsbVolumeFormat(port));
}

bool UsbVolumeHere(int port)
{
    if (port < 0 || port >= USB_VOLUME_PORTS)
        return false;
    Lock();
    Check(port);
    const bool here = g_ports[port].mounted;
    Unlock();
    return here;
}

const char *UsbVolumeFormat(int port)
{
    if (port < 0 || port >= USB_VOLUME_PORTS || !g_ports[port].mounted)
        return NULL;
    if (g_ports[port].isNtfs)
        return "NTFS";
    switch (g_ports[port].fs.fs_type)
    {
    case FS_FAT12: return "FAT12";
    case FS_FAT16: return "FAT16";
    case FS_FAT32: return "FAT32";
    case FS_EXFAT: return "exFAT";
    }
    return NULL;
}

// "Usb1:\Games\Halo 3" -> port 1, "1:/Games/Halo 3"; NTFS wants it from the
// third character. False if it isn't a
// UsbN: path, or the drive isn't one read here.
static bool ToFatFs(const char *path, int *port, char *out, size_t outSize)
{
    if (path == NULL || _strnicmp(path, "Usb", 3) != 0 || path[3] < '0' || path[3] > '2' || path[4] != ':')
        return false;
    const int n = path[3] - '0';
    if (!UsbVolumeHere(n))
        return false;
    const char *rest = path + 5;
    while (*rest == '\\' || *rest == '/')
        ++rest;
    const int written = _snprintf(out, outSize, "%d:/%s", n, rest);
    if (written < 0 || written >= (int)outSize)
        return false;
    for (char *c = out; *c != '\0'; ++c)
        if (*c == '\\')
            *c = '/';
    size_t len = strlen(out);
    while (len > 3 && out[len - 1] == '/')
        out[--len] = '\0';
    if (port != NULL)
        *port = n;
    return true;
}

bool IsUsbVolumePath(const char *path)
{
    char fat[8];
    // Only the drive's part is needed to tell.
    if (path == NULL || strlen(path) < 5)
        return false;
    char drive[8];
    memcpy(drive, path, 5);
    drive[5] = '\0';
    return ToFatFs(drive, NULL, fat, sizeof(fat));
}

DWORD UsbVolumeAttributes(const char *path)
{
    char fat[MAX_PATH * 2];
    int port = 0;
    if (!ToFatFs(path, &port, fat, sizeof(fat)))
        return (DWORD)-1;
    if (strlen(fat) <= 3)
        return FILE_ATTRIBUTE_DIRECTORY; // the drive itself
    Port &p = g_ports[port];
    bool found, folder;
    Lock();
    if (p.isNtfs)
    {
        NtfsEntry entry;
        found = NtfsFind(&p.ntfs, fat + 3, &entry);
        folder = entry.folder;
    }
    else
    {
        FILINFO info;
        found = f_stat(fat, &info) == FR_OK;
        folder = found && (info.fattrib & AM_DIR) != 0;
    }
    Unlock();
    if (!found)
        return (DWORD)-1;
    return folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}

// --- Folders and files --------------------------------------------------------

struct UsbDir
{
    Port *port;
    DWORD mounts; // the port's, when this was opened
    bool isNtfs;
    DIR dir;
    NtfsDir ntfs;
};

// Where a file's pieces are on an exFAT drive, worked out once, so that a
// seek in a 7 GB image needn't follow the chain of them from its start. Room
// for about 2000 pieces; a file in more than that seeks slowly. (NTFS keeps
// such a map itself, and NtfsReader reads it on opening.)
#define SEEK_MAP_SIZE 4096

struct UsbFile
{
    Port *port;
    DWORD mounts;
    bool isNtfs;
    FIL file;
    DWORD seekMap[SEEK_MAP_SIZE];
    bool seekMapTried;
    NtfsStream ntfs;
    unsigned long long at; // NTFS: where UsbReadFile is
};

// Under the lock. Whether what this was opened on is still the drive there.
template <class T> static bool SameDrive(const T *opened)
{
    return opened->port->mounted && opened->port->mounts == opened->mounts;
}

UsbDir *UsbOpenDir(const char *path)
{
    char fat[MAX_PATH * 2];
    int port = 0;
    if (!ToFatFs(path, &port, fat, sizeof(fat)))
        return NULL;
    UsbDir *d = new UsbDir;
    Port &p = g_ports[port];
    Lock();
    d->port = &p;
    d->mounts = p.mounts;
    d->isNtfs = p.isNtfs;
    bool opened;
    if (p.isNtfs)
    {
        NtfsEntry entry;
        opened = NtfsFind(&p.ntfs, fat + 3, &entry) && NtfsOpenDir(&p.ntfs, entry.ref, &d->ntfs);
    }
    else
        opened = f_opendir(&d->dir, fat) == FR_OK;
    Unlock();
    if (!opened)
    {
        delete d;
        return NULL;
    }
    return d;
}

bool UsbNextEntry(UsbDir *dir, char *name, size_t nameSize, bool *folder, unsigned long long *size)
{
    if (dir == NULL)
        return false;
    for (;;)
    {
        // System and hidden entries stay out of sight, as Windows keeps
        // them: "System Volume Information" and the like. So do NTFS's links
        // to folders, which can lead back to where they're from.
        if (dir->isNtfs)
        {
            NtfsEntry entry;
            Lock();
            const bool more = SameDrive(dir) && NtfsNextEntry(&dir->ntfs, &entry);
            Unlock();
            if (!more)
                return false;
            if (entry.hidden || (entry.folder && entry.reparse))
                continue;
            _snprintf(name, nameSize, "%s", entry.name);
            *folder = entry.folder;
            *size = entry.folder ? 0 : entry.size;
        }
        else
        {
            FILINFO info;
            Lock();
            const FRESULT result = f_readdir(&dir->dir, &info);
            Unlock();
            if (result != FR_OK || info.fname[0] == '\0')
                return false;
            if (info.fattrib & (AM_SYS | AM_HID))
                continue;
            _snprintf(name, nameSize, "%s", info.fname);
            *folder = (info.fattrib & AM_DIR) != 0;
            *size = *folder ? 0 : (unsigned long long)info.fsize;
        }
        name[nameSize - 1] = '\0';
        return true;
    }
}

void UsbCloseDir(UsbDir *dir)
{
    if (dir == NULL)
        return;
    if (!dir->isNtfs)
    {
        Lock();
        f_closedir(&dir->dir);
        Unlock();
    }
    delete dir;
}

UsbFile *UsbOpenFile(const char *path, unsigned long long *size)
{
    char fat[MAX_PATH * 2];
    int port = 0;
    if (!ToFatFs(path, &port, fat, sizeof(fat)))
        return NULL;
    UsbFile *f = new UsbFile;
    f->seekMapTried = false;
    f->at = 0;
    Port &p = g_ports[port];
    Lock();
    f->port = &p;
    f->mounts = p.mounts;
    f->isNtfs = p.isNtfs;
    bool opened;
    if (p.isNtfs)
    {
        NtfsEntry entry;
        opened = NtfsFind(&p.ntfs, fat + 3, &entry) && !entry.folder && NtfsOpenRef(&p.ntfs, entry.ref, &f->ntfs);
    }
    else
        opened = f_open(&f->file, fat, FA_READ) == FR_OK;
    if (opened && size != NULL)
        *size = p.isNtfs ? f->ntfs.size : (unsigned long long)f_size(&f->file);
    Unlock();
    if (!opened)
    {
        delete f;
        return NULL;
    }
    return f;
}

bool UsbReadFile(UsbFile *file, void *buffer, DWORD length, DWORD *got)
{
    *got = 0;
    if (file == NULL)
        return false;
    if (file->isNtfs)
    {
        const unsigned long long left = file->ntfs.size - file->at;
        const DWORD piece = left < length ? (DWORD)left : length;
        if (piece > 0 && !UsbReadFileAt(file, file->at, buffer, piece))
            return false;
        file->at += piece;
        *got = piece;
        return true;
    }
    UINT read = 0;
    Lock();
    const FRESULT result = f_read(&file->file, buffer, length, &read);
    Unlock();
    *got = read;
    return result == FR_OK;
}

// Under the lock.
static bool ReadPiece(UsbFile *file, unsigned long long offset, unsigned char *to, DWORD length)
{
    if (file->isNtfs)
        return SameDrive(file) && NtfsRead(&file->port->ntfs, &file->ntfs, offset, to, length);
    if (f_tell(&file->file) != offset && f_lseek(&file->file, offset) != FR_OK)
        return false;
    UINT read = 0;
    return f_read(&file->file, to, length, &read) == FR_OK && read == length;
}

bool UsbReadFileAt(UsbFile *file, unsigned long long offset, void *buffer, DWORD length)
{
    if (file == NULL)
        return false;
    if (!file->isNtfs && !file->seekMapTried)
    {
        file->seekMapTried = true;
        Lock();
        file->seekMap[0] = SEEK_MAP_SIZE;
        file->file.cltbl = file->seekMap;
        const FRESULT mapped = f_lseek(&file->file, CREATE_LINKMAP);
        if (mapped != FR_OK)
            file->file.cltbl = NULL;
        Unlock();
        if (mapped != FR_OK)
            dprintf("[usb] no seek map (FatFs %d): a file in many pieces, read more slowly\n", (int)mapped);
    }
    // In pieces, so nothing else that wants the drive - the Files page's
    // list, the drive watch - waits long for the lock.
    unsigned char *to = (unsigned char *)buffer;
    while (length > 0)
    {
        const DWORD piece = length > READ_PIECE ? READ_PIECE : length;
        Lock();
        const bool read = ReadPiece(file, offset, to, piece);
        Unlock();
        if (!read)
            return false;
        to += piece;
        offset += piece;
        length -= piece;
    }
    return true;
}

void UsbCloseFile(UsbFile *file)
{
    if (file == NULL)
        return;
    if (!file->isNtfs)
    {
        Lock();
        f_close(&file->file);
        Unlock();
    }
    delete file;
}

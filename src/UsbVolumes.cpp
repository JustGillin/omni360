/*
FILE : UsbVolumes.cpp
PROJECT : Omni360
DESCRIPTION : USB drives the console won't mount, read raw through FatFs.
              See UsbVolumes.h.
*/

#include "UsbVolumes.h"
#include "driveMount.h"    // NtOpenFile, NtClose, RtlInitAnsiString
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

// One USB port: the raw device under it, and FatFs's volume when there's
// one it can read. FatFs's volume N is port N.
struct Port
{
    HANDLE device;     // \Device\MassN, open while a drive's mounted here
    bool mounted;
    FATFS fs;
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

// --- Finding the drives -----------------------------------------------------

static void Release(Port &p, int port)
{
    if (p.mounted)
    {
        char drive[4] = { (char)('0' + port), ':', '\0', '\0' };
        f_mount(NULL, drive, 0);
        p.mounted = false;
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
    const FRESULT result = f_mount(&p.fs, drive, 1);
    if (result != FR_OK)
    {
        // NTFS, or nothing FatFs knows: logged once a drive, while it stays in.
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
    switch (g_ports[port].fs.fs_type)
    {
    case FS_FAT12: return "FAT12";
    case FS_FAT16: return "FAT16";
    case FS_FAT32: return "FAT32";
    case FS_EXFAT: return "exFAT";
    }
    return NULL;
}

// "Usb1:\Games\Halo 3" -> port 1, "1:/Games/Halo 3". False if it isn't a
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
    if (!ToFatFs(path, NULL, fat, sizeof(fat)))
        return (DWORD)-1;
    if (strlen(fat) <= 3)
        return FILE_ATTRIBUTE_DIRECTORY; // the drive itself
    Lock();
    FILINFO info;
    const FRESULT result = f_stat(fat, &info);
    Unlock();
    if (result != FR_OK)
        return (DWORD)-1;
    return (info.fattrib & AM_DIR) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}

// --- Folders and files --------------------------------------------------------

struct UsbDir
{
    DIR dir;
};

// Where a file's pieces are on the drive, worked out once, so that a seek in
// a 7 GB image needn't follow the chain of them from its start. Room for about
// 2000 pieces; a file in more than that seeks slowly.
#define SEEK_MAP_SIZE 4096

struct UsbFile
{
    FIL file;
    DWORD seekMap[SEEK_MAP_SIZE];
    bool seekMapTried;
};

UsbDir *UsbOpenDir(const char *path)
{
    char fat[MAX_PATH * 2];
    if (!ToFatFs(path, NULL, fat, sizeof(fat)))
        return NULL;
    UsbDir *d = (UsbDir *)malloc(sizeof(UsbDir));
    if (d == NULL)
        return NULL;
    Lock();
    const FRESULT result = f_opendir(&d->dir, fat);
    Unlock();
    if (result != FR_OK)
    {
        free(d);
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
        FILINFO info;
        Lock();
        const FRESULT result = f_readdir(&dir->dir, &info);
        Unlock();
        if (result != FR_OK || info.fname[0] == '\0')
            return false;
        // System and hidden entries stay out of sight, as Windows keeps
        // them: "System Volume Information" and the like.
        if (info.fattrib & (AM_SYS | AM_HID))
            continue;
        _snprintf(name, nameSize, "%s", info.fname);
        name[nameSize - 1] = '\0';
        *folder = (info.fattrib & AM_DIR) != 0;
        *size = *folder ? 0 : (unsigned long long)info.fsize;
        return true;
    }
}

void UsbCloseDir(UsbDir *dir)
{
    if (dir == NULL)
        return;
    Lock();
    f_closedir(&dir->dir);
    Unlock();
    free(dir);
}

UsbFile *UsbOpenFile(const char *path, unsigned long long *size)
{
    char fat[MAX_PATH * 2];
    if (!ToFatFs(path, NULL, fat, sizeof(fat)))
        return NULL;
    UsbFile *f = (UsbFile *)malloc(sizeof(UsbFile));
    if (f == NULL)
        return NULL;
    Lock();
    const FRESULT result = f_open(&f->file, fat, FA_READ);
    f->seekMapTried = false;
    Unlock();
    if (result != FR_OK)
    {
        free(f);
        return NULL;
    }
    if (size != NULL)
        *size = (unsigned long long)f_size(&f->file);
    return f;
}

bool UsbReadFile(UsbFile *file, void *buffer, DWORD length, DWORD *got)
{
    *got = 0;
    if (file == NULL)
        return false;
    UINT read = 0;
    Lock();
    const FRESULT result = f_read(&file->file, buffer, length, &read);
    Unlock();
    *got = read;
    return result == FR_OK;
}

bool UsbReadFileAt(UsbFile *file, unsigned long long offset, void *buffer, DWORD length)
{
    if (file == NULL)
        return false;
    if (!file->seekMapTried)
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
        UINT read = 0;
        Lock();
        FRESULT result = f_tell(&file->file) == offset ? FR_OK : f_lseek(&file->file, offset);
        if (result == FR_OK)
            result = f_read(&file->file, to, piece, &read);
        Unlock();
        if (result != FR_OK || read != piece)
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
    Lock();
    f_close(&file->file);
    Unlock();
    free(file);
}

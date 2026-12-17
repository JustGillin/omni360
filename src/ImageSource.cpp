/*
FILE : ImageSource.cpp
PROJECT : Omni360
DESCRIPTION : Reads an ISO file for the Games on Demand converter.
              See ImageSource.h.
*/

#include "ImageSource.h"
#include "UsbVolumes.h"
#include "OutputConsole.h" // dprintf

ImageSource::ImageSource() : usb(NULL), file(INVALID_HANDLE_VALUE), size(0) {}

ImageSource::~ImageSource() { Close(); }

bool ImageSource::Open(const char *path)
{
    Close();
    if (IsUsbVolumePath(path))
    {
        usb = UsbOpenFile(path, &size);
        return usb != NULL;
    }
    file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER length;
    if (!GetFileSizeEx(file, &length))
    {
        Close();
        return false;
    }
    size = (unsigned long long)length.QuadPart;
    return true;
}

void ImageSource::Close()
{
    if (usb != NULL)
        UsbCloseFile(usb);
    if (file != INVALID_HANDLE_VALUE)
        CloseHandle(file);
    usb = NULL;
    file = INVALID_HANDLE_VALUE;
    size = 0;
}

bool ImageSource::ReadAt(unsigned long long offset, void *buffer, unsigned long len)
{
    bool ok;
    if (usb != NULL)
        ok = UsbReadFileAt(usb, offset, buffer, len);
    else
    {
        LARGE_INTEGER at;
        at.QuadPart = (LONGLONG)offset;
        DWORD got = 0;
        ok = file != INVALID_HANDLE_VALUE && SetFilePointerEx(file, at, NULL, FILE_BEGIN) &&
             ReadFile(file, buffer, len, &got, NULL) && got == len;
    }
    if (!ok)
        dprintf("[iso] couldn't read %lu bytes at %I64u\n", len, offset);
    return ok;
}

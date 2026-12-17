#ifndef IMAGE_SOURCE_H
#define IMAGE_SOURCE_H

#include "GodConvert.h"
#include <xtl.h>

struct UsbFile;

// An ISO file as a GodSource, so one can be installed as Games on Demand
// from where it is: on an exFAT USB drive (UsbVolumes.h), where a whole 360
// disc fits in one file, or on a drive the console mounts.
class ImageSource : public GodSource
{
public:
    ImageSource();
    ~ImageSource();

    bool Open(const char *path);
    void Close();

    bool ReadAt(unsigned long long offset, void *buffer, unsigned long len);
    unsigned long long Size() { return size; }

private:
    UsbFile *usb;
    HANDLE file;
    unsigned long long size;
};

#endif

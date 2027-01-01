/*
FILE : DiscAddOns.cpp
PROJECT : Omni360
DESCRIPTION : The add-ons a game's own disc carries, found in the installed
              game. See DiscAddOns.h.
*/

#include "DiscAddOns.h"
#include "GodConvert.h"
#include "StfsParser.h"
#include "OutputConsole.h"
#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ADD_ON_CONTENT_TYPE 0x00000002UL
#define PACKAGE_HEADER_MIN  0xA000UL // a smaller file is no package
#define HEADER_READ         0x1000UL // through its name; the pictures after that aren't wanted
#define MAX_CONTENT_FILES   64

static unsigned long ReadBE32(const unsigned char *p)
{
    return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) | ((unsigned long)p[2] << 8) | p[3];
}

int ListDiscAddOns(const char *packagePath, unsigned long titleId, DiscAddOn *out, int max)
{
    if (packagePath == NULL || titleId == 0 || strlen(packagePath) >= sizeof(out[0].packagePath))
        return 0;
    GodPackageSource package;
    if (!package.Open(packagePath))
        return 0;
    GodDiscFile *files = (GodDiscFile *)malloc(MAX_CONTENT_FILES * sizeof(GodDiscFile));
    unsigned char *header = (unsigned char *)malloc(HEADER_READ);
    int count = 0;
    const int n = files != NULL && header != NULL
                      ? GodListFolder(&package, 0, "content", files, MAX_CONTENT_FILES) : 0;
    for (int i = 0; i < n && count < max; ++i)
    {
        const char *slash = strrchr(files[i].path, '\\');
        const char *fileName = slash != NULL ? slash + 1 : files[i].path;
        if (files[i].size < PACKAGE_HEADER_MIN || strlen(fileName) >= sizeof(out[0].fileName) ||
            !package.ReadAt(files[i].offset, header, HEADER_READ))
            continue;
        StfsTitleInfo info;
        if (!StfsParseTitleInfo(header, HEADER_READ, &info))
            continue;
        // The header says whose it is and what kind - or leaves it out, and
        // then it's this game's add-on, as an install takes it (MovePackagesIn).
        const bool noTitle = info.titleId == 0 || info.titleId == 0xFFFFFFFFUL || info.titleId == 0xFFED2000UL;
        const bool noType = info.contentType == 0 || info.contentType == 0xFFFFFFFFUL;
        // One file, not a package with its data in a folder beside it.
        const bool oneFile = ReadBE32(header + 0x3A9) == 0;
        if (oneFile && (noTitle || info.titleId == titleId) && (noType || info.contentType == ADD_ON_CONTENT_TYPE))
        {
            DiscAddOn &addOn = out[count++];
            memset(&addOn, 0, sizeof(addOn));
            strcpy(addOn.packagePath, packagePath);
            strcpy(addOn.fileName, fileName);
            _snprintf(addOn.name, sizeof(addOn.name), "%s", info.displayName[0] != '\0' ? info.displayName : fileName);
            addOn.name[sizeof(addOn.name) - 1] = '\0';
            addOn.offset = files[i].offset;
            addOn.size = files[i].size;
        }
        StfsFreeTitleInfo(&info);
    }
    free(files);
    free(header);
    return count;
}

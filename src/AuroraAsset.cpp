/*
FILE : AuroraAsset.cpp
PROJECT : Omni360
DESCRIPTION : Decodes the textures in Aurora's .asset files. See AuroraAsset.h.
*/

#include "AuroraAsset.h"

#include <stdlib.h>
#include <string.h>

#define ASSET_HEADER_SIZE 0x800
#define ASSET_SLOT_SIZE   0x40
#define ASSET_SLOTS       ((ASSET_HEADER_SIZE - 0x10) / ASSET_SLOT_SIZE)

// The GPU's texture formats this reads.
#define GPU_FORMAT_8888 6
#define GPU_FORMAT_DXT1 18
#define GPU_FORMAT_DXT3 19
#define GPU_FORMAT_DXT5 20

static unsigned long Be32(const unsigned char *p)
{
    return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) | ((unsigned long)p[2] << 8) | p[3];
}

// Where block (x, y) of a tiled texture is, in blocks - Xenia's port of
// XGAddress2DTiledOffset. alignedWidth in blocks, a multiple of 32.
static unsigned long TiledOffset(unsigned long x, unsigned long y, unsigned long alignedWidth, unsigned long logBpp)
{
    const unsigned long macro = ((x >> 5) + (y >> 5) * (alignedWidth >> 5)) << (logBpp + 7);
    const unsigned long micro = ((x & 7) + ((y & 6) << 2)) << logBpp;
    const unsigned long offset = macro + ((micro & ~15UL) << 1) + (micro & 15) + ((y & 8) << (3 + logBpp)) +
                                 ((y & 1) << 4);
    return (((offset & ~511UL) << 3) + ((offset & 448) << 2) + (offset & 63) + ((y & 16) << 7) +
            (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >> logBpp;
}

static unsigned long Expand565(unsigned long c)
{
    const unsigned long r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    return ((r * 255 / 31) << 16) | ((g * 255 / 63) << 8) | (b * 255 / 31);
}

static unsigned long Mix(unsigned long a, unsigned long b, int wa, int wb, int div)
{
    unsigned long out = 0;
    for (int s = 0; s < 24; s += 8)
        out |= ((((a >> s) & 255) * wa + ((b >> s) & 255) * wb) / div) << s;
    return out;
}

// One 4x4 block's colour half (DXT1's whole block): little-endian, as the
// bytes are once swapped back.
static void ColourBlock(const unsigned char *b, bool dxt1, unsigned long out[16])
{
    const unsigned long c0 = b[0] | (b[1] << 8), c1 = b[2] | (b[3] << 8);
    unsigned long col[4];
    col[0] = Expand565(c0) | 0xFF000000UL;
    col[1] = Expand565(c1) | 0xFF000000UL;
    if (!dxt1 || c0 > c1)
    {
        col[2] = Mix(col[0], col[1], 2, 1, 3) | 0xFF000000UL;
        col[3] = Mix(col[0], col[1], 1, 2, 3) | 0xFF000000UL;
    }
    else
    {
        col[2] = Mix(col[0], col[1], 1, 1, 2) | 0xFF000000UL;
        col[3] = 0; // transparent black
    }
    const unsigned long idx = b[4] | (b[5] << 8) | (b[6] << 16) | ((unsigned long)b[7] << 24);
    for (int i = 0; i < 16; ++i)
        out[i] = col[(idx >> (2 * i)) & 3];
}

static void AlphaDxt5(const unsigned char *b, unsigned long alpha[16])
{
    const unsigned long a0 = b[0], a1 = b[1];
    unsigned long pal[8];
    pal[0] = a0;
    pal[1] = a1;
    if (a0 > a1)
        for (int i = 1; i < 7; ++i)
            pal[i + 1] = (a0 * (7 - i) + a1 * i) / 7;
    else
    {
        for (int i = 1; i < 5; ++i)
            pal[i + 1] = (a0 * (5 - i) + a1 * i) / 5;
        pal[6] = 0;
        pal[7] = 255;
    }
    unsigned long long bits = 0;
    for (int i = 5; i >= 0; --i)
        bits = (bits << 8) | b[2 + i];
    for (int i = 0; i < 16; ++i)
        alpha[i] = pal[(bits >> (3 * i)) & 7];
}

bool AuroraAssetHasSlot(const unsigned char *header, unsigned long headerSize, unsigned long fileSize, int slot)
{
    if (header == NULL || headerSize < ASSET_HEADER_SIZE || memcmp(header, "RXEA", 4) != 0 || slot < 0 ||
        slot >= ASSET_SLOTS)
        return false;
    const unsigned char *s = header + 0x10 + slot * ASSET_SLOT_SIZE;
    const unsigned long offset = Be32(s + 4), dataSize = Be32(s + 8);
    if (dataSize == 0 || ASSET_HEADER_SIZE + (unsigned long long)offset + dataSize > fileSize)
        return false;
    const unsigned long fetch0 = Be32(s + 0x2C), fetch1 = Be32(s + 0x30), fetch2 = Be32(s + 0x34);
    (void)fetch0;
    const unsigned long format = fetch1 & 0x3F;
    const int w = (int)(fetch2 & 0x1FFF) + 1, h = (int)((fetch2 >> 13) & 0x1FFF) + 1;
    if (w < 4 || h < 4 || w > 4096 || h > 4096)
        return false;
    return format == GPU_FORMAT_DXT1 || format == GPU_FORMAT_DXT3 || format == GPU_FORMAT_DXT5 ||
           format == GPU_FORMAT_8888;
}

unsigned long *DecodeAuroraAsset(const unsigned char *file, unsigned long size, int slot, int *outW, int *outH)
{
    *outW = *outH = 0;
    if (file == NULL || size < ASSET_HEADER_SIZE || memcmp(file, "RXEA", 4) != 0 || slot < 0 ||
        slot >= ASSET_SLOTS)
        return NULL;
    const unsigned char *s = file + 0x10 + slot * ASSET_SLOT_SIZE;
    const unsigned long offset = Be32(s + 4), dataSize = Be32(s + 8);
    if (dataSize == 0 || ASSET_HEADER_SIZE + (unsigned long long)offset + dataSize > size)
        return NULL;
    unsigned long fetch[6];
    for (int i = 0; i < 6; ++i)
        fetch[i] = Be32(s + 0x2C + i * 4);
    const unsigned long format = fetch[1] & 0x3F, endian = (fetch[1] >> 6) & 3;
    const bool tiled = (fetch[0] >> 31) != 0;
    const unsigned long pitchPx = ((fetch[0] >> 22) & 0x1FF) * 32;
    const int w = (int)(fetch[2] & 0x1FFF) + 1, h = (int)((fetch[2] >> 13) & 0x1FFF) + 1;
    if (w < 4 || h < 4 || w > 4096 || h > 4096)
        return NULL;

    const bool block = format == GPU_FORMAT_DXT1 || format == GPU_FORMAT_DXT3 || format == GPU_FORMAT_DXT5;
    if (!block && format != GPU_FORMAT_8888)
        return NULL;
    const unsigned long unit = format == GPU_FORMAT_DXT1 ? 8 : (block ? 16 : 4); // bytes a block, or a pixel
    const unsigned long logBpp = unit == 16 ? 4 : (unit == 8 ? 3 : 2);
    const unsigned long across = block ? (unsigned long)(w + 3) / 4 : (unsigned long)w;
    const unsigned long down = block ? (unsigned long)(h + 3) / 4 : (unsigned long)h;
    unsigned long rowUnits = block ? pitchPx / 4 : pitchPx;
    if (rowUnits < across)
        rowUnits = across;
    const unsigned long alignedWidth = (rowUnits + 31) & ~31UL;

    // The data with its bytes back in order.
    unsigned char *data = (unsigned char *)malloc(dataSize);
    unsigned long *pixels = (unsigned long *)malloc((size_t)w * h * 4);
    if (data == NULL || pixels == NULL)
    {
        free(data);
        free(pixels);
        return NULL;
    }
    memcpy(data, file + ASSET_HEADER_SIZE + offset, dataSize);
    if (endian == 1) // 8 in 16
        for (unsigned long i = 0; i + 1 < dataSize; i += 2)
        {
            const unsigned char t = data[i];
            data[i] = data[i + 1];
            data[i + 1] = t;
        }
    else if (endian == 2) // 8 in 32
        for (unsigned long i = 0; i + 3 < dataSize; i += 4)
        {
            unsigned char t = data[i];
            data[i] = data[i + 3];
            data[i + 3] = t;
            t = data[i + 1];
            data[i + 1] = data[i + 2];
            data[i + 2] = t;
        }
    else if (endian == 3) // 16 in 32
        for (unsigned long i = 0; i + 3 < dataSize; i += 4)
        {
            unsigned char t0 = data[i], t1 = data[i + 1];
            data[i] = data[i + 2];
            data[i + 1] = data[i + 3];
            data[i + 2] = t0;
            data[i + 3] = t1;
        }

    memset(pixels, 0, (size_t)w * h * 4);
    for (unsigned long y = 0; y < down; ++y)
        for (unsigned long x = 0; x < across; ++x)
        {
            const unsigned long at = (tiled ? TiledOffset(x, y, alignedWidth, logBpp) : y * rowUnits + x) * unit;
            if (at + unit > dataSize)
                continue;
            const unsigned char *b = data + at;
            if (!block)
            {
                // 8888: A, R, G, B once the endian swap has put them in order.
                pixels[y * w + x] = ((unsigned long)b[0] << 24) | ((unsigned long)b[1] << 16) |
                                    ((unsigned long)b[2] << 8) | b[3];
                continue;
            }
            unsigned long col[16], alpha[16];
            if (format == GPU_FORMAT_DXT1)
                ColourBlock(b, true, col);
            else
            {
                ColourBlock(b + 8, false, col);
                if (format == GPU_FORMAT_DXT5)
                    AlphaDxt5(b, alpha);
                else
                    for (int i = 0; i < 16; ++i)
                        alpha[i] = ((b[i / 2] >> ((i & 1) * 4)) & 15) * 17;
                for (int i = 0; i < 16; ++i)
                    col[i] = (col[i] & 0x00FFFFFFUL) | (alpha[i] << 24);
            }
            for (int i = 0; i < 16; ++i)
            {
                const unsigned long px = x * 4 + (i & 3), py = y * 4 + (i >> 2);
                if (px < (unsigned long)w && py < (unsigned long)h)
                    pixels[py * w + px] = col[i];
            }
        }
    free(data);
    *outW = w;
    *outH = h;
    return pixels;
}

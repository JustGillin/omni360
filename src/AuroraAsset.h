#ifndef AURORA_ASSET_H
#define AURORA_ASSET_H

// ---------------------------------------------------------------------------
// Aurora's .asset files: a game's art, as the 360's GPU holds it
// ---------------------------------------------------------------------------
//
// Aurora keeps each game's art in Data\GameData\<TitleID>_<item>\, one file
// a kind - GC<TitleID>.asset the cover, GL the icon, BK the background, SS
// the screenshots. Each is an "RXEA" file (seen 2026-12-09, Aurora 0.7b):
//
//   0x000  "RXEA", version 1 (big-endian, as everything here)
//   0x010  slots, 0x40 bytes each: ?, data offset, data size, ?, then a
//          D3D texture header - 0x2C in, its six-dword fetch constant,
//          which says the format, endianness, size and pitch. The offset is
//          0 in most files; a background that was replaced can have the old
//          picture's data left in front of its own (2026-12-17)
//   0x800  the texture data, each slot's at its offset
//
// The slot a cover is in is 2; an icon's 0; a background's 4, 1280x720 in
// DXT5 (all 64 on one console, 2026-12-17). A cover is the whole case
// insert, 900x600 - the picture xboxunity serves - in DXT5, its rows
// padded to the pitch, bytes swapped in pairs (the GPU's 8-in-16 endian).
// Tiled textures are untiled as the GPU lays them out (XGAddress2DTiledOffset).

// The slot's picture as ARGB (malloc'd), or NULL: an empty slot, or a format
// other than DXT1/3/5 or 8888.
unsigned long *DecodeAuroraAsset(const unsigned char *file, unsigned long size, int slot, int *outW, int *outH);

// Whether the slot holds a picture DecodeAuroraAsset can read, from the
// file's first 0x800 bytes (its header) and the file's size - without
// reading the rest. Some games' cover files have an empty cover slot.
bool AuroraAssetHasSlot(const unsigned char *header, unsigned long headerSize, unsigned long fileSize, int slot);

#define AURORA_SLOT_ICON  0
#define AURORA_SLOT_COVER 2
#define AURORA_SLOT_BACKGROUND 4

#endif

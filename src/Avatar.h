#ifndef AVATAR_H
#define AVATAR_H

#include <xtl.h>

// ---------------------------------------------------------------------------
// The signed-in profile's avatar, drawn by the system's own avatar renderer
// ---------------------------------------------------------------------------
//
// The XDK's avatar library (xavatar2.lib) reads a profile's avatar and draws
// it in 3D, playing the console's idles - shifting its weight, looking
// round - as the 360's dashboard did. Omni360 draws flat, with no depth
// buffer, so the avatar is drawn into a texture of its own before each
// frame, with its own depth, and the frame shows that texture like any
// picture.
//
// A TEST for now (2026-12-07): Home shows it in its bottom right corner, to
// prove it works on the console before it becomes a tile or a widget.

// Starts the avatar system on the UI's device. False if it couldn't start;
// AvatarTexture is then always NULL.
bool AvatarStart(IDirect3DDevice9 *device);
void AvatarStop();

// The profile whose avatar to show: a user index, or -1 for nobody. The UI
// thread calls this; the avatar loads in the background.
void AvatarSetUser(int user);

// Before a frame, on the UI thread, with the device resumed and nothing
// drawn yet - it draws into the start of EDRAM, which the frame then
// clears: the avatar moved on by the time since the last call, and drawn
// into its texture. Returns that texture, AVATAR_TEX_W x AVATAR_TEX_H, or
// NULL while there's no avatar (yet).
IDirect3DTexture9 *AvatarRender();

#define AVATAR_TEX_W 512
#define AVATAR_TEX_H 1024

#endif

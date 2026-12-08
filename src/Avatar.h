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
// Home's Profile widget shows it in place of the gamer picture when its
// Picture is Avatar (head and shoulders, in the picture's square) or Full
// avatar (all of it, standing beside the gamertag).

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
// into its texture, AVATAR_TEX_W x AVATAR_TEX_H, on nothing: all of it,
// or head and shoulders in the texture's top square. Returns that texture,
// or NULL while there's no avatar (yet). Called only while something shows
// it, so it costs nothing otherwise.
IDirect3DTexture9 *AvatarRender(bool fullBody);

// The part of AvatarRender's texture the avatar fills, 0 to 1 - narrower
// than the texture, as the avatar is, so a widget can hug it.
void AvatarArea(bool fullBody, float *u0, float *v0, float *u1, float *v1);

// What it does on coming back to Home, then back to its idles: the
// console's own moves. Laugh is the male or female one, as its body is.
enum AvatarGreeting
{
    AVATAR_GREET_WAVE,
    AVATAR_GREET_CLAP,
    AVATAR_GREET_CELEBRATE,
    AVATAR_GREET_LAUGH,
    AVATAR_GREET_ANY,     // one of the four, picked each time
    AVATAR_GREET_NOTHING,
    AVATAR_GREET_COUNT
};

// Greets, once it's loaded. Again before it has: still the one greeting,
// this one. A profile's avatar loading greets with the last one asked for.
void AvatarGreet(int greeting);

#define AVATAR_TEX_W 512
#define AVATAR_TEX_H 1024

#endif

#ifndef MUSIC_PLAYER_H
#define MUSIC_PLAYER_H

// Background music (Settings > Personalize > Background music): MP3s from
// game:\Music, decoded by minimp3 on a thread of its own and played on the
// interface sounds' XAudio2. Its voice is a music voice, so the console
// mutes it by itself while someone plays their own soundtrack from the
// Guide. It fades in and out, and stops with Omni360 when a game starts.

#define MUSIC_DIR "game:\\Music"

// The thread. After StartUiSounds, whose engine it plays on; false, logged,
// if it won't start - SetMusic then does nothing.
bool StartMusicPlayer();

// What to play: on or off; track, a file name in MUSIC_DIR, or "" for every
// MP3 there in a shuffled order; volume 0 to 1. A track plays on a loop.
void SetMusic(bool on, const char *track, float volume);

// Quiet while something else plays sound (a startup video's preview):
// true fades the music out and waits for it, up to half a second; false
// brings it back where it was.
void HoldMusic(bool hold);

#endif

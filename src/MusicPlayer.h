#ifndef MUSIC_PLAYER_H
#define MUSIC_PLAYER_H

// Background music (Settings > Personalize > Background music): MP3s from
// game:\Music, decoded by minimp3 on a thread of its own and played on the
// interface sounds' XAudio2. Its voice is a music voice, so the console
// mutes it by itself while someone plays their own soundtrack from the
// Guide. It fades in and out, and stops with Omni360 when a game starts.

#include "downloadFile.h" // DownloadProgressFn

#define MUSIC_DIR "game:\\Music"
#define MUSIC_DOWNLOADS_DIR MUSIC_DIR "\\Omni360" // Omni360's tracks downloaded: not listed as yours
// Where those come from: Media/Music/Downloads in the repository. Moving
// them breaks every Omni360 that has this address.
#define MUSIC_DOWNLOAD_URL "https://raw.githubusercontent.com/JustGillin/omni360/master/Media/Music/Downloads/"

// Omni360's own tracks: some inside its XEX (Media/Music), the rest on
// GitHub until they're downloaded. id is what a track's setting holds -
// "omni360:" can't begin a file name, so it's never one of Music's; name is
// what the list shows; section the XEX section it's in, or NULL for one to
// download, as file, size bytes and SHA-256 (hex).
struct OmniTrack
{
    const char *id;
    const char *name;
    const char *section;
    const char *file;
    unsigned long size;
    const char *sha256;
};
const OmniTrack *OmniMusic(int *count);

// Whether it can play: built in, or downloaded.
bool OmniTrackHere(const OmniTrack &track);

enum MusicDownloadResult
{
    MUSIC_DOWNLOAD_OK,
    MUSIC_DOWNLOAD_CANCELLED,
    MUSIC_DOWNLOAD_FAILED,   // no connection, or GitHub said no
    MUSIC_DOWNLOAD_BAD_FILE, // not the size or SHA-256 the list says
    MUSIC_DOWNLOAD_NOT_SAVED // the drive wouldn't take it
};
// One to download, into MUSIC_DOWNLOADS_DIR. Blocks; progress is called
// from its read loop, and returning false from it cancels.
MusicDownloadResult DownloadOmniTrack(const OmniTrack &track, DownloadProgressFn progress);

// The thread. After StartUiSounds, whose engine it plays on; false, logged,
// if it won't start - SetMusic then does nothing.
bool StartMusicPlayer();

// What to play: on or off; track, a bundled track's id or a file name in
// MUSIC_DIR, or "" for all of them - the bundled ones and Music's - in a
// shuffled order, each fading in and out; volume 0 to 1, the setting - it
// plays at -45 dB at a tenth to -18 dB at the top. A track plays on
// a loop, with no gap if its MP3 has an Info frame (as LAME and ffmpeg
// write) and runs straight round, as tools/make_music_loop.py makes them.
void SetMusic(bool on, const char *track, float volume);

// Quiet while something else plays sound (a startup video's preview):
// true fades the music out and waits for it, up to half a second; false
// brings it back where it was.
void HoldMusic(bool hold);

#endif

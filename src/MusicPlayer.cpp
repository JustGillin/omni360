/*
FILE : MusicPlayer.cpp
PROJECT : Omni360
DESCRIPTION : Background music. See MusicPlayer.h.

One thread, waking every 20 ms: it reads what's wanted, steps the fade,
and keeps three buffers of decoded sound queued on an XAudio2 source voice
(a fourth is filled while they play). A buffer is 16 MP3 frames, about
0.4 s, so about a second is queued. A track is a file in Music or one of
Omni360's own, an XEX section read in place. A track on a loop rewinds in
place, with no gap when its Info frame says what silence to cut; with all
of them, each fades in and out, and the next file opens once the last
one's sound has played, since it may have another rate. Off, another
track, or a hold fades the voice out first (0.4 s); on fades it in over a
second.
*/

#include "MusicPlayer.h"
#include "UiSound.h"       // UiSoundEngine
#include "OutputConsole.h" // dprintf
#include "parsing.h"       // LogEscapePercent

#include <xtl.h>
#include <xaudio2.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "inc\\bearssl.h" // SHA-256, to check a download against the list

#include <string>

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_SIMD // the console's CPU has neither SSE nor NEON
#include "../minimp3/minimp3.h"

#define MUSIC_FRAMES_PER_BUFFER 16
#define MUSIC_BUFFERS 4
#define MUSIC_QUEUED 3
#define MUSIC_BUFFER_SAMPLES (MUSIC_FRAMES_PER_BUFFER * MINIMP3_MAX_SAMPLES_PER_FRAME) // both channels'
#define MUSIC_TRACKS_MAX 128
#define MUSIC_NAME 128
#define MUSIC_IN_BYTES 32768
#define MUSIC_REFILL_UNDER 16384 // read more once less than this is left: minimp3 wants a few frames to find its place

static CRITICAL_SECTION g_lock;
static bool g_started = false;
static bool g_on = false;
static char g_track[MUSIC_NAME] = "";
static float g_volume = 0.5f;

// The setting, 0 to 1, as a gain: 3 dB a tenth, from -45 dB at a tenth to
// -18 dB at the top. Music is mastered with its peaks at full scale, far
// louder than a menu's sounds; over the TV's volume for games, -18 dB is
// already plenty (measured by ear on a console, December 2026: anything
// past about -21 dB was loud).
static float MusicGain(float volume)
{
    if (volume <= 0.0f)
        return 0.0f;
    return powf(10.0f, (-18.0f - (1.0f - volume) * 30.0f) / 20.0f);
}
static volatile LONG g_changes = 0; // SetMusic's calls, so the thread sees a new one
static volatile LONG g_hold = 0;
static volatile LONG g_audible = 0; // the fade's above nothing: HoldMusic waits on it

// Omni360's tracks, made by tools/make_music_loop.py: first those inside
// the XEX, each its own section (XboxTLS2.vcxproj's AdditionalSections),
// then those in Media/Music/Downloads, fetched when they're picked.
static const OmniTrack kBundled[] = {
    { "omni360:bounce", "Bounce", "bounce", NULL, 0, NULL },
    { "omni360:drift", "Drift", "drift", NULL, 0, NULL },
    { "omni360:float", "Float", "float", NULL, 0, NULL },
    { "omni360:aero", "Aero", NULL, "aero.mp3", 1072065,
      "f112f524de88131356760950ddea8ec46faa83f58d3a8e0ae2bf4cb1b0c53ba8" },
    { "omni360:bubbles", "Bubbles", NULL, "bubbles.mp3", 1101844,
      "2197ab578fa34ffe81e383a9f303ef6c9970edc5c507b30c605a350ae0a3dae6" },
    { "omni360:garden", "Garden", NULL, "garden.mp3", 1132147,
      "63d2494773221565e6651c8397d1ba9a5cdd5fdd1a048d5becd171b7cdc7a06d" },
    { "omni360:glow", "Glow", NULL, "glow.mp3", 1121698,
      "cbe065e592672fc01d8656f247d844c0415c74362c8c139c913603d02809fa16" },
    { "omni360:lounge", "Lounge", NULL, "lounge.mp3", 1142073,
      "df47fcb4535094c750880925d73c9ea34d5ab2f4d854c89fb4b4ac5855ca18f0" },
    { "omni360:rain", "Rain", NULL, "rain.mp3", 1101844,
      "3944147e6b02fd37493fb8bcbdb6378cd211287b2e2b28f2eace187bb1072909" },
    { "omni360:snow", "Snow", NULL, "snow.mp3", 1081991,
      "044001674fa860018dee2581f99b920eea31cc0cc36fe6650aa656c4426848c5" },
};
#define BUNDLED_COUNT ((int)(sizeof(kBundled) / sizeof(kBundled[0])))

const OmniTrack *OmniMusic(int *count)
{
    *count = BUNDLED_COUNT;
    return kBundled;
}

static const OmniTrack *FindOmniTrack(const char *id)
{
    for (int i = 0; i < BUNDLED_COUNT; ++i)
        if (strcmp(kBundled[i].id, id) == 0)
            return &kBundled[i];
    return NULL;
}

static void DownloadedPath(const OmniTrack &track, char *out, size_t size)
{
    _snprintf(out, size, MUSIC_DOWNLOADS_DIR "\\%s", track.file);
    out[size - 1] = '\0';
}

bool OmniTrackHere(const OmniTrack &track)
{
    if (track.section != NULL)
        return true;
    char path[MAX_PATH];
    DownloadedPath(track, path, sizeof(path));
    return GetFileAttributesA(path) != (DWORD)-1;
}

static bool Sha256Matches(const char *data, unsigned long size, const char *expectHex)
{
    br_sha256_context sha;
    br_sha256_init(&sha);
    br_sha256_update(&sha, data, size);
    unsigned char hash[32];
    br_sha256_out(&sha, hash);
    char hex[65];
    for (int i = 0; i < 32; ++i)
        _snprintf(hex + i * 2, 3, "%02x", hash[i]);
    hex[64] = '\0';
    return _stricmp(hex, expectHex) == 0;
}

static void QuietPrint(const char *, ...)
{
}

MusicDownloadResult DownloadOmniTrack(const OmniTrack &track, DownloadProgressFn progress)
{
    if (track.section != NULL || track.file == NULL)
        return MUSIC_DOWNLOAD_OK;
    const unsigned long long capacity = (unsigned long long)track.size + 64 * 1024;
    char *buffer = (char *)malloc((size_t)capacity + 1);
    if (buffer == NULL)
        return MUSIC_DOWNLOAD_FAILED;
    std::string url = MUSIC_DOWNLOAD_URL;
    url += track.file;
    unsigned long long len = capacity;
    const int status = httpRequestHTTPS(url, HTTP_GET, NULL, "", "", buffer, &len, false, NULL, 0, QuietPrint,
                                        track.size, progress);
    if (status == HTTP_STATUS_CANCELLED)
    {
        free(buffer);
        return MUSIC_DOWNLOAD_CANCELLED;
    }
    if (status != 200)
    {
        dprintf("[music] %s: HTTP %d\n", track.file, status);
        free(buffer);
        return MUSIC_DOWNLOAD_FAILED;
    }
    if (len != track.size || !Sha256Matches(buffer, track.size, track.sha256))
    {
        dprintf("[music] %s: %llu bytes, not what the list says (%lu) - or its SHA-256 differs\n", track.file, len,
                track.size);
        free(buffer);
        return MUSIC_DOWNLOAD_BAD_FILE;
    }
    // Written beside, then renamed: a half-written file is never taken for the track.
    CreateDirectoryA(MUSIC_DIR, NULL);
    CreateDirectoryA(MUSIC_DOWNLOADS_DIR, NULL);
    char path[MAX_PATH], temp[MAX_PATH + 8];
    DownloadedPath(track, path, sizeof(path));
    _snprintf(temp, sizeof(temp), "%s.part", path);
    temp[sizeof(temp) - 1] = '\0';
    FILE *out = fopen(temp, "wb");
    bool written = false;
    if (out != NULL)
    {
        written = fwrite(buffer, 1, (size_t)len, out) == (size_t)len;
        written = (fclose(out) == 0) && written;
    }
    free(buffer);
    DeleteFileA(path);
    if (!written || !MoveFileA(temp, path))
    {
        DeleteFileA(temp);
        return MUSIC_DOWNLOAD_NOT_SAVED;
    }
    dprintf("[music] downloaded %s\n", track.file);
    return MUSIC_DOWNLOAD_OK;
}

// An MP3, a file read in pieces or a section in memory, decoded a frame at
// a time.
struct Mp3Stream
{
    FILE *file;
    const unsigned char *mem; // a bundled track's section, in place of file
    long size;                // the whole file's or section's
    long start;               // past an ID3v2 tag - Suno's carry the cover picture
    long readTo;              // how far it's been read into in[]
    bool open;
    mp3dec_t dec;
    unsigned char in[MUSIC_IN_BYTES];
    int len, pos;
    bool eof;
    int hz, channels; // the first frame's; frames that differ are dropped
    bool first;       // the next frame is the first: it may be an Info frame
    long skip;        // samples a channel still to drop: the encoder's delay
    long left;        // samples a channel to the end, from the Info frame's padding; -1 not known
    long played;      // samples a channel given out since the start
    long decodedBytes; // what those took, for guessing the end without an Info frame
};
static Mp3Stream g_stream;

// Where the sound starts: past an ID3v2 tag at the front, if there's one.
// minimp3 would skip it too, but a tag holding a picture can have bytes
// that look like a frame.
static long Id3Size(const unsigned char *h, size_t got)
{
    if (got >= 10 && h[0] == 'I' && h[1] == 'D' && h[2] == '3')
    {
        const long size = ((long)(h[6] & 0x7F) << 21) | ((long)(h[7] & 0x7F) << 14) | ((long)(h[8] & 0x7F) << 7) |
                          (long)(h[9] & 0x7F);
        return 10 + size + ((h[5] & 0x10) ? 10 : 0); // and a footer, if it says it has one
    }
    return 0;
}

// Up to size bytes from where the stream has read to.
static size_t ReadStream(Mp3Stream &s, unsigned char *to, size_t size)
{
    size_t got;
    if (s.mem != NULL)
    {
        got = s.readTo < s.size ? (size_t)(s.size - s.readTo) : 0;
        if (got > size)
            got = size;
        memcpy(to, s.mem + s.readTo, got);
    }
    else
        got = fread(to, 1, size, s.file);
    s.readTo += (long)got;
    return got;
}

static void RewindStream(Mp3Stream &s)
{
    if (s.file != NULL)
        fseek(s.file, s.start, SEEK_SET);
    s.readTo = s.start;
    mp3dec_init(&s.dec);
    s.len = s.pos = 0;
    s.eof = false;
    s.first = true;
    s.skip = 0;
    s.left = -1;
    s.played = 0;
    s.decodedBytes = 0;
}

// A track by its name: a file in Music, or a bundled one's id.
static bool OpenStream(Mp3Stream &s, const char *name)
{
    s.file = NULL;
    s.mem = NULL;
    char path[MAX_PATH];
    const OmniTrack *bundled = FindOmniTrack(name);
    if (bundled != NULL)
    {
        PVOID data = NULL;
        ULONG size = 0;
        if (bundled->section == NULL)
            DownloadedPath(*bundled, path, sizeof(path));
        else
        {
            if (!XGetModuleSection(GetModuleHandle(NULL), bundled->section, &data, &size) || data == NULL ||
                size == 0)
                return false;
            s.mem = (const unsigned char *)data;
            s.size = (long)size;
        }
    }
    else
        _snprintf(path, sizeof(path), MUSIC_DIR "\\%s", name);
    path[sizeof(path) - 1] = '\0';
    if (s.mem == NULL)
    {
        s.file = fopen(path, "rb");
        if (s.file == NULL)
            return false;
        fseek(s.file, 0, SEEK_END);
        s.size = ftell(s.file);
        fseek(s.file, 0, SEEK_SET);
    }
    unsigned char h[10];
    s.readTo = 0;
    s.start = Id3Size(h, ReadStream(s, h, sizeof(h)));
    s.hz = s.channels = 0;
    s.open = true;
    RewindStream(s);
    return true;
}

static void CloseStream(Mp3Stream &s)
{
    if (s.file != NULL)
        fclose(s.file);
    s.file = NULL;
    s.mem = NULL;
    s.open = false;
}

// An Info or Xing frame - the first, written by the encoder in place of
// sound - holds how many frames follow and, from LAME and ffmpeg, the
// silence the encoder put before and after the sound. True, with them, if
// frame is one; samples is a frame's count a channel. As minimp3_ex.h's
// mp3dec_check_vbrtag, which this follows.
static bool ReadInfoFrame(const unsigned char *frame, int bytes, int samples, long *delay, long *left)
{
    if (bytes < 4 + 32 + 8)
        return false;
    const bool mpeg1 = (frame[1] & 0x08) != 0, mono = (frame[3] & 0xC0) == 0xC0;
    int at = 4 + (!(frame[1] & 1) ? 2 : 0) + (mpeg1 ? (mono ? 17 : 32) : (mono ? 9 : 17)); // past the side info
    if (at + 8 > bytes || (memcmp(frame + at, "Xing", 4) != 0 && memcmp(frame + at, "Info", 4) != 0))
        return false;
    const unsigned char flags = frame[at + 7];
    at += 8;
    if (!(flags & 1) || at + 4 > bytes)
        return true; // no frame count: nothing to cut by, but not sound either
    const long frames = ((long)frame[at] << 24) | ((long)frame[at + 1] << 16) | ((long)frame[at + 2] << 8) | frame[at + 3];
    at += 4;
    if (flags & 2) at += 4;   // the byte count
    if (flags & 4) at += 100; // the seek table
    if (flags & 8) at += 4;   // the quality
    long before = 0, after = 0;
    if (at + 24 <= bytes && frame[at] != 0) // LAME's tag, or ffmpeg's alike
    {
        const unsigned char *d = frame + at + 21;
        before = (((long)d[0] << 4) | (d[1] >> 4)) + 529; // and the decoder's own delay
        after = ((((long)d[1] & 0xF) << 8) | d[2]) - 529;
    }
    *delay = before;
    const long total = frames * samples - before - after;
    *left = total > 0 ? total : -1;
    return true;
}

// The next frame's sound into pcm, both channels' samples side by side:
// how many samples a channel, or 0 at the file's end.
static int NextFrame(Mp3Stream &s, short *pcm)
{
    for (int tries = 0; tries < 4096; ++tries)
    {
        if (s.len - s.pos < MUSIC_REFILL_UNDER && !s.eof)
        {
            memmove(s.in, s.in + s.pos, s.len - s.pos);
            s.len -= s.pos;
            s.pos = 0;
            const size_t got = ReadStream(s, s.in + s.len, sizeof(s.in) - s.len);
            s.len += (int)got;
            if (got == 0)
                s.eof = true;
        }
        if (s.pos >= s.len || s.left == 0)
            return 0;
        mp3dec_frame_info_t info;
        const unsigned char *at = s.in + s.pos;
        int samples = mp3dec_decode_frame(&s.dec, at, s.len - s.pos, pcm, &info);
        if (info.frame_bytes == 0)
        {
            // No frame in all that's here: the end, or something that isn't MP3.
            if (s.eof)
                return 0;
            s.pos = s.len;
            continue;
        }
        s.pos += info.frame_bytes;
        if (samples <= 0)
            continue; // a tag or junk, stepped over
        if (s.first)
        {
            s.first = false;
            if (ReadInfoFrame(at + info.frame_offset, info.frame_bytes - info.frame_offset, samples, &s.skip, &s.left))
                continue; // the encoder's notes, not sound
        }
        if (s.hz == 0)
        {
            s.hz = info.hz;
            s.channels = info.channels;
        }
        if (info.hz != s.hz || info.channels != s.channels)
            continue;
        s.decodedBytes += info.frame_bytes;
        if (s.skip > 0)
        {
            const int drop = s.skip < samples ? (int)s.skip : samples;
            memmove(pcm, pcm + drop * s.channels, (samples - drop) * s.channels * sizeof(short));
            samples -= drop;
            s.skip -= drop;
            if (samples == 0)
                continue;
        }
        if (s.left >= 0)
        {
            if (samples > s.left)
                samples = (int)s.left; // the encoder's padding past the end
            s.left -= samples;
        }
        s.played += samples;
        return samples;
    }
    return 0;
}

// About how many samples a channel are left: exact from an Info frame,
// otherwise guessed from the bytes left at the rate they've decoded so far.
static long SamplesLeft(const Mp3Stream &s)
{
    if (s.left >= 0)
        return s.left;
    if (s.decodedBytes <= 0)
        return 0x7FFFFFFF;
    const long bytesLeft = s.size - (s.readTo - (s.len - s.pos));
    return (long)((double)bytesLeft * s.played / s.decodedBytes);
}

// The bundled tracks, then the MP3s in Music.
static int ListTracks(char (*names)[MUSIC_NAME], int max)
{
    int count = 0;
    for (int i = 0; i < BUNDLED_COUNT && count < max; ++i)
        if (OmniTrackHere(kBundled[i])) // a download not yet fetched isn't in the shuffle
            strcpy(names[count++], kBundled[i].id);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(MUSIC_DIR "\\*.mp3", &fd);
    if (h == INVALID_HANDLE_VALUE)
        return count;
    do
    {
        if (count < max && !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && strlen(fd.cFileName) < MUSIC_NAME)
            strcpy(names[count++], fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return count;
}

static void LogTrack(const char *what, const char *name)
{
    char safe[MUSIC_NAME * 3];
    if (!LogEscapePercent(name, safe, sizeof(safe)))
        strcpy(safe, "?");
    dprintf("[music] %s %s\n", what, safe);
}

static DWORD WINAPI MusicThread(LPVOID)
{
    static short buffers[MUSIC_BUFFERS][MUSIC_BUFFER_SAMPLES];
    static short frame[MINIMP3_MAX_SAMPLES_PER_FRAME];
    static char tracks[MUSIC_TRACKS_MAX][MUSIC_NAME];
    int order[MUSIC_TRACKS_MAX];
    int trackCount = 0, orderPos = 0;
    IXAudio2SourceVoice *voice = NULL;
    int voiceHz = 0, voiceChannels = 0;
    bool running = false;    // the voice started
    int nextBuffer = 0;
    LONG seen = -1;
    bool switching = false;  // fading out to change track, or to stop
    bool playingAll = false; // the file open is one of all of them, not a track picked
    char playing[MUSIC_NAME] = "", failed[MUSIC_NAME] = "";
    float level = 0.0f;      // the fade, 0 to 1
    bool on = false;
    char track[MUSIC_NAME] = "";
    float volume = 0.0f;
    srand(GetTickCount());

    for (;;)
    {
        Sleep(20);
        if (g_changes != seen)
        {
            EnterCriticalSection(&g_lock);
            seen = g_changes;
            on = g_on;
            strcpy(track, g_track);
            volume = g_volume;
            LeaveCriticalSection(&g_lock);
            // Off, or something else to play: fade out, then start again.
            if (g_stream.open && (!on || (track[0] != '\0' ? strcmp(track, playing) != 0 : !playingAll)))
                switching = true;
            if (track[0] == '\0')
                orderPos = trackCount; // all of them: list Music again, for any added
            failed[0] = '\0';
        }

        const bool want = on && g_hold == 0 && !switching;
        if (want && level < 1.0f)
            level = level + 0.02f > 1.0f ? 1.0f : level + 0.02f;
        else if (!want && level > 0.0f)
            level = level - 0.05f < 0.0f ? 0.0f : level - 0.05f;
        g_audible = level > 0.0f ? 1 : 0;
        if (voice != NULL)
            voice->SetVolume(level * level * MusicGain(volume)); // the fade on a curve the ear hears as even

        if (!want)
        {
            if (level > 0.0f)
                continue; // fading out: it plays on until it's quiet
            if (voice != NULL && running)
            {
                voice->Stop(0);
                running = false;
            }
            if (switching || !on)
            {
                if (voice != NULL)
                    voice->FlushSourceBuffers();
                if (g_stream.open)
                    LogTrack("stopped", playing);
                CloseStream(g_stream);
                playing[0] = '\0';
                switching = false;
            }
            continue;
        }

        XAUDIO2_VOICE_STATE state;
        state.BuffersQueued = 0;
        if (voice != NULL)
            voice->GetState(&state);
        UINT32 queued = state.BuffersQueued;

        // The next file, once the last one's sound has played: it may have
        // another rate, which takes another voice.
        if (!g_stream.open && queued == 0)
        {
            char name[MUSIC_NAME] = "";
            playingAll = track[0] == '\0';
            if (!playingAll)
                strcpy(name, track);
            else
            {
                if (orderPos >= trackCount)
                {
                    trackCount = ListTracks(tracks, MUSIC_TRACKS_MAX);
                    for (int i = 0; i < trackCount; ++i)
                        order[i] = i;
                    for (int i = trackCount - 1; i > 0; --i)
                    {
                        const int j = rand() % (i + 1);
                        const int t = order[i];
                        order[i] = order[j];
                        order[j] = t;
                    }
                    // Not the one that just played, first again.
                    if (trackCount > 1 && strcmp(tracks[order[0]], playing) == 0)
                    {
                        const int t = order[0];
                        order[0] = order[1];
                        order[1] = t;
                    }
                    orderPos = 0;
                }
                if (orderPos < trackCount)
                    strcpy(name, tracks[order[orderPos++]]);
            }
            if (name[0] == '\0' || strcmp(name, failed) == 0)
            {
                Sleep(480); // Music is empty, or the track won't play: look again soon
                continue;
            }
            if (!OpenStream(g_stream, name))
            {
                LogTrack("couldn't open", name);
                strcpy(failed, name);
                continue;
            }
            strcpy(playing, name);
            LogTrack("playing", name);
        }

        while (g_stream.open && queued < MUSIC_QUEUED)
        {
            short *out = buffers[nextBuffer];
            int count = 0; // samples, both channels'
            while (count + MINIMP3_MAX_SAMPLES_PER_FRAME <= MUSIC_BUFFER_SAMPLES)
            {
                int samples = NextFrame(g_stream, frame);
                if (samples == 0 && !playingAll && g_stream.hz != 0)
                {
                    RewindStream(g_stream); // a track on a loop: round again
                    samples = NextFrame(g_stream, frame);
                }
                if (samples == 0)
                {
                    if (g_stream.hz == 0)
                    {
                        LogTrack("no MP3 sound in", playing);
                        strcpy(failed, playing);
                    }
                    CloseStream(g_stream);
                    break;
                }
                // With all of them, each fades in and out, so songs don't cut
                // into each other; a track on a loop runs straight round.
                if (playingAll)
                {
                    const long rate = g_stream.hz, fadeIn = rate * 3 / 2, fadeOut = rate * 3;
                    const long from = g_stream.played - samples, left = SamplesLeft(g_stream) + samples;
                    if (from < fadeIn || left < fadeOut)
                    {
                        for (int i = 0; i < samples; ++i)
                        {
                            float gain = 1.0f;
                            if (from + i < fadeIn)
                                gain = (float)(from + i) / fadeIn;
                            if (left - i < fadeOut)
                            {
                                const float fade = (float)(left - i) / fadeOut;
                                gain = fade < gain ? fade : gain;
                            }
                            if (gain < 0.0f)
                                gain = 0.0f;
                            for (int c = 0; c < g_stream.channels; ++c)
                                frame[i * g_stream.channels + c] = (short)(frame[i * g_stream.channels + c] * gain);
                        }
                    }
                }
                memcpy(out + count, frame, samples * g_stream.channels * sizeof(short));
                count += samples * g_stream.channels;
            }
            if (count == 0)
                break;

            IXAudio2 *engine = UiSoundEngine();
            if (voice != NULL && (voiceHz != g_stream.hz || voiceChannels != g_stream.channels))
            {
                voice->DestroyVoice(); // nothing's queued on it: files only change once it's played out
                voice = NULL;
                running = false;
            }
            if (voice == NULL && engine != NULL)
            {
                WAVEFORMATEX format;
                memset(&format, 0, sizeof(format));
                format.wFormatTag = WAVE_FORMAT_PCM;
                format.nChannels = (WORD)g_stream.channels;
                format.nSamplesPerSec = g_stream.hz;
                format.wBitsPerSample = 16;
                format.nBlockAlign = (WORD)(g_stream.channels * sizeof(short));
                format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
                // A music voice: muted by the console while the Guide plays music.
                const HRESULT hr = engine->CreateSourceVoice(&voice, &format, XAUDIO2_VOICE_MUSIC);
                if (FAILED(hr))
                {
                    dprintf("[music] no voice for %d Hz, %d channels: 0x%08X\n", g_stream.hz, g_stream.channels,
                            (unsigned)hr);
                    voice = NULL;
                    strcpy(failed, playing);
                    CloseStream(g_stream);
                    break;
                }
                voiceHz = g_stream.hz;
                voiceChannels = g_stream.channels;
                voice->SetVolume(level * level * MusicGain(volume));
            }
            if (voice == NULL)
                break;
            XAUDIO2_BUFFER buffer;
            memset(&buffer, 0, sizeof(buffer));
            buffer.AudioBytes = count * sizeof(short);
            buffer.pAudioData = (const BYTE *)out;
            if (FAILED(voice->SubmitSourceBuffer(&buffer)))
                break;
            nextBuffer = (nextBuffer + 1) % MUSIC_BUFFERS;
            queued++;
        }
        if (voice != NULL && !running && queued > 0)
        {
            voice->Start(0);
            running = true;
        }
    }
}

bool StartMusicPlayer()
{
    if (g_started)
        return true;
    InitializeCriticalSection(&g_lock);
    HANDLE thread = CreateThread(NULL, 128 * 1024, MusicThread, NULL, CREATE_SUSPENDED, NULL);
    if (thread == NULL)
    {
        dprintf("ERROR: the music thread didn't start (%lu)\n", GetLastError());
        return false;
    }
    // Off 4 and 5, where XAudio2 mixes (issue #96).
    XSetThreadProcessor(thread, 1);
    ResumeThread(thread);
    CloseHandle(thread);
    g_started = true;
    return true;
}

void SetMusic(bool on, const char *track, float volume)
{
    if (!g_started)
        return;
    EnterCriticalSection(&g_lock);
    g_on = on;
    _snprintf(g_track, sizeof(g_track), "%s", track != NULL ? track : "");
    g_track[sizeof(g_track) - 1] = '\0';
    g_volume = volume < 0.0f ? 0.0f : (volume > 1.0f ? 1.0f : volume);
    InterlockedIncrement(&g_changes);
    LeaveCriticalSection(&g_lock);
}

void HoldMusic(bool hold)
{
    g_hold = hold ? 1 : 0;
    if (!hold || !g_started)
        return;
    const DWORD since = GetTickCount();
    while (g_audible && GetTickCount() - since < 500)
        Sleep(10);
}

/*
FILE : MusicPlayer.cpp
PROJECT : Omni360
DESCRIPTION : Background music. See MusicPlayer.h.

One thread, waking every 20 ms: it reads what's wanted, steps the fade,
and keeps three buffers of decoded sound queued on an XAudio2 source voice
(a fourth is filled while they play). A buffer is 16 MP3 frames, about
0.4 s, so about a second is queued. A track on a loop rewinds in place,
with no gap; with all of them, the next file opens once the last one's
sound has played, since it may have another rate - a gap of a few
milliseconds between songs. Off, another track, or a hold fades out
first (0.4 s); on fades in over a second.
*/

#include "MusicPlayer.h"
#include "UiSound.h"       // UiSoundEngine
#include "OutputConsole.h" // dprintf
#include "parsing.h"       // LogEscapePercent

#include <xtl.h>
#include <xaudio2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
static float g_volume = 0.4f;
static volatile LONG g_changes = 0; // SetMusic's calls, so the thread sees a new one
static volatile LONG g_hold = 0;
static volatile LONG g_audible = 0; // the fade's above nothing: HoldMusic waits on it

// An MP3 file, read in pieces and decoded a frame at a time.
struct Mp3Stream
{
    FILE *file;
    long start; // past an ID3v2 tag - Suno's carry the cover picture
    mp3dec_t dec;
    unsigned char in[MUSIC_IN_BYTES];
    int len, pos;
    bool eof;
    int hz, channels; // the first frame's; frames that differ are dropped
};
static Mp3Stream g_stream;

// Where the sound starts: past an ID3v2 tag at the front, if there's one.
// minimp3 would skip it too, but a tag holding a picture can have bytes
// that look like a frame.
static long SkipId3(FILE *f)
{
    unsigned char h[10];
    if (fread(h, 1, sizeof(h), f) == sizeof(h) && h[0] == 'I' && h[1] == 'D' && h[2] == '3')
    {
        const long size = ((long)(h[6] & 0x7F) << 21) | ((long)(h[7] & 0x7F) << 14) | ((long)(h[8] & 0x7F) << 7) |
                          (long)(h[9] & 0x7F);
        return 10 + size + ((h[5] & 0x10) ? 10 : 0); // and a footer, if it says it has one
    }
    return 0;
}

static void RewindStream(Mp3Stream &s)
{
    fseek(s.file, s.start, SEEK_SET);
    mp3dec_init(&s.dec);
    s.len = s.pos = 0;
    s.eof = false;
}

static bool OpenStream(Mp3Stream &s, const char *path)
{
    s.file = fopen(path, "rb");
    if (s.file == NULL)
        return false;
    s.start = SkipId3(s.file);
    s.hz = s.channels = 0;
    RewindStream(s);
    return true;
}

static void CloseStream(Mp3Stream &s)
{
    if (s.file != NULL)
        fclose(s.file);
    s.file = NULL;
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
            const size_t got = fread(s.in + s.len, 1, sizeof(s.in) - s.len, s.file);
            s.len += (int)got;
            if (got == 0)
                s.eof = true;
        }
        if (s.pos >= s.len)
            return 0;
        mp3dec_frame_info_t info;
        const int samples = mp3dec_decode_frame(&s.dec, s.in + s.pos, s.len - s.pos, pcm, &info);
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
        if (s.hz == 0)
        {
            s.hz = info.hz;
            s.channels = info.channels;
        }
        if (info.hz != s.hz || info.channels != s.channels)
            continue;
        return samples;
    }
    return 0;
}

// The MP3s in Music.
static int ListTracks(char (*names)[MUSIC_NAME], int max)
{
    int count = 0;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(MUSIC_DIR "\\*.mp3", &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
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
            if (g_stream.file != NULL && (!on || (track[0] != '\0' ? strcmp(track, playing) != 0 : !playingAll)))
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
            voice->SetVolume(level * level * volume * volume); // both on a curve the ear hears as even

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
                if (g_stream.file != NULL)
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
        if (g_stream.file == NULL && queued == 0)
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
            char path[MAX_PATH];
            _snprintf(path, sizeof(path), MUSIC_DIR "\\%s", name);
            path[sizeof(path) - 1] = '\0';
            if (!OpenStream(g_stream, path))
            {
                LogTrack("couldn't open", name);
                strcpy(failed, name);
                continue;
            }
            strcpy(playing, name);
            LogTrack("playing", name);
        }

        while (g_stream.file != NULL && queued < MUSIC_QUEUED)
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
                voice->SetVolume(level * level * volume * volume);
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

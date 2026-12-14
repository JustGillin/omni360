/*
FILE : UiSound.cpp
PROJECT : Omni360
DESCRIPTION : The interface's sounds. See UiSound.h.
*/

#include "UiSound.h"
#include "OutputConsole.h" // dprintf

#include <xtl.h>
#include <xaudio2.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h> // fopen, _snprintf: sound files of your own

#define SOUND_RATE 48000

// A sound is one or more taps, mixed: a sine at a pitch - which can drop
// to another over the first few milliseconds, a "tok" - rising over riseMs
// and fading from gain, with a puff of soft noise at its start if noise is
// set. The same table is in tools/preview_ui_sounds.py, which renders it to
// WAVs to hear on a PC.
struct Tap
{
    float fromHz;
    float toHz;
    float glideMs;
    float ms;
    float gain;
    float decayMs;
    float noise;
    float startMs;
    float riseMs;
    float harmonic; // the second harmonic's share: 0 for a pure sine
};

struct SoundDef
{
    const Tap *taps;
    int tapCount;
};

// Each sound plays on a few voices in turn (issue #96). XAudio2 stops a
// voice on its next pass, not at once, so stopping, flushing and starting
// one voice again could leave the tick still playing and queue the new one
// behind it: two or three ticks at once while scrolling. The voice a sound
// goes to next was stopped a few plays ago, so it's quiet and empty.
#define VOICES_PER_SOUND 3

struct Clip
{
    short *pcm;
    UINT32 bytes;
    IXAudio2SourceVoice *voices[VOICES_PER_SOUND];
    int last;            // the voice it last played on
    WAVEFORMATEX format; // the voices': the synthesised 48 kHz mono, or a file's
};

static IXAudio2 *g_audio = NULL;

IXAudio2 *UiSoundEngine()
{
    return g_audio;
}
static IXAudio2MasteringVoice *g_master = NULL;
static float g_volume = 1.0f;
static Clip g_clips[UI_SOUND_COUNT];
static bool g_started = false;
static bool g_on = true;
static int g_set = UI_SOUND_SET_SOFT;
static char g_folder[260] = ""; // SetUiSoundFolder's; "" for the set's own

static unsigned long g_seed = 1;

// White noise, -1 to 1.
static float Noise()
{
    g_seed = g_seed * 1103515245UL + 12345UL;
    return (float)((g_seed >> 8) & 0xFFFF) / 32768.0f - 1.0f;
}

static int Samples(float ms)
{
    return (int)(ms * SOUND_RATE / 1000.0f);
}

static void MixTap(const Tap &tap, float *mix, int total)
{
    const float twoPi = 6.2831853f;
    const int samples = Samples(tap.ms), first = Samples(tap.startMs);
    const int rise = Samples(tap.riseMs), fall = Samples(8.0f);
    float phase = 0.0f, smooth = 0.0f;
    for (int i = 0; i < samples && first + i < total; ++i)
    {
        const float tMs = i * 1000.0f / SOUND_RATE;
        const float hz = tap.toHz + (tap.fromHz - tap.toHz) * expf(-tMs / tap.glideMs);
        phase += twoPi * hz / SOUND_RATE;
        if (phase > twoPi)
            phase -= twoPi;

        float envelope = tap.gain * expf(-tMs / tap.decayMs);
        if (i < rise && rise > 0)
            envelope *= (float)i / rise;
        if (i > samples - fall)
            envelope *= (float)(samples - i) / fall;

        smooth += (Noise() - smooth) * 0.25f; // dull, not hissy
        const float puff = tap.noise * expf(-tMs / 2.0f) * smooth;
        mix[first + i] += envelope * (sinf(phase) + tap.harmonic * sinf(phase * 2.0f)) + puff;
    }
}

// The sound into 16-bit mono PCM - native byte order, which is what XAudio2
// takes on the 360.
static short *Synthesise(const SoundDef &def, UINT32 *outBytes)
{
    float endMs = 0.0f;
    for (int n = 0; n < def.tapCount; ++n)
    {
        if (def.taps[n].startMs + def.taps[n].ms > endMs)
            endMs = def.taps[n].startMs + def.taps[n].ms;
    }
    const int total = Samples(endMs);
    float *mix = (float *)calloc(total, sizeof(float));
    short *pcm = (short *)malloc(total * sizeof(short));
    if (mix == NULL || pcm == NULL || total <= 0)
    {
        free(mix);
        free(pcm);
        return NULL;
    }

    for (int n = 0; n < def.tapCount; ++n)
        MixTap(def.taps[n], mix, total);

    for (int i = 0; i < total; ++i)
    {
        float v = mix[i];
        if (v > 1.0f) v = 1.0f;
        if (v < -1.0f) v = -1.0f;
        pcm[i] = (short)(v * 32767.0f);
    }
    free(mix);
    *outBytes = (UINT32)(total * sizeof(short));
    return pcm;
}

// The sets, three sounds each: move, select, back.
//
// from Hz, to Hz, glide ms, length ms, gain, decay ms, noise gain, start ms, rise ms, harmonic
//
// Soft is fitted to sounds the user picked: a soft, high tick to move, a
// short tick for A, and a low round bump for B - its fast fade and long
// quiet tail as two taps at one pitch. Pure sines, no glide.
static const Tap kSoftMove[] = { { 523.0f, 523.0f, 1.0f, 40.0f, 0.28f, 21.0f, 0.0f, 0.0f, 4.4f, 0.01f } };
static const Tap kSoftSelect[] = { { 481.0f, 481.0f, 1.0f, 45.0f, 0.28f, 12.5f, 0.0f, 0.0f, 4.4f, 0.01f } };
static const Tap kSoftBack[] = { { 187.0f, 187.0f, 1.0f, 215.0f, 0.78f, 18.0f, 0.0f, 0.0f, 4.4f, 0.01f },
                                 { 187.0f, 187.0f, 1.0f, 215.0f, 0.34f, 110.0f, 0.0f, 0.0f, 4.4f, 0.01f } };
// Click: short and bright, with a puff of noise at the front - a switch.
static const Tap kClickMove[] = { { 1800.0f, 1800.0f, 1.0f, 18.0f, 0.18f, 5.0f, 0.25f, 0.0f, 0.5f, 0.2f } };
static const Tap kClickSelect[] = { { 1400.0f, 1400.0f, 1.0f, 26.0f, 0.24f, 7.0f, 0.35f, 0.0f, 0.5f, 0.25f },
                                    { 2100.0f, 2100.0f, 1.0f, 18.0f, 0.12f, 5.0f, 0.0f, 22.0f, 0.5f, 0.1f } };
static const Tap kClickBack[] = { { 900.0f, 900.0f, 1.0f, 30.0f, 0.24f, 9.0f, 0.3f, 0.0f, 0.5f, 0.3f },
                                  { 600.0f, 600.0f, 1.0f, 30.0f, 0.18f, 9.0f, 0.0f, 28.0f, 0.5f, 0.2f } };
// Classic: tones that slide - up for move and select, down for back - with
// a little warmth in a second harmonic, after the dashboards of the time.
static const Tap kClassicMove[] = { { 660.0f, 880.0f, 14.0f, 70.0f, 0.22f, 30.0f, 0.0f, 0.0f, 3.0f, 0.3f } };
static const Tap kClassicSelect[] = { { 520.0f, 780.0f, 10.0f, 60.0f, 0.24f, 24.0f, 0.0f, 0.0f, 3.0f, 0.3f },
                                      { 780.0f, 1040.0f, 10.0f, 90.0f, 0.18f, 40.0f, 0.0f, 50.0f, 3.0f, 0.3f } };
static const Tap kClassicBack[] = { { 520.0f, 330.0f, 30.0f, 160.0f, 0.4f, 60.0f, 0.0f, 0.0f, 3.0f, 0.35f } };

static const SoundDef kSets[UI_SOUND_SET_COUNT][UI_SOUND_BUILT_IN_COUNT] = {
    { { kSoftMove, 1 }, { kSoftSelect, 1 }, { kSoftBack, 2 } },
    { { kClickMove, 1 }, { kClickSelect, 2 }, { kClickBack, 2 } },
    { { kClassicMove, 1 }, { kClassicSelect, 2 }, { kClassicBack, 1 } },
};

static void SynthFormat(WAVEFORMATEX *format)
{
    memset(format, 0, sizeof(*format));
    format->wFormatTag = WAVE_FORMAT_PCM;
    format->nChannels = 1;
    format->nSamplesPerSec = SOUND_RATE;
    format->wBitsPerSample = 16;
    format->nBlockAlign = 2;
    format->nAvgBytesPerSec = SOUND_RATE * 2;
}

static unsigned long Le32(const unsigned char *p)
{
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8) | ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

static unsigned short Le16(const unsigned char *p)
{
    return (unsigned short)(p[0] | (p[1] << 8));
}

// A WAV file's samples, for XAudio2: 16-bit PCM only, its samples turned
// big-endian as the console's audio wants them. NULL if it isn't one, or is
// over two seconds.
static short *ReadWav(const char *path, WAVEFORMATEX *format, UINT32 *outBytes)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return NULL;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *file = (size > 44 && size < 2 * 1024 * 1024) ? (unsigned char *)malloc(size) : NULL;
    const bool read = file != NULL && fread(file, 1, size, f) == (size_t)size;
    fclose(f);
    if (!read || memcmp(file, "RIFF", 4) != 0 || memcmp(file + 8, "WAVE", 4) != 0)
    {
        free(file);
        dprintf("[sound] %s isn't a WAV file\n", path);
        return NULL;
    }
    bool haveFormat = false;
    short *pcm = NULL;
    long at = 12;
    while (at + 8 <= size)
    {
        const unsigned long len = Le32(file + at + 4);
        const unsigned char *body = file + at + 8;
        if (at + 8 + (long)len > size)
            break;
        if (memcmp(file + at, "fmt ", 4) == 0 && len >= 16)
        {
            SynthFormat(format);
            const unsigned short tag = Le16(body), channels = Le16(body + 2), bits = Le16(body + 14);
            const unsigned long rate = Le32(body + 4);
            if (tag != 1 || bits != 16 || channels < 1 || channels > 2 || rate < 8000 || rate > 48000)
            {
                dprintf("[sound] %s: only 16-bit PCM, mono or stereo, up to 48 kHz\n", path);
                break;
            }
            format->nChannels = channels;
            format->nSamplesPerSec = rate;
            format->nBlockAlign = (WORD)(channels * 2);
            format->nAvgBytesPerSec = rate * channels * 2;
            haveFormat = true;
        }
        else if (memcmp(file + at, "data", 4) == 0 && haveFormat)
        {
            const UINT32 bytes = (UINT32)(len & ~1UL);
            if (bytes == 0 || bytes > format->nAvgBytesPerSec * 2)
            {
                dprintf("[sound] %s is empty or over two seconds\n", path);
                break;
            }
            pcm = (short *)malloc(bytes);
            if (pcm != NULL)
            {
                for (UINT32 i = 0; i < bytes / 2; ++i)
                    pcm[i] = (short)Le16(body + i * 2);
                *outBytes = bytes;
                dprintf("[sound] %s: %lu Hz, %d channel(s), %lu ms\n", path, (unsigned long)format->nSamplesPerSec,
                        (int)format->nChannels, (unsigned long)(bytes * 1000UL / format->nAvgBytesPerSec));
            }
            break;
        }
        at += 8 + (long)((len + 1) & ~1UL);
    }
    free(file);
    return pcm;
}

// A clip's voices for its format: made again when the format changes.
static void VoicesFor(Clip &clip, const WAVEFORMATEX &format)
{
    if (clip.voices[0] != NULL && memcmp(&clip.format, &format, sizeof(format)) == 0)
        return;
    for (int v = 0; v < VOICES_PER_SOUND; ++v)
    {
        if (clip.voices[v] != NULL)
        {
            clip.voices[v]->DestroyVoice();
            clip.voices[v] = NULL;
        }
    }
    clip.format = format;
    clip.last = 0;
    for (int v = 0; v < VOICES_PER_SOUND; ++v)
    {
        if (FAILED(g_audio->CreateSourceVoice(&clip.voices[v], &clip.format)))
        {
            dprintf("[sound] couldn't set up a voice for %lu Hz, %d channels\n",
                    (unsigned long)format.nSamplesPerSec, (int)format.nChannels);
            clip.voices[v] = NULL;
        }
    }
}

// Stops a clip's voices and drops what they had queued.
static void StopClip(Clip &clip)
{
    for (int v = 0; v < VOICES_PER_SOUND; ++v)
    {
        if (clip.voices[v] != NULL)
        {
            clip.voices[v]->Stop(0);
            clip.voices[v]->FlushSourceBuffers();
        }
    }
}

// The set's sounds made afresh - or, with a folder, its files where they
// read - the last ones let go.
static void MakeSoundSet()
{
    static const char *const kFiles[UI_SOUND_COUNT] = { "move.wav",  "select.wav", "back.wav",   "page.wav",
                                                        "open.wav",  "toast.wav",  "error.wav", "startup.wav" };
    for (int s = 0; s < UI_SOUND_COUNT; ++s)
    {
        StopClip(g_clips[s]);
        free(g_clips[s].pcm);
        g_clips[s].pcm = NULL;
        WAVEFORMATEX format;
        SynthFormat(&format);
        if (g_folder[0] != '\0')
        {
            char path[300];
            _snprintf(path, sizeof(path), "%s\\%s", g_folder, kFiles[s]);
            path[sizeof(path) - 1] = '\0';
            g_clips[s].pcm = ReadWav(path, &format, &g_clips[s].bytes);
            if (g_clips[s].pcm == NULL)
                SynthFormat(&format);
        }
        if (g_clips[s].pcm == NULL && s < UI_SOUND_BUILT_IN_COUNT)
            g_clips[s].pcm = Synthesise(kSets[g_set][s], &g_clips[s].bytes);
        if (g_clips[s].pcm != NULL)
            VoicesFor(g_clips[s], format);
    }
}

void SetUiSoundFolder(const char *folder)
{
    const char *want = folder != NULL ? folder : "";
    if (strcmp(want, g_folder) == 0)
        return;
    _snprintf(g_folder, sizeof(g_folder), "%s", want);
    g_folder[sizeof(g_folder) - 1] = '\0';
    if (g_started)
        MakeSoundSet();
}

void SetUiSoundSet(int set)
{
    if (set < 0 || set >= UI_SOUND_SET_COUNT || set == g_set)
        return;
    g_set = set;
    if (g_started)
        MakeSoundSet();
}

bool StartUiSounds()
{
    if (g_started)
        return true;

    HRESULT hr = XAudio2Create(&g_audio, 0, XAUDIO2_DEFAULT_PROCESSOR);
    if (FAILED(hr))
    {
        dprintf("[sound] XAudio2 didn't start (0x%08lX) - no interface sounds\n", (unsigned long)hr);
        return false;
    }
    hr = g_audio->CreateMasteringVoice(&g_master);
    if (FAILED(hr))
    {
        dprintf("[sound] no mastering voice (0x%08lX) - no interface sounds\n", (unsigned long)hr);
        g_audio->Release();
        g_audio = NULL;
        return false;
    }

    g_master->SetVolume(g_volume);
    memset(g_clips, 0, sizeof(g_clips)); // MakeSoundSet makes each one's voices
    g_started = true;
    MakeSoundSet();
    dprintf("[sound] interface sounds ready\n");
    return true;
}

void PlayUiSound(UiSound sound)
{
    if (!g_started || !g_on || sound < 0 || sound >= UI_SOUND_COUNT)
        return;
    // A sound the set has no file for: page as move, error as toast, the
    // rest quiet.
    if (g_clips[sound].pcm == NULL && sound == UI_SOUND_PAGE)
        sound = UI_SOUND_MOVE;
    if (g_clips[sound].pcm == NULL && sound == UI_SOUND_ERROR)
        sound = UI_SOUND_TOAST;
    Clip &clip = g_clips[sound];
    if (clip.pcm == NULL)
        return;

    // The one before it cut off, as ever - and the next voice, stopped two
    // plays ago, cleared of anything still queued and started afresh.
    IXAudio2SourceVoice *before = clip.voices[clip.last];
    clip.last = (clip.last + 1) % VOICES_PER_SOUND;
    IXAudio2SourceVoice *voice = clip.voices[clip.last];
    if (before != NULL && before != voice)
        before->Stop(0);
    if (voice == NULL)
        return;
    voice->Stop(0);
    voice->FlushSourceBuffers();

    XAUDIO2_BUFFER buffer;
    memset(&buffer, 0, sizeof(buffer));
    buffer.AudioBytes = clip.bytes;
    buffer.pAudioData = (const BYTE *)clip.pcm;
    buffer.Flags = XAUDIO2_END_OF_STREAM;
    if (SUCCEEDED(voice->SubmitSourceBuffer(&buffer)))
        voice->Start(0);
}

void SetUiSoundsOn(bool on)
{
    g_on = on;
}

void SetUiSoundVolume(float volume)
{
    g_volume = volume < 0.0f ? 0.0f : (volume > 1.0f ? 1.0f : volume);
    if (g_master != NULL)
        g_master->SetVolume(g_volume);
}

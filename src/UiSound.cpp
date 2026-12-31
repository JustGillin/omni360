/*
FILE : UiSound.cpp
PROJECT : Omni360
DESCRIPTION : The interface's sounds. See UiSound.h.
*/

#include "UiSound.h"
#include "OutputConsole.h" // dprintf

#include <xtl.h>
#include <xaudio2.h>
#include <xma2defs.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h> // fopen, _snprintf: sound files of your own

#define SOUND_RATE 48000

// ---- Which sounds there are ------------------------------------------------------

#define NO_SOUND -1

struct SoundInfo
{
    const char *name; // its file's, and its name in a pack
    int nearest;      // what plays in a set without it
    float seconds;    // the longest a file for it may be
};

// In UiSound's order.
static const SoundInfo kSounds[UI_SOUND_COUNT] = {
    { "move", NO_SOUND, 2.0f },
    { "select", NO_SOUND, 2.0f },
    { "back", NO_SOUND, 2.0f },
    { "edge", NO_SOUND, 2.0f },
    { "tab", UI_SOUND_MOVE, 2.0f },
    { "adjust", UI_SOUND_MOVE, 2.0f },
    { "page", UI_SOUND_MOVE, 2.0f },
    { "on", UI_SOUND_SELECT, 2.0f },
    { "off", UI_SOUND_SELECT, 2.0f },
    { "mark", UI_SOUND_SUCCESS, 2.0f },
    { "unmark", UI_SOUND_SUCCESS, 2.0f },
    { "denied", NO_SOUND, 2.0f },
    { "open", NO_SOUND, 2.0f },
    { "close", UI_SOUND_BACK, 2.0f },
    { "game", UI_SOUND_SELECT, 2.0f },
    { "game-close", UI_SOUND_BACK, 2.0f },
    { "zoom-out", UI_SOUND_SELECT, 2.0f },
    { "zoom-in", UI_SOUND_BACK, 2.0f },
    { "grab", UI_SOUND_SELECT, 2.0f },
    { "drop", UI_SOUND_SELECT, 2.0f },
    { "delete", UI_SOUND_SUCCESS, 2.0f },
    { "toast", NO_SOUND, 2.0f },
    { "success", UI_SOUND_TOAST, 2.0f },
    { "error", UI_SOUND_TOAST, 2.0f },
    { "warning", UI_SOUND_OPEN, 2.0f },
    { "connect", UI_SOUND_TOAST, 2.0f },
    { "disconnect", UI_SOUND_TOAST, 2.0f },
    { "queued", UI_SOUND_TOAST, 2.0f },
    { "ready", UI_SOUND_SUCCESS, 6.0f },
    { "startup", NO_SOUND, 6.0f },
    { "welcome", UI_SOUND_SELECT, 6.0f },
    { "launch", NO_SOUND, 6.0f },
    { "sleep", NO_SOUND, 6.0f },
    { "shutdown", NO_SOUND, 6.0f },
};

const char *UiSoundName(int sound)
{
    return sound >= 0 && sound < UI_SOUND_COUNT ? kSounds[sound].name : "";
}

// The full sets' packs in the XEX (AdditionalSections in XboxTLS2.vcxproj),
// in UiSoundSet's order. tools/make_ui_sounds.py says how one is laid out.
static const char *const kPackSections[UI_SOUND_SET_FULL_COUNT] = { "felt", "glass", "deep" };

// ---- What's loaded ---------------------------------------------------------------

// A sound ready to play: XMA2 out of a pack, or 16-bit samples made here or
// read from a file.
struct Clip
{
    const BYTE *data; // NULL for none
    UINT32 bytes;
    bool xma;
    bool shared;     // in g_pack, or another clip's: not this one's to free
    bool standIn;    // the nearest one's, for want of its own
    DWORD channels, rate;
    UINT32 samples;  // to play, a channel
};

// What plays the sounds: as many as could overlap, shared by all of them.
// XAudio2 stops a voice on its next pass, not at once, so stopping, flushing
// and starting one voice again could leave a tick still playing and queue the
// new one behind it (issue #96). A voice is only given a sound once it has
// run out of the last one; one that's to be cut off is turned down instead
// and left to finish unheard, which doesn't click either.
#define VOICE_COUNT 16
#define VOICES_READY 8 // made with a set; the others only if they're needed

struct Voice
{
    IXAudio2SourceVoice *voice;
    bool xma;
    DWORD channels, rate;
    int sound;   // what it last played
    float level; // and how loud
    bool cut;    // turned down before its end
    DWORD given; // which play it was, for the longest unused
};

static IXAudio2 *g_audio = NULL;
static IXAudio2MasteringVoice *g_master = NULL;
static float g_volume = 1.0f; // what each sound is played at
static Clip g_clips[UI_SOUND_COUNT];
static Voice g_voices[VOICE_COUNT];
static unsigned long g_played = 0;
static DWORD g_playingUntil = 0;
static bool g_started = false;
static bool g_on = true;
static bool g_hushed = false;
static int g_set = UI_SOUND_SET_DEFAULT;
static char g_folder[260] = ""; // SetUiSoundFolder's; "" for the set's own

// The chosen pack, where the XMA decoder can read it. Taken once, big enough
// for any of them, so trying sets doesn't break up physical memory.
static BYTE *g_pack = NULL;
static ULONG g_packRoom = 0;
static int g_packSet = NO_SOUND; // which is in it

IXAudio2 *UiSoundEngine()
{
    return g_audio;
}

// ---- Soft, Click and Classic, made in code ---------------------------------------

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

// Three sounds each: move, select, back.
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

static const SoundDef kTicks[UI_SOUND_SET_COUNT - UI_SOUND_SET_FULL_COUNT][UI_SOUND_TICK_COUNT] = {
    { { kSoftMove, 1 }, { kSoftSelect, 1 }, { kSoftBack, 2 } },
    { { kClickMove, 1 }, { kClickSelect, 2 }, { kClickBack, 2 } },
    { { kClassicMove, 1 }, { kClassicSelect, 2 }, { kClassicBack, 1 } },
};

static unsigned long Le32(const unsigned char *p)
{
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8) | ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

static unsigned short Le16(const unsigned char *p)
{
    return (unsigned short)(p[0] | (p[1] << 8));
}

// One of Soft's, Click's or Classic's three.
static bool MakeTick(int set, int sound, Clip *clip)
{
    UINT32 bytes = 0;
    short *pcm = Synthesise(kTicks[set - UI_SOUND_SET_FULL_COUNT][sound], &bytes);
    if (pcm == NULL)
        return false;
    clip->data = (const BYTE *)pcm;
    clip->bytes = bytes;
    clip->channels = 1;
    clip->rate = SOUND_RATE;
    clip->samples = bytes / 2;
    return true;
}

// ---- Sounds of your own ------------------------------------------------------------

// A WAV file's samples, for XAudio2: 16-bit PCM only, its samples turned
// big-endian as the console's audio wants them. False, logged, if it isn't
// one, or is longer than it may be.
static bool ReadWav(const char *path, float maxSeconds, Clip *clip)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return false;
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
        return false;
    }
    DWORD channels = 0, rate = 0;
    long at = 12;
    while (at + 8 <= size)
    {
        const unsigned long len = Le32(file + at + 4);
        const unsigned char *body = file + at + 8;
        if (len > (unsigned long)(size - at - 8))
            break;
        if (memcmp(file + at, "fmt ", 4) == 0 && len >= 16)
        {
            const unsigned short tag = Le16(body), bits = Le16(body + 14);
            channels = Le16(body + 2);
            rate = Le32(body + 4);
            if (tag != 1 || bits != 16 || channels < 1 || channels > 2 || rate < 8000 || rate > 48000)
            {
                dprintf("[sound] %s: only 16-bit PCM, mono or stereo, up to 48 kHz\n", path);
                break;
            }
        }
        else if (memcmp(file + at, "data", 4) == 0 && channels != 0)
        {
            const UINT32 samples = len / (2 * channels);
            if (samples == 0 || samples > maxSeconds * rate)
            {
                dprintf("[sound] %s is empty or over %d seconds\n", path, (int)maxSeconds);
                break;
            }
            const UINT32 bytes = samples * 2 * channels;
            short *pcm = (short *)malloc(bytes);
            if (pcm != NULL)
            {
                for (UINT32 i = 0; i < bytes / 2; ++i)
                    pcm[i] = (short)Le16(body + i * 2);
                clip->data = (const BYTE *)pcm;
                clip->bytes = bytes;
                clip->channels = channels;
                clip->rate = rate;
                clip->samples = samples;
                dprintf("[sound] %s: %lu Hz, %lu channel(s), %lu ms\n", path, rate, channels,
                        (unsigned long)(samples * 1000.0f / rate));
            }
            break;
        }
        at += 8 + (long)((len + 1) & ~1UL);
    }
    free(file);
    return clip->data != NULL;
}

// The folder's files, each into the sound it's named for. Listed rather than
// tried one by one: most folders have a few of the 34.
static int ReadSoundFolder(Clip *clips)
{
    char path[300];
    _snprintf(path, sizeof(path), "%s\\*.wav", g_folder);
    path[sizeof(path) - 1] = '\0';
    WIN32_FIND_DATA found;
    HANDLE find = FindFirstFile(path, &found);
    if (find == INVALID_HANDLE_VALUE)
        return 0;
    int count = 0;
    do
    {
        for (int s = 0; s < UI_SOUND_COUNT; ++s)
        {
            const size_t length = strlen(kSounds[s].name);
            if (_strnicmp(found.cFileName, kSounds[s].name, length) != 0 ||
                _stricmp(found.cFileName + length, ".wav") != 0)
                continue;
            _snprintf(path, sizeof(path), "%s\\%s", g_folder, found.cFileName);
            path[sizeof(path) - 1] = '\0';
            if (clips[s].data == NULL && ReadWav(path, kSounds[s].seconds, &clips[s]))
                ++count;
            break;
        }
    } while (FindNextFile(find, &found));
    FindClose(find);
    return count;
}

// ---- The full sets -----------------------------------------------------------------

struct PackHeader
{
    char magic[4]; // "OSND"
    DWORD version; // 1
    DWORD count;
};

struct PackEntry
{
    char name[16];
    DWORD offset;  // of its XMA2 data, on a 2048-byte boundary
    DWORD bytes;
    DWORD samples; // to play, a channel
    DWORD encoded; // what it decodes to, padding and all
};

static bool PackSection(int set, const BYTE **data, ULONG *size)
{
    PVOID found = NULL;
    *size = 0;
    if (!XGetModuleSection(GetModuleHandle(NULL), kPackSections[set], &found, size) || found == NULL ||
        *size < sizeof(PackHeader))
        return false;
    *data = (const BYTE *)found;
    return true;
}

// A full set's sounds into the clips that have none yet. The caller has
// stopped whatever was playing out of g_pack.
static bool ReadPack(int set, Clip *clips)
{
    if (g_packSet != set)
    {
        const BYTE *section;
        ULONG size;
        if (!PackSection(set, &section, &size))
        {
            dprintf("[sound] no \"%s\" sounds in this build\n", kPackSections[set]);
            return false;
        }
        if (g_pack == NULL)
        {
            for (int s = 0; s < UI_SOUND_SET_FULL_COUNT; ++s)
            {
                const BYTE *other;
                ULONG room;
                if (PackSection(s, &other, &room) && room > g_packRoom)
                    g_packRoom = room;
            }
            g_pack = (BYTE *)XPhysicalAlloc(g_packRoom, MAXULONG_PTR, 2048, PAGE_READWRITE);
        }
        if (g_pack == NULL || size > g_packRoom)
        {
            dprintf("[sound] no room for the \"%s\" sounds (%lu KB)\n", kPackSections[set], g_packRoom / 1024);
            return false;
        }
        memcpy(g_pack, section, size);
        g_packSet = set;
        // Out of the cache and into memory, which is all the decoder sees.
        for (ULONG at = 0; at < size; at += 128)
            __dcbst(at, g_pack);
        __sync();
    }

    const PackHeader *header = (const PackHeader *)g_pack;
    const PackEntry *entries = (const PackEntry *)(header + 1);
    if (memcmp(header->magic, "OSND", 4) != 0 || header->version != 1 || header->count > 256)
    {
        dprintf("[sound] the \"%s\" sounds can't be read\n", kPackSections[set]);
        return false;
    }
    for (DWORD i = 0; i < header->count; ++i)
    {
        const PackEntry &entry = entries[i];
        for (int s = 0; s < UI_SOUND_COUNT; ++s)
        {
            if (clips[s].data != NULL || strncmp(entry.name, kSounds[s].name, sizeof(entry.name)) != 0 ||
                entry.offset + entry.bytes > g_packRoom)
                continue;
            clips[s].data = g_pack + entry.offset;
            clips[s].bytes = entry.bytes;
            clips[s].xma = clips[s].shared = true;
            clips[s].channels = 2;
            clips[s].rate = SOUND_RATE;
            clips[s].samples = entry.samples;
        }
    }
    return true;
}

// ---- Voices ------------------------------------------------------------------------

static bool VoiceIdle(const Voice &v)
{
    XAUDIO2_VOICE_STATE state;
    v.voice->GetState(&state);
    return state.BuffersQueued == 0;
}

static bool MakeVoice(Voice &v, bool xma, DWORD channels, DWORD rate)
{
    XMA2WAVEFORMATEX format;
    memset(&format, 0, sizeof(format));
    format.wfx.nChannels = (WORD)channels;
    format.wfx.nSamplesPerSec = rate;
    format.wfx.wBitsPerSample = 16;
    format.wfx.nBlockAlign = (WORD)(channels * 2);
    format.wfx.nAvgBytesPerSec = rate * channels * 2;
    format.wfx.wFormatTag = WAVE_FORMAT_PCM;
    if (xma)
    {
        // What one sound's length and size are goes in with it; these only
        // have to be true of them all, which is how the SDK's
        // XAudio2VoiceReuse plays different files on one voice.
        format.wfx.wFormatTag = WAVE_FORMAT_XMA2;
        format.wfx.cbSize = sizeof(format) - sizeof(format.wfx);
        format.NumStreams = 1;
        format.ChannelMask = channels == 2 ? 0x3 : 0x4; // front left and right, or centre
        format.SamplesEncoded = rate;
        format.BytesPerBlock = 128 * 1024;
        format.PlayLength = rate;
        format.EncoderVersion = 4;
        format.BlockCount = 1;
    }
    memset(&v, 0, sizeof(v));
    v.sound = NO_SOUND;
    v.xma = xma;
    v.channels = channels;
    v.rate = rate;
    const HRESULT hr = g_audio->CreateSourceVoice(&v.voice, &format.wfx);
    if (FAILED(hr))
    {
        dprintf("[sound] couldn't set up a voice for %lu Hz, %lu channel(s)%s (0x%08lX)\n", rate, channels,
                xma ? ", XMA" : "", (unsigned long)hr);
        v.voice = NULL;
        return false;
    }
    return true;
}

// A voice for a clip: the one of its kind that's been quiet longest, else a
// new one - over another kind's quiet one, if every place is taken. NULL if
// they're all playing.
static Voice *VoiceFor(const Clip &clip)
{
    Voice *best = NULL, *empty = NULL, *other = NULL;
    for (int i = 0; i < VOICE_COUNT; ++i)
    {
        Voice &v = g_voices[i];
        if (v.voice == NULL)
        {
            if (empty == NULL)
                empty = &v;
            continue;
        }
        if (!VoiceIdle(v))
            continue;
        // Turned down as it was cut off: back up now, not as its next sound
        // starts, so that one's beginning is all there.
        if (v.cut)
        {
            v.voice->SetVolume(g_volume);
            v.cut = false;
        }
        const bool same = v.xma == clip.xma && v.channels == clip.channels && v.rate == clip.rate;
        Voice *&found = same ? best : other;
        if (found == NULL || v.given < found->given)
            found = &v;
    }
    if (best != NULL)
        return best;
    Voice *place = empty != NULL ? empty : other;
    if (place == NULL)
        return NULL;
    if (place->voice != NULL)
        place->voice->DestroyVoice();
    return MakeVoice(*place, clip.xma, clip.channels, clip.rate) ? place : NULL;
}

// Everything stopped, and nothing still reading a clip's samples: they can be
// let go once this returns. A pass is about 5 ms.
static void QuietVoices()
{
    for (int i = 0; i < VOICE_COUNT; ++i)
    {
        if (g_voices[i].voice == NULL)
            continue;
        g_voices[i].voice->Stop(0);
        g_voices[i].voice->FlushSourceBuffers();
    }
    const DWORD started = GetTickCount();
    for (int i = 0; i < VOICE_COUNT; ++i)
    {
        Voice &v = g_voices[i];
        while (v.voice != NULL && !VoiceIdle(v))
        {
            if (GetTickCount() - started < 40)
            {
                Sleep(1);
                v.voice->FlushSourceBuffers();
                continue;
            }
            v.voice->DestroyVoice(); // waits for the pass it's in
            v.voice = NULL;
        }
    }
    g_playingUntil = 0;
}

// ---- The chosen set ----------------------------------------------------------------

// Each sound there's nothing for yet gets its nearest's, or that one's.
static void StandIn()
{
    for (int s = 0; s < UI_SOUND_COUNT; ++s)
    {
        int from = s;
        while (from != NO_SOUND && (g_clips[from].data == NULL || g_clips[from].standIn))
            from = kSounds[from].nearest;
        if (g_clips[s].data != NULL || from == NO_SOUND)
            continue;
        g_clips[s] = g_clips[from];
        g_clips[s].shared = g_clips[s].standIn = true;
    }
}

// Its sounds loaded - and over them the folder's, where there is one - and
// the last ones let go.
static void MakeSoundSet()
{
    QuietVoices();
    for (int s = 0; s < UI_SOUND_COUNT; ++s)
        if (g_clips[s].data != NULL && !g_clips[s].shared)
            free((void *)g_clips[s].data);
    memset(g_clips, 0, sizeof(g_clips));

    if (g_folder[0] != '\0')
    {
        const int files = ReadSoundFolder(g_clips);
        dprintf("[sound] %s: %d of %d sounds\n", g_folder, files, UI_SOUND_COUNT);
        StandIn(); // a folder with a move.wav has tabs that sound like it, not like Felt
    }
    // Soft if a pack won't load: better than nothing at all.
    if (g_set >= UI_SOUND_SET_FULL_COUNT || !ReadPack(g_set, g_clips))
    {
        for (int s = 0; s < UI_SOUND_TICK_COUNT; ++s)
            if (g_clips[s].data == NULL)
                MakeTick(g_set >= UI_SOUND_SET_FULL_COUNT ? g_set : UI_SOUND_SET_SOFT, s, &g_clips[s]);
        StandIn();
    }

    // Voices for most of them now, so the first presses don't wait for one.
    const Clip &usual = g_clips[UI_SOUND_MOVE];
    int ready = 0;
    for (int i = 0; i < VOICE_COUNT; ++i)
        if (g_voices[i].voice != NULL && g_voices[i].xma == usual.xma && g_voices[i].channels == usual.channels &&
            g_voices[i].rate == usual.rate)
            ++ready;
    for (int i = 0; i < VOICE_COUNT && ready < VOICES_READY && usual.data != NULL; ++i)
        if (g_voices[i].voice == NULL && MakeVoice(g_voices[i], usual.xma, usual.channels, usual.rate))
            ++ready;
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

    memset(g_clips, 0, sizeof(g_clips));
    memset(g_voices, 0, sizeof(g_voices));
    g_started = true;
    MakeSoundSet();
    dprintf("[sound] interface sounds ready\n");
    return true;
}

// ---- Playing -----------------------------------------------------------------------

// Held down a list, the ticks after the first are quieter: they're the same
// news over and over.
static float HeldLevel(UiSound sound, DWORD now)
{
    static DWORD last = 0;
    static int run = 0;
    if (sound != UI_SOUND_MOVE && sound != UI_SOUND_ADJUST)
        return 1.0f;
    run = now - last < 180 ? run + 1 : 0;
    last = now;
    return run == 0 ? 1.0f : (run == 1 ? 0.62f : 0.42f);
}

bool PlayUiSound(UiSound sound, int instead)
{
    if (!g_started || !g_on || g_hushed || sound < 0 || sound >= UI_SOUND_COUNT)
        return false;
    if (instead >= 0 && instead < UI_SOUND_COUNT && (g_clips[sound].data == NULL || g_clips[sound].standIn))
        sound = (UiSound)instead;
    const DWORD now = GetTickCount();
    if (sound == UI_SOUND_EDGE)
    {
        // Once, however long the D-pad is held against it.
        static DWORD last = 0;
        const bool held = now - last < 350;
        last = now;
        if (held)
            return false;
    }
    const Clip &clip = g_clips[sound];
    if (clip.data == NULL)
        return false;
    ++g_played;

    for (int i = 0; i < VOICE_COUNT; ++i)
    {
        Voice &v = g_voices[i];
        if (v.voice != NULL && v.sound == sound && !v.cut && !VoiceIdle(v))
        {
            v.voice->SetVolume(0.0f);
            v.cut = true;
        }
    }
    Voice *voice = VoiceFor(clip);
    if (voice == NULL)
        return true; // sixteen at once: this one wouldn't be told apart

    float level = 1.0f, pitch = 1.0f;
    if (clip.xma)
    {
        // The full sets' small sounds: never quite the same twice, as
        // tapping something isn't. A file plays as it was made.
        level = HeldLevel(sound, now);
        if (sound == UI_SOUND_MOVE || sound == UI_SOUND_ADJUST || sound == UI_SOUND_TAB)
            pitch = 1.0f + 0.01f * Noise();
    }
    voice->level = level * g_volume;
    voice->voice->SetVolume(voice->level);
    voice->voice->SetFrequencyRatio(pitch);

    XAUDIO2_BUFFER buffer;
    memset(&buffer, 0, sizeof(buffer));
    buffer.AudioBytes = clip.bytes;
    buffer.pAudioData = clip.data;
    buffer.Flags = XAUDIO2_END_OF_STREAM;
    if (clip.xma)
        buffer.PlayLength = clip.samples; // less the padding at its end
    voice->sound = sound;
    voice->cut = false;
    voice->given = g_played;
    const HRESULT hr = voice->voice->SubmitSourceBuffer(&buffer);
    if (FAILED(hr))
    {
        dprintf("[sound] %s didn't play (0x%08lX)\n", kSounds[sound].name, (unsigned long)hr);
        return true;
    }
    voice->voice->Start(0);
    const DWORD until = now + (DWORD)(clip.samples * 1000.0f / clip.rate) + 1;
    if (g_playingUntil == 0 || (LONG)(until - g_playingUntil) > 0)
        g_playingUntil = until;
    return true;
}

unsigned long UiSoundsPlayed()
{
    return g_played;
}

int UiSoundLeft()
{
    if (g_playingUntil == 0)
        return 0;
    const LONG left = (LONG)(g_playingUntil - GetTickCount());
    if (left <= 0)
        g_playingUntil = 0;
    return left > 0 ? (int)left : 0;
}

void FadeUiSounds(float level)
{
    level = level < 0.0f ? 0.0f : (level > 1.0f ? 1.0f : level);
    for (int i = 0; i < VOICE_COUNT; ++i)
    {
        Voice &v = g_voices[i];
        if (v.voice != NULL && !v.cut && !VoiceIdle(v))
            v.voice->SetVolume(v.level * level);
    }
}

void SetUiSoundsOn(bool on)
{
    g_on = on;
}

void HushUiSounds(bool hush)
{
    g_hushed = hush;
}

void SetUiSoundVolume(float volume)
{
    // Each sound's own voice is played at it, rather than the mastering voice:
    // the background music goes through that one too, and has its own volume.
    g_volume = volume < 0.0f ? 0.0f : (volume > 1.0f ? 1.0f : volume);
}

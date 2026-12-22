"""Make a background-music loop for Omni360 from a WAV.

    pip install lameenc
    python tools/make_music_loop.py in.wav out.mp3 [--trim-end 2.0] [--crossfade 3.0]

The track is cut --trim-end seconds before its end (past a fade-out or a
silent tail), then its last --crossfade seconds are mixed into its first, so
the end runs straight into the start: played on a loop there's no jump. It's
written as 160 kbps CBR MP3 with an "Info" frame first, holding LAME's
encoder delay and padding, which MusicPlayer.cpp reads to cut the silence MP3
adds at both ends - without it a loop has a gap. lameenc writes no Info
frame of its own, so this does.

The input is 16-bit PCM WAV, mono or stereo, any rate MP3 has. To start from
an MP3, export it as WAV from Audacity first.

Media/Music's bundled tracks were made with this (see Media/Music/README.md).
"""

import argparse
import math
import struct
import sys
import wave

import lameenc

BITRATE = 160
ENCODER_DELAY = 576  # LAME's own, in samples a channel, at the default settings


def read_wav(path):
    with wave.open(path, 'rb') as w:
        if w.getsampwidth() != 2:
            sys.exit('%s: only 16-bit PCM WAV' % path)
        channels, rate = w.getnchannels(), w.getframerate()
        data = w.readframes(w.getnframes())
    samples = struct.unpack('<%dh' % (len(data) // 2), data)
    return [list(samples[c::channels]) for c in range(channels)], rate


def make_loop(chans, rate, trim_end, crossfade):
    n = len(chans[0]) - int(trim_end * rate)
    c = int(crossfade * rate)
    if n <= 2 * c:
        sys.exit('too short for that crossfade')
    out = []
    for ch in chans:
        ch = ch[:n]
        body = ch[c:]  # starts where the crossfade's fade-in arrives
        for i in range(c):
            t = (i + 0.5) / c
            # Equal power: the level holds through the mix.
            v = ch[n - c + i] * math.cos(t * math.pi / 2) + ch[i] * math.sin(t * math.pi / 2)
            body[len(body) - c + i] = max(-32768, min(32767, int(round(v))))
        out.append(body)
    return out


def frame_length(h):
    bitrates = [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320]
    rates = [44100, 48000, 32000]
    return 144000 * bitrates[h[2] >> 4] // rates[(h[2] >> 2) & 3] + ((h[2] >> 1) & 1)


def count_frames(mp3):
    pos, frames = 0, 0
    while pos + 4 <= len(mp3):
        if mp3[pos] != 0xFF or (mp3[pos + 1] & 0xE0) != 0xE0:
            sys.exit('lameenc wrote something that is not a frame at %d' % pos)
        pos += frame_length(mp3[pos:pos + 4])
        frames += 1
    return frames


def info_frame(first_header, frames, samples, channels):
    """A silent frame like the first, holding an Info tag and LAME's delay and padding."""
    h = bytearray(first_header)
    h[2] &= ~0x02  # no padding byte
    size = frame_length(h)
    side = 32 if channels == 2 else 17  # MPEG-1 side info
    frame = bytearray(size)
    frame[0:4] = h
    tag = 4 + side
    frame[tag:tag + 4] = b'Info'
    frame[tag + 4:tag + 8] = struct.pack('>I', 1)  # flags: the frame count only
    frame[tag + 8:tag + 12] = struct.pack('>I', frames)
    lame = tag + 12
    frame[lame:lame + 9] = b'LAME3.100'
    padding = frames * 1152 - samples - ENCODER_DELAY
    d = lame + 21
    frame[d:d + 3] = bytes([ENCODER_DELAY >> 4, ((ENCODER_DELAY & 0xF) << 4) | (padding >> 8), padding & 0xFF])
    return bytes(frame)


def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    p.add_argument('wav')
    p.add_argument('mp3')
    p.add_argument('--trim-end', type=float, default=0.0)
    p.add_argument('--crossfade', type=float, default=3.0)
    a = p.parse_args()

    chans, rate = read_wav(a.wav)
    loop = make_loop(chans, rate, a.trim_end, a.crossfade)
    channels, samples = len(loop), len(loop[0])
    pcm = struct.pack('<%dh' % (samples * channels), *[s for frame in zip(*loop) for s in frame])

    e = lameenc.Encoder()
    e.set_bit_rate(BITRATE)
    e.set_in_sample_rate(rate)
    e.set_channels(channels)
    e.set_quality(2)
    mp3 = bytes(e.encode(pcm) + e.flush())
    frames = count_frames(mp3)
    if frames * 1152 - samples - ENCODER_DELAY < 0 or frames * 1152 - samples - ENCODER_DELAY > 0xFFF:
        sys.exit('padding out of range: not the encoder delay this expects')
    with open(a.mp3, 'wb') as f:
        f.write(info_frame(mp3[:4], frames, samples, channels))
        f.write(mp3)
    print('%s: %.2f s loop, %d frames, %.2f MB' % (a.mp3, samples / rate, frames, (len(mp3) + 522) / 1e6))


if __name__ == '__main__':
    main()

# Omni360's background music

The tracks Omni360 comes with, built into the XEX as sections (`AdditionalSections` in `XboxTLS2.vcxproj`) and listed in `kBundled` in `src/MusicPlayer.cpp`.

| File | Name in the list |
|---|---|
| `bounce.mp3` | Bounce |
| `bubbles.mp3` | Bubbles |
| `float.mp3` | Float |

Made by the maintainer with Stable Audio in December 2026, on a plan that allows commercial use. Each was a 60-second 320 kbps MP3; they were decoded to WAV and made into loops with `tools/make_music_loop.py`, 160 kbps:

| File | `--trim-end` | `--crossfade` |
|---|---|---|
| `bounce.mp3` | 0 | 3 |
| `bubbles.mp3` | 2.0 (a silent tail) | 3 |
| `float.mp3` | 4.5 (a fade-out) | 3 |

To add one: make it with the script, put it here, add its section to `AdditionalSections` (a section's name is at most 8 characters) and a line to `kBundled`.

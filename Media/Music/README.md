# Omni360's background music

Omni360's own tracks, listed in `kBundled` in `src/MusicPlayer.cpp`. Those here are built into the XEX as sections (`AdditionalSections` in `XboxTLS2.vcxproj`); those in `Downloads/` are fetched from GitHub when someone picks one, from `raw.githubusercontent.com/JustGillin/omni360/master/Media/Music/Downloads/`. Don't move or rename those: every Omni360 since has their address, size and SHA-256.

All were made by the maintainer with Stable Audio in December 2026, on a plan that allows commercial use. Each was a 60-second 320 kbps MP3; they were decoded to WAV and made into loops with `tools/make_music_loop.py`, at 160 kbps, all with `--crossfade 3`:

| Track | Where | `--trim-end` |
|---|---|---|
| Bounce | built in | 0 |
| Drift | built in | 0 |
| Float | built in | 4.5 (a fade-out) |
| Aero | download | 3.5 (a fade-out) |
| Bubbles | download | 2.0 (a silent tail) |
| Garden | download | 0.5 |
| Glow | download | 1.0 |
| Lounge | download | 0 |
| Rain | download | 2.0 (a fade-out) |
| Snow | download | 3.0 (a fade-out) |

To add one: make it with the script. To build it in, put it here, add its section to `AdditionalSections` (a section's name is at most 8 characters) and a line to `kBundled`. To offer it as a download, put it in `Downloads/` and add a line to `kBundled` with its file name, size and SHA-256; it can be downloaded once it's on `master`.

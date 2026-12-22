# minimp3

[minimp3](https://github.com/lieff/minimp3) by lieff, CC0 (public domain), unmodified at commit `0dd168c43a4168a5954a8931d0c60f41ddf25322`.

It is compiled only through `src/MusicPlayer.cpp`, which defines `MINIMP3_IMPLEMENTATION` and `MINIMP3_NO_SIMD` (the console's CPU has neither SSE nor NEON) and includes it.

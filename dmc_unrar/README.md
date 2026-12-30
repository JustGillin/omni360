# dmc_unrar

[dmc_unrar](https://github.com/DrMcCoy/dmc_unrar) by Sven Hesse (DrMcCoy), GPL-2.0-or-later, at commit `ab8bbddfb84f4b5853c8184be84a8c2565f4a4bb`, with one addition of our own.

It is compiled only through `src/RarUnpack.cpp`, which sets its options and includes it. `xbox/intrin.h` stands in for a header the Xbox 360 SDK doesn't have.

The addition is `rar30_fast.h`: a faster decoder for the kind of compression RAR 2.9 to 4 uses most, under the same licence. Its top says how it works. `dmc_unrar.c` includes it twice and hands it as much of each block as it can take; those places are marked `Omni360:`. Everything else there is as it came, but for the RAR 2.9 to 4 code tables, which are now `rar30_fast.h`'s.

`tools/test_rar/run_test.py` compares it with the original on real RARs, whole and damaged.

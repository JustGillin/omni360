# dmc_unrar

[dmc_unrar](https://github.com/DrMcCoy/dmc_unrar) by Sven Hesse (DrMcCoy), GPL-2.0-or-later, at commit `ab8bbddfb84f4b5853c8184be84a8c2565f4a4bb`, with two additions of our own.

It is compiled only through `src/RarUnpack.cpp`, which sets its options and includes it. `xbox/intrin.h` stands in for a header the Xbox 360 SDK doesn't have.

The additions are `rar30_fast.h` and `rar50_fast.h`: faster decoders for the kind of compression RAR 2.9 to 4 uses most, and for RAR 5's, under the same licence. Their tops say how they work. `dmc_unrar.c` includes them and hands them as much of each block as they can take; those places are marked `Omni360:`. Everything else there is as it came, but for both kinds' code tables, which are now `rar30_fast.h`'s.

`tools/test_rar/run_test.py` compares it with the original on real RARs, and RAR 5 ones it makes with WinRAR, whole and damaged.

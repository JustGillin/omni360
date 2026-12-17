# FatFs

ChaN's FatFs R0.16 (<https://elm-chan.org/fsw/ff/>), unchanged apart from the two edits below. Its licence is at the top of `ff.c`: redistribution is allowed as long as that notice stays.

Omni360 uses it to read USB drives the console won't mount itself: exFAT (and FAT12/16, which no one has any more). `src/UsbVolumes.cpp` gives it sectors from the drive's raw device; nothing else in the app calls it.

Edits:

- `ff.h`: an `_XBOX` branch for the integer types, which includes `xtl.h` where the `_WIN32` one includes `windows.h`, which the XDK doesn't have.
- `ffconf.h`: read-only, exFAT and 64-bit sector numbers on, long names as UTF-8, fast seek, three volumes (one for each USB port), code page 437.

`diskio.c` and `ffsystem.c` aren't here: `UsbVolumes.cpp` has the disk functions, and with long names kept in a static buffer, FatFs needs nothing from the system. That buffer isn't safe for two threads, so `UsbVolumes.cpp` holds one lock around every call.

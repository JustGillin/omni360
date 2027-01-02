# Documentation

## Using Omni360

- [Everything Omni360 does](features.md) - every feature, sorted by where you'd meet it.
- [Known limitations](known-limitations.md) - what it can't do yet; check here before reporting a bug.
- [Setup Guide](Setup%20Guide.md) - from a modded console to your first game, and making Omni360 your dashboard.
- Guides, one for each part of Omni360:
  - [Your library](guides/library.md)
  - [Installing from the Store](guides/store.md)
  - [Covers and artwork](guides/covers.md)
  - [Startup animation, sounds and music](guides/startup-and-sound.md)
  - [While you play](guides/in-game.md)
  - [Profiles](guides/profiles.md)
  - [Files and drives](guides/files-and-drives.md)
  - [Troubleshooting](guides/troubleshooting.md)
- [PC helper](pc-helper.md) - setting up and using Omni360 Helper on Windows, Mac or Linux.
- [Download speed](download-speed.md) - why the 360 downloads slower than a PC, with measurements, and when the PC helper helps.
- [Making a theme](themes.md) - the theme folder and `theme.txt` (format 2), for theme creators.
- [How Omni360 compares](comparison.md) - Omni360 next to X-Store, GodStix, Valkyrie, ConsoleCrate and ReLive.
- [Xbox 360 ports](ports.md) - every port to the console Omni360 knows of, installable or not, with its maker and a link to their page.

## How it's built

- [How it works](how-it-works.md) - the library, the Store, installs, DLC, disc installs and the Original Xbox emulator, with the files behind each. Start here.
- [Project Layout](project-layout.md) - the solution's projects, the folders, and the core source files.
- [Theme Store](theme-store.md) - how themes are submitted, checked, published and installed.
- [`COMPILING.md`](../COMPILING.md) and [`RELEASING.md`](../RELEASING.md) - building, and publishing a signed release.
- [`Languages/README.md`](../Languages/README.md) - translating Omni360.

## Reference and working notes

- [Keeping `featured.json` filled](featured-instructions.md) - instructions for planning the Store's weekly featured games, and how the featured homebrew is listed.
- [`dev/`](dev/README.md) - UI audits, handoff notes and reference lists kept while building Omni360.

Below the level of these documents, the source comments are the documentation: most files open with what they do, and the networking layer is described at the top of `src/downloadFile.h` and `src/XboxTLS.h`. Where any document and the source disagree, the source is right.

The ATG framework under `Common/` is intentionally not documented in depth. It is Microsoft helper/sample code used for console rendering, input, resources, and related XDK support.

## What this fork actually does

`main.cpp` mounts storage aliases, creates the console, brings up the drawn UI, then scans the console's own games folder - reading each title's ID, name and cover art straight out of its STFS package header (`StfsParser.cpp`), entirely offline. The list from last time (`LibraryCache.cpp`) is drawn immediately while that runs.

The app opens on **Home**: the games played most recently (`Recents.cpp`), the focused one's Xbox Live wallpaper filling the screen behind them, and a row of circular icon buttons across the top for the four places to go - **Games + Apps**, **Store**, **Queue** and **Settings**. **B** returns to Home from anywhere; **B** on Home asks whether to leave.

**Games + Apps** is the only page with a sidebar, and that sidebar is its own group's navigation rather than the app's: Games, and Apps, Homebrew or Emulators once each has folders. Every other page runs full width. On a game, **A** plays it and **X** opens its page, where **Find DLC** and **Title updates** authenticate to archive.org with an IAS3 access/secret key pair (`ArchiveOrgDLC.cpp`) and search a collection by fuzzy game-name match. A disc in the drive appears as the first tile on both Home and Games, and installs as Games on Demand (`DiscSource.cpp` reads the drive raw, `GodConvert.cpp` writes the package - no network involved).

- **DLC** comes from the `msx360gcdlc` item as `.rar` archives. Their member lists are read by walking the RAR header chain over small `Range` requests. A stored member is then read straight out of the RAR, and a compressed one is unpacked on the console by `dmc_unrar` as it downloads; archive.org's virtual-path URL, which serves a member already extracted, is only the fallback. Members land in `Content\0000000000000000\{TitleID}\{ContentType}\{ContentID}`. Avatar items are skipped, unless a pack holds nothing else.
- **Title updates** come from the `microsoft_xbox360_title-updates` item as `.zip` archives holding a single member. Its name is read from the zip's central directory and decides the destination: a lowercase `tu...` name installs under `{TitleID}\000B0000\`, an uppercase `TU_...` name into the console's `Cache` folder.

Networking still goes through `downloadFileHTTPS()` / `httpRequestHTTPS()` in `downloadFile.cpp`, which parses the URL, initializes XNet/Winsock, builds an `XboxTLSContext`, injects hardcoded trust anchors, resolves DNS, performs a BearSSL TLS 1.2 handshake, sends an HTTP/1.1 request, and streams the response into either a file or a memory buffer. That layer was inherited from X-Store and has grown since: resuming with `Range` requests, keep-alive sessions and ChaCha20-first cipher suites. The top of `src/downloadFile.h` and `src/XboxTLS.h` describes it.

The project is built around console limitations: no normal OS certificate store, limited memory, FATX/FAT32 file-size limits, and Xbox path aliases such as `game:\`. Most of the custom glue exists to keep large downloads streaming rather than loading whole files into RAM.

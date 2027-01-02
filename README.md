<div align="center">

# Omni360

### A dashboard, store and library for your modded Xbox 360

Browse thousands of Xbox 360 and Original Xbox games on your TV, install them in the background, and start everything you own from one home screen. No PC needed once it's set up.

[![Version](https://img.shields.io/github/v/release/JustGillin/omni360?include_prereleases&label=version&color=107c10)](https://github.com/JustGillin/omni360/releases)
[![Downloads](https://img.shields.io/github/downloads/JustGillin/omni360/total?color=107c10)](https://github.com/JustGillin/omni360/releases)
[![Platform: Xbox 360](https://img.shields.io/badge/platform-Xbox%20360-107c10?logo=xbox&logoColor=white)](#install-it)
[![Built with C++](https://img.shields.io/badge/built%20with-C%2B%2B-00599c?logo=cplusplus&logoColor=white)](COMPILING.md)
[![License: AGPL-3.0](https://img.shields.io/badge/license-AGPL--3.0-blue)](LICENSE)

**[Download](https://github.com/JustGillin/omni360/releases/latest)** &nbsp;·&nbsp; **[Setup Guide](docs/Setup%20Guide.md)** &nbsp;·&nbsp; **[Everything it does](docs/features.md)** &nbsp;·&nbsp; **[All docs](docs/docs.md)**

<br>

<img src="docs/screenshots/home.png" width="860" alt="Home: a row of covers with BattleBlock Theater picked, its logo, genre and achievements over it, and its own art behind">

</div>

## What you get

- **A home screen that's yours.** Your games under their own wallpapers, with widgets, pages, sounds and a Theme Store full of looks from other players.
- **A store on the console.** About 1,500 disc games, 700 Arcade games, 3,400 indie games and 1,100 Original Xbox games from Internet Archive, with DLC and title updates.
- **Downloads that stay out of your way.** They install while you browse and pick up where they left off after a restart.
- **One library** for every drive, with covers, achievements and time played. It can bring over what you set up in Aurora.
- **Help with Original Xbox games.** It sets up the emulator, suggests the version that runs each game best, and shows known issues before you start.
- **Homebrew and [ports](docs/ports.md)**: apps, emulators, and games rebuilt for the 360, such as Ocarina of Time and Half-Life.

There's a lot more, like trainers, system link over the internet and a phone app. See [everything it does](docs/features.md).

## Install it

**You need** a modded Xbox 360 (RGH, JTAG, BadUpdate, ABadAvatar or PeerPressure) on the internet, a free [Internet Archive account](https://archive.org/account/signup) for downloads, and 10-15GB free to install a typical game.

1. Download `Omni360.xex` from the [latest release](https://github.com/JustGillin/omni360/releases/latest).
2. Copy it into a folder of its own on the console, and launch it.
3. Follow first setup. It finds your games and helps you sign in to Internet Archive with your phone.

Stuck? The [Setup Guide](docs/Setup%20Guide.md) goes step by step.

**Want it as your dashboard?** Choose **As my dashboard** in first setup, or turn on **Settings → System → Start Omni360 when the console turns on**. It needs DashLaunch. Keep Aurora or another file manager installed too, [on a button you can hold at startup](docs/Setup%20Guide.md#7-make-it-your-dashboard-optional), in case you ever need a way back in.

## Screenshots

<table>
  <tr>
    <td width="50%"><img src="docs/screenshots/store.png" alt="The Store: this week's featured fighting games and the Homebrew, Arcade, Indie games and Original Xbox buttons"><br><sub><b>Store</b>: featured games change every week.</sub></td>
    <td width="50%"><img src="docs/screenshots/360-game-details.png" alt="Halo 3's page: description, ratings, screenshots and more like this"><br><sub><b>A game's page</b>: install it, play it, or get its DLC and updates.</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/screenshots/library.png" alt="Games: installed games as a grid of covers, with All games, Xbox 360, Original Xbox, Arcade and Indie games filters along the top"><br><sub><b>Games</b>: everything on your drives in one grid.</sub></td>
    <td width="50%"><img src="docs/screenshots/queue.png" alt="The Queue: Castlevania: Mirror of Fate HD downloading through the PC helper, CastleStorm waiting, and the games installed recently above"><br><sub><b>Queue</b>: downloads and installs, while you do something else.</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/screenshots/settings.png" alt="Settings on its Storage page: a hard drive and a USB drive, a bar of what fills the hard drive, and its games by size with when each was last played"><br><sub><b>Settings</b>: see what's filling each drive.</sub></td>
    <td width="50%"><img src="docs/screenshots/setup-use.png" alt="First setup: How will you use Omni360? As my dashboard, or as an app"><br><sub><b>First setup</b>: one question, and the rest is set to match.</sub></td>
  </tr>
</table>

## Faster downloads with a PC (optional)

If your downloads are slow, **Omni360 Helper** can often speed them up. Your computer downloads the game and hands it to the console over your network, up to about 10 MB/s. It can also keep downloading while the console is off, and send over games you already have.

Get it for Windows, Mac or Linux from the [latest release](https://github.com/JustGillin/omni360/releases/latest), then follow the [PC helper guide](docs/pc-helper.md).

## Good to know

- **Speed depends on your connection.** Use a network cable if you can. [Download speed](docs/download-speed.md) explains why.
- **Some features need DashLaunch**, such as starting with the console, time played and the Guide extras.
- **Missing artwork or descriptions?** They come from Xbox Live's servers, which DashLaunch's `livestrong` setting blocks.

[Known limitations](docs/known-limitations.md) has the full list. Check there and in [Troubleshooting](docs/Setup%20Guide.md#troubleshooting) before reporting a bug.

## Help out

Omni360 is free and always will be, with no ads and no tracking. Starring the repo, [reporting a bug](https://github.com/JustGillin/omni360/issues) or [translating it](Languages/README.md) all help. You can also sponsor it if you'd like to, but every feature stays free either way.

<a href="https://github.com/sponsors/JustGillin"><img src="https://img.shields.io/badge/Sponsor-Omni360-ea4aaa?style=for-the-badge&logo=githubsponsors&logoColor=white" alt="Sponsor Omni360 on GitHub"></a>

To build it yourself, you need the Xbox 360 XDK and Visual Studio 2010. See [`COMPILING.md`](COMPILING.md).

Looking around? [How Omni360 compares](docs/comparison.md) covers X-Store, GodStix, Valkyrie, ConsoleCrate and ReLive.

## License

[AGPL-3.0](LICENSE). If you share a modified version, it has to stay under AGPL-3.0, keep the copyright notices, and come with its source.

### Credits

Omni360 was forked from [X-Store](https://github.com/951261/X-Store) by 951261 (AGPL-3.0) on 2026-09-25 and has been modified since; this paragraph is the notice AGPL-3.0 section 5(a) asks for. X-Store is its own app, and well worth trying too. The code that came from it is:

- **By 951261:** the HTTPS client (`downloadFile.cpp`), DNS (`dns.cpp`), URL helpers (`parsing.cpp`) and the on-screen keyboard (`Keyboard.cpp`).
- **Brought in by X-Store from other projects:** the TLS wrapper (`XboxTLS.cpp/.h`) from [XboxTLS](https://github.com/JakobRangel/XboxTLS) by JakobRangel, and drive mounting (`driveMount.c`) and the log console (`OutputConsole.cpp`) from [Simple 360 NAND Flasher](https://github.com/Swizzy/XDK_Projects) by Swizzy.

Everything else was written for Omni360. The `PROGRAMMER : 951261` headers in those files are copyright notices: leave them, and this section, in place.

**Game data:** [Redump](http://redump.org), [xboxunity.net](https://xboxunity.net), [LaunchBox Games Database](https://gamesdb.launchbox-app.com), [MobCat's original Xbox game list](https://github.com/MobCat/MobCats-original-xbox-game-list), [ConsoleMods](https://consolemods.org/wiki/Xbox_360:Original_Xbox_Games_Compatibility_List) and Xbox Live.

**Bundled, under their own licenses:** [BearSSL](https://bearssl.org) and [cJSON](https://github.com/DaveGamble/cJSON) (MIT), [zlib](https://zlib.net) (zlib), [dmc_unrar](https://github.com/DrMcCoy/dmc_unrar) (GPL-2.0-or-later), [FatFs](https://elm-chan.org/fsw/ff/) (BSD-style), [stb](https://github.com/nothings/stb) and LZMA (public domain), minimp3 (CC0), the [fonts](Media/Fonts) (OFL) and the Phosphor icons (MIT).

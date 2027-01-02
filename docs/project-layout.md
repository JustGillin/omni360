# Project Layout

The repository is a Visual Studio 2010 Xbox 360 solution, `Omni360.sln`. The main project is `XboxTLS2.vcxproj`, which builds `Omni360.xex`.

The project file keeps its original name even though the app no longer does — it is named after the TLS wrapper it was originally built around. Renaming it would mean reworking the solution's project GUID references for no functional gain, so it was left alone.

## Solution Projects

The solution has three projects:

`XboxTLS2.vcxproj` is the main executable. It holds the app entry point, the archive.org client, the drawn UI, STFS parsing, HTTPS download logic, the XboxTLS wrapper, the DNS helper, logging, and the embedded BearSSL, zlib, LZMA and dmc_unrar sources.

`GuidePlugin/Omni360Guide.vcxproj` builds `Omni360Guide.xex`, a small system module for an "Omni360 Home" button in the Xbox Guide (the `guide-home:` setting) and, when `guide-temps:` is on (the default), the console's CPU, GPU, memory and case temperatures, the running game's Title ID and its title update version on the Guide's Home tab. It also counts the time played in each game (`play-time:`, on by default), so Omni360 loads it at start for that even with the Guide setting off. All three are turned on and off in Settings → In game. The same plugin runs the in-game trainer menu (`TrainerMenu.cpp`, the `trainer-menu:` shortcut), opening a native message box while a game with its trainer runs. It also brings the console's Avatar Editor back to Omni360 when Omni360 opened it, so Omni360 loads it for that even with the Guide setting off. It is built first: the main project embeds it in `Omni360.xex` as a section (`AdditionalSections` in `XboxTLS2.vcxproj`), and `LoadGuidePlugin` in `Launch.cpp` loads it from there.

`Common/AtgFramework2010.vcxproj` builds the ATG framework — Microsoft helper/sample code. The app uses it for the on-screen console, D3D device setup and font rendering. Its internals are out of scope here.

X-Store's other five projects (`user interface`, `7zip`, `xiso extract`, `updater`, `miniz`) were deleted along with the features that needed them. They are gone from disk and from the solution; if a document still references them, that document is stale.

## App-Owned Source Areas

All of the app's own source - and the headers generated into it by `tools/` - is in `src/`; the files below are the core of it. [How it works](how-it-works.md) names the files behind each feature (installs, DLC, disc installs, the Original Xbox emulator).

The repository's top level has the solution, the project files and `xex.xml`, and these folders:

| Folder | What's in it |
|---|---|
| `src/` | the app's own source |
| `GuidePlugin/` | the Guide plugin, above |
| `InputBridgePlugin/` | a separate DashLaunch plugin that injects virtual controllers, driven from a PC by `tools/omni360_input_bridge.py`. Not in the solution; its README says how to build and use it. Its `xkelib/` folder is also what the Guide plugin builds against |
| `helper/` | Omni360 Helper, the PC/Mac/Linux download helper, in Go. See [PC helper](pc-helper.md) and `RELEASING.md` |
| `Languages/` | the translations, compiled into `src/LanguagePacks.h` by `tools/make_languages.py`. See `Languages/README.md` |
| `tools/` | the scripts that generate headers in `src/`, plus build, signing and release helpers |
| `tests/` | host-only tests built with any C++ compiler on a PC, not the XDK: `profile_look_test.cpp` checks the per-profile look lines (`src/ProfileLook.h`) |
| `Media/` | fonts and art compiled into the XEX |
| `art/homebrew/` | homebrew covers and wallpapers the console fetches from GitHub, not compiled in: a folder an app, made and checked by `tools/homebrew_art.py` |
| `Common/` | Microsoft's ATG framework |
| `SSL/`, `zlib/`, `lzma/`, `dmc_unrar/`, `fatfs/`, `minimp3/`, `stb/` | vendored BearSSL, zlib, 7-Zip's LZMA decoder, dmc_unrar, FatFs, minimp3 and stb_truetype |
| `docs/` | these documents |

`main.cpp` drives the whole user-facing flow: mounting drive aliases, console setup, the game-list session loop, settings parsing, and the DLC / title-update download paths.

`ArchiveOrgDLC.cpp` / `.h` is the archive.org client — IAS3 authentication, metadata lookup, fuzzy game-name matching (`ScoreDlcMatch`), RAR header-chain and ZIP central-directory walking, avatar-item filtering, already-installed detection, and the destination rules for both DLC and title updates.

`GameListUI.cpp` / `.h` is the drawn UI: one `Render*Frame` call per page, plus the choice picker, the progress bar and the status/message screens. It renders with D3D quads and a gradient pixel shader rather than text on a blank framebuffer, and it only draws — `main.cpp` owns what every button does.

Two pieces of chrome live here and are worth knowing apart. The **sidebar** is the Games/Apps/Homebrew/Emulators/Ports group's own navigation, not the app's: `ShellSidebar::shown` says whether a page draws it, and `SetShellSidebar` moves `g_M.contentX` to match, so the pages without one reclaim its width. **Home** (`RenderHomeFrame`) draws no sidebar at all — a nav row of circular icon buttons across the top instead, over the focused game's wallpaper at full screen.

`Recents.cpp` / `.h` keeps the games played most recently in `game:\Recents.txt`, most recent first, for Home. It is written just before a game is handed to the loader, because starting one ends Omni360 and nothing reports back when the game finishes.

`StfsParser.cpp` / `.h` reads STFS package headers — title ID, display name, media ID, disc numbers and the embedded thumbnail used as cover art. Field offsets come from the Free60 wiki's STFS page (Metadata Version 1).

`MultiDisc.cpp` / `.h` works out which library entries are discs of one game, from their headers or, where those don't say, their names. It has no Xbox headers, so `tools/test_multidisc/run_test.sh` runs it on a PC.

`SharedTitle.cpp` / `.h` works out which game a name is where two Store games share a title ID. It has no Xbox headers either: `tools/test_shared_title/run_test.py` checks it on a PC against every shared title ID in the Store.

`GamesPlayed.cpp` / `.h` reads the games the signed-in profile has played, for its page.

`MusicPlayer.cpp` / `.h` plays background music: MP3s from `game:\Music`, decoded on a thread of its own and played on `UiSound`'s XAudio2.

`Keyboard.cpp` / `.h` wraps the XDK on-screen keyboard, used for typed text such as signing in to Internet Archive with the controller.

`downloadFile.cpp` / `.h` implements HTTPS downloads and HTTP response handling on top of XboxTLS. It streams to a file or fills a caller-provided memory buffer, and reports byte-level progress through a callback. Note that file-mode requests do **not** follow redirects — the caller re-resolves a 302 through buffer mode.

`ConsoleStatus.cpp` / `.h` posts the console's live phase, queue and speed to the helper (`POST /pc/console/status`) so the helper page can show Console Status. The helper side is `helper/consolestatus.go`. This feature idea came from IDIR54.

`XboxTLS.cpp` / `.h` wraps BearSSL into a small Xbox-friendly TLS 1.2 client API: context allocation, trust anchor insertion, socket setup, encrypted reads/writes, cleanup.

`dns.cpp` wraps `XNetDnsLookup()` with guarded failure handling and a small static fallback cache.

`parsing.cpp` / `.h` holds low-level helpers for URLs, HTTP headers, transfer-encoding detection and chunk sizes, plus `LogEscapePercent()` — the logging path formats twice, so a `%` in a URL has to be doubled or the string is mangled.

`Behind.cpp` / `.h` is the one thread for small jobs a page mustn't wait for, mostly questions for a drive: `RunBehind()` hands it one, and `FinishWriting()` waits for whatever is still to be written before a game starts or Omni360 closes.

`SystemLink.cpp` / `.h` loads Silta360's plugin with Omni360, for System Link games over the internet, and asks it how it's doing for **Settings → In game**.

`OutputConsole.cpp` / `.h` and `Debug.cpp` / `.h` log to the ATG console, the debug channel and `game:\DebugInfo.txt`. `dprintf()` writes to all three until the interface is up, then only to the file; `log_printf()` and `debug_tls()` skip the on-screen console, for quieter internal logging. `SetConsoleQuiet()` stops the console repainting over the drawn UI without silencing the log.

`driveMount.c` / `.h` (named `Corona4G.c` / `.h` in X-Store) comes from a Simple 360 NAND Flasher-style helper set. The app uses its `mount()` wrapper to create the `game:`, `Usb0:`, `Usb1:` and `Hdd:` aliases — nothing else in the project declares `mount()`, so it is load-bearing despite looking like vendor debris. The NAND read/write helpers in the same file are inherited and unused.

`TrustAnchors.h` holds the compiled-in TLS root certificates, added during handshake setup in `downloadFile.cpp`. The console has no OS certificate store, so every root is embedded. The header is generated by `tools/make_trust_anchors.py` from the certificate files in `tools/trust-anchors/`; that script documents where each came from and how it was checked.

`GodConvert.cpp` / `.h` turns a disc image into a Games on Demand package: it reads the XDVDFS file table and `default.xex`'s execution ID, then writes the hashed `Data` files and the LIVE header, header last. `GodConvert` does that from a whole image; `GodStreamWriter` makes the same package from one that's still arriving. It reads through a small `GodSource` interface and has no Xbox dependencies, so it is tested on a PC against real ISOs: `tools/test_god/build_and_run.bat` makes packages both ways, compares them, and reads them back as a disc. `DiscSource.cpp` / `.h` is the console's `GodSource`: the drive, opened raw through the kernel and read in whole sectors. `ImageSource.cpp` / `.h` is another, for an ISO file on any drive, exFAT ones included. `ReadAhead.cpp` / `.h` wraps it with a background thread that keeps the drive reading while the converter hashes and writes, instead of the two taking turns; it is portable too, and tested on a PC against a deliberately slowed source.

`DiscAddOns.cpp` / `.h` lists the add-ons a game's own disc carries, read out of the installed package through `GodConvert`'s `GodPackageSource`; `FileJobs.cpp` copies one out.

`TransferMeter.h` evens out the speed and time left shown on the Queue. Every worker feeds it its own byte counts; it has no Xbox dependencies either.

`LocalTransfer.cpp` / `.h` copies a game the PC helper prepared on its local page onto the console: it polls `/pc/local/queue`, downloads the files, and routes them by content type. The helper's own XISO-to-GOD conversion is `helper/godconvert.go`, matching `GodConvert.cpp` so the helper stays a single Go binary.

`TitleNames.h` maps Xbox 360 title IDs to names, to prefill the name when a disc is installed. It is generated by `tools/make_title_names.py` from iso2god-rs's list (MIT, notice in the header). `TitleOverrides.cpp` / `.h` reads an optional `game:\TitleNames.csv` (`TitleID,Name` lines) that takes precedence over the compiled lists in Files and the folder pickers.

`ButtonAtlas.h` is art compiled into the XEX as PNG bytes, by `tools/make_button_atlas.py`: the footer's controller buttons. It's rendered at 8x in PIL and filtered down, because antialiasing strokes on the console would mean render targets and EDRAM resolves. Re-run the script and commit the regenerated header with its `Media/*.png` beside it.

`BoxArtBanner.h` is too, by `tools/make_box_banner.py`: the strip down the left of each box art tile, one for each kind of game. They're kept in `Media/Banners/` drawn sideways (512×94), as the strip across the top of a real case, and the script turns them upright (94×512) as it compiles them; only the ones listed in the script are compiled in. The bold banners (a word in white on a colour) aren't pictures: `src/BoldBanner.cpp` draws them on the console in the language Omni360 is in, with stb_truetype and the built-in fonts (Selawik Semibold first, which matches the Segoe UI Semibold the originals use).

`BuiltInAvatars.h` is the same kind of header, by `tools/make_avatars.py`: the eleven stock profile pictures behind **Y → Choose a picture** (256×256 PNGs, also kept as `Media/Avatars/*.png`). By aRczi137.

Every icon in the UI - the nav row's, the sidebar's, list rows', Home's tiles - is a font: Phosphor (`Media/Fonts/Phosphor.ttf`, and `Phosphor-Light`, `-Bold` and `-Fill.ttf` for the Icons setting; MIT; its notice is appended to `Media/Fonts/OFL.txt`, which travels in the XEX). It's compiled in with the other fonts by `tools/make_font_data.py` and drawn by `UiText`. `GameListUI.cpp`'s `kNavIconGlyph` says which icon each of the UI's own stands for; `src/PhosphorIcons.h` lists all of them, with their groups and search words, for the tile icon picker. It is made by `tools/make_phosphor_icons.py` from `tools/data/phosphor/icons.tsv`; the script's notes say how to move to a newer Phosphor.

`ArabicText.cpp` / `.h` joins Arabic letters and puts a line in visual order for `UiText` and the bold banners, since the console's text drawing does neither. Its font, `Media/Fonts/NotoSansArabic-Omni360-*.ttf`, is made by `tools/make_arabic_font.py`, which also writes `ArabicExtraLetters.h` (where the font keeps the joined forms of Sorani's and Persian's letters), and compiled in by `tools/make_font_data.py`, as `NotoSansSC-Subset-*.ttf` is by `tools/make_cjk_font.py`.

The logo comes from `Media/Omni360-logo.svg`. `tools/make_wordmark.py` reads it into `Wordmark.h`: the mark's geometry (the ring, the arc in its gap and the dot, which the startup screen draws itself so it can build them up), "MNI" and "360" baked to images, and the mark as shaded ASCII for the terminal startup screen. `TerminalFont.h` is that screen's font, Space Mono (`Media/Fonts/SpaceMono-*.ttf`, OFL) baked to one image by `tools/make_terminal_font.py`. Re-run the scripts and commit the regenerated headers after changing the SVG or the font.

`Media/Sounds/` holds the interface sounds: `felt.bin`, `glass.bin` and `deep.bin`, one pack for each full set, built into the XEX as sections. `tools/make_ui_sounds.py` makes them from nothing but code and encodes them with the XDK's `xma2encode`; with `--wavs <folder>` it writes ordinary WAV files instead, to listen to.

`Media/Music/` holds Omni360's own background music, built into the XEX, and `Media/Music/Downloads/` the tracks the app downloads from GitHub when they're picked (don't move them: their address is in every Omni360 since); `tools/make_music_loop.py` makes a track for it from a WAV (see `Media/Music/README.md`).

`ThemePreview.h` is the picture the Themes page shows for Omni360's own theme, a JPG the app writes beside that theme's `theme.txt`. `tools/make_theme_preview.py` makes it from a screenshot of Home with the theme in use; take a new one when a new install's look changes.

`tools/make_startup_video.ps1` is for people, not the build: it converts a video into the WMV9 file the startup video plays, with Windows' own encoders.

`settings.h` holds the version string and `MAX_TEXT_LENGTH`.

## Embedded Libraries And Vendor Code

`SSL/` is BearSSL source, compiled directly into the main binary. These docs cover how `XboxTLS.cpp` uses BearSSL, not BearSSL internals.

`Common/` is ATG/XDK sample framework code, treated as a black box.

`zlib/` inflates zip members, `lzma/` is 7-Zip's own decoder for `.7z` archives (`SevenZip.cpp`), and `dmc_unrar/` unpacks RAR (`RarUnpack.cpp`), with faster decoders of Omni360's own added to it (`rar30_fast.h`, `rar50_fast.h`). Its `README.md` says where, and `tools/test_rar/run_test.py` checks it on a PC, with the unpacking of folder games' RARs.

`minimp3/` is lieff's minimp3 (CC0), unmodified, which decodes background music's MP3s; it's compiled only through `src/MusicPlayer.cpp`. Its `README.md` says which commit.

`stb/` is Sean Barrett's stb_truetype (public domain or MIT), unmodified, which draws the bold box art banners' words; it's compiled only through `src/BoldBanner.cpp`. Its `README.md` says which commit.

`fatfs/` is ChaN's FatFs, which reads the exFAT USB drives the console won't mount (`UsbVolumes.cpp` / `.h`). Its `README.md` lists the edits made to it. NTFS drives are read by the project's own `NtfsReader.cpp` / `.h`, which has no Xbox dependencies and is tested on Linux or in WSL by `tools/test_ntfs/run_test.sh`. Multi-disc name parsing, grouping, preferred-disc marks and the library cache are tested on a PC by `tools/test_multidisc/run_test.sh`.

`src/cJSON.c` / `.h` is MIT-licensed third-party JSON parsing, used for archive.org's item metadata and GitHub's release list, among others.

## Build Artifacts

Generated output under `Release/`, `Debug/`, `Profile/`, `ipch/` and `Common/Release_LTCG/` is not part of the source architecture and should not be read as documentation.

## Runtime Files And Paths

`game:\ArchiveOrgKeys.txt` holds the archive.org IAS3 access key (line 1) and secret key (line 2), in plain text.

`game:\settings.txt` optionally sets `games-path:` (the first is where games install, the rest more folders of games), `og-install:` (where Original Xbox games install, when not with the rest), `xbla-path:` (where arcade games, DLC and updates install), `apps-path:`, `homebrew-path:`, `emulators-path:` and `ports-path:` (the four shelves' folders), `apps-install:`, `homebrew-install:`, `emulators-install:` and `ports-install:` (where the Store's Homebrew and Ports pages install each), `library-autoscan:`, `group-multidisc:` (Group multi-disc games, on unless `off`), and `games-ask:` and `addons-follow-game:` (Ask each time and Keep with game, issue #50). Every drive's Content folder and every install folder are looked in whether or not they're listed - see BuildLibraryFolders and ReadShelfFolders in main.cpp. The `app:` key is gone: it listed extra places to exit to in a menu that B on the sidebar used to open, and B now goes to Home instead, where it asks whether to leave.

`game:\DebugInfo.txt` is the main log file.

`game:\PcTransfer-<id>.txt` lists the files a game sent from the PC has put on the drive so far. There's one only while a game is being copied, paused or waiting for the PC to come back.

`game:\Library.cache` is the game list as last scanned, each disc as its own entry, drawn at startup while the drive is read behind it; `game:\Apps.cache` is the same for the Apps, Homebrew, Emulators and Ports pages; `game:\Recents.txt` is what Home's row shows. All three can be deleted safely, and so can `game:\Shaders.cache`, the compiled shaders kept from the first start. `game:\GameMarks.txt` keeps favourites, hidden games, new names, collections and each multi-disc game's default disc.

DLC and title updates end up in `Content\0000000000000000\{TitleID}\{ContentType}\` (DLC and lowercase `tu...` updates) or `{device}\Cache\` (uppercase `TU_...` updates). A game download is kept in a staging folder of 32 MB pieces, with a note saying what it is, so it can carry on after a restart; the pieces are removed once the game is installed, and a staging folder with no readable note is swept at startup. A DLC pack that has to be unpacked from its start is kept as 1 GB pieces in `Omni360-partial\packed` on the drive it installs to, until it's installed or stopped for good. `game:\QueuedDownloads.txt` holds the Queue's unfinished jobs from one run to the next.

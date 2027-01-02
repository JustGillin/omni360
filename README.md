<div align="center">

# Omni360

### A dashboard, store and library for your modded Xbox 360

A home screen you can make your own, a store of thousands of Xbox 360 and Original Xbox games, DLC and title updates that install in the background, and everything on your hard drive in one library. No PC needed once it's set up.

<br>

[![Version](https://img.shields.io/github/v/release/JustGillin/omni360?include_prereleases&label=version&color=107c10)](https://github.com/JustGillin/omni360/releases)
[![Downloads](https://img.shields.io/github/downloads/JustGillin/omni360/total?color=107c10)](https://github.com/JustGillin/omni360/releases)
[![Platform: Xbox 360](https://img.shields.io/badge/platform-Xbox%20360-107c10?logo=xbox&logoColor=white)](#quick-start)
[![Built with C++](https://img.shields.io/badge/built%20with-C%2B%2B-00599c?logo=cplusplus&logoColor=white)](COMPILING.md)
[![License: AGPL-3.0](https://img.shields.io/badge/license-AGPL--3.0-blue)](LICENSE)

**[Quick start](#quick-start)** &nbsp;·&nbsp; **[What it does](#what-it-does)** &nbsp;·&nbsp; **[Screenshots](#screenshots)** &nbsp;·&nbsp; **[Docs](docs/docs.md)**

</div>

<br>

## Quick start

**You need:**

- A soft-modded (BadUpdate, ABadAvatar, PeerPressure) or hard-modded (RGH, JTAG) Xbox 360, connected to the internet. Ethernet is recommended.
- A free Internet Archive account. Every collection Omni360 downloads from is marked private, so Internet Archive refuses downloads without signing in. Browsing works without one.
- Free space for installing games: the download and the installed game both, while it installs — around 7GB plus 3-8GB for a typical game. The download is removed once it's installed. A **Smaller download** only needs the installed game's.

**Then:**

1. Download `Omni360.xex` from the [latest release](https://github.com/JustGillin/omni360/releases).
2. Copy `Omni360.xex` into a folder of its own on the console, and launch it.
3. Follow first setup. It asks whether Omni360 is your dashboard or an app, checks your network, offers to bring over Aurora's covers, wallpapers, favourites, recent games, folders and title updates if Aurora is there, finds your games on every drive, then asks you to sign in to Internet Archive: scan the QR code with your phone and sign in there, or type your email and password with the controller. You can also skip signing in and do it later, from the Store or Settings. Last, if Original Xbox or indie games are missing something they need to start, it offers to fix it.

   <img src="docs/screenshots/ia-sign-in.png" width="640" alt="Signing in to Internet Archive: a QR code to scan with your phone, or Sign in with the controller">

If you'd rather use keys, get them at [archive.org/account/s3.php](https://archive.org/account/s3.php) and put them in a plain text file, `ArchiveOrgKeys.txt`, beside `Omni360.xex`: access key on line 1, secret key on line 2.

The [Setup Guide](docs/Setup%20Guide.md) covers the whole thing step by step, including where games and downloads go.

### Use it as your dashboard

Omni360 can be the first thing you see when the console starts: Home, your games, themes, the Store, and restart or turn off from the Exit menu. Choose **As my dashboard** in first setup, or turn on **Settings → System → Start Omni360 when the console turns on**, and, with DashLaunch running, Omni360 sets `Default` in `launch.ini` for you, keeping the file as it was beside it as `launch.ini.omni360.bak`. Or set it yourself, to where you put it:

```ini
[Paths]
Default = Hdd:\Apps\Omni360\Omni360.xex
```

Keep Aurora or another file manager on the console as well, and give it a button (`BUT_X = Hdd:\Apps\Aurora\Aurora.xex`) so holding that button at startup opens it instead. When Omni360 is the default, its Exit menu offers the Xbox Dashboard instead of Exit. And if B opening that menu is one press too many, **Settings → Home → B on Home opens** can turn B off on Home, or swap B and Back so the Exit menu is the small button's job. On a soft-modded console, DashLaunch only loads once the exploit has run, so start the exploit as usual first. More in the [Setup Guide](docs/Setup%20Guide.md#7-make-it-your-dashboard-optional).

<br>

## What it does

Omni360 is a dashboard, a store and a library in one app on the console. Launch it like any other app, or [make it your dashboard](#use-it-as-your-dashboard).

### General

- **Sets itself up.** The first start asks one question - dashboard or app - and sets the rest to match. It checks every service it uses and says what a download will take, finds your games, apps and homebrew on every drive, and fetches their covers while you read. It checks that Original Xbox and indie games have what they need to start, and fixes it on A.
- **A home screen of its own.** It opens on your games, each under its own wallpaper, with covers and artwork found for you - as an endless carousel of everything you have, the ones you played last at the front, NXE-style if you like. On a new install two more pages sit under it, their tops showing at the foot of the screen: **down** goes to what you added lately, your favourites, a game picked at random, your profile and the drive's room, then to what's in the Store and the themes, wallpapers and Edit Home for changing all of it.
- **Make it yours.** Edit Home lets you move everything around Home and change how it all looks: the carousel's shape and what it shows (a kind of game, your favourites, or a collection you made with Y → Add to collection), tiles for your favourite games, the Store's featured games, the disc in the drive or shortcuts to your apps (with any of 1,500 icons, or a picture of your own), widgets like a clock, your downloads or your profile with your avatar moving in it (up to four of each, on any page), more pages beside and below the first (click the right stick to zoom out and see them all), each with its own carousels if you like, any colour you like, and your own wallpapers, fonts, sounds and button art. Across the whole app you can set the sidebar's, panels', buttons' and secondary text's colours, show focus as a ring, a glow or both, and give titles and headings a font of their own. Three sets of sounds, Felt, Glass and Deep, answer everything you do, from moving along a row to a download finishing. Starting up shows the Omni360 logo forming, or, if you'd rather, a terminal listing each step as it happens.
- **Your own covers, backgrounds and logos.** Press Y on a game and choose Change cover: pick from every cover found on Xbox Live, Xbox Unity, LaunchBox and MobCat (and SteamGridDB's community covers, backgrounds and logos too, with a free SteamGridDB key added in **Settings → Library**), press X to search for one on your phone, crop it there and send it, press Y to browse the console's drives for a picture, or press Back to search SteamGridDB by another name. Y → Change banner gives a game a different banner down the side of its cover, and **Settings → Customization → Box art banners** sets each kind's, from twenty-four: Kinect, Platinum Hits, Classics, the Original Xbox's and bold ones in a solid colour among them. The bold ones are written in your language, with their words on the left, in the centre or on the right. A picture that isn't a cover's shape can be moved with the right stick, or shown whole with R3, so a title at its top or bottom isn't cut off. Games that share a title ID, like GTA IV and Episodes from Liberty City, each get their own, in the Store too, and so does each game without a title ID. Change background and Change logo work the same way, with Xbox Live's background, LaunchBox's fanart, screenshots and logos, and wallpapers found on Wallhaven to pick from, and change the game's art on Home, its page and the Wide and Card tiles. Apps and homebrew have all three as well.
- **Themes, and a Theme Store.** Save your look as a theme, or share your own from the console with a QR code. **Store → Themes** has the community's themes, made by other Omni360 players: Featured, rows by category, search, and filters for what a theme comes with. Each profile keeps its own look: its theme, colours, Home layout and wallpaper switch with whoever signs in. Thanks kidseib!
- **Background music**, if you want it: three calm tracks of Omni360's own, seven more to download from the list, and any MP3s you add, playing while you browse, all of them shuffled or one on a loop. It's off until you turn it on in **Settings → Customization → Background music**, and it goes quiet when a game starts or you play your own music from the Guide.
- **A page for your profile.** Press **A** on your picture on Home: your gamerscore, achievements and time played, and every game you've played, the last one first, with how far you got in each. **X** sorts them, and **A** opens a game's page.
- **Achievements** on every game's page: what you've unlocked and your gamerscore for it, and a look at a game's achievements before you've played it.
- **Time played** in each game, on its page and in Home's Game name widget, counted in the background while you play. It needs DashLaunch; turn it off in **Settings → In game → Count time played**.
- **Who's playing today?** at start, if you want it: your profiles in a row with their gamer pictures, as an Xbox Series asks, or one profile signed in automatically. **Settings → System → Sign in at start**. Later, **A** on your picture on Home and then **Y** has **Switch profile**, which picks from that same row (signed out, **A** on Home's profile offers **Sign in**). Adding a profile or signing in to Xbox Live still opens the console's own screen. **Y** on a profile gives it a picture of its own, one of Omni360's or your own JPG or PNG, shown there and on Home. Thanks aRczi137!
- **In the Xbox Guide**: Omni360 Home in place of Xbox Home, and the console's temperatures, the running game's Title ID and its title update number on its Home tab, when there's room: a profile signed in to Xbox Live fills the tab with rows of its own. Both need DashLaunch, and are in **Settings → In game**.
- **System Link online**: System Link games with friends over the internet, through [Silta360](https://github.com/Digiex/Silta360), jessenic's free app. Get it and turn it on in **Settings → In game**, and it starts with Omni360 from then on. Your friends need it too, and it needs DashLaunch.
- **On your phone**, with [OmniDash](https://github.com/aRczi137/omnidash), aRczi137's Android app: what the console is doing, its games, files and screen, and Store games to download, through the [PC helper](docs/pc-helper.md#companion-android-app-omnidash). It's off until you connect a phone. Turn on **Settings → In game → Live status for OmniDash** to see temperatures and time played there too, and to restart or switch off the console from the phone. That part needs DashLaunch.
- **Your whole library in one place**, read straight off the hard drive and sorted into Games, Apps, Homebrew, Emulators and Ports - point it at as many folders as you like. A game that came on several discs is one tile: **A** asks which disc to start, and **X** there makes one the default, so **A** starts it straight away from then on. **Settings → Library → Group multi-disc games** lists each disc on its own instead. Hide the games you don't want to see with **Y → Hide**: they stay installed, under **Hidden** in Games. **Y → Show or hide** does the same for apps, homebrew, emulators and ports, or hides them from Home alone; they can be favourites and go in collections too. **Y → Move to default** moves a game into its folder from **Where new things go**, from any drive. Sort Games by name, last played, date added, release date or size with **View → Sort**; pick the same sort again to reverse it. **View** can also take the banners off the covers, and the name off the tile you're on. **View → More games in the sidebar** lists Xbox 360, Original Xbox, Arcade and indie games under Games in the sidebar, each with its own count.
- **Bring your Aurora library over**: its covers, wallpapers, favourites, recent games, folders and the title updates turned on in it, from first setup's Import step or later with **Settings → Library → Aurora library → Import**. Aurora itself isn't changed.
- **Homebrew in the Store**: the ConsoleMods repo's apps, games and emulators, and featured apps from their creators - [AnyLink 360](https://github.com/Tupapa2712/AnyLink360) for modern controllers, headsets and network adapters, [Tube360](https://github.com/revive360/tube360) and [Replay 360 Ultra](https://github.com/samueljoseramosgomez/tube360-ultra) for YouTube, [Blue360](https://github.com/sebastian09781/Blue360) for Bluetooth, [XenonNow](https://github.com/PrincessGhostface/XenonNow) for GeForce NOW, [Stremio360](https://github.com/Mxchievous/Stremio360) for Stremio and [Silta360](https://github.com/Digiex/Silta360) for System Link games over the internet - always at their latest version. If you like them, give them a star on GitHub.
- **Ports in the Store**: games rebuilt to run on the Xbox 360 itself - The Legend of Zelda: Ocarina of Time, Majora's Mask, Twilight Princess and The Minish Cap, Super Smash Bros., GoldenEye 007, Crash Team Racing, Super Mario All-Stars, Tetris Attack, Star Fox 64, Super Mario Sunshine, Tomb Raider, Half-Life, Hexen II, Grand Theft Auto III, Vice City, Sega Rally Championship, Resident Evil 4, Killer Instinct, Virtua Fighter, Virtua Racing, Scud Race, Daytona USA 2, Ridge Racer Collection, Ace Driver Collection, Armed Police Batrider, Sonic 3 A.I.R., Dirt Dash, Driver 2, Vice City Stories, Super Smash Bros. Melee, Among Us, Plants vs. Zombies 2, Red Ball and Flappy Bird to start. Most ports need the original game's ROM or disc image beside them, so Omni360 brings that too: the port's latest release from its maker's GitHub or Internet Archive page, then the game from Internet Archive, checked to be the version the port wants and named the way it looks for it. They land on the **Ports** page, ready to start. Ports that are made on a PC from your own copy of the game (God of War Collection, Cuphead, Balatro, Deus Ex, Capcom vs. SNK 2, Re-Volt, Quake III Arena and Five Nights at Freddy's among them) wear a **PC REQUIRED** pill: **A** shows what to do on the PC, and where the folder goes once it's made, and for some of them **Install** brings the console's part first. Ports with no release yet (F-Zero X, A Link to the Past, Super Metroid, Mario Kart: Double Dash!!, God of War: Ghost of Sparta, Celeste and Pokémon Stadium among them) are listed too, marked **NO RELEASE**, with a link to their maker's page (their GitHub, itch.io or Reddit post), so the Store shows every port there is. Many of those have a copy Tokyo Games built and shares, marked **UNOFFICIAL** instead: **Get it from Tokyo Games** shows an address for a PC and a QR code for a phone: you get through their download pages there (they are full of ads, so a browser with an ad blocker helps), download the file, and send it to the Xbox from the same page, which installs it. The page says plainly it isn't an official release; Omni360 doesn't host it or check it. [Xbox 360 ports](docs/ports.md) is the whole list as a page, with each port's maker. The ports are their makers' work: [3Shipsty](https://github.com/becaring/3Shipsty), [Majora's Mask 360](https://github.com/wasdconnor/MajorasMask360), [Dusklight](https://github.com/xenosworks/dusklight-xenon), [Warwing](https://github.com/becaring/Warwing), [ProjectMidas 360](https://github.com/SrPereira117/ProjectMidas-360), [CTR360](https://github.com/dougieprishpreed/ctr360), [Super Mario All-Stars for Xbox 360](https://github.com/oktanon/SMAS-Xbox-360), [Plants vs. Zombies 2](https://github.com/Sr-Davenson/PVZ2_XBOX_360), [Dino Block Stacker](https://github.com/sirdankz/Dino-Block-Stacker), [Starship](https://github.com/xenosworks/starship-xenon), [Sega Rally Championship](https://github.com/wanszai/Sega-Rally-Championship-1995), and 18woldemar's [Super Mario Sunshine](https://archive.org/details/super-mario-sunshine-xbox360), [Tomb Raider (OpenLara)](https://archive.org/details/tomb-raider-openlara-xbox360), [Half-Life (Xash3D)](https://archive.org/details/xash3d-xenon-half-life-xbox360), [Hexen II (uHexen2)](https://archive.org/details/hexen2-xbox360) and [GTA III and Vice City (re3 / reVC)](https://archive.org/details/re3-revc-xenon-gta3-vc-xbox360).
- **A full store** with featured games, collections, genres, series and search, filtered by region, language or rating. Every game gets a proper page with its description, ratings, screenshots and artwork. No room for a game yet? Press **Y** on its page to add it to your **Wishlist**, **X** on the Store's front page. Arcade also has **GoldenEye 007 Remastered**, Rare's Xbox Live Arcade remake that was finished but never released, from a build that leaked; its page says so.
- **Background downloads.** Everything downloads and installs while you keep browsing, with a popup when one that waited its turn starts, and when each job finishes or fails. Nothing downloads without you choosing it.
- **Trainers**: cheats for playing offline. Get one from the community pack on a game's page, or use your own Aurora trainer from a USB drive. In a game with its trainer loaded, **Back + RB** opens a menu (the Trainer on box says so as the game starts) to turn its cheats on or off; choose another pair or turn it off in **Settings → In game → Trainer menu shortcut**.
- **USB drives.** A popup when one is plugged in, with its free space, or taken out. exFAT and NTFS drives, which the console can't use on its own, can be read too: copy files off one in **Files**, install a game straight from an ISO on it, or pick a cover, wallpaper or font from it. They're read only, and games can't be played from them.
- **Memory units.** A memory unit in either slot shows up in **Files** as `Mu0:` or `Mu1:`, and built-in flash memory (such as a 4 GB Slim's) shows up as `OnBoardMU:`, where saves and folders can be copied, moved, renamed and deleted like on the hard drive. Over FTP they are at `/Mu0`, `/Mu1` and `/OnBoardMU`.
- **Merge folders.** In **Files**, copying or moving a folder into a folder that already has one of the same name merges them: new files and subfolders go in, and anything already there is kept, never overwritten. A move leaves the conflicting originals in the source folder, and on the same drive it takes a moment whatever the size. Useful for putting a DLC folder such as `00000002` beside a game's `00007000` folder.
- **Game names beside title IDs.** Folders named with a title ID show the game's name beside the ID in Files and the folder pickers, using the library, the Store and the built-in list. Add or fix names in `TitleNames.csv` beside Omni360, or turn them off in **Settings → Library → Game names in file lists**.
- **Add any `.xex` or `.xbe` from Files.** In **Files**, press **Y → Add to Games or Apps** on one and pick Games, Apps, Homebrew, Emulators or Ports. That one file is listed there, without its folder being added in Settings. **Y → Remove from Games** (or whichever page it's on) takes it off again and leaves the file where it is.
- **Fourteen languages**, Danish, Russian, Turkish, Hungarian, Simplified Chinese, Arabic and Kurdish Sorani included. Arabic and Sorani read right to left, but the screens are still laid out left to right.
- **Updates itself** from inside the app, installing only releases signed with the project's key.
- **Faster downloads with the optional [PC/Mac helper](#faster-downloads-with-the-pc-helper-optional).**

### Xbox 360

- **About 1,500 disc games** from Internet Archive, installed as Games on Demand. About 1,200 of them have a **Smaller download** too, under **Versions** on the game's page: the same game, usually a bit over half the size.
- **DLC and title updates** for any of them - or **X** on **Install** for the game with its newest title update and its DLC in one go. Installed title updates are listed by their update number (such as Title Update 27), even where the header's version field is a different number. An add-on that came on a game's own disc but isn't installed, like Battlefield 3's HD textures, is there too, with nothing to download.
- **About 700 Xbox Live Arcade and 3,400 indie games**, compilations included.
- **Play games right from the disc**, or copy one to the hard drive - the tray ejects when it's done.
- **Reads and launches** Games on Demand installs and plain `default.xex` folders alike, and ports whose one `.xex` has its own name. For a folder game with more than one executable, **Y → Start from file** picks which one its cover starts, such as Watch_Dogs's `game.xex`.

### Original Xbox

- **About 1,100 games** from Internet Archive - every one Microsoft made run on the 360, and hundreds more it didn't.
- **Play games right from the disc**, or copy one to the hard drive - the tray ejects when it's done.
- **Sets up the emulator for you.** If the console is missing the partition or the files Original Xbox games run on, Omni360 offers to fix it - formatting the partition and installing ConsoleMods' unlocked emulator, which runs games beyond Microsoft's list.
- **Gets unsupported games running.** Games Microsoft never made work on the 360 are marked as such. Before one starts, Omni360 offers the emulator version players found runs it best - or lets you pick - and puts the usual one back next time it starts. It does the same for the few supported games that play better on another one, such as Silent Hill 4.
- **Known issues up front.** Before any of those games starts, Omni360 shows what players have reported going wrong with it.

<br>

## Screenshots

<table>
  <tr>
    <td width="50%"><img src="docs/screenshots/setup-use.png" alt="First setup: How will you use Omni360? As my dashboard, or as an app"><br><sub><b>First setup</b>: one question - your dashboard, or an app you open from Aurora - and the rest is set to match. Your network and drives are already being checked while you choose.</sub></td>
    <td width="50%"><img src="docs/screenshots/setup-storage.png" alt="First setup's storage screen: 54 games and 17 apps found on Hdd1: and Usb0:, with their covers"><br><sub><b>Found for you</b>: games and apps on every drive, their covers fetched before you reach Home, and a say in where new downloads go.</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/screenshots/home.png" alt="Home: a row of covers with BattleBlock Theater picked, its logo, genre and achievements over it, and its own art behind"><br><sub><b>Home</b>: picks up where you left off. The games you played last are at the front, the rest after them, each under its own full-screen wallpaper with its logo and how far you've got. Your gamertag and gamerscore are up top, and B gets you out, restarts or turns the console off.</sub></td>
    <td width="50%"><img src="docs/screenshots/home-further-down.png" alt="Home's second page: a Recently added row, then tiles for Favourites, Surprise me and Profile, and the space left on the hard drive"><br><sub><b>Further down</b>: what you added lately, your favourites, a game picked for you, your profile and the space you have left, then the Store's featured games. All of it moves, changes and comes off in Edit Home.</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/screenshots/library.png" alt="Games: installed games as a grid of covers, with All games, Xbox 360, Original Xbox, Arcade and Indie games filters along the top"><br><sub><b>Games</b>: everything on your drives in one grid, whether it's a Games on Demand package, an arcade or indie game, or a plain folder with a default.xex. Filter by kind, choose small, medium or large tiles or a list with View, sort by name, last played, date added, release date or size, jump by letter with LT and RT, favourite, rename or hide anything with Y, and keep an eye on your downloads and free space from the sidebar.</sub></td>
    <td width="50%"><img src="docs/screenshots/store.png" alt="The Store: this week's featured fighting games and the Homebrew, Arcade, Indie games and Original Xbox buttons"><br><sub><b>Store</b>: about 1,500 disc games, 700 arcade games, 3,400 indie games, 1,100 Original Xbox games and a shelf of homebrew. The featured games change every week on their own, and for events like E-Day. Browsing needs no account.</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/screenshots/360-game-details.png" alt="Halo 3's page: description, ratings, screenshots and more like this"><br><sub><b>A game's page</b>: details, ratings and screenshots from Xbox Live's own catalog. Install it, or play it if you have it, then pick a different region or edition with Y, grab its DLC and title updates, or manage what's on your drive.</sub></td>
    <td width="50%"><img src="docs/screenshots/dlc.png" alt="Choosing a Halo 3 DLC pack from Internet Archive"><br><sub><b>DLC</b>: searches Internet Archive for packs made for that game and ranks the best match first. A pack can hold several items, and anything you already have is skipped.</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/screenshots/settings.png" alt="Settings on its Storage page: a hard drive and a USB drive, a bar of what fills the hard drive, and its games by size with when each was last played"><br><sub><b>Settings</b>: eight pages down the side, from Internet and Downloads to what each game shows while you play. <b>Storage</b> shows what fills each drive, and lists its games and apps by size, by name or by how long since you played them.</sub></td>
    <td width="50%"><img src="docs/screenshots/queue.png" alt="The Queue: Castlevania: Mirror of Fate HD downloading through the PC helper, CastleStorm waiting, and the games installed recently above"><br><sub><b>Queue</b>: downloads and installs happen in the background while you keep browsing, and pick up where they left off after a restart. Pause one, stop one, or press Y to turn the console off when everything's done. With the PC helper, they come through your computer, up to about 10 MB/s.</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/screenshots/store-popular.png" alt="The Store's Collections and Publishers rows"><br><sub><b>Browse</b>: collections for the big series, a shelf for each publisher, every game from A to Z, and rows of what's popular and top rated in each genre, ranked by Xbox Live's own ratings.</sub></td>
    <td width="50%"><img src="docs/screenshots/xbla-game-details.png" alt="Castlevania: Mirror of Fate HD installing, 17%"><br><sub><b>Xbox Live Arcade</b>: arcade games get full pages too. The button shows the install as it goes, A jumps to the Queue, and the game's in your library the moment it's done.</sub></td>
  </tr>
</table>

<br>

## Faster downloads with the PC helper (optional)

Omni360 works on its own, but if you have a computer on the same network, **Omni360 Helper** can often make Store downloads faster: the computer downloads from Internet Archive and hands the game to the console over your network, up to about 10 MB/s. It makes the most difference where the console is slow on its own, far from Internet Archive's servers. The console still checks, installs and manages everything.

1. Download the helper for your computer (`Omni360Helper.exe` for Windows, `Omni360Helper-macos.zip` for Mac, `Omni360Helper-linux`) from the [latest release](https://github.com/JustGillin/omni360/releases) and run it. Allow it through the firewall when asked (Linux doesn't ask: open TCP port 36061 yourself, as [the helper page](docs/pc-helper.md#setting-it-up) shows).
2. On the console: **PC helper** on first setup's network screen, or **Settings → Downloads → Your PC** later.
3. Your computer asks whether to allow the Xbox. Check it shows the same code as your TV, and allow it.

<img src="docs/screenshots/helper-queue.png" width="640" alt="The Queue: 007 - Nightfire downloading through the PC at 10.1 MB/s, its numbers in green with + PC">

A download coming through your computer shows its speed in green with **+ PC**. Queue games, whole DLC packs or title updates and **switch the console off**: with the PC left on, the computer keeps fetching them, one at a time, and they're ready when you come back. You can also fetch Store games on the PC before the console is even switched on: choose **Download games on this PC** in the helper's menu, and when the console comes on Omni360 installs them by itself (see [downloading games with the console off](docs/pc-helper.md#downloading-games-with-the-console-off)). The same page can send a game already on the PC: drop an `.iso` / `.xiso` and the helper converts it to Games on Demand, or queue a GOD package, an extracted folder or an XBLA / indie package, and Omni360 copies it into the folders from Settings (see [sending a game already on this PC](docs/pc-helper.md#sending-a-game-already-on-this-pc)). **Console Status** on that page shows whether the Xbox is connected, what it is doing, the queue, and both download speeds, so a long install can be watched with the TV off. If the helper goes away partway through, the download carries on from Internet Archive by itself. The [PC helper guide](docs/pc-helper.md) covers the Mac and Linux details, updates, and [why it isn't always faster](docs/download-speed.md#why-isnt-the-helper-faster).

<br>

## Known limitations

- **Download speed depends on where you are.** The console's network port takes about 11 MB/s at most. One on a cable got a whole 5 GB game from Internet Archive in 11 minutes, installed as it downloaded (December 2026); Wi-Fi, a slow server or a long way to it takes longer. First setup tells you what your console gets, and **Settings → Internet → Speed test** checks it in more detail in about a minute, and the optional [PC helper](#faster-downloads-with-the-pc-helper-optional) can get around it, up to about 10 MB/s. [Download speed](docs/download-speed.md) has the details and measurements.
- **Ports need an Internet Archive sign-in, and room.** Their games come from Internet Archive, as every Store download does. Twilight Princess's and Resident Evil 4's disc images are 1.4 GB downloads each. Some ports build their game data on their first start, which takes a few minutes.
- **A few dozen games aren't in the Store**, as Internet Archive doesn't have them. About 30 more are there only as compressed RARs (the DiRT series and Deadpool among them). Those are unpacked on the console as they download, like any other game. But if you pause one, or turn the console off, with little room left on the drive, the part it had already unpacked is downloaded again.
- **A smaller download always installs as a folder** (`default.xex`), even with **Install games as** set to Games on Demand. Omni360 checks that it unpacked without damage, but not against the original disc. Games whose discs have add-ons to install, such as Halo 4 and Grand Theft Auto V, don't have one.
- **A multi-disc game installed some other way** — from real discs, or another tool — can't be uninstalled by version from its Store page, since Omni360 can't tell which disc is which. Its own library entry still can be, if the Store hasn't got it.
- **On a 4:3 screen, Home is drawn in a 16:9 band** across the middle, the wallpaper filling above and below, so every theme keeps its layout. The rest of the app uses the whole screen.
- **A scratched disc can fail partway through a disc install.** Lower the disc read speed in Settings and try again.
- **A game disc that was in the tray when the console started can say "Unrecognized Disc"** on consoles modded with BadAvatar/XeUnshackle. The console checks the disc while the exploit is starting up and rejects it until it's taken out. Eject it and put it back in, and it plays — from Omni360, Aurora or the stock dashboard alike. Omni360 can still read and install the disc either way.
- **The library lists up to 4096 games.** Each disc of a multi-disc game counts toward that, even when grouping shows them as one tile. Past that, the folders listed last in **Settings → Library** aren't all read.
- **Key entry** on the on-screen keyboard isn't masked.
- **Time played starts counting once Omni360 has opened** since the console was turned on, since that's when it loads the part that counts. As your dashboard, that's from the start. Turning the console off mid-game loses up to a minute.
- **System Link online hasn't been tried in a match yet.** On one console it starts, connects and games run with it (January 2027). Aurora's LiNK is a separate system: a friend using LiNK won't see you.
- **DLC matching is deliberately loose**, since packs are named every which way, so it can offer the wrong pack. You always confirm the pack yourself.
- **Some features won't work if Xbox Live is blocked.** Omni360 fetches game descriptions, Store artwork, wallpapers, and Xbox 360 game icons from Xbox Live. If DashLaunch's `livestrong` is on, or another DNS-level block covers Xbox Live's servers, those won't load. Omni360 names `livestrong` as the cause only where DashLaunch is running and it's on. `liveblock` on its own doesn't block them. Original Xbox game icons come from MobCat's game list instead and aren't affected.

<br>

## Check out X-Store too

Omni360 started from [X-Store](https://github.com/951261/X-Store) by 951261, which at the time was a Vimm's Lair downloader. Its networking code gave Omni360 a head start, and that part is still in here (see [Credits](#credits)). The rest went a different way: the Internet Archive library, installer, DLC and title updates, and the whole interface were written for Omni360. X-Store later added Internet Archive support of its own, written separately.

The two are separate apps now, and X-Store is a great one. It's well worth trying alongside Omni360.

For how Omni360 compares with X-Store, GodStix, Valkyrie, ConsoleCrate and ReLive — where each gets its games, what it covers, how fast it downloads, and whether it's open source — see [How Omni360 compares](docs/comparison.md).

<br>

## Building it yourself

You need the official Microsoft Xbox 360 XDK and Visual Studio 2010 (`XboxTLS2.vcxproj` targets `Platform=Xbox 360` directly — this is **not** buildable with the open free60/libxenon toolchain). Sourcing the XDK is on you. See [`COMPILING.md`](COMPILING.md), and [`RELEASING.md`](RELEASING.md) for publishing a version people can update to.

<br>

## Supporting Omni360

Omni360 is free, and always will be: no ads, no tracking, nothing locked away. The best ways to help are free too:

- **Star the repo** so more people find it.
- **[Report a bug](https://github.com/JustGillin/omni360/issues)** or a game that won't install. It's how things get fixed.
- **Tell someone** with a modded 360 who'd use it.

If you'd like to chip in anyway, you can sponsor it on GitHub. It's entirely optional, and every feature stays free either way.

<a href="https://github.com/sponsors/JustGillin"><img src="https://img.shields.io/badge/Sponsor-Omni360-ea4aaa?style=for-the-badge&logo=githubsponsors&logoColor=white" alt="Sponsor Omni360 on GitHub"></a>

<br>

## License

AGPL-3.0, inherited from the original X-Store project (see `LICENSE`). Vendored components keep their own licenses: BearSSL (`SSL/`, MIT), zlib (`zlib/`, zlib license), cJSON (`cJSON.c/.h`, MIT), dmc_unrar (`dmc_unrar/`, GPL-2.0-or-later), FatFs (`fatfs/`, its own BSD-style licence), the Selawik, Open Sans, Space Grotesk and Space Mono fonts (OFL), and the Phosphor icon font (MIT). A modified version you distribute must stay under AGPL-3.0 with copyright notices preserved and source available to anyone you give the binary to.

### Credits

Omni360 was forked from [X-Store](https://github.com/951261/X-Store) by 951261 (AGPL-3.0) on 2026-09-25 and has been modified since; this paragraph is the notice AGPL-3.0 section 5(a) asks for. The code that came from X-Store is the networking layer and a few small helpers:

- **By 951261 (X-Store):** the HTTPS client (`downloadFile.cpp`), DNS (`dns.cpp`), URL helpers (`parsing.cpp`) and the on-screen keyboard (`Keyboard.cpp`).
- **Brought in by X-Store from other projects:** the TLS wrapper around BearSSL (`XboxTLS.cpp/.h`) from [XboxTLS](https://github.com/JakobRangel/XboxTLS) by JakobRangel, and drive mounting (`driveMount.c`) and the log console (`OutputConsole.cpp`) from [Simple 360 NAND Flasher](https://github.com/Swizzy/XDK_Projects) by Swizzy.

Everything else (the Internet Archive library, installer, DLC and title updates, the interface) was written for Omni360. Several of the files above carry `PROGRAMMER : 951261` headers. Those headers are copyright notices, and AGPL-3.0 requires them to stay - rename the product as much as you like, but leave them, and this section, in place.

Game data comes from [Redump](http://redump.org) (title IDs, by disc serial), [xboxunity.net](https://xboxunity.net) (covers), [LaunchBox Games Database](https://gamesdb.launchbox-app.com) (covers and wallpapers for the games Xbox Live, xboxunity and MobCat have none for, its box fronts as a last resort, and the case spines on Home's carousels), Xbox Live's own servers (art, details and icons), [MobCat's original Xbox game list](https://github.com/MobCat/MobCats-original-xbox-game-list) (Original Xbox cover art and icons) and [ConsoleMods](https://consolemods.org/wiki/Xbox_360:Original_Xbox_Games_Compatibility_List) (the Hacked Xefu Pack, and the community compatibility list that picks each unsupported game's emulator and its known issues); the games themselves from the Internet Archive collections named above.

Built with [BearSSL](https://bearssl.org) (TLS), [zlib](https://zlib.net) (inflate), [dmc_unrar](https://github.com/DrMcCoy/dmc_unrar) (RAR unpacking), [FatFs](https://elm-chan.org/fsw/ff/) (exFAT drives), [cJSON](https://github.com/DaveGamble/cJSON) (JSON) and [stb_image](https://github.com/nothings/stb) (JPEG and PNG decoding, public domain).

# Omni360 Setup Guide

Start-to-finish setup for a console you already have modded. Adapted from X-Store's original setup guide by 951261 — the transfer and Aurora advice is still theirs in substance; the rest describes a different application and has been rewritten.

## Prerequisites

**Required:**
- A soft-modded (BadUpdate, ABadAvatar, PeerPressure) or hard-modded (RGH, JTAG) Xbox 360.
- A working internet connection on the console. Ethernet recommended — game downloads are several gigabytes.
- A free Internet Archive account. Every collection Omni360 downloads from is marked private, so downloading needs you signed in. Browsing the Store works without it.
- Room on the drive your games go to, if you'll install games: while a game installs, both its download (around 7GB) and the installed game (3-8GB) are on the drive. The download is removed once it's installed.

**Not required:**
- Xbox Live
- Stealth server
- A PC, after the initial file transfer. That is the whole point of the app.

## 1. Get the XEX

Use a released `Omni360.xex`, or build it: `XboxTLS2.vcxproj` from `Omni360.sln`, in Visual Studio 2010 with the official Microsoft Xbox 360 XDK. The Release configuration produces `Omni360.xex`. See `COMPILING.md`.

## 2. Signing in to Internet Archive

Nothing to prepare: first setup, the screens the first start opens with, asks you to sign in (see [Run it](#6-run-it)). Later, the Store and Settings ask the same way. Three ways:

- **With your phone** — scan the QR code on screen and sign in on the page it opens. The page only exists while the question is on screen, and only on your home network.
- **On the console** — your email and password, typed with the controller.
- **With keys** — your IAS3 access key and secret key from [archive.org/account/s3.php](https://archive.org/account/s3.php), the pair Internet Archive's own `ia` tool uses. The phone page takes them too, pasted.

Made your Internet Archive account with **Sign in with Google**? Omni360 can't use Google's sign-in, since it finishes on archive.org's own site. Either sign in to archive.org with Google on your phone and paste your keys from [archive.org/account/s3.php](https://archive.org/account/s3.php) under **Use keys instead**, or add a password to your account at [archive.org/account/settings](https://archive.org/account/settings) and sign in with your email and that password. The sign-in screens on the console and the phone page say this too.

Or choose **Not now**: browsing works without signing in, and Omni360 asks again when you download something. You can sign in, change account or sign out any time from the top of the Store or **Settings → Downloads → Account**.

Your password is only sent to Internet Archive, and never saved. What Omni360 keeps is the account's keys, in `ArchiveOrgKeys.txt` beside the XEX. You can also make that file yourself on a PC — access key on line 1, secret key on line 2 — and copy it over with the XEX.

**That file is plain text.** That is fine on a console only you use. Delete it if anyone else has physical or FTP access — and never share it, or a build folder with it inside.

## 3. Folders: where things go, and where Omni360 looks

The app works with no settings file. Everything here is set on the console, which writes `settings.txt` for you: where things go in **Settings → Downloads**, and where Omni360 looks in **Settings → Library**.

**Where new things go**, on **Downloads**, has one row for each kind of thing Omni360 installs. **A** on a row changes it:

| Row | Default | What goes there |
|---|---|---|
| **Games** | `Hdd1:\Content\0000000000000000` | Store downloads and disc installs |
| **Original Xbox** | with your games | Original Xbox games from the Store and from discs. Pick your Games folder to keep them with the rest |
| **Arcade, DLC and updates** | the Content folder of the Games drive | Arcade and indie games, DLC, title updates |
| **Apps**, **Homebrew**, **Emulators** | `Hdd1:\Apps`, `Hdd1:\Homebrew`, `Hdd1:\Emulators` | Installs from the Store's Homebrew section |
| **Ports** | `Hdd1:\Ports` | Installs from the Store's Ports section, each with its game |

**Arcade, DLC and updates** asks for a drive, not a folder: the console only finds them in a drive's `Content\0000000000000000` folder, so that's where they go. On a console with no internal hard drive, first setup puts Games on the roomiest drive it has, and Apps, Homebrew, Emulators and Ports default to the same folders on that drive instead of `Hdd1:`. A row's folder doesn't have to exist yet: one that doesn't says it's made the first time something goes there.

If your games are on more than one drive:

- **Ask where each time**, under **Games**, makes each Store download and disc install ask where it goes. The choices are your games folders, as listed under **Where Omni360 looks**, each with its drive's free space; **B** cancels the install. With installs set to plain folders, a game goes in the chosen drive's `Games` folder, so that's what's listed, once a drive. An add-on disc isn't asked: its packages go to the add-ons drive.
- **Keep DLC and updates with their game** puts a game's DLC and title updates in the Content folder on the drive the game is on, so the game and its add-ons stay together. Arcade games, and add-ons for a game you play from its disc, still go to the drive picked under **Arcade, DLC and updates**. Title updates the console keeps in its cache (the `TU_` files) always go on the hard drive.

**Where Omni360 looks**, on **Library**, lists every folder that's read for your games and apps:

- Every drive's **Content** folder, and every folder from **Where new things go**, is always looked in. These say **Always looked in**, and can't be removed here. To change where something installs, use **Settings → Downloads**.
- **Add a folder** adds any other folder on the hard drive or a USB drive, and asks what's in it: games, homebrew, apps, emulators or ports. **A** on a folder you added opens its options: **Shown in** (the page its contents go on), **Scan depth**, **Change folder** and **Remove from this list**. **X** removes it too. Removing a folder only takes it off the list; nothing on the drive is deleted.
- One folder can be looked in for more than one kind. The line under it counts each, like "48 games · 2 apps".

Folders are scanned for Games on Demand, arcade games and installed packages (the `{TitleID}\{ContentType}\...` layout, even when it's kept under folders of its own like `Games\Xbox 360\Halo 3\...`), and for extracted games: a folder with a `default.xex`, or without one, a `.xex` named after the folder or the only `.xex` in it, as some ports have (`Usb0:\Ports\Sonic\SonicPort.xex`), or else the largest of several, as dev builds often have (`evolve_release.xex` beside `evolve_profile.xex`). A port installed from the Store whose maker names the one to start (Deus Ex's `DXLauncher.xex`) starts that one. **Y → Start from file** starts another. A game found in two folders is listed once, as a copy, only when its folders have the same name and its `.xex` is the same size: a beta or dev build kept apart from the retail game (`Dev Builds\The Simpsons Game`) is listed as a game of its own, with its own cover, named after its folder. An extracted game copied straight into a game's content folder, the way mods like Rock Band 3 Deluxe are installed (`Content\0000000000000000\45410914\00007000\default.xex`), is found too, and is listed beside the original with "(extracted)" after its name. Apps are folders holding `default.xex` or `default.xbe`, just one other `.xex`, or one named after the folder, such as Aurora's `Aurora.xex` in `Aurora`. Add the folder that holds your apps, like `Usb0:\Apps`; an app's own folder works too when its `.xex` is a `default.xex` or named after the folder, so adding `Usb0:\Aurora` lists Aurora.

**Scan depth** is how many folders down from a path things are looked for: 0 means the folder is a game itself, 1 means games are in folders right inside it, and so on up to 6. It's 3 unless you change it, and a row only shows it when it isn't. An **Always looked in** folder that something installs to takes **A** for its scan depth too. When it's looked in for more than one kind, that's the depth for the kind that installs there (homebrew, say), and games in a Content folder they don't install to are still looked for 3 deep.

**Scan when Omni360 starts** reads your folders again each time. Turn it off and Omni360 starts with the list from last time, which is quicker for big libraries; **Scan now** finds anything new. Games you install from the Store show up by themselves either way. While a scan runs, the line under the clock shows how far it's got, and a message says what it found when it's done.

**Group multi-disc games**, on the same page, is on unless you turn it off: a game that came on several discs is one tile, whatever its discs' folders are called and whichever drives they're on. Omni360 goes by what each disc says about itself. Where a converted copy doesn't say, the discs need the same name apart from **Disc 1**, **Play Disc** and the like. Games that only share a title ID, such as Grand Theft Auto IV and Episodes from Liberty City, stay separate. Turned off, each disc is a tile of its own, with its number in its name. Neither way reads the drives again.

**A** on a game with several discs opens **Choose a disc**: **A** starts the highlighted one, and **X** makes it the default, or stops it being the default. With a default, **A** on the game starts that disc without asking, unless it isn't there - on a drive that isn't plugged in, say. **Y → Discs** always opens the list. The default is kept in `GameMarks.txt`. **Y → Details** lists every disc's path and media ID, and **Y → Move to default** asks whether to move every disc or one of them.

The library lists up to 4096 games. Each disc counts toward that, even when grouping shows them as one tile. Past that, the folders are read in the order above until it's full, and the rest of their games aren't listed.

A drive the dashboard formatted as Xbox storage keeps its files in a container Omni360 can't reach. A USB drive formatted FAT32 is `Usb0:` or `Usb1:`, as in Aurora.

If a third USB drive doesn't show up, unplug one of the others: the console seems to handle only two USB storage drives at a time.

An **exFAT** or **NTFS** USB drive shows up in **Settings → Storage → Browse files**, marked "Read only". The console can't use one by itself, so Omni360 reads it: you can copy files and folders off it, but nothing can be written to it, and games on it can't be played or added to the library from there. When copying:

- The console's own drives can't hold a file of 4 GB or more, so a bigger one isn't copied.
- Names longer than 42 characters are shortened, and characters the hard drive doesn't allow, such as commas, become `_`.
- On NTFS, encrypted files, and ones Windows keeps compressed with `compact /exe` or OneDrive, can't be read. Folders with ordinary NTFS compression are fine.

Covers, wallpapers, fonts, startup videos, music and trainers can be picked straight from one too. A folder of sounds can't: copy it to the hard drive first.

**Copying and moving.** In **Browse files**, a copy or move runs in the background, one at a time, with its progress bar in the **Queue**. Once it's added, **View in the queue** goes there; **Stay here** keeps browsing.

**Memory units.** A memory unit in either memory unit slot shows up in **Browse files** as `Mu0:` or `Mu1:`, with the same file actions as the hard drive: copy, move, rename, new folder and delete. A slot with no memory unit in it is left out. Built-in flash memory (such as a 4 GB Slim's) also shows up as `OnBoardMU:`. Over FTP they are `/Mu0`, `/Mu1` and `/OnBoardMU`, so saves and profiles can be copied to and from a PC.

**Installing from an ISO.** In **Browse files**, press **A** on an `.iso` (or **Y → Install**). It installs as that game's disc would, to the folder new games go to, and the ISO stays where it is. This is the way to install an ISO of 4 GB or more from an exFAT or NTFS drive. Several can wait in the Queue; keep the drive plugged in until they're done.

**Game names in file lists.** In **Browse files** and the folder pickers, a folder named with a title ID shows the game's name beside it, like `41560845 (Blur)`. Names come from your library, the Store's list and the built-in list, and **Settings → Library → Game names in file lists** turns them off. To add a game the lists don't have or fix a name, put a `TitleNames.csv` in Omni360's folder (beside `Omni360.xex`), one `TITLEID,Name` a line:

```
41560845,Blur
4D5307E6,"Halo 3"
```

The ID is up to eight hex digits, names are UTF-8 and lines starting with `#` or `;` are skipped. IDs not in any list keep just the code.

<details>
<summary><b>The settings.txt lines, for editing by hand</b></summary>
<br>

```
games-path: Hdd1:\Games                      # the first is where games install
games-path: Usb0:\Games|5                    # more folders of games; |5 is a scan depth
og-install: Hdd1:\Xbox                        # where Original Xbox games go, if not with the rest
xbla-path: Hdd1:\Content\0000000000000000    # where arcade games, DLC and updates go
games-ask: yes                               # Ask where each time: pick a games folder for each install
addons-follow-game: yes                      # Keep DLC and updates with their game
apps-install: Hdd1:\Apps                     # where each kind installs
homebrew-install: Hdd1:\Homebrew
emulators-install: Hdd1:\Emulators
ports-install: Hdd1:\Ports
apps-path: Usb0:\Apps                        # more folders of each kind, more than once each
homebrew-path: Hdd1:\Homebrew
emulators-path: Hdd1:\Emulators
ports-path: Usb0:\Ports
library-autoscan: off
```

Without `og-install:`, Original Xbox games go where the other games do. Without `xbla-path:`, arcade games, DLC and updates go to the Content folder of the drive `games-path:` names. Without an `-install:` line, a kind installs to the first of its `-path:` folders, or the default.

</details>

**Leaving.** **B** goes back to Home from any page; **B** on Home asks whether to exit, and leaving takes the console wherever it normally starts — whatever DashLaunch is set to. To reach another dashboard or a file manager instead, put it in your Apps folder and start it from the **Apps** page.

**Trainers.** A trainer adds cheats to a game, for playing offline. Where the community pack has one, **Get a trainer** downloads it: it's a button on the game's page and a row in its **Options** (**Y** in the library). To use one of your own, pick **Trainer from a drive** in **Options** and choose its `.xex` on a USB drive or the hard drive. It has to be made for Aurora.

Once a game has a trainer, **Trainer** chooses which cheats start with it. With more than one trainer, it asks which to use first; changing trainers clears the cheats you'd chosen. They're kept in `Hdd1:\Omni360\Trainers\<Title ID>\`, and adding one never removes another. To remove one, delete its file there in **Browse files**.

While a game is running with its trainer loaded, press **Back + RB** together to open a menu over the game (the **Trainer on** box that comes up as the game starts says so) and turn its cheats on or off. The menu has **Toggle**, **Next** and **Close**: **Next** moves to the following cheat, **Toggle** changes it and saves the choice for next time, and **Close** (or **B**) returns to the game. If a game or its trainer already uses that pair, pick another in **Settings → In game → Trainer menu shortcut**: **Back + RB**, **Back + LB**, **LB + RB**, **Back + Start**, or **Off**. Back + Start isn't the default because XYZEngine trainers, Halo 3's for one, open their own menu on it. It needs Omni360's Guide plugin, which Omni360 loads at start.

**In the Xbox Guide**, the same plugin can count time played, send live status to OmniDash through the paired PC helper, and replace Xbox Home with Omni360 Home. **Info in the Guide** adds temperatures, the running game's Title ID and title update number to the Guide's Home tab; **Count time played** keeps each game's time; **Live status for OmniDash** sends the running game, temperatures and time played to the helper, and lets the phone ask the console to restart or switch off on the dashboard or during a game (after a switch-off you turn the console back on with its power button). It is off until turned on, and all of these settings are in **Settings → In game → Xbox Guide** and need DashLaunch.

**Apps, Homebrew, Emulators and Ports.** These four pages show what's in those folders as tiles, like the library does, and **A** starts one. **X** opens its page, as it does a game's: the Store's page for it, with **Play** before **Install again**, when it's one the Store installs and it's in the folder the Store put it in; otherwise its cover, time played and where it is, with **Play**. **Y** there, as on the tile, is **Options**. A port is named after its folder, so `Zelda - Ocarina of Time` shows as that rather than as `3Shipsty`. Each page appears in the **Games + Apps** sidebar once it has something to show. An app that doesn't ask the console for internet access can't get online while DashLaunch's `sockpatch` is off, so starting one then asks first, once per app: **Start it**, or **Turn on sockpatch and restart** (see [Troubleshooting](#troubleshooting)). Apps that work offline don't need it.

**Homebrew in the Store.** The Store's **Homebrew** button lists the ConsoleMods repo's apps, homebrew games and emulators, the same list Aurora's Xbox 360 Homebrew Store shows. **A** opens an item's page, laid out as a game's: its wallpaper and box where Omni360 has art for it, who made it, its version and size, **About**, and **Install**, which adds it to the Queue. Once it's installed, **Play** starts it and **Install again** replaces its files. Each install goes to its kind's folder under **Where new things go**. The list is built into Omni360 for now; `tools/make_homebrew.py` explains how to update it.

Above those rows, **Featured** shows homebrew whose creators agreed to be in the Store, as large tiles with wallpapers like the Store's featured games, installed from their own GitHub pages rather than ConsoleMods: AnyLink 360 (controllers, headsets and network adapters), Tube360 and Replay 360 Ultra (YouTube), Blue360 (Bluetooth), XenonNow (GeForce NOW) and Stremio360 (Stremio). The first five are large tiles; the rest are in a row under them. More than five go in a **More featured** row under them. Each one is always its creator's latest release. Opening the Homebrew page asks GitHub for those releases, so the first look at a featured item can say it's still asking; try again a moment later. The list comes from `featured.json` in this repository, so it can change without an Omni360 update.

**Ports in the Store.** The Store's **Ports** button lists games rebuilt to run on the Xbox 360 itself: a few featured across the top, then every port in a grid, **Ports, A to Z**. Most ports play the original game, which they don't come with, so **Install** brings both: the port's latest release from its maker's GitHub or Internet Archive page, then the game's ROM or disc image from Internet Archive, unzipped beside it under the name the port looks for. Omni360 checks the game against the version the port needs (by the CRC-32 or size its zip records, or by its size when it isn't zipped) and says so if Internet Archive's copy is a different one. Installing asks you to sign in to Internet Archive first if you haven't. A port that comes with its game's files (Tomb Raider, Half-Life, Hexen II, the two GTAs) is only the one download. Each port goes in its own folder, named after the game, under **Ports** in **Where new things go** (`Hdd1:\Ports` unless you change it), and shows on the **Ports** page in the sidebar. Installing a port again keeps the game it already has. Ports you copied over yourself show on that page too, once their folder is there.

**PC REQUIRED.** Some ports are made on a PC from your own copy of the game, by a converter or a build the port's maker provides (God of War Collection, The Binding of Isaac: Rebirth, Balatro and more). Their tiles wear an amber **PC REQUIRED** pill. Their page wears the pill too, and **About** has the steps under **Set it up on a PC** (**Set up on a PC** shows them all), and where to copy the folder once it's made: `Ports\<the name shown>` in **Where new things go**. A few, such as Halo 360 FPS, are written to a USB drive by their installer and play from there instead, and their details say so. Copy it there and the port shows as installed and plays from **Ports**. For some of them (Grand Theft Auto 2, Balatro, New Super Mario Bros. Wii and others) **Install** brings the console's part first, and the steps say which files from your copy to add to it. 

**NO RELEASE.** Ports whose makers haven't posted a build yet are on the page too, with a grey **NO RELEASE** pill, so you know they exist. Its page says what the port is and where its maker posts it, with **Not available** where **Install** goes. When one gets a release, it gains **Install**.

**Get it from Tokyo Games.** Many ports with no release have a copy someone else built and shares, so far only Tokyo Games. Their tiles wear a blue **UNOFFICIAL** pill instead of **NO RELEASE**, and their page has **Get it from Tokyo Games** where **Install** goes. It isn't an official release, and Omni360 doesn't host it or check it: **About** says so, and says anything to know first, such as a copy whose text is in Brazilian Portuguese. Their downloads sit behind link shorteners only a person can get through, so it's done in a browser on a PC or phone. Press the button: the console shows an address to type on a PC on the same network, and a QR code to scan with a phone. Those pages are full of ads, and on a phone without an ad blocker they're hard to use, so a PC with one is easiest. uBlock Origin in Firefox works on a PC and on Android; on an iPhone, turn on an ad-blocking content blocker for Safari (AdGuard is one) or use a browser that blocks ads, such as Brave. On that page, **Open Tokyo Games** opens their post in a new tab: press its download button and get through the pages after it until MediaFire opens. You don't need to download it there. Copy that MediaFire page's address, go back to the Omni360 tab, paste it and press **Send to the Xbox**. The Xbox checks it, the QR code closes, and the download starts in the **Queue**, landing on **Ports** like any port. Where the copy leaves out the game it plays (Pokémon Stadium needs its ROM), Omni360 brings that from Internet Archive afterwards, as it does for other ports, and **About** names it. [Xbox 360 ports](ports.md) lists them all.

The lists come from `featured.json`'s `ports` and `ports.json`'s `pc_ports` and `listed_ports`.

**Homebrew covers.** A homebrew's tile uses Omni360's own art where there is some (the `art/homebrew` folder in this repository, which `tools/homebrew_art.py` makes from an app's icon or screenshots), and xboxunity.net's cover otherwise. Installed apps on the Apps, Homebrew, Emulators and Ports pages get the same covers. A cover, once downloaded, is kept, so art added later doesn't replace a cover a console already has.

ConsoleMods' bot protection used to refuse Omni360 outright. They now let it through by the user agent it sends, agreed with them in November 2026, so downloads work as they are — please don't change that agent. A "Refused by ConsoleMods" message means something has changed at their end; it's worth reporting.

<details>
<summary><b>Serving the archives from your PC instead</b></summary>
<br>

Useful for testing an install without going out to consolemods.org:

1. Download the items' `.7z` files from consolemods.org in your browser into one folder, keeping their names. The item's details page shows where it installs, and the names are in `tools/data/homebrew/*.ini`.
2. In that folder, start a web server: `python -m http.server 8000`. Allow it through Windows Firewall on your private network if Windows asks.
3. Add `homebrew-mirror: http://192.168.1.10:8000` to `settings.txt`, with your PC's address, and restart Omni360. The Homebrew page then says it downloads from there.

Remove the line to go back to downloading from consolemods.org.

</details>

## 4. Transfer files to the console

Copy `Omni360.xex`, plus `ArchiveOrgKeys.txt` and `settings.txt` if you made them, into a single folder on the console — something like `Hdd1:\Apps\Omni360\` or `Usb0:\Apps\Omni360\`. Keep them together, and do not put any other `.xex` in that folder. Omni360 keeps its caches beside them: `Covers\` and `Store\` for artwork, `Library.cache` for the game list it draws at startup, `Shaders.cache` so it starts faster, and `Recents.txt` for what Home shows. All five can be deleted safely; they rebuild. Its fonts are built into the XEX. (Versions up to 0.48.0 wrote them to `Fonts\Built-in\`; that folder can be deleted.)

The easiest way to use your own cover: **Y → Change cover** on a game, then press **X** (**From your phone**) and scan the QR code with a phone on the same network. Its page has a **Search Google Images** button for the game's name: save a picture you like and choose it on the page, or skip saving: press and hold the picture, **Copy image** (or copy its address), and paste it into the box on the page. Then drag and pinch it to fit the frame, and press **Send to Xbox**. It shows up in the picker, ready to pick with **A**. Any picture the phone can open works, and what's inside the frame is exactly what you get. The page keeps its address until Omni360 closes, so for a lot of games, scan it once and leave it open: each time you press **X** in another game's or app's picker, the page switches to it by itself. Or press **Y** (**Browse console**) to pick a JPEG or PNG from a USB drive or the hard drive. `CustomCovers\` is yours too, and Omni360 never clears it. Put a JPEG or PNG there (up to 2048 pixels a side) and pick it with **Y → Change cover** on a game. A file named for a game's title ID (`4D5307E6.jpg`) is used for that game without picking, and so is a `.bin` made by [Omni360-cover-maker](https://github.com/Stitch3010/Omni360-cover-maker).

Some entries share a title ID with another: Episodes from Liberty City with GTA IV, or a second release of a game. GTA IV and Episodes from Liberty City, Bejeweled 3 and Plants vs. Zombies, and Super and Ultra Street Fighter IV each get their own cover automatically: in the Store, the Queue and once installed. A cover, background or logo picked for one of them with **Y → Change cover**, **Change background** or **Change logo** is kept for that entry alone and shown on its tile in Games, in Home's carousel and on its page when opened from there; **Automatic** goes back to the shared one. Home's recently played games and **Last played** in Games go by the entry you started, and only that one: a modded copy doesn't bring the original up with it. Its own background is on screen as it starts. Favourites still show the title's shared art, and a Home tile set to a game shows, and goes to, the first of them in your library.

Where those are two games, the cover and the Store page go by which one Omni360 installed. A copy you put there yourself is told by its name: "GTA IV", "Grand Theft Auto 4" and "GTA EFLC" all work, and so does a folder's name for an extracted game. If **X** on your copy opens the other game's page, give it the right name with **Y → Rename**.

**A picture that isn't a cover's shape**, like SteamGridDB's covers (600x900, taller than an Xbox 360 cover without its top strip) or a photo, is cut from its middle, which can cut off a title at its top or bottom. While one is in the preview, the line under it says what to do: move the **right stick** to choose which part is kept (up and down for a tall picture, sideways for a wide one), or press **R3** to show all of it, on a blurred copy of itself, where the stick moves it along the room it leaves, and again to go back. **A** keeps it as you see it.

**Box art banners.** The strip down the left of each cover says what kind of game it is: Xbox 360, Arcade, Indie, Original Xbox, an app, homebrew, an emulator or a port (apps, homebrew, emulators and ports go by the page they're on, and all start with the Homebrew banner). **Settings → Customization → Box art banners** picks each kind's from twenty-four: the case designs (Kinect, Xbox Live, Only on Xbox 360, Platinum Hits, Classics, the Original Xbox's) and bold ones, a word in white on a solid colour (Xbox 360, Original Xbox, Arcade, Kinect, Indie Games, Homebrew, App, Port, Emulator). The bold ones are written in the language Omni360 is in, and **Text on bold banners** puts their words on the left, in the centre or on the right. The ones made for that kind come first, and the preview shows the banner beside one of your covers. A single game can have its own: **Y → Change banner**, where **Automatic** goes back to its kind's. A game's own banners are kept in `CustomCovers\Banners.txt`, and the kinds' in `settings.txt` (`banner-360:`, `banner-arcade:`, `banner-indie:`, `banner-xbox:`, `banner-app:`, `banner-homebrew:`, `banner-emulator:`, `banner-port:`), with `banner-align:` (`centre` or `right`; left when it isn't there).

**SteamGridDB** (optional): with a free key of your own, Change cover, Change background and Change logo also list up to eight of [SteamGridDB](https://www.steamgriddb.com)'s community covers, wide banners or logos for the game, found by its name (static pictures only, none marked adult or as a joke). Make an account at steamgriddb.com and copy the key from **Preferences → API**, then add it in **Settings → Library → SteamGridDB → Add key**: scan the QR code and paste the key on your phone, or choose **Type it**. Omni360 checks the key with SteamGridDB before keeping it, in `settings.txt` as `steamgriddb-key:` (it can be put there by hand too). **A** on the row afterwards changes the key or removes it. Without a key nothing from SteamGridDB is shown.

**Y → Change background** and **Y → Change logo** work the same way: Automatic (what Omni360 found), Xbox Live's background for a 360 game (Original Xbox games never had one, so it isn't listed for them), LaunchBox's fanart and gameplay screenshots (up to four of each) or its logo where it has them, up to eight wallpapers found on [Wallhaven](https://wallhaven.cc) by the game's name for a background (ones tagged as video games, or for the series - "Fable" for Fable II - when the name finds none; safe-for-work ones only, screen-shaped and at least 1280x720; no account needed), **X** to send one from your phone (a logo keeps its clear background), or **Y** for a JPEG or PNG of your own from the console's drives, up to 4096 pixels a side. When the sites don't know the game by its name - a port, say - press **Back** (**Search**) and type the name they know it by: SteamGridDB (with a key) and, for a background, Wallhaven are asked again. **Change cover** has **Search** too, with a SteamGridDB key. A logo looks best as a PNG with a clear background. What you pick is kept in `CustomArt\` beside the app, resized to fit (a background to 1280x720, a logo inside 800x400), and shown on Home, the game's page and the Wide and Card tiles, with the background on screen as the game or app starts. **Automatic** goes back to the downloaded one. Apps, homebrew and emulators have **Change cover**, **Change background** and **Change logo** on **Y** too, and so does a game without a title ID (homebrew and ports often have none): each keeps its own. So does the disc in the tray: **Y** on its tile, in Games or on Home. What you pick for a disc is kept by its title ID, so an installed copy of the same game shows it too.

**Y → Discs**, on a game with several discs, lists the ones that are installed: **A** starts one, and **X** sets or clears the default.

**Y → Start from file**, on an extracted 360 game (a folder with a `default.xex`), lists the other `.xex` files at the top of its folder and picks the one its cover starts. Some games need it: Watch_Dogs with its install disc merged in starts from `game.xex`, and that's where its title update and DLC attach, so renaming the file isn't a fix. **Automatic** goes back to `default.xex`. The choice is kept in `GameMarks.txt` beside the app, by the game's folder, so two copies of one game can start different files.

**Y → Add to collection** puts a game in a list you name yourself: Racing, Co-op night, the kids' games. **New collection** makes one, with this game in it. Press **A** on a collection to put the game in or take it out; the list stays open, so you can add a game to a few at once. To rename or delete a collection, select its name along the top of **Collections** and press **Y** (**Rename or delete**), or press **Y** on it in this list. Deleting one leaves its games installed. Each one has a filter along the top of **Collections** in the sidebar, after **Favorites**. To see one on Home, open **Edit Home**, pick a carousel and step **Show** to the collection's name. Collections are kept in `GameMarks.txt` beside the app, by title ID and name, like favourites, so a reinstall or rescan doesn't lose them. Apps, homebrew, emulators and ports can be favourites and go in collections too, from **Y** on their tile: they show in a Favourites or collection carousel on Home, though not in **Collections** in Games + Apps.

**Y → Hide** takes a game out of Games, Collections and Home's carousels without deleting anything: extra copies, demos, games you've finished. Hidden games are listed under **Hidden**, the last filter along the top of Games, which shows while at least one game is hidden. Press **Y** on one there and choose **Show in Games again** to bring it back. A Home tile set to a hidden game still shows it, and so does a Recently played tile once you've played it. Hidden games are kept in `GameMarks.txt` beside the app, by title ID and name, so a reinstall or rescan doesn't bring them back.

**Y → Show or hide**, on an app, homebrew, emulator or port, asks where it shows. **Hide from Home** takes it out of Home's carousels, and it stays on its own page (Apps, Homebrew, Emulators or Ports). **Hide everywhere** takes it off its page too: the page then has **All** and **Hidden** along the top, and it's under **Hidden**. **Show everywhere** brings it back.

**Y → Details**, on a game or an app, shows where it is on your drives (each disc's folder, for a game on more than one), its size once Storage has counted it, and its title ID and media ID: the same details DLC and title updates show. **Open in file manager** goes to its folder, which helps when copying title updates, DLC or mods over FTP.

**Y → Move to default** moves a game into its folder from **Where new things go**: Games for Xbox 360 games, Original Xbox for those, and **Arcade, DLC & updates** for Arcade and indie games. Its note says where that is, or **Already there**. After you confirm, it moves in the Queue like a move in the file manager: to another drive, it copies first and removes the original only once the copy is complete. Its saves, DLC and title updates stay where they are; the console finds those on any drive. A game extracted into a content folder, like a modded Rock Band 3, isn't offered it, because the original game can share that folder.

Three ways to get them across:

- **USB drive** — easiest. Copy to a FAT32 drive from your PC or phone, then either run from the USB or use a file manager (Aurora, XEX Menu) to move the files to the internal HDD.
- **FTP** — copy straight to the HDD or a USB over the network. To use Omni360's own FTP server, see [Connecting over FTP](#connecting-over-ftp). It also takes `SITE REBOOT`, which restarts the console, and `SITE EXEC /Hdd1/Homebrew/App/default.xex`, which closes Omni360 and starts that `.xex` from Hdd1 or a USB drive. Both stop downloads and installs first, and wait while a message or menu is open on the console.
- **Xbox 360 Neighborhood** — works, but is prone to crashing and failed transfers. Not recommended.

### Connecting over FTP

Turn on **Settings → Internet → FTP server**. It runs while Omni360 is open, and its help text shows the address, username and password to use. In an FTP app such as FileZilla, on a PC on the same network, enter:

| | |
|---|---|
| **Host** | the console's address, without the `ftp://` |
| **Port** | `21` |
| **Username** | `xboxftp` |
| **Password** | `xboxftp` |

The username and password are the same as Aurora's.

To change them, add these lines to `settings.txt`, beside `Omni360.xex`, and restart Omni360:

```
ftp-user: yourname
ftp-password: yourpassword
```

Each can be 3 to 63 characters; a shorter one is ignored, and `xboxftp` is used instead. Don't use a colon, and put nothing else on the line, not even a comment.

Uploads are slower while Omni360 is downloading something, as they share the console's connection. For a big folder, pause the Queue first.

Everyone knows the default password, and FTP sends whatever you choose unencrypted. Use it only on a network you trust, and never open port 21 to the internet on your router.

## 5. Point Aurora at the right folders

If you use Aurora, add the paths you configured to **Settings → Content → Path**, and set scan depth to at least 4. Without this, installed games and downloaded content will not show up in Aurora even though they installed correctly. With the defaults, that's `Hdd1:\Content\0000000000000000`.

While you are there, make sure Aurora can see `Omni360.xex` so you can launch it from the home screen.

Going the other way, Omni360 brings Aurora's library over on first setup's **Import** step, and again whenever you choose **Settings → Library → Aurora library → Import** (the row is there when Aurora is found in `Aurora`, `Apps\Aurora` or one folder down on any drive). It copies:

- **Covers** - the one Aurora shows for each game. In first setup, covers wait until you've answered the Import step, so Aurora's are used and only the games it has no cover for download theirs; later, only games with no cover get one.
- **Wallpapers** - the background Aurora shows for each game, for games you haven't given one in Omni360. It's used instead of the one Omni360 downloads; **Y → Change background → Automatic** goes back to that. The JPEGs and PNGs in Aurora's own `User\Backgrounds` folder are copied into Omni360's `Backgrounds` folder, to pick for Home. DDS pictures aren't.
- **Favourites**, for any profile.
- **Recent games**, only if Omni360's own list is still empty.
- **Folders** from Aurora's scan paths, as Games, Apps, Homebrew or Emulators folders, by the type Aurora gives each (its Applications folders become Apps folders). Content folders and `Development` are left out.
- **Title updates turned on in Aurora**: each is turned on here too, as starting the game from Aurora would. One Omni360 doesn't have is copied back from Aurora's own copy. The game's other updates are set aside, where **Y → Title updates** can turn them back on. Aurora only knows about updates after its own scan (**Settings → Content → Title Updates → Scan Now** in Aurora), so with none scanned there's nothing to bring over.

In first setup, the Import step lists how many of each it would bring before you choose **Import** or **Skip**, and the same rows show its progress and what came over. From Settings, a progress window shows over the page while it runs, then what came over. It only reads Aurora's files; Aurora works as before. FSD's library isn't read.

## 6. Run it

Launch `Omni360.xex` from a file manager or your dashboard's home screen.

The first start opens with **first setup**. Its slow parts start on the first screen, so they're mostly done by the time you reach them:

- **How will you use Omni360?** **As my dashboard** turns on starting at power on (see [step 7](#7-make-it-your-dashboard-optional)), the Guide button's Home and the FTP server; **As an app** leaves all three off. The next screen shows those settings with clock setting, update checks and navigation sounds, to change before anything is saved.
- **Network**: cable or Wi-Fi, the console's clock (set from the internet if it's wrong, which secure downloads need), and whether Internet Archive, GitHub, Xbox Live, Xbox Unity and LaunchBox answer. With keys saved it measures a real download from Internet Archive and says how long a 7 GB game would take; without them, the speed is measured after you sign in. With a [PC helper](pc-helper.md) paired and running, it measures through that too and goes by the faster. **PC helper** beside **Test again** finds and pairs one, as in Settings.
- **Import** - only when Aurora is on a drive: how many covers, wallpapers, favourites, recent games, folders and title updates Aurora's library would bring over. **Import** brings them over, showing each as it goes; **Skip** leaves them (see [step 5](#5-point-aurora-at-the-right-folders)). Covers don't download until this is answered, so the games Aurora has art for use Aurora's.
- **Storage**: every drive, and any `Games`, `Apps`, `Homebrew`, `Emulators` or `Ports` folder at a drive's root, which is added to **Settings → Library** and read straight away. Covers download for every game that doesn't have one yet. **Games** and **Apps** say where new downloads go; **A** changes them.
- **Sign in** to Internet Archive, as in [step 2](#2-signing-in-to-internet-archive) - only when no keys are saved. **Not now** skips it.
- **Extras**: whether the console has the Original Xbox partition, the Original Xbox emulator (ConsoleMods' unlocked one, which plays games beyond Microsoft's list) and the Indie Games update every indie game needs, each marked Ready or not. **A** on one that isn't fixes it: the emulator and the update go in the Queue, and each says Downloading until it's in place. The update comes from archive.org: if you aren't signed in, the row says **Sign in first** and **A** takes you back to sign in, then queues it, and making the partition can mean the console restarts once - the emulator is queued when it starts again.

Leaving part way picks up at the same screen next start. **Settings → System → First setup → Run again** goes through it again; **B** on its first screen leaves.

1. The app mounts drive aliases, then scans your library and reads each title's name and icon out of its package header. This is offline and takes a moment on a large library; covers fill in over the next few seconds, and are cached after the first run.
2. **Home** is where it starts: all your games, A to Z, each with its own art behind it, starting on the first that has some; and a row of icons across the top for **Games + Apps**, **Store**, **Queue** and **Settings**. Move with the **D-pad or left stick**, **up** from the games to reach the icons. **B** goes back to Home from anywhere, and **B** on Home asks whether to exit.
3. **Games + Apps** has a sidebar of its own — **Games**, **Collections** (your favourites, and a filter along the top for each collection you've made), and **Apps**, **Homebrew** or **Emulators** once those have folders. Left from the first column reaches it. The Store, the Queue and Settings have no sidebar; they open full width. In a long list of games, **LB** and **RB** move a page at a time, **LT** and **RT** jump to the next letter or back to the start of this one, and **Back** searches by name. **View**, at the right end of the row along the top (press up from the first row), makes the tiles **Small**, **Medium** or **Large**, or shows a **List** of one game a row with its cover, name and kind. It's kept for Games, Collections, Apps, Homebrew and Emulators alike. On Games, the row after them is **Sort**: by **Name**, **Last played**, **Date added**, **Release date** or **Size**. Pick the sort you're on again to reverse it. Sorted by release date, **LT** and **RT** jump a year instead of a letter; sorted any other way but name, they don't jump. Games with nothing to sort by (never played, no known release date) go last. Size uses the numbers from the Storage page, so the drives are measured the first time you pick it. The next two are for the tiles, each turned on or off by pressing **A**. **Banners on covers** is the strip down the left of each cover; off, a cover is the front of the case alone, taller than wide, with one more across. **Names on tiles** is the name on the tile you're on; off, only a tile with no cover says its name. The List always shows names, so it has only the first of the two. Two rows for the sidebar come last, turned on or off the same way. **More games in the sidebar** lists **Xbox 360**, **Original Xbox**, **Arcade** and **Indie games** under **Games**, each with its count, so a kind is one press away. Nothing else leaves the sidebar for them, and a kind you have no games of isn't listed. With them on, the storage ring at the bottom of the sidebar gives way when there isn't room for it. **Sidebar on game pages** keeps the sidebar beside a game's page opened from Games or Home; off, the page fills the screen.
4. **To install a game**, open the **Store**, pick a letter, then a game. Its page has its description, screenshots and versions — USA and World versions first, and a multi-disc game's discs together as one version. Choose one in the list if you want a different version, then press **Install**. Many games have a **Smaller download** at the end of the list: the same game, usually a bit over half the size, so it's quicker to install when your connection is the slow part. It installs as a folder (`default.xex`) rather than as Games on Demand. **Install** gets the disc version unless you pick another. Each version in the list shows its languages, up to five, and its size; **Y** on one shows all of them, and the game's title ID. A version's media ID is only known once it's installed, and then **Y → Details** in Games shows it. **X** on **Install** installs the game with its title update and DLC: Omni360 searches Internet Archive for them, takes only ones named for the whole game, and the newest title update for that version's region (one for every language where there is one, otherwise one in the version's first language), and says which it found before you go to the Queue. It joins the **Queue** and installs as it downloads, and you can keep browsing meanwhile. How long depends on the connection: a 5 GB game took 11 minutes on one wired console (December 2026), and at 2-3 MB/s it's 30-40. A popup says when it's done.

   No room for it yet? **Y** on a Store game's page adds it to your **Wishlist**, and **Y** again takes it off. **X** on the Store's front page opens your **Wishlist**, which lists them newest first, with the ones you've since installed marked. **A** opens one; **Y** removes it. The list is kept in `Wishlist.txt` beside the app.
5. **For DLC or title updates**, open a game's page — from the Store, or **X** on a game in Games or on Home — and press **DLC** or **Title updates**. A page opened from Home or the Store fills the screen. One opened from Games keeps the sidebar beside it; to have it fill the screen instead, turn off **View → Sidebar on game pages** on Games. Both are for the version chosen under **Versions**, which is the one you have if the game is in your library: some editions and regions have a title ID of their own, such as Batman: Arkham Asylum's Game of the Year Edition, and with it their own DLC and updates. It searches Internet Archive by name and shows what it found, ranked. **Nothing downloads without you choosing it** — you pick the pack yourself, or **X** on **Install** picks for you, and anything already installed is marked as such. The same dialog lists what's installed by update number (such as **Title Update 27**, or the header's own name where no number is known), each with its size. Where the number isn't known, or two updates share one, the header's version is there too, to tell them apart; **Find more online** looks up the missing numbers and remembers them. **A** on one shows where it is (the full path and file name), its size, title ID and media ID, with **Open in file manager** to go straight to it. Under the update number its card shows size and drive rather than the header's separate version field. If the game's disc came with an add-on that isn't installed, **DLC** lists it under **On the game's disc, not installed**: **A** copies it out of the installed game, with nothing to download.
6. **To install a disc**, put it in the drive: it shows up as the first tile on Home and in Games. **A** installs it as Games on Demand; you confirm its name, it checks there's room, and it copies the disc to your games folder. A disc that carries add-ons for its own game, like Need for Speed: Rivals' HD content, has them installed too, as a Store download does: the game would otherwise ask for them and hang, with no disc to install them from. A game installed without them can get them later, from **DLC** on its page.
7. **To remove a game**, press **Uninstall** on its page. Its DLC and title updates stay.
8. **On the Queue**, **X** stops a download or install (nothing is left behind), or clears a finished one. What's running has a card with its speed, the time left and a progress bar; what's waiting or finished is a slim row with its percentage and status, so a long queue fits on one screen. Games install one at a time, but once one has downloaded and is only being installed, the next one starts downloading, if the drive has room for both. DLC, title updates and apps have a line of their own, so one of those can download alongside a game and share its speed; turn on **Settings → Downloads → One download at a time** to have them take turns instead. Games that just installed sit in a row along the top: **A** on one plays it. The row steps aside while the queue needs the whole screen.

Because DLC matching is deliberately loose — it has to cope with release-group naming like `Halo.1.Combat.Evolved.Anniversary` — read the filename before confirming. That check is the reason auto-selection was removed.

## 7. Make it your dashboard (optional)

Omni360 works as a full dashboard: Home, your games and apps, themes, the Store, and restart or turn off from the Exit menu. To have the console start in it, set DashLaunch's `Default` path.

First setup does this for you: choose **As my dashboard** with **Start Omni360 when the console turns on** ticked. The same setting is in **Settings → System**, to turn on or off later. It's about the copy you're using: if `Default` starts another copy of Omni360, such as the one in the folder you moved it from, it shows as off, and turning it on switches to this one. Turning it off there puts back the `Default` Omni360 replaced, or takes the line out if it didn't replace one. It writes `Default` in the first `launch.ini` DashLaunch reads (or makes `Hdd1:\launch.ini` if there's none), keeps the file as it was beside it as `launch.ini.omni360.bak`, and remembers the old `Default` so running setup again as an app puts it back. It needs DashLaunch running. To do it by hand instead:

1. Open `launch.ini` — DashLaunch reads the first one it finds, on a USB drive or at the root of the hard drive.
2. Under `[Paths]`, point `Default` at Omni360, using the folder you copied it to in step 4. DashLaunch calls the hard drive `Hdd:` and the first USB port `Usb:`:

   ```ini
   [Paths]
   Default = Hdd:\Apps\Omni360\Omni360.xex
   BUT_X = Hdd:\Apps\Aurora\Aurora.xex
   ```

3. Restart the console.

Keep a second way in. The `BUT_X` line above means holding **X** while the console starts opens Aurora instead, so a broken or missing `Omni360.xex` never leaves you stuck. Any file manager works there.

When Omni360 is the default, **B** on Home opens the Exit menu without a plain Exit (it would only open Omni360 again). It offers **Xbox Dashboard**, **Restart** and **Turn off** instead. Games you start return to Omni360 when you quit them. **B** does not have to open that menu: **Settings → Home → B on Home opens** can leave it doing nothing on Home (Back still opens System), or swap the two, so Back opens the Exit menu and B the System panel. **Settings → Customization → Startup animation** sets what shows while it starts each time: **Omni360**, its logo; **Terminal**, a boot sequence in a terminal: the mark drawn in characters, a few commands typed, then each of Omni360's real startup steps a line at a time; **Orbit**, the mark large on black, breathing gently, with a thin arc in your accent colour circling it until Omni360 is ready; **Phosphor**, an old green screen: the mark built out of scan lines in your accent colour, and a NOW LOADING line that fills as Omni360 starts, then says OK; **Video**, a video of your own; or **Off**, a plain screen until it's ready, then straight to Home. **A** on the row lists them, with a still of the highlighted one beside the list, so you can see each before you pick it. **Y** on the row previews the one set, full screen, as if Omni360 were starting; **B** stops it. The logo doesn't make starting take longer, apart from a second or two at the end. Terminal plays out in beats, so it takes about ten seconds in all (measured on a console with 61 games, December 2026); choose the logo or Off if you'd rather be at Home sooner. Or keep it for when the console is turned on: **Play it → Only at power-on** plays it then, and coming back from a game or app shows the plain screen instead. Omni360 tells the two apart by when the console was turned on, which it saves in `PowerOn.txt` each time it starts.

Picking **Video** asks which video: one already in Omni360's `Videos` folder or a theme's, or **Find a video on a drive**, which copies the one you pick (from a USB stick, say) into `Videos`. Pick **Video** again to change it. Backing out without a video leaves the animation as it was. The video plays with its sound, then stays on its last picture until Omni360 is ready, so a short one is fine and a long one plays to the end. **A** or **B** skips to that last picture. It also plays each time you come back from a game, unless **Play it** is set to **Only at power-on**. If the file is missing or won't play, you get the logo instead.

The Xbox 360 only plays one kind of video file: WMV9 (Main profile) with a sound track. On a console in December 2026 it refused VC-1, older WMV files and a video with no sound track, even a silent one. Most videos aren't in that format, so convert yours on a Windows 10 or 11 PC first, with Windows' own encoders: download `tools/make_startup_video.ps1` from the repository and run `powershell -ExecutionPolicy Bypass -File make_startup_video.ps1 -In yourvideo.mp4`. It writes `yourvideo.wmv` beside it, as large as fits in 1280x720 and the same shape as yours; a video that isn't 16:9 plays with black round it rather than stretched. A video with no sound track needs one added first; a silent track is fine. Online converters' "Xbox 360" presets make older WMV files (WMV7, WMV8 or MS-MPEG4), which won't play: if you pick one, Omni360 says it won't play rather than taking it.

**Sounds.** Omni360 has a sound for each thing you do: moving, opening a game, turning a switch on or off, picking something up in Edit Home, a download finishing, a game starting. **Edit Home → Screen → Style → Sounds** steps through six sets: **Felt** (the default), **Glass** and **Deep**, which cover everything, and **Soft**, **Click** and **Classic**, which only tick as you move and press A and B. **Sound volume**, below it, sets how loud they are. You can add a set of your own there too ([Themes](themes.md#sounds) lists the files). **Settings → Customization → Sounds** turns them all off. With night mode on, nothing makes a sound until you turn it off.

**Background music.** **Settings → Customization → Background music** plays calm music while you browse. It's off until you turn it on. Omni360 comes with three tracks of its own, **Bounce**, **Drift** and **Float**, has seven more to download (**Aero**, **Bubbles**, **Garden**, **Glow**, **Lounge**, **Rain** and **Snow**, about 1 MB each), and plays any MP3s you add too. With it on, two more rows appear:

- **Music**: press **A** to pick **All, shuffled**, one track to play on a loop, or **Find music on a drive**, which copies an MP3 you pick (from a USB stick, say) into Omni360's `Music` folder. You can also copy MP3s into `Music` over FTP; a new one joins All, shuffled the next time the list comes round.
- **Music volume**: left and right, 10% to 100%, and 50% to start. Each step is the same change to the ear, and 100% is still well under a song's own level, which over a TV turned up for games would drown everything else. Omni360's other sounds stay as they are.

Omni360's tracks come first in the list. The ones it comes with say "Omni360"; the rest say "Download" and their size, and picking one downloads it from GitHub (**B** cancels), then plays it. Downloaded ones are kept in `Music\Omni360` and join All, shuffled; ones not downloaded yet don't. Deleting one there puts it back to "Download".

With **All, shuffled**, each track fades in and out, so one song never cuts into the next. A track on a loop goes straight round instead; Omni360's own are made to loop with no join you can hear. Yours loop without a gap if the MP3 says how much silence its encoder added at each end, as LAME and ffmpeg write it; otherwise there's a moment of quiet at the join. To make your own track loop the way Omni360's do, export it as a WAV and run `tools/make_music_loop.py` from the repository (its first lines say how). The music starts once the startup animation is over, so it never plays over a startup video. It fades out while **Y** previews the startup animation, and stops when a game or app starts. Playing your own music from the Guide mutes it until yours stops; the console does that itself. If a track you picked is deleted from `Music`, it goes back to All, shuffled. MP3s at any bit rate work, mono or stereo; a tag with a cover picture, as Suno's MP3s have, is skipped.

**Soft-modded consoles** (BadUpdate, ABadAvatar, PeerPressure): `Default` needs DashLaunch, which only loads once the exploit has run. PeerPressure's release doesn't run DashLaunch, and where it isn't running Omni360 doesn't send you to its settings: the line under **Omni360 Home in the Guide**, **Count time played**, **Live status for OmniDash** and **Trainer menu shortcut** says it isn't running, and a game page with no details says the Xbox Live catalog can't be reached rather than blaming `livestrong`. Start the exploit as usual each time the console turns on, and DashLaunch takes over from there. Without DashLaunch, launch Omni360 from a file manager as in step 6.

**Signing in at start.** **Settings → System → Sign in at start** picks what happens when Omni360 starts and nobody is signed in: **Off**, one of your profiles (signed in with nothing to press, as Aurora does), or **Ask who's playing**. Ask shows **Who's playing today?**: a circle for each profile on your drives, with its gamer picture, then **Add new** and **Skip sign in**. It starts on whoever was signed in last. Left and right choose, and **A** signs that profile in and goes to Home. Behind the circles is Home's wallpaper, if Home's background is **Wallpaper**, or else the highlighted picture's colours. **Add new** opens the console's own sign-in screen, where you can create a profile; **Skip sign in** (or **B**) carries on signed out. **Y** on a profile opens **Choose a picture**: one of Omni360's eleven, or **Your own picture**, a JPG or PNG from a drive, cut to a square. Only Omni360 shows it, here and on Home's profile widget, where **Y** changes it too; the console's gamer picture stays as it is. **X** goes back to the gamer picture. Coming back from a game never asks again, because someone is still signed in. With **Settings → Internet → Sign in to Xbox Live at start** on, the online sign-in follows the profile you pick.

**Your profile's page.** **A** on Home's profile picture opens it: your gamerscore, how many achievements you have and in how many games, and how long you've played on this console (that part needs [DashLaunch](#7-make-it-your-dashboard-optional), and counts from when Omni360 started counting). Under those is every game you've played, the last one first, with its achievements and gamerscore so far and when you last played it, where that's known. **X** sorts them by time played, by achievements or A to Z. **A** opens a game's page, whether or not it's still on the console, and **B** comes back.

**Y** there is **Options**. **Switch profile** shows your profiles in the same circle row as at start: left and right choose, **A** switches to that profile (signing out whoever was signed in first), and **B** goes back without changing anything. **Add new** in that row and signing in to Xbox Live still open the console's own sign-in screen, and if switching fails Omni360 opens that screen too. **Change picture** gives your profile a picture of its own, as **Y** on Home's profile does. **Xbox Dashboard** leaves Omni360 for the stock Xbox dashboard, the same way **B → Xbox Dashboard** in the Exit menu does. With nobody signed in, **A** on Home's profile opens a small menu instead, with **Sign in** and **Xbox Dashboard**. The in-game Guide is not changed.

## Troubleshooting

`game:\DebugInfo.txt` is the log, and it keeps recording even once the drawn UI takes over the screen. Check it first.

- **Empty game list** — the games folder is pointing somewhere without games. The empty list shows which folder it searched; change it under **Settings → Downloads → Where new things go**, or add the folder your games are in under **Settings → Library** (step 3).
- **Some games are missing from a very big library** — the library lists up to 4096 games, and once it's full, the folders further down **Where Omni360 looks** aren't all read. `DebugInfo.txt` says `[library] full` when that happens. Versions before 0.45 stopped at 2048, and before 0.44 at 1024.
- **"Keys not accepted"** — Internet Archive refused your keys. This usually means keys put in `ArchiveOrgKeys.txt` by hand are wrong or in the wrong order (access key line 1, secret key line 2), or were reset at archive.org. Sign in again in **Settings → Downloads → Account**.
- **"Not enough space"** — the drive needs room for the download and the installed game at once, as in Prerequisites. Free some space, pick the game's **Smaller download** under **Versions** if it has one, which only needs room for the installed game, or point the games folder at a bigger drive.
- **A download slows down, or seems to pause** — Internet Archive's servers go quiet now and then; Omni360 drops a stalled connection after a few seconds and carries on where it stopped, and moves to another server if one keeps failing. The speed on screen is what the last few seconds came to, and the time left goes by the last half minute or so, so a pause shows in both.
- **A game isn't in the Store** — Internet Archive doesn't have every game. A few dozen aren't there at all.
- **Home's Recent row is empty** — it fills as you start games from Omni360. A game started from another dashboard isn't recorded, and a game that's since been uninstalled drops out.
- **No DLC or updates for a game you know has them** — the collection may genuinely not have them, or the game's display name may be too abbreviated to match. Not every title has DLC or updates archived.
- **A game freezes when it asks to install its HD content** — Battlefield 3, Need for Speed: Rivals and others carry an add-on on their disc and offer to install it as they start, which can freeze a game installed as Games on Demand. Installing a disc or a Store game puts the add-on in place, so the game doesn't ask, but a game installed before v0.44.0, or made into a package on a PC, doesn't have it. Open the game's page (or **Y** on it in Games), press **DLC**, pick the add-on under **On the game's disc, not installed**, then **Install**. This works for Games on Demand packages, not for games installed as folders.
- **An app says it can't connect, but works from Aurora** — the app's XEX doesn't ask for internet access (the "insecure sockets" privilege), so the console refuses its connections unless something lets every app online: DashLaunch's `sockpatch = true` in `launch.ini`, or Aurora's Nova plugin, which stays loaded from Aurora's start until the console restarts. That's why it works from Aurora, or from anything started after Aurora, and not after a restart straight into Omni360. Turn `sockpatch` on (Omni360 offers to when such an app starts) and restart the console. Tube360 0.4.1 is one such app (December 2026).
- **Game pages with no description, wallpaper or screenshots** — they come from Xbox Live's servers, and DashLaunch's `livestrong` setting blocks those (the log shows `[dns] download.xbox.com: the DNS server says there's no such name`). Box art still comes from xboxunity, and downloads from Internet Archive are unaffected. Turn `livestrong` off in `launch.ini` if you want the details; `liveblock` on its own doesn't block them.
- **"Turn the console off and on" after an update** — updating restarts Omni360, but its part of the Guide stays as it was until the console is turned off. Until then, the Guide's Home tab can show the old version's mistakes, such as a wrong title update number. Turn the console off and on when it suits you, then open Omni360. It asks once for each version, and only with **Omni360 Home in the Guide** on.
- **Friends and Messages are dimmed, or "Cannot connect to Xbox Live"** — those screens need a profile signed in to Xbox Live, not just on the console, and Omni360 signs a profile in on the console only. If you use Insignia or a stealth server instead of Xbox Live, turn on **Settings → Internet → Sign in to Xbox Live at start**: Omni360 then shows the console's online sign-in at start, and the same sign-in opens from a dimmed Friends or Messages tile. It needs DashLaunch's `liveblock` off in `launch.ini`, or the connection is blocked before it starts (the log says so). Do not use it to reach Microsoft's Xbox Live from a modded console without Insignia or a stealth server: signing in to Live from a custom dashboard is a known way to get a console's key vault banned, and no stealth service makes that risk zero.
- **Nothing will connect, but Aurora can** — look for `WSA error 10060` in the log: every connection is timing out, so something between the console and the internet is dropping the app's connections. Open an issue on GitHub with the log; it helps to say how the console is modded and which plugins it runs.
- **An Original Xbox game crashes, or stays on a black screen** — [ConsoleMods' guide](https://consolemods.org/wiki/Xbox_360:Original_Xbox_Games) says stealth server plugins, and the HvP2 plugin, can stop Original Xbox games from running. Turn the console on with its power button, press eject straight away so the tray opens, and a stealth server stays off until the next restart. If the game then runs, that plugin was the cause.
- **The Original Xbox emulator won't install** — if it says **Couldn't unpack it**, update Omni360: v0.49.0 and earlier needed about twice the room to install it. If it now says **The emulator's files couldn't be written**, the part of the hard drive it goes on is full or damaged. Start the game again and Omni360 offers **Erase and fix**, which erases that part and installs the emulator again. Your games and their saves are kept somewhere else, so they stay; anything you put there yourself, such as other emulator files, goes. To keep those, pick **Cancel**, make room with **Files** (the drive named **HddX**), then start the game again. You don't need to run HDD Compatibility Fixer first.
- **Garbled game names** — STFS display-name encoding. `StfsParser.cpp` detects UTF-8 versus UTF-16BE per file and re-encodes both to UTF-8. If a name still looks wrong, that is worth reporting rather than expected.

Unfinished downloads survive quitting Omni360 or turning the console off: the Queue is saved, and each one carries on from where it stopped the next time Omni360 starts. A paused one stays paused. Updating Omni360 restarts it, so **Update** waits until nothing in the Queue is going: pause it, stop it or let it finish. A game that comes as a compressed RAR carries on too, unless the drive is short of room: then the part it had already unpacked is downloaded again. So does a DLC pack, with the files it has already installed left alone. In some packs every file is packed as a continuation of the one before; after a restart those unpack again from the start, without downloading it again. Stopping a DLC download for good deletes what had arrived of one. A download that failed isn't retried by itself; start it again from the game's page. A homebrew app or port whose file comes down smaller than the size the Store lists isn't unpacked: its Queue row says it ended before it was all there, the part that came down is kept, and **Install** again downloads the rest. One that comes down bigger is thrown away, and **Install** again downloads it afresh.

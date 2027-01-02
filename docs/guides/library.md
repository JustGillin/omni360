# Your library

Where Omni360 puts your games, where it looks for them, and what you can do with them.

**On this page:** [Where new things go](#where-new-things-go) · [Where Omni360 looks](#where-omni360-looks) · [What counts as a game or app](#what-counts-as-a-game-or-app) · [Scanning](#scanning) · [Getting around](#getting-around) · [The Y menu](#the-y-menu) · [Multi-disc games](#multi-disc-games) · [Bringing over Aurora's library](#bringing-over-auroras-library) · [Editing settings.txt](#editing-settingstxt)

## Where new things go

**Settings → Downloads → Where new things go** has a row for each kind of thing Omni360 installs. Press **A** on one to change it. The folder doesn't have to exist yet.

| Row | Default | What goes there |
|---|---|---|
| **Games** | `Hdd1:\Content\0000000000000000` | Store downloads and disc installs |
| **Original Xbox** | with your games | Original Xbox games from the Store and from discs |
| **Arcade, DLC and updates** | the Content folder of the Games drive | Arcade and indie games, DLC, title updates |
| **Apps**, **Homebrew**, **Emulators** | `Hdd1:\Apps`, `Hdd1:\Homebrew`, `Hdd1:\Emulators` | The Store's homebrew |
| **Ports** | `Hdd1:\Ports` | The Store's ports, each with its game |

- **Arcade, DLC and updates** asks for a drive, not a folder, because the console only finds them in a drive's `Content\0000000000000000` folder.
- **With no internal hard drive**, first setup uses the drive with the most room instead.
- **Games sent from a PC** with the [PC helper](../pc-helper.md#sending-a-game-already-on-this-pc) go to the same folders.

**If your games are on more than one drive:**

- **Ask where each time** makes each Store download and disc install ask which games folder to use, and shows the free space on each. With installs set to plain folders, a game goes in that drive's `Games` folder.
- **Keep DLC and updates with their game** puts them on the same drive as the game. Add-ons for a game you play from its disc still go to the **Arcade, DLC and updates** drive, and so do Arcade games. Title updates the console keeps in its cache (the `TU_` files) are always on the hard drive.

## Where Omni360 looks

**Settings → Library → Where Omni360 looks** lists every folder that's read for your games and apps.

- **Always looked in**: every drive's **Content** folder, and every folder from **Where new things go**. You can't remove these here.
- **Add a folder** adds any other, on the hard drive, a USB drive or a memory unit, and asks what's in it: games, homebrew, apps, emulators or ports.
- **A** on a folder you added changes the page it's shown on, its scan depth or its location. **X** takes it off the list. Nothing on the drive is deleted.

**To add just one `.xex` or `.xbe`**, such as a tool in a folder of other things, highlight it in **Settings → Storage → Browse files**, press **Y → Add to Games or Apps** and pick a page. **Y → Change where it's listed** moves it, and **Y → Remove from Games** takes it off. The file stays where it is, and stays listed if you rename or move it in **Browse files**.

## What counts as a game or app

- **Installed packages**: Games on Demand, Arcade and indie games, even in folders of their own, like `Games\Xbox 360\Halo 3\...`.
- **Extracted games**: a folder with a `default.xex`. Without one, Omni360 uses the `.xex` named after the folder, the only one there, or the largest. If it starts the wrong one, use [**Start from file**](#the-y-menu).
- **Mods copied into a game's content folder**, like Rock Band 3 Deluxe. They're listed beside the original, with "(extracted)" after the name.
- **Apps**: a folder with a `default.xex` or `default.xbe`, just one other `.xex`, or one named after the folder. Add the folder that holds your apps, like `Usb0:\Apps`.

A game found twice is listed once if its folders have the same name and its `.xex` is the same size. Otherwise, such as a beta kept beside the retail game, each gets its own tile.

Omni360 can't read a USB drive the Xbox Dashboard set up as Xbox storage. Use one formatted FAT32. For exFAT and NTFS drives, see [Files and drives](files-and-drives.md#exfat-and-ntfs-usb-drives).

The library lists [up to 4096 games](../known-limitations.md#library).

## Scanning

- **Scan depth** is how many folders down to look: 0 means the folder is a game itself, 1 means games are right inside it, and so on up to 6. It's 3 unless you change it.
- **Scan when Omni360 starts** reads your folders each time. Turn it off for a quicker start with a big library, and use **Scan now** to find anything new. Games you install from the Store show up either way.

## Getting around

- **B** goes back to Home from anywhere. On Home, it opens the Exit menu.
- **LB** and **RB** move a page at a time. **LT** and **RT** jump to another letter, or another year if you sort by release date. **Back** searches by name.
- **Left** from the first column reaches the sidebar: Games, Collections, Apps, Homebrew, Emulators and Ports, once each has something in it.
- **View**, at the right end of the top row, changes how the page looks:
  - **Small**, **Medium** or **Large** tiles, or a **List**.
  - **Sort** by name, last played, date added, release date or size. Pick the same one again to reverse it.
  - **Banners on covers** and **Names on tiles** show or hide those.
  - **More games in the sidebar** lists Xbox 360, Original Xbox, Arcade and Indie games, each with its count.
  - **Sidebar on game pages** keeps the sidebar beside a game's page, or lets the page fill the screen.
- **A** starts a game, an app or a port. **X** opens its page.

## The Y menu

Press **Y** on a tile.

| Choice | What it does |
|---|---|
| **Add to collection** | Puts the game or app in a list you name, like Racing or Co-op night. **New collection** makes one. Press **Y** on a collection's name to rename or delete it. |
| **Hide** | Takes a game out of Games, Collections and Home's carousels. It stays installed, under **Hidden** at the top of Games, where **Y → Show in Games again** brings it back. |
| **Show or hide** | For apps, homebrew, emulators and ports: hides them from Home only, or everywhere. |
| **Change cover**, **background**, **logo**, **banner** | See [Covers and artwork](covers.md). |
| **Rename** | Gives a game another name. |
| **Start from file** | For an extracted 360 game with more than one `.xex`, picks the one its cover starts, such as Watch_Dogs's `game.xex`. **Automatic** goes back to `default.xex`. |
| **Discs** | Lists a multi-disc game's discs. |
| **DLC**, **Title updates**, **Trainer** | See [DLC and title updates](store.md#dlc-and-title-updates) and [Trainers](in-game.md#trainers). |
| **Details** | Where it is, its size, title ID and media ID. **Open in file manager** goes to its folder. |
| **Move to default** | Moves a game to its folder from **Where new things go**. Its saves, DLC and updates stay where they are, and still work. |

**Collections** in the sidebar shows your favourites and each collection, with games and apps together. To show a collection on Home, open **Edit Home**, pick a carousel and change **Show** to its name.

Favourites, collections, hidden games and the other choices here are kept in `GameMarks.txt` beside Omni360, so a rescan or reinstall doesn't lose them.

## Multi-disc games

A game that came on several discs is one tile, even if the discs are on different drives.

- **A** opens **Choose a disc**. Press **X** on one to make it the default, and **A** on the game starts it straight away from then on. **Y → Discs** opens the list again.
- **If two discs don't group**, give them the same name apart from **Disc 1**, **Disc 2** and so on. Omni360 goes by what each disc says about itself, and some converted copies don't say.
- **To list each disc on its own**, turn off **Settings → Library → Group multi-disc games**.

Games that only share a title ID, such as GTA IV and Episodes from Liberty City, stay separate. Omni360 tells your own copies apart by name, so if **X** opens the wrong game's page, fix the name with **Y → Rename**.

## Bringing over Aurora's library

First setup offers this, and **Settings → Library → Aurora library → Import** does it again whenever you like. The row shows when Aurora is found in `Aurora`, `Apps\Aurora` or one folder down on any drive. Aurora's own files aren't changed.

- **Covers**, for games that don't have one here yet.
- **Wallpapers**, for games you haven't given one. Pictures in Aurora's `User\Backgrounds` are copied too, to pick for Home, except DDS ones.
- **Favourites**, for any profile.
- **Recent games**, if Omni360's own list is empty.
- **Folders** from Aurora's scan paths, as the kind Aurora has them set to.
- **Title updates turned on in Aurora.** The game's other updates are set aside, where **Y → Title updates** can turn them back on. Aurora only knows about updates it has scanned for, in its **Settings → Content → Title Updates → Scan Now**.

FreeStyle Dash's library isn't read.

## Editing settings.txt

You don't need to: everything here is in Settings, which writes `settings.txt` for you.

<details>
<summary><b>The folder lines, if you'd rather edit by hand</b></summary>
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

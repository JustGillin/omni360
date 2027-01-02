# Instructions: keeping `featured.json` filled

You maintain `featured.json`, in the root of this repository. It decides which
games the Omni360 Store shows at the top of its front page (and, in a part
you leave alone, the featured homebrew). Omni360 is an
Xbox 360 app. Your job: plan the featured games for the next **12 weeks**,
week by week, then check your work with the tool.

## What the file does

```json
{
  "events": [
    { "from": "2026-10-05", "to": "2026-10-11", "label": "Gears of War: E-Day is out",
      "games": ["4D5307D5", "4D53082D", "4D5308AB", "4D530A26"] }
  ],
  "rotation": [
    ["4D5307E6", "545407D8", "4D530AA4"]
  ]
}
```

- **events**: each one is shown from its `from` date to its `to` date, both
  days included. `label` is the heading shown over the games. `games` is a
  list of 1 to 5 title IDs. The first game in the list gets the big tile.
- **rotation**: sets of 1 to 5 title IDs. These are used automatically in any
  week that has no event. Do not delete existing rotation sets; you may add
  more.
- If two events cover the same day, the one earlier in the file wins. Avoid
  overlaps.
- **homebrew**: the Featured row on the Store's Homebrew page. **Leave it
  alone** when you plan the games: see
  [Featured homebrew](#featured-homebrew) below.

## Rules (all of them are required)

1. **Never type a title ID from memory.** Every ID must come from this tool:
   ```
   python tools/featured.py search <words of the game's name>
   ```
   It prints `TITLEID  Name`. Copy the 8-character ID exactly (capital
   letters).
2. **Only Xbox 360 games.** If the search output says
   `(Original Xbox - no wallpaper, can't be featured)`, do not use that game.
3. If the search output says `(shows as "...")`, the Store will show that
   other name. Only use it if that name looks right; otherwise pick another
   game.
4. If a game is not found by the search, the Store does not have it. Do not
   use it, and do not invent an ID. Pick a related game the Store does have.
5. Each event and each rotation set has **1 to 5 games**. **3 to 5 looks
   best.** No game twice in one list.
6. Events are **one week long, Monday to Sunday**. Dates are `YYYY-MM-DD`.
7. **Labels are short**: under 40 characters. Plain English, no emoji, and
   nothing that could be read as an official Microsoft or Xbox announcement.
   Good: `Grand Theft Auto VI is out`, `Racing week`,
   `Hidden gems: puzzle games`. Bad: `XBOX OFFICIAL: GTA6 LAUNCH EVENT!!!`.
8. Keep any event that is still running or in the future. Delete events
   whose `to` date is in the past.
9. The file must stay valid JSON.

## How to plan the 12 weeks

**Step 1: big releases come first.** Look up the release dates of big new
games coming out in the next 12 weeks, on any platform: for example a new
Grand Theft Auto, Fable, Call of Duty, Halo, Gears of War, Forza, Battlefield,
Assassin's Creed, Elder Scrolls or Fallout. Only use a date you found from a
reliable source (the publisher, or a major games news site). If a date is
only rumoured, skip it.

For each confirmed release, make an event for the week (Monday to Sunday)
that contains the release day. Feature the **older games in that series that
the Store has**, for example:

- a new Grand Theft Auto: search `grand theft auto`, use GTA V, San Andreas
  and Episodes from Liberty City
- a new Fable: search `fable`
- a new Call of Duty: search `call of duty`, `modern warfare`, `black ops`

Label it `<Game name> is out`, or `<Game name> is out this week` if it comes
out mid-week. If a series has no 360 games in the Store, fill that week with
a theme instead (step 2), for example `Open worlds` for an open-world game.

**Step 2: every other week gets a theme.** Make an event for each week that
is still empty, with a theme. Vary them, and don't repeat a theme within the
12 weeks. Ideas:

- By genre: `Shooters`, `Racing`, `Puzzle games`, `Fighting games`,
  `Role-playing games`, `Platformers`, `Sports`, `Strategy`, `Horror`
- Hidden gems: good games that were less popular, for example
  `Hidden gems: action`, `Hidden gems: puzzle games`
- Collections: `Rare on the Xbox 360`, `BioWare's best`, `Halo`, `Couch co-op`
- Seasons and dates: `Spooky games` in the week of Oct 31,
  `Winter games` in December

For each theme, first think of 6 to 10 Xbox 360 games that fit it, by name.
`search` only matches game names, never genres: `search puzzle` finds
nothing, but `search portal`, `search catherine` or `search tetris` do.
Search each name, keep the ones the Store has, and use 3 to 5 of them.
Expect misses: the Store has disc games only, so Xbox Live Arcade games
(Braid, Limbo, Castle Crashers and so on) are never found. If you aren't
sure what genre a game is, don't use it.

## Check your work

After editing, run:

```
python tools/featured.py check --art
```

It must say `0 error(s)`. Fix every `ERROR` and run it again. Warnings are
allowed, but read them. Then spot-check a few weeks:

```
python tools/featured.py show 2026-11-02
```

This prints exactly what the Store will show that day.

## When you finish

Report a short table: each week's dates, its label, and its games by name.
Then list any big releases you found but could not feature, and why.

## Featured homebrew

The same file lists the homebrew shown in the **Featured** row of the Store's
**Homebrew** page. These are added by the maintainer, **only for creators who
have said yes to it**. Never add, remove or reorder one while planning games.

```json
"homebrew": [
  { "name": "Tube360", "author": "revive360", "repo": "revive360/tube360",
    "asset": "-xbox360.zip", "folder": "Tube360", "kind": "app",
    "description": "YouTube on the Xbox 360..." }
]
```

- **repo**: the GitHub repository, `owner/name`. Omni360 installs its
  **latest release**, so a new version needs no change here. The Releases
  workflow looks every release up each hour (`releases.json` on the
  `store-data` branch) and when `featured.json` changes, so a new version
  appears in the Store within the hour.
- **asset**: how the name of the release's file ends. It must match exactly
  one `.zip` or `.7z` file with the whole app in it, in one folder or none.
  Pick an ending that stays the same from release to release. Where two files
  end the same, one `*` gives how it starts too: `Dusklight-Xbox360-*.zip`.
- **folder**: the folder it installs as, under **Apps**, **Homebrew** or
  **Emulators**, chosen by **kind** (`app`, `homebrew` or `emulator`). Use the
  folder name the creator's own install steps use, so a copy someone already
  has is shown as installed.
- **description**: plain words about what it does and what it needs. Include
  anything a user should know before installing: an account it needs, data
  it sends.
- Up to 64 with the ports below (apps before 0.42 read the first 24), in
  the file's order: the first five as large tiles with wallpapers, the rest
  in a row under them. On the Ports page the first five ports are featured
  the same way, and under them every port, those five too, is in a grid
  A to Z by name, so a port's place in the file only decides whether it's
  featured.
- **Art:** each needs a wallpaper and a cover in `art/homebrew/`, or its
  tile is plain. Make them with `python tools/homebrew_art.py make <folder>
  --icon icon.png` (add `--wallpaper` for a 16:9 picture of its own), then
  `python tools/homebrew_art.py check`.

### Ports

`ports` is the Store's **Ports** page: games rebuilt to run on the Xbox 360,
each installed with the game it plays. Its entries are the homebrew's, with
no **kind**, plus:

```json
"ports": [
  { "name": "GoldenEye 007", "author": "SrPereira117",
    "repo": "SrPereira117/ProjectMidas-360", "asset": ".zip",
    "unpack": "ProjectMidas360", "folder": "GoldenEye 007",
    "description": "...",
    "game": { "name": "GoldenEye 007 (USA)",
              "url": "https://archive.org/download/No-Intro_N64_Collection/mnt/user/ROMS/Nintendo/N64/GoldenEye%20007%20%28USA%29.zip",
              "take": ".z64", "save_as": "goldeneye.z64",
              "size": 12582912, "crc": "B6330846", "zip_size": 10773748 } }
]
```

- **folder**: the game's name, which the **Ports** page shows it as. It can
  differ from the port's own folder.
- A port kept on Internet Archive rather than GitHub gives **url** instead of
  **repo** and **asset**: its `.zip` or `.7z`, URL-encoded, under
  `https://archive.org/download/`, with **version**, **date**
  (`YYYY-MM-DD`) and **size** in bytes, as the file itself has nothing to
  ask. Omni360 0.41.0 and older leave such an entry out.
- **game** can be left out for a port that comes with its game's files
  (Tomb Raider on OpenLara). For a game of several files, **game** is a list
  of up to eight objects like the one above, fetched in order, the first
  giving the **name** (Killer Instinct's two MAME zips and two `.chd`
  discs). Omni360 0.45.0 and older read four, and leave out a port with more
  (Ridge Racer Collection's six). Omni360 0.42.0 and older leave a port with a list out, so a port
  those versions can't install (one with a `save_as` in a folder) gives a
  list of one.
- **xex**: optional, the `.xex` to start when the port has several (see
  [PC ports](#pc-ports)).
- **unpack**: the folder inside the release's zip or `.7z` that is the port:
  its contents go straight into **folder**, and files beside it (a
  `README.txt` at the top) are left out. Left out, it's **folder**. Ending in
  `*`, it's the first folder whose name starts with the rest, for a zip whose
  folder carries its version (`batrider360_*` for `batrider360_v0.43`); apps
  before 0.46 leave such a port out. A release that is a bare `.xex` (Majora's Mask 360) is
  saved into the folder as it is.
- **files**: in place of **asset**, for a port released as loose files
  rather than one archive: a list of up to four file names, fetched in that
  order and each saved into **folder** as it is. Each comes from the newest
  of the repo's ten newest releases (pre-releases left out) that has a file
  of that exact name, for a maker who puts only what changed in each
  release, as Plants vs. Zombies 2 does:
  `"files": ["data.pak", "textures.pak", "audio.pak", "default.xex"]`. No
  **unpack**, **url** or **asset** with it. The Releases workflow leaves
  such a port to the console, which asks GitHub for the list of releases.
  Omni360 0.45.0 and older leave it out, as it has no **asset**.
- **game.url**: Internet Archive's zip of the game, or the game's own file
  (ending in the first type in **take**, and with a **save_as**),
  URL-encoded, under `https://archive.org/download/`. Nothing else is
  accepted: the user's Internet Archive keys go with it. Check what the zip
  holds before adding it: Redump sets often keep GameCube discs as `.rvz`,
  which a port wanting an `.iso` can't read.
- **game.take**: which files to take out of the zip, by type: `.z64`, `.iso`,
  or `.bin;.cue`. They land in the port's folder. `.zip` keeps the zip
  itself, unopened, for a port that reads a MAME set (Sega Rally's
  `srallyc.zip`); give it a **save_as**.
- **game.save_as**: the name the first type's file is given. Needed when the
  port looks for one name (`dusklight.iso`), and when the zip's name is
  longer than the 42 characters the drive allows. Left out, files keep their
  own names (a `.cue` names its `.bin`). A file that isn't a zip to open (a
  bare `.iso` or `.chd`, or a `take` of `.zip`) can go in one folder of the
  port's: `"roms\\vf.zip"`, which is made if it isn't there.
- **game.size** and **game.crc**: the first type's file's size in bytes and
  its CRC-32, as the zip records them: the version the port needs. A
  different one fails with "It isn't the version of the game needed". Give
  the CRC where the port wants one release (the US v1.0, say); the size alone
  where only the size is known. `python -c "import zipfile;
  [print(i.filename, i.file_size, '%08X' % i.CRC) for i in zipfile.ZipFile('x.zip').infolist()]"`
  prints both.
- **game.zip_size**: the zip's size (or the file's, when it isn't a zip),
  shown in the details and used for the space check. A file that isn't a zip
  is checked by **size** alone, as it comes down.
- **Art:** from the LaunchBox Games Database (`tools/cache/launchbox-metadata.zip`,
  the game on its own platform): North America's **Box - Front** for the
  cover and a **Fanart - Background** for the wallpaper.
  `python tools/homebrew_art.py make <folder> --box box.jpg --wallpaper fanart.jpg`
  keeps the whole box on the cover, wide or tall. Put the two images'
  addresses in the folder's `source.txt` rather than the files themselves.

### PC ports

`pc_ports`, in `ports.json` beside `featured.json`, is ports made on a PC from the user's own copy of the game, by a
converter, an installer or a build its maker provides (God of War
Collection, Isaac, GTA 2's converter). They're on the **Ports** page with a
**PC REQUIRED** pill, and **A** shows their steps instead of **Install**.
The entries are the ports', with no **game**, **url** or **unpack**, plus:

```json
"pc_ports": [
  { "name": "Grand Theft Auto 2", "author": "MDashK",
    "repo": "MDashK/Grand-Theft-Auto-2-Recompiled", "asset": "GTA2_X360.zip",
    "installs": true, "unpack": "Xbox360", "folder": "Grand Theft Auto 2",
    "description": "...",
    "pc_steps": "1. On a Windows PC ...\n2. Run Converter\\Gta2Conv.exe ...\n3. Copy ..." }
]
```

- **pc_steps**: what to do on the PC, a line a step (`\n` between them),
  999 bytes at most. Name the files and buttons as the port's README does,
  and point to "the port's GitHub page" for a long build guide. The details
  then say where the folder goes: `Ports\<folder>`, so the steps needn't.
- **asset**: optional, and only for the version and date the details show,
  unless the entry **installs**.
- **installs**: `true` where the release has a console part Omni360 can
  install as any port's (GTA 2's `Xbox360` folder, Balatro's `balatro360`),
  with **unpack** if it's one folder of the zip; **pc_steps** then say what
  to add to it from the user's copy. Leave it out where the release is only
  a PC tool or the `.xex` has to be built.
- **usb**: `true` for a port that plays from the USB drive its steps make
  rather than from **Ports** (Halo 360 FPS's installer writes the game to a
  drive). The details then say to start it from there, instead of where to
  copy its folder. Not with **installs**.
- **xex**: for a port whose folder has several `.xex` files and none is
  `default.xex` (Deus Ex's `DXLauncher.xex` beside its larger
  `DXEngine.xex`, Ibara's four), the one to start. Install writes it into
  the folder as `Omni360-xex.txt`, which the library reads before its usual
  choice (the one named after the folder, else the only one, else the
  largest). Any port in `ports` can have one too.
- Omni360 0.45.0 and older don't read `pc_ports`, and leave out anything past
  the first 64 homebrew and ports.

**Why two files.** Omni360 0.45.0 and older fetch `featured.json` into 64 KB,
and when it's any bigger they keep the copy they had: the Store stops
changing on every console (it did for ten hours on 2026-12-29). So
`pc_ports` and `listed_ports`, which those apps never read, are in
`ports.json`, and `featured.json` stays under 60 KB, which
`python tools/featured.py check` enforces.

### Ports with no release

`listed_ports`, also in `ports.json`, is every other port: one whose maker hasn't posted a build
(only its source, or progress posts). They're on the **Ports** page with a
grey **NO RELEASE** pill, so the Store lists every port there is, and **A**
shows what it is and where to follow it.

```json
"listed_ports": [
  { "name": "F-Zero X", "author": "Matherzinho",
    "repo": "Matherzinho/F-Zero-X---Xbox-360-port", "folder": "F-Zero X",
    "description": "...",
    "page": "https://github.com/Matherzinho/F-Zero-X---Xbox-360-port" }
]
```

- **page**: the maker's own page, `https://`: their GitHub repo, their
  Internet Archive item, their itch.io page (for a port downloaded there, which
  the console can't fetch), their Game Jolt page, or their own post on Reddit
  or Facebook or video on YouTube (check the channel is the maker's). With
  both a **repo** and a **page**, the page is the one shown. Never a repost (Tokyo Games'
  MediaFire copies and the like): it can't be checked against the maker's
  build, and it may carry game data the maker asks not to share. A repost
  can be a **copy** instead, below, which says what it is.
- **repo**: optional. With one, the finder looks at the repo on every run,
  and the Port candidates issue says when it has a release, to move it to
  `ports` or `pc_ports`.
- No **asset**, **game**, **url**, **unpack** or **pc_steps**.
- **copy**: optional, for a port someone other than its maker has built and
  shares, behind link shorteners (Tokyo Games'). The Store gives it a blue
  UNOFFICIAL pill in place of NO RELEASE, says in **About** that it isn't an
  official release, and gives it
  **Get it from** *by*: the person gets through the shorteners in a browser,
  downloads the file, and sends it to the console from the page its QR code
  opens (MediaFire doesn't let the console download it). Nothing is hosted,
  and the direct link is never put in this file: that would skip the
  shorteners the site is paid by.
  - **by**: who built it, up to 31 bytes: `"Tokyo Games"`.
  - **post**: their page for it, `https://`, which the phone opens.
  - **unpack**: optional, the folder in the zip that is the port, which may
    end in `*` for a name that starts so (`"Hollow Knight PT-BR*"`). Without
    one, the console takes the folder of the zip's shallowest `default.xex`
    (or other `.xex`, not a `.dll.xex`). Either way the rest of the zip
    (their readme, banner and links) is left out. A `.7z` is unpacked whole.
  - **note**: what to know first, added to **About**: `"Its text is in
    Brazilian Portuguese."`
  - **game** and **xex**: optional, as a port's own (see [Ports](#ports)),
    for a copy that leaves out the game it plays: Pokémon Stadium's copy
    wants the user's US v1.0 ROM beside it as `pokestadium.us.1.0.z64`, so
    its **game** fetches that from Internet Archive once the copy is in, and
    the port isn't installed until it is. Check the copy's readme for what
    it needs: a recompiled port started without its ROM can hang.
  Only `.zip` and `.7z` files up to 4 GB are taken: a `.rar` isn't.

  ```json
  "copy": { "by": "Tokyo Games",
            "post": "https://www.tokyogamesrgh.com/post/hollow-knight-...",
            "note": "Its text is in Brazilian Portuguese." }
  ```

  Pair a copy with its port by the maker Tokyo's post credits: Tokyo
  sometimes has two ports of one game.
- Art as for any port.

After changing `ports`, `pc_ports` or `listed_ports`, run
`python tools/make_ports_page.py`, which writes [docs/ports.md](ports.md),
the public list of them all. The Docs workflow fails if the page is out of
date.

**Finding new ports.** `tools/find_ports.py` searches GitHub and Internet
Archive (and Reddit's r/360hacks and r/x360ports, given a Reddit app key) for
ports, reads Tokyo Games' new posts for who made each one, looks
through every repo of the makers already in this file, and
sorts what it finds by each one's latest release or upload: **Ready to add** has a `.xex` and needs nothing
done on a PC, **Needs a PC step** has a `.xex`, or a release that builds one,
but its README or release notes ask for something run on a PC first (God of
War Collection's installer builds the game on a PC), **No console build yet** is a port with no `.xex` released,
**On Tokyo Games** is their posts nobody has looked at yet, for a **copy**,
and **Homebrew, apps and tools** isn't a game. The PC-step guess comes from
the README's wording, so read the quote it shows. The Port candidates
workflow runs it daily and keeps the **Port candidates** issue up to date,
commenting when new ones turn up. A lead that's been looked at and isn't
wanted goes in `tools/data/ports-seen.txt`, so it stops being listed, and a
Tokyo Games post goes in `tools/data/tokyo-seen.txt`; ports
already in this file are skipped by themselves.

Check with `python tools/featured.py check --releases`, which asks GitHub for
each one's latest release and prints the file it would install. To try a
change on a console before it's on GitHub, copy the file to
`game:\Store\featured-test.json`: while it's there, Omni360 reads it instead
of GitHub's.

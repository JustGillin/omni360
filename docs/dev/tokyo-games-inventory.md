# Tokyo Games inventory (2026-12-28)

A working note, not kept current. Tokyo Games (tokyogamesrgh.com) lists 133
Xbox 360 ports as blog posts (`blog-posts-sitemap.xml`, slugs matching
`port`). Each post's **Créditos** block names who made the port; "DIHH'Z" /
"Dih'zz" is the uploader, never the maker. Their downloads are MediaFire
reposts, so the Store links the maker's own page only, and a port whose maker
has no page of their own isn't added.

At the start, featured.json had 47 of them. This note covers the other 86.

## Added in 10d6c11 (batch 1: the maker's page linked from Tokyo)

- **ports** (all in the release): Among Us, Flappy Bird, Mombo Quest (demo),
  Red Ball, 360Sweeper (Tokyo's "Campo Minado").
- **pc_ports that install**: Ace Driver Collection, Daytona USA Deluxe,
  Deltarune (Butterscotch), Heretic, Witchaven, Strife, Re-Volt (RVGL),
  Capcom vs. SNK 2, Sonic 1 Forever, Sonic 3 A.I.R., Armed Police Batrider,
  Five Nights at Freddy's (Recomp).
- **pc_ports made on a PC**: Paprium (a .rar), Sonic 2 Absolute (its .bat
  builds the folder).
- **listed_ports** (no release): God of War: Ghost of Sparta, God of War:
  Chains of Olympus, The Punisher, New Super Mario Bros. 2, Midnight Club 3:
  DUB Edition Remix, Diddy Kong Racing, Pokémon Stadium.

## Added in batch 2

The user agreed (2026-12-28) that a maker's own Reddit post or itch.io page
counts as their page for a NO RELEASE entry. Reddit refuses anonymous reads,
so the Reddit posts' authors weren't checked: the makers are as Tokyo credits
them.

- **ports**: Sonic Robo Blast 2, 360rdle.
- **pc_ports that install**: Quake III Arena (ioQuake360), Sega Rally
  Championship (PC), Hexen.
- **pc_ports made on a PC**: 3D Pinball Space Cadet (its creator script).
- **listed_ports, Reddit**: Doki Doki Literature Club, Rogue Legacy,
  Carmageddon, GTA Classics Collection, Tricky Towers, Celeste, Hotline Miami.
- **listed_ports, itch.io**: Bounce Tales HD, Supra Mayro Kratt, Granny: LE,
  Baldi's Basics Classic Remastered, Bendy and the Ink Machine.
- **listed_ports, GitHub**: Luigi's Mansion (GameCube), Desert/Jungle/Urban
  Strike, Super Mario Strikers, Jet Set Radio Future, Mario Kart: Double Dash!!,
  Mario Kart 7, Super Mario 3D Land, Shadow of the Colossus, Bloody Roar
  Extreme, Killer Instinct (UltraCombo), Ocarina of Time (Ship of Harkinian),
  Majora's Mask (2 Ship 2 Harkinian).

Still open: Cube Master and Gunzle (Reddit only, no art reachable), Stardew
Valley (pidiotto: no post link), Gold Clicker (its release has cacert.pem and
update.json beside default.xex: does it need them?), Super Mario 64 HD (a .7z,
not looked in), OpenWheels and wiidash360, Team Arena and OpenArena
(OpenArena needs `game.take` into `baseoa\`), MDashK/sonic-chaos-demo (a fan
demo, PC step), David2dev-svg/vsimpostor-x360 (a bare default.xex, no
README), and Limp1707/Chess360 (homebrew, not a port: Homebrew page only with
the maker's yes). Doom 64, Wave Race 64 and Wind Waker's repos are empty.

## Added in batch 3 (2026-12-29)

- **ports**: OpenWheels (Happy Wheels; radmanplays's Xbox 360 build of
  officialmelon's remake, with the game's files), WiiDash 360 (Geometry Dash;
  "slop port", its README says never built, but the release has a .xex).
  Both installed on the console with b885. OpenWheels loses 57 files whose
  names are over the drive's 42 characters (character and vehicle sprites).
  Both launched from the Ports library the same day: WiiDash plays Stereo
  Madness; OpenWheels reaches the menu, character select and level 1 with
  Business Guy. Other characters weren't tried.
- **pc_ports that install**: Quake III: Team Arena and OpenArena
  (ioQuake360's `_ta` and `_oa` builds). OpenArena's `baseoa` comes from
  openarena.ws on a PC, as `game.take` can't fill a sub-folder.
- **pc_ports made on a PC**: Super Mario 64 HD (Anes223HD's HD texture
  patcher; its .7z carries the sm64.xex it patches).
- Not added: Gold Clicker (pl5492802-tech/gold-click) is an original clicker
  that updates itself from update.json, so homebrew, not a port: the
  Homebrew page only, with its maker's yes.

## Batch 5 (2026-12-29)

The user agreed that a maker's YouTube video, Game Jolt page or Facebook post
counts as their page too. Each YouTube channel was checked with YouTube's
oEmbed (the channel is the credited maker's), and Game Jolt's API names
Louisfe14 as Slendytubbies 360's developer. The Facebook group post needs a
sign-in, so it's as Tokyo credits it.

- **listed_ports**: Power Instinct 2 (channel "Arlen Rodrigues", Tokyo's
  NELRA PORTS / Nelra Rodrigues), Pokémon Type: Wild, Hollow Knight,
  SuperTuxKart, Doom 64 and Counter-Strike 1.6 (both keep their empty repos
  for the finder; the page shown is the video), Slither.io (MathuwsGamerMW),
  Slendytubbies (Game Jolt), Run and Gun (Facebook).
- Pokémon Type: Wild and Run and Gun have no LaunchBox art: their tiles show
  the name.

That leaves Parasite Eve HD, Fallout, Super Mario 64 Split Screen, Street
Chaves, Stardew Valley, Cube Master and Gunzle with no page of their maker's
found, and Sonic.exe and Subway Surfers with no credits.

## Batch 4 (2026-12-29)

Tokyo's sitemap had no new ports since the survey (its 21 new posts that
match `port` are retail games: "sports", Portal, Motorsport).

- **pc_ports that install**: Sonic Mania (UncreativeXenon's RSDKv5
  decompilation, `RSDKv5_v0_1_3.zip`: `Shaders\` and `RSDKv5.xex` at the top;
  the user adds `Data.rsdk`). Not installed on the console.
- **pc_ports made on a PC**: gMod 360 (sebbz360: gManager.exe builds a Garry's
  Mod-style sandbox from your own Orange Box and its TU5).
- **Already on the Homebrew page** (the ConsoleMods repo), so not added as
  ports: Beats of Rage, Pac-Man Colors, Flashback (Reminiscene360), Super
  Mario War, A Little More Intense Snake, Bermuda Syndrome (xBermuda360).
- **Not ports**: Perfil360 Horizon (ZenithUzu: a profile editor and
  achievement unlocker, homebrew), Gold Clicker.
- Matherzinho's new repos (Barnyard, NSMBW, Alien Trilogy, Batman & Robin,
  GTA LCS, AvP) were already listed by the daily finder. Doom 64, Wave Race
  64, Wind Waker, Gunzle-360 and CS-1.6 are still empty repos.
- **Still without a page we accept**: Power Instinct 2, Pokémon Type Wild,
  Hollow Knight, SuperTuxKart, Doom 64 and Counter-Strike 1.6 (YouTube),
  Slendytubbies (Game Jolt), Run and Gun (Facebook), Parasite Eve HD
  (XeCrippy: no GitHub user, and xecrippy.github.io is a 404), Fallout
  (Karoless: GitHub has nothing of theirs), Super Mario 64 Split Screen
  (ZenithUzu: no repo), Street Chaves (BOXXY: no post link), Stardew Valley
  (pidiotto: no post link), Cube Master and Gunzle (Reddit, no art),
  Slither.io (MW, YouTube), Sonic.exe and Subway Surfers (no credits).

## Batch 6 (2027-01-01)

Nine new ports since batch 5. `tools/find_ports.py` reads the site's list of
posts from now on, so new ones turn up in the Port candidates issue.

- **listed_ports with a copy**: Mario Kart Wii, Super Mario Galaxy, Super
  Mario Galaxy 2, Donkey Kong Country Returns (all EduDicaseGameplay). Shadow
  of the Colossus was listed already and now has its copy.
- **listed_ports without one**: Overcooked (ivysGabriel; GZEE-SCRIPTS-DEV has
  an updated build) and The Henry Stickmin Collection (PixelMaskNewPortsDev,
  Reddit; the short link Tokyo credits, not opened). Both are still on sale,
  and Overcooked's release was seen to hold the whole game.
- **pc_ports**: Vector (Hentxy7).
- **Not added**: Soul Knight (Kaio Tomaz: no page of theirs found yet).

Added the same day, not from Tokyo: The Minish Cap (**ports**), Sega Rally 2,
Pixel Gun 360, Blue Archive Mario 64 Co-op and Magic Knight Rayearth
(**pc_ports**), Tenchu and Kandidatos Kart (**listed_ports**). Left out:
valenzer17's Super Mario Bros. 3 (its zip is an NES emulator's filters beside
smb3.nes), Vtgamer998's Budokai Tenkaichi 3 (its page says it isn't finished)
and Chess360 (homebrew).

## Found for batch 2 (as first surveyed)

Finder verdicts from `tools/find_ports.py --repo` (with the rule fixes below).

**Ready (a release with a .xex)**

| Port | Repo | Notes |
|---|---|---|
| Quake III Arena / Team Arena / OpenArena | Mayo1970/ioQuake360 | three bare .xex assets. Q3A and TA: pc_port with your own paks in `baseq3\` (and `missionpack\`). OpenArena's data is free (IA `openarena-0.8.8`, `openarena-0.8.8.zip`, 425 MB) but has to land in `baseoa\`: `game.take` can't put zipped files in a sub-folder yet |
| Sega Rally Championship (PC) | MDashK/SegaRallyChampionshipPC | `SegaRallyChPC_X360.zip`, unpack `Xbox360`; RallyConv.exe on a PC makes the data from your CD, copied beside default.xex. Not the same port as wanszai's |
| Super Mario 64 HD | Anes223HD/Super-Mario-64-HD-Xbox360 | `Sm64.Github.7z`, contents not checked; HD textures on ConfusionRS's port |
| Wordle (360rdle) | radmanplays/360rdle | bare `360rdle.xex`, nightly tags |
| Pinball (Space Cadet) | glasscleaner0/Pinball-Port-Creator | `payload/default.xex` inside the zip; the name says it makes the port from your own files: check |
| Gold Clicker | pl5492802-tech/gold-click | bare default.xex + cacert.pem, update.json; no README |
| Sonic Robo Blast 2 | friendly-neighbor-92/SRB2-Xbox360 | "slop port"; `SRB2-360/SRB2-Xbox360.xex` |
| Happy Wheels (OpenWheels) | radmanplays/OpenWheels | `Openwheels-Xbox360-Packaged.zip`, `OpenWheelsXboxGame.xex` + 322 png / 309 ogg in `assets\`: maybe whole, though the README says no game assets are included. Check |
| Geometry Dash (WiiDash 360) | friendly-neighbor-92/wiidash360 | "slop port", README says never built with the XDK. Questionable |

**No release yet (listed_ports candidates)**

| Port | Repo |
|---|---|
| Luigi's Mansion (GameCube) | EduDicaseGameplay/LuigisMansion-X360 |
| Desert / Jungle / Urban Strike | EduDicaseGameplay/StrikeTrilogy-X360 |
| Super Mario Strikers | EduDicaseGameplay/SuperMarioStrikers-X360 |
| Jet Set Radio Future | EduDicaseGameplay/JetSetRadioFuture-X360 |
| Mario Kart: Double Dash!! | EduDicaseGameplay/MarioKartDoubleDash-X360 (not on Tokyo) |
| Mario Kart 7 | EduDicaseGameplay/MarioKart7-X360 (not on Tokyo) |
| Super Mario 3D Land | EduDicaseGameplay/SuperMario3DLand-X360 (not on Tokyo) |
| Shadow of the Colossus | EduDicaseGameplay/ShadowOfTheColossus-X360 (not on Tokyo) |
| Bloody Roar Extreme | EduDicaseGameplay/BloodyRoarExtreme-X360 (not on Tokyo) |
| Killer Instinct (UltraCombo) | EduDicaseGameplay/KI-X360: a second KI port, KI 1 only; we list Matherzinho/Killer-Box-360 (KI 1 and 2) |
| Doom 64 | Matherzinho/Doom-64---Xbox-360-Port |
| Wave Race 64 | Matherzinho/Wave-Race-64---Xbox-360-Port (not on Tokyo) |
| The Wind Waker | Matherzinho/Wind-Waker---Xbox-360-Port (not on Tokyo) |
| Ocarina of Time (Ship of Harkinian) | Matherzinho/Zelda-Ocarina-of-Time-HD---Xbox-360 (a second OoT port: name it apart from 3Shipsty) |
| Majora's Mask (2 Ship 2 Harkinian) | Matherzinho/Zelda-Majoras-Mask-HD---Xbox-360 (likewise) |
| Super Smash Bros. 64 / Star Fox 64 | Matherzinho/...: patch repos for ports we already have; probably skip |
| Perfil360 Horizon | ZenithUzu/Perfil360-Horizon-Xbox360-port: unclear what it is |

**Makers named, but no page of their own to link** (Tokyo credits; GitHub
has nothing): Doki Doki Literature Club (Bunzo Bunny, Reddit post), Power
Instinct 2 (NELRA PORTS, YouTube), Parasite Eve HD (XeCrippy: no GitHub user
by that name), Rogue Legacy (zZDubstepZz, Reddit), Carmageddon and GTA
Classics Collection and Street Chaves (BOXXY, Reddit), Pokémon Type Wild
(Kaio Tomaz, YouTube), Hollow Knight (FaireGodis, YouTube; FireGodis's repo
says no port exists), Fallout (Karoless), Tricky Towers (Same-Scale-666,
Reddit), Super Mario 64 Split Screen (ZenithUzu: no repo), Run and Gun
(Victor GalMa, Facebook), Stardew Valley (pidiotto, Reddit), Bermuda
Syndrome (A600), A Little More Intense Snake and Pac-Man Colors (Gunz4Hire,
Digiex), SuperTuxKart (Savepoint-Studios, YouTube; duck-dev781's repo is a
different, early project), Cube Master (r98_h, Reddit), Flashback (MagicSeb,
an old libxenon port), Celeste (bromurokkk, Reddit), Gunzle (Shaolin, Reddit;
ShaolindoDev/Gunzle-360 is empty), Slendytubbies (Louisfe14, Game Jolt), Super
Mario War (Cancerous1), Hotline Miami (Charliebear31, Reddit), Counter-Strike
1.6 (DevIshimura/CS-1.6-XBOX-360-: empty), Sonic Mania (UncreativeXenon),
Beats of Rage (Senile Team), Slither.io (MW). Reddit posts could be a maker's
page: the Ports rule is "the maker's own page", so a maker's own post may do.
Ask.

**itch.io makers** (a page of their own, no download the console can fetch):
Bounce Tales HD (DevPolarex), Supra Mayro Kratt (Chromeno), Granny Legacy
Edition (zec2235), Baldi's Remastered and Bendy (Golden Monkey Productions).
They could be listed_ports linking itch.io, if the user wants.

**Left out**: God of War: Betrayal (samioan's is a Windows port; BOXXY's 360
build has no page), gMod360 (its releases are a gManager zip: look again),
Garena Free Fire, Fortnite, Minecraft Java and Gorilla Tag (repacks, no
maker), Subway Surfers, Sonic.exe and Quake III's Tokyo post (no credits).

## Finder fixes found on the way

`tools/find_ports.py` called 18 real ports tools: "Double Dash", "not an
emulator", "1-4 player", "with the Xbox 360 SDK", "no game files included"
matched its tool words, and repos with no README failed the console test even
when their name says Xbox 360. Fixed beside the rules (`NOT_A_TOOL`,
`NATIVE_PORT`, a console test that also reads the name).

# Making a theme

A theme is a whole look for Omni360: colours, Home's carousel and widgets,
background, wallpapers, fonts, sounds and controller buttons. It
is one folder in `game:\Themes` (over FTP, `/Game/Themes`). Settings > Home >
Theme lists every folder there that has a `theme.txt`.

The easiest start is to build the look on the console in Edit Home, then
choose **Save as a theme** when you leave. That writes the folder for you,
with a preview picture taken from Home; add more wallpapers, fonts or sounds
to it afterwards. In Edit Home's panels, a row with a small **A** beside
its value opens more when you press **A**: a colour picker, the icon picker,
a list to pick from, or the keyboard. Every panel is in sections that fold
away: **A** on a section's name shows or hides its rows (**Right** shows,
**Left** hides), and only the first starts open. The **Screen** panel (**Y**)
has Widgets, Tiles, Background, Effects, Style, Colours, Focus and Edges; a
carousel's starts with Games shown; a tile's has Tile, Look and Pages; a
widget's has Options, Size, Colours and Pages (the Pages widget adds Buttons
shown and Icons). Reset and the buttons that add or remove a widget stay
below the sections.

To share it, open the theme on the Themes page and press **Y Share**: scan
the QR code with your phone (or open the address on a PC) to get its zip,
then submit it to the Theme Store from there. See
[theme-store.md](theme-store.md) for how submissions are checked.

## Each profile's own look

Each Xbox profile keeps its own look: the theme in use, its colours, Home's layout from **Edit Home**, the fonts, the sounds and Home's wallpaper. Pick a theme or change Home while you're signed in, and it's yours alone. When someone else signs in, through **Profile → Switch profile**, **Who's playing today?** or the Guide, Home changes to their look within a moment, with no restart. Signed back in, your own look returns, after a restart of Omni360 too.

The look belongs to whoever is signed in on the first controller, the same profile Home's profile picture shows. With nobody signed in, Omni360 uses the console's own look, as it always has. A profile Omni360 hasn't seen before starts with a copy of that look and its wallpaper, so nothing changes until they change it.

Shared by everyone:

- The themes themselves. A theme one person installs is in everyone's list, but it's only in use for whoever picks it.
- Your games folders, what Home's row shows, what **B** on Home does, and every other setting that isn't part of the look.

Each profile's look is kept in `settings.txt` as `profile-look-<profile ID>:` lines, and its wallpaper in `Wallpapers\Profiles\<profile ID>\`. Keep both when you back up Omni360's folder. The files in `Wallpapers\` itself are the look's wallpaper with nobody signed in. Older versions of Omni360 ignore the profile lines and use the console's own look.

## The folder

```
Themes\Gears of War\
  theme.txt               the manifest (below)
  preview.png             the picture the Themes page shows (or .jpg), 16:9 -
                          Save as a theme takes one; without one the page
                          shows the theme's wallpaper. The Theme Store needs one
  Wallpapers\  Ashes.jpg  Embers.png ...
  Fonts\       BlackOpsOne-Regular.ttf  BlackOpsOne-Bold.ttf ...
  Sounds\      Gears\  move.wav select.wav back.wav page.wav ...
               Quiet\  move.wav ...
  Buttons\     Gunmetal.png ...
  Images\      Cog.png ...
  Videos\      Lancer.wmv ...
```

Omni360's icons - the page buttons', the sidebar's, the tiles' - are all
[Phosphor](https://phosphoricons.com)'s now, drawn in the theme's text
colours, in one of its weights: `home-icon-weight:` `light`, `regular`
(the default), `bold` or `fill` (**Edit Home → Screen → Style → Icons**). Themes made before then may have an `Icons\` folder and a
`home-icons:` line; both are ignored.

Each page button can have an icon of its own: in the Pages widget's panel,
the **Icons** section has a row for each button that's shown. **A** opens the
icon picker, and **left** or **right** puts the button's own icon back. They're
saved by the button's action, `home-pages-icons: games=ph:trophy
store=ph:shopping-cart` (`home-pages-icons-2:` for a second Pages widget).

Every folder can hold as many as you like. `theme.txt` says which one the
theme **starts with**; the others are alternates people can switch to:

| Folder | Holds | Switch in |
| --- | --- | --- |
| `Wallpapers\` | PNG or JPEG, ideally 1280x720 or 1920x1080 | Settings > Home > Wallpaper, **Theme** tab |
| `Fonts\` | TrueType `.ttf`, for the font and, if you like, a second one for headings. A bold is found by name beside the regular: `Name-Regular.ttf` + `Name-Bold.ttf` or `Name-SemiBold.ttf`. Without one, the regular is used for bold too. To share the theme, the font must be free to share - Google Fonts' (SIL Open Font License or Apache) are; Windows' own, like Segoe UI, aren't. In Russian, a font without Cyrillic letters is drawn in Open Sans instead. | Edit Home > Style > Font, Headings font |
| `Sounds\<set>\` | one folder per sound set, WAV files named below | Edit Home > Style > Sounds |
| `Buttons\` | a 256x256 PNG laid out like the built-in button atlas (`tools/make_skin_sample.py` makes a template) | Edit Home > Style > Controller buttons |
| `Images\` | PNG or JPEG for the Image widget and the tiles' pictures, up to 512 px a side | Edit Home > Image widget, a tile's **Picture** and **Background picture** |
| `Videos\` | startup videos: WMV9 with a sound track, made by `tools/make_startup_video.ps1` ([how to make one](guides/startup-and-sound.md#your-own-startup-video)). They count toward the Theme Store's 20 MB: 12 seconds at the script's 4 Mb/s came to 6 MB. Picking one doesn't come with the theme: people choose it under Video | Settings > Customization > Startup animation > Video |

Alternates show as "Name (Theme)" in those lists. Nothing is copied out of
the folder when a theme is used, so deleting the folder removes everything.

### Sounds

Omni360 comes with three full sets, **Felt** (the default), **Glass** and
**Deep**, and three plain ones with only a tick for moving, A and B: **Soft**,
**Click** and **Classic**.

A set of your own is a folder of 16-bit PCM WAV files, mono or stereo, any
rate. Include as many as you like. One you leave out plays the sound in the
last column if your folder has that, or else Felt's. To keep a moment quiet,
include a short silent file for it.

| File | When it plays | Without the file |
| --- | --- | --- |
| `move.wav` | focus moves | |
| `select.wav` | A | |
| `back.wav` | B | |
| `edge.wav` | a press at the end of a row or list, with nowhere to go | |
| `tab.wav` | LB, RB and the triggers jump along | `move.wav` |
| `adjust.wav` | left and right change a value | `move.wav` |
| `page.wav` | another page opens | `move.wav` |
| `on.wav` | a switch or tick box goes on, a download carries on | `select.wav` |
| `off.wav` | it goes off, a download pauses | `select.wav` |
| `mark.wav` | a game joins your favourites or wishlist | `success.wav` |
| `unmark.wav` | it leaves them | `success.wav` |
| `denied.wav` | A on something that can't be used now | |
| `open.wav` | a dialog, list or panel opens | |
| `close.wav` | it closes | `back.wav` |
| `game.wav` | a game's page opens | `select.wav` |
| `game-close.wav` | it closes | `back.wav` |
| `zoom-out.wav` | Home zooms out to show all its pages | `select.wav` |
| `zoom-in.wav` | it zooms back in | `back.wav` |
| `grab.wav` | Edit Home picks something up | `select.wav` |
| `drop.wav` | it's put down | `select.wav` |
| `delete.wav` | something was deleted | `success.wav` |
| `toast.wav` | a notice | |
| `success.wav` | a notice that something worked | `toast.wav` |
| `error.wav` | a notice that something went wrong | `toast.wav` |
| `warning.wav` | a question to read first, such as deleting a game | `open.wav` |
| `connect.wav` | a USB drive or disc goes in | `toast.wav` |
| `disconnect.wav` | it comes out | `toast.wav` |
| `queued.wav` | something joins the queue | `toast.wav` |
| `ready.wav` | a game or download is installed | `success.wav` |
| `startup.wav` | with the startup animation, as it finishes loading | |
| `welcome.wav` | a profile is picked, or setup is done | `select.wav` |
| `launch.wav` | a game or app starts | |
| `sleep.wav` | night mode is armed: everything after it is silent until it's off | |
| `shutdown.wav` | the console restarts or turns off from Omni360 | |

Each can be up to 2 seconds, or 6 for `ready`, `startup`, `welcome`,
`launch`, `sleep` and `shutdown`. Longer files aren't played. Keep the start
of `launch.wav` strong, as the game takes over about a second in, and
`shutdown.wav` under two and a half seconds, as the console waits no longer.
`startup.wav` plays with the animation, so it's quiet when **Startup
animation** is off, set to a video (which has its own sound), or skipped.

You don't have to copy a set over FTP. In **Edit Home → Screen → Style →
Sounds**, press **A** and go to the folder on a USB stick or the hard drive.
Omni360 copies the WAVs it plays from that folder into
`Sounds\<folder name>` and switches to the set, so the stick can come out
afterwards. If that name is taken, the copy gets ` (2)` and so on. **Left**
and **right** step through the sets you have.

Fonts and button art work the same way. **A** on **Font** finds a `.ttf`
on any drive and copies it into `Fonts\`, with its bold (`Name-Bold.ttf`)
if it's beside it. **A** on **Controller buttons** finds a PNG and copies it
into `Buttons\`. If a file by that name is already there, Omni360 uses that
one as it is. Omni360's own fonts are built into the XEX, and on the Font list
by name. A `Fonts\Built-in\` folder is left from versions up to 0.48.0, which
wrote them out there; it can be deleted.

Wallpapers too: in **Settings → Home → Wallpaper**, press **X** to browse your
drives for a JPG or PNG, up to 4096 pixels a side and 8 MB. It's copied
into `Backgrounds\` and set as Home's wallpaper (or, with **Without game
art** on, the one behind games with no art), and it stays under the
**Yours** tab afterwards.

## theme.txt

Plain text, one `key: value` per line. Lines starting with `#` are comments.
Saving from Edit Home writes a comment above each line you'd edit by hand
(name, author, version, description, tags, min-app), and leaves description
and tags in even when empty, so there's a place to fill them in. The rest -
the look - has no comments: change it in Edit Home and save over the theme.

```
format: 2
name: Gears of War
author: YourGamertag
version: 1.2
description: Gunmetal and embers.
tags: dark, red, gears of war, games
min-app: 0.29.0

wallpaper: Ashes.jpg
font: BlackOpsOne-Regular.ttf
home-sounds: Gears
home-sounds-volume: 70
home-buttons: Gunmetal.png
home-image-file: Cog.png

theme: series
accent: red
...
```

- `format` - the layout version of the theme folder (this page describes 2).
  A theme with a higher format still loads in an older Omni360, which warns
  that some of it may not show.
- `min-app` - the Omni360 version the theme was made with (numbers only,
  `0.29.0`). Saving from Edit Home writes it. An older Omni360 still loads
  the theme, with the same warning; the Theme Store will use it to say
  "needs an update".
- `name`, `author`, `version`, `description` - shown on the Themes page
  (Settings > Home > Theme) beside the preview. `version` is yours: any text,
  for telling your releases apart.
- `tags` - words to find the theme by in the Theme Store, separated by
  commas: its colours (`dark`, `light`, `red`), mood (`minimal`, `retro`,
  `neon`), subject (`anime`, `beach`, `space`) and the game, show or
  character it's about (`naruto`, `halo`). Lowercase, a few words each,
  up to about 10 tags. Kept when you save over the theme from Edit Home.
- `wallpaper`, `font`, `font-headings`, `home-sounds`, `home-buttons`, `home-image-file` -
  what the theme starts with, by file (or sound set
  folder) name inside its own folders. Each copy of the Image widget has
  its own picture: `home-image-2-file`, `home-image-3-file` and so on.
  `font` can also be a built-in font:
  `selawik`, `open-sans`, `space-grotesk`, `barlow`, `titillium-web`,
  `chakra-petch`. Buttons and icons can be a built-in style instead: `flat`,
  `jewel`, `original-xbox` (buttons) and `outline`, `filled`,
  `original-xbox` (icons). Sounds can be `felt`, `glass`, `deep`, `ticks`
  (Soft), `click` or `classic`. `soft`, which themes saved before v0.49 have,
  means the default, Felt.
- Everything else is the look as Edit Home saves it to `settings.txt`
  (`theme`, `accent`, `colors-*`, `carousel-*`, `home-*`). The easiest way
  to get these right is to save from Edit Home and edit the result.

Unknown lines are ignored, and anything left out (or left blank, like
`accent:`) falls back to the default, so a theme keeps working as Omni360
adds settings. Saving from Edit Home writes every setting that has a value,
so the theme stays the same even if a later Omni360 changes a default.

The Themes page also deletes a theme (X): its whole folder. Omni360's own
theme and the one in use can't be deleted.

Omni360 ships one theme of its own, **Omni360**: the look a new install
starts with. The focused game's own art is behind Home, tiles are Portrait,
and Home is three pages, one under another:

1. Your games, the ones you played last at the front, with the focused one's
   logo, genre, achievements and time played over them. A download shows in
   the corner while there is one.
2. **Recently added**, a tile that goes through your favourites, **Surprise
   me**, **Profile**, and how much room the drive has.
3. Three featured games from the Store, then **Store**, **Themes**,
   **Wallpapers** and **Edit Home**.

Pick it to go back to that, or to get it if you were using Omni360 before
0.49: an update never changes your Home. As with any theme, it replaces the
tiles and widgets you have, so save yours as a theme first to keep them.
(Before 0.49 picking it gave a black Home with a moving green glow; if that's
the look you're on, it stays until you pick a theme again.) The Series, Xbox 360,
Original Xbox and Light themes it used to write are removed from Themes
when Omni360 starts (only the copies it wrote - author `Omni360`). The
looks people want from those dashboards are for the community's themes.
The palettes underneath stay, so a theme.txt can still say `theme:
xbox360`, `original` or `light` to start from one.

### Controller buttons without an image

Instead of a `Buttons\` PNG, a theme can describe its buttons and Omni360
draws them (Edit Home > Style > Controller buttons > Custom):

```
home-buttons: design
home-button-shape: diamond          circle, rounded, square, diamond, oval
home-button-colours: classic        classic, accent, one, own
home-button-colour: 210,70,80       with "one": hue, colourfulness, brightness
home-button-own: theme,red,hsv:212:78:82,yellow
                                    with "own": A, B, X and Y's colours ("theme" their classic one)
home-button-fill: glossy            solid, gradient, glossy, outline
home-button-border: 2               its width, 0 (none) to 12
home-button-border-colour: white    darker, letter, or any colour
home-button-letter: white           dark, colour (the button's), or any colour
home-button-effect: glow            none, shadow, glow
home-button-others: colour          grey, colour (LB, RB, triggers, Start, Back)
```

Anything left out takes the default: circle, classic, solid, no border,
white letters, no effect, grey others. Older themes' words still read:
`home-button-hues` (as hues), and `none`, `thin`, `thick` for the border.

### Colours and numbers

Every colour setting takes the same words: `theme` (what the theme draws
there), `accent`, a preset (`white`, `light-grey`, `grey`, `dark-grey`,
`black`, `red`, `orange`, `yellow`, `green`, `teal`, `blue`, `purple`,
`pink`) or your own as `hsv 210 60 80` - hue 0-360, colourfulness and
brightness 0-100. A tile's line writes it `hsv:210:60:80`.

Sizes, opacities, padding, corners and counts are numbers. A widget's
`-size` is a percentage, 100 its old Medium; older themes' `small`,
`medium` and `large` still read as the sizes they were. Each widget has a
background - `home-<widget>-background: none`, `plate` or `bar` - with
`-background-colour`, `-background-opacity` (0-100), `-sheen` (`on`:
lighter at the top, as a tile with **Sheen**; `off`, the default, flat),
`-corners` (`-1` its own shape, else 0-30), `-padding` (`-1` its own, else
pixels) and `-text-colour`.

A widget can also have a box, sized the way a tile is: `-box-width` in
grid columns (1-60), `-box-height` in grid rows (1-40) and `-box-shape`
(`1x1`, `4x3`, `16x9`, `3x4` or `9x16`, the shape that last set its
height). With both set, the box is the widget's size: what's on it is
scaled to fit inside, keeping its own proportions, and sits in its middle,
with the background filling the box. `0` for either, the default, is
**Auto**: the widget is its **Size**, as before.

Every widget's panel is laid out the same way: **Options** first (what's
on it), then **Size** (**Size**, **Shape**, **Width**, **Height** and
**Padding**), then **Colours** (its background, **Sheen**, **Corners** and
its text colour), then **Pages**. In Edit Home the box rows are the widget's
**Width**, **Height** and **Shape**, as
a tile's are. The first press on **Width** or **Height** turns the box on
at the size the widget already is, so nothing jumps, and **Size** goes away
while the box is on. **Shape** sets the height for the width and shows
**Custom** once the height is your own; while it matches, changing
**Width** keeps the shape. Taking **Width** or **Height** below 1 turns the
box off and brings **Size** back. The game name's **Text width**
(`home-name-width`) is how far its text runs, not its box.

A tile has `cols=` (its width in grid columns, 1-60; older
themes' `across=` still reads), `tall=` (its height in grid rows, so tiles
side by side line up; left out, it comes from `shape=`), `corners=0`-`30`
and `fill=` (its opacity, 0-100). In Edit Home a tile's **Width** and
**Height** set them; **Shape** sets the height for the width, and shows
**Custom** once the height is your own. Its **Sheen** (`look=series`;
`look=metro` is flat) adds a soft sheen, and a white ring when it's focused; its
**Corners** round it with or without the sheen. A game or app tile's **Blurred
art** (`back=blur`) puts its cover over a blurred copy of itself, filling
the tile, instead of over the tile's colour; a wide game tile still shows
the game's wallpaper when it has one. An icon tile's **Icon position**
(`icon-at=`) is `middle` (big, the default), `top-right` or `top-left`
(small in that corner, its name at the foot, as the 360's own tiles had
it).

Its **Icon** is **Match action** - the action's own icon
(`icon=default`) - one you pick, or a picture. **A** on **Icon** opens the icon picker: about 1,500 icons from
[Phosphor](https://phosphoricons.com) in groups - Suggested first, then
Phosphor's own (Arrows, Games, Media and so on). **LB** and **RB** change the group, the D-pad moves, **LT** and
**RT** go a page at a time, and **Y** searches by name or by what the icon
shows ("controller", "music"). The tile tries on each icon as you move;
**A** keeps it, **B** puts back what was there. **Left** and **right** on
**Icon** step between **Match action**, the one you picked and a picture. A
Phosphor icon is saved by its name (`icon=ph:game-controller`). A tile
saved before then with one of the old built-in icons (`icon=games`) shows
the Phosphor icon that replaced it.

**A picture** (`icon=picture`) comes from the Images folder (`picture=`),
in the icon's place with its shape kept: **Icon colours** keeps its own
(the default) or makes it white like the other icons
(`icon-colours=white`, for a PNG with a see-through background). If the
picture won't load, the tile shows its action's own icon.

An icon tile's **Background** is what's behind its icon: **Colour** (the
tile's colour, the default), **A picture** (`bg=picture`, from the Images
folder with `bg-picture=`, filling the tile, its middle cropped to fit) or
**Your games** (`bg=games`: a strip of art from each of the games you played
lately, side by side and fading into each other, then your library's first
games if there aren't enough). Over either, the icon gets a soft shadow and
the tile darkens toward its foot, for the name. Make a background picture the
tile's shape; over 512 pixels a side, save it as a JPG, as the console won't
open bigger PNGs.

A picture tile's picture, or an icon tile's picture icon, has a **Picture
fit**. **Fit** (`fit=fit`) shows the whole picture with its shape kept and the
tile's colour around it. **Fill** (`fit=fill`) covers the whole tile and crops
the picture's edges to the tile's shape, darkening toward the foot so the name
reads. A picture tile fills by default and an icon's picture fits.

Every picture row (a picture tile's **Picture**, an icon's picture, a
**Background picture** and the Image widget's **Image**) works the same
way. **A** opens a browser of your drives: go to a USB stick or a folder on
the hard drive and pick a JPG or PNG. Omni360 copies it into its Images
folder (`/Game/Images` over FTP) and uses it, so the stick can come out
afterwards. A picture over 2560 pixels a side is shrunk to fit 1024 and saved
as a PNG. If a picture with that name is already there, the copy is named
`Name (2).png` and so on. **Left** and **right** step through the pictures
already in Images, and a theme's. **Save as a theme** copies the tiles'
pictures into the theme's `Images\`, and `theme.txt` names them there
plainly (`picture=Cog.png`); before 0.44 they were left out, so a theme
saved then shows its tiles without them.

**Action** can also open one of the Guide's own screens for the signed-in
profile: **Friends** (`action=friends`), **Messages** (`messages`),
**Achievements** (`achievements`: every game played, with your
progress in each), **Gamer card** (`gamercard`), **Recent
players** (`players`) and **Redeem code** (`redeem`). With nobody signed in,
they open sign-in instead. Friends, Messages, Recent players and Redeem code
need a profile that's on Xbox Live: with a local profile signed in, their
tiles are dimmed, and **A** opens the online sign-in instead (unless
DashLaunch's `liveblock` is on) - sign in there
(for Insignia or a stealth server, **Settings → Internet → Sign in to Xbox
Live at start** asks at every start), and the same press then opens the screen.
**Surprise me** (`action=surprise`) starts a game
from your library, picked at random. **Profile** (`action=profile`) opens
your profile's page in Omni360: your gamerscore, and every game you've
played with your progress in each.

**Action** can be **An app** (`action=app`): **App** picks one from your
Apps, Homebrew, Emulators and Ports pages, and the tile takes its name and
its page's icon (`icon=ports` for the Ports page's). The line keeps its path (`app=Hdd1:\Apps\XeXMenu\default.xex`),
so it still starts if its folder leaves Settings. A picture tile has
an **Action** too (`opens=`, `none` by default), so a picture can be a
shortcut.

A tile's **Type** can also be **An app** (`shows=app`): the app's own art,
as a carousel shows it, instead of an icon. **App** picks it the same way,
**A** on the tile starts it, and **Name** can rename it. If it's no longer
on your Apps, Homebrew, Emulators or Ports pages, the tile shows the Apps icon.

A **Favourites** tile (`shows=favourites`) has a **Style**:
**Grid** (the default) shows as many of your favourites' covers as fit
while each stays at least a third of the tile's height, up to 16.
**Spotlight** (`favourites=spotlight`) shows one favourite at a time,
filling the tile (its wallpaper on a wide tile, when it has one), and fades
to the next every five seconds. **Stack** (`favourites=stack`) lays up to five
covers over each other, the first in front.

**Featured in the Store** (`shows=featured`) shows one of the Store's
featured games, by its Store art whether you have it or not. **Which game**
picks **Featured 1** to **Featured 5** (`recent=1` to `recent=5`); 1 is the
big tile on the Store's front page. The tile changes when the featured games
do, and **A** opens the game's page in the Store. Until the featured list has
loaded, or if it has fewer games than that, the tile shows the Store's icon
and **A** opens the Store.

**Disc** (`shows=disc`) shows the disc in the drive. With a game disc in, it
shows the game's art and name, and **A**, **X** and **START** do what they do
on the carousel's disc tile. With no game disc, it shows the disc icon and
what the drive is doing: **No disc**, **Tray open**, **Reading disc...** or
**Can't read this disc**. **Y** opens or closes the tray, and so does **A**
when there's no disc in. This is not the same as the **Disc tray** action on
an icon tile, which only opens and closes the tray.

### The whole app: colours, focus and headings

These go everywhere, not only on Home: Settings, the Store, Games, the
Queue. They're in **Edit Home → Screen → Style**, under **Colours** and
**Focus**, and save with a theme like the rest.

- **Colours** over the theme's, each a colour word as above, `theme` (the
  default) leaving the theme's: `colors-sidebar:` (the sidebar on Games and
  Apps), `colors-panels:` (rows, cards and panels), `colors-selected:` (the
  row you're on, and the current page in the sidebar), `colors-buttons:`
  (buttons on rows; a lighter shade is worked out for focus),
  `colors-secondary-text:` (the smaller text under names; captions are a
  shade nearer the background) and `colors-lines:` (dividers, and the empty
  part of progress and storage bars). Pages drawn over a game's wallpaper -
  Home, a game's page - keep their own colours so they read on any picture.
- **Focus**: `home-focus:` `ring` (the default), `glow` or `both`, in
  `home-focus-colour:` (`theme` is the theme's), with `home-focus-glow:`
  0-100 for how far the glow spreads. Home's carousel has its own focus
  options, in its panel.
- **Headings font**: `font-headings:`, like `font:` - a preset or a `.ttf`
  in `Fonts\` - for titles and headings, which is everything drawn in bold.
  Unset, they're in the font. A headings font without Cyrillic or Chinese
  letters falls back the way `font:` does.

### Pages

Home is laid out for a 16:9 screen. On a 4:3 one it's drawn the same, a
little smaller, in a 16:9 band across the middle, with the wallpaper, any
dimming and the floor reaching the top and bottom of the screen. A theme
made at 16:9 keeps its layout there, and one arranged in Edit Home on a 4:3
screen looks the same on a widescreen one.

Home's pages are a grid: columns side by side, as the 360's dashboard had,
and each column can go down as far as you like, as the Xbox Series's does.
Page 1 is the first column's top; `2` is the next column's, `2a` the page
under it, `2b` the one under that. Up to 8 columns, each up to 8 pages.

`home-page-columns:` says how many pages each column has, left to right:
`home-page-columns: 1 2 3` is page 1 on its own, then 2 and 2a, then 3,
3a and 3b. Left out, Home has one page (it grows to any page a tile, widget
or carousel is put on).

In Edit Home, **Screen > Pages** opens a map of them. The D-pad moves
round it; **A** on a page goes to it, **A** on a **+** adds a page there
(under a column, or a new column after the last), and **X** removes a page.
If a page has things on it, Omni360 asks whether to move them to the page
before it or delete them. Page 1 can't be removed. Pages after a removed
one move up (or left) to fill its place. **Y** names a page, "Games" say;
left empty, it goes by its number again. A name is
`home-page-name-2a: Games`, and it moves with its page.

On Home, Right and Left go to the next column (to the page in the same
row, or its last if it's shorter), and Down and Up go down and up a
column, once there's nothing more that way on the page you're on. A
carousel set to **Ends: Stop** leads on from its first and last games to
the column beside it; an **Endless** one goes round again. LB and RB go to
the column before and after from anywhere on Home. A page with nothing on it yet is still somewhere to
go: it says so, and **A** there opens Edit Home on it at **Add a widget**.

**Screen > Page scrolling** (`home-page-scroll:`) is how far Home goes
up and down between pages. `page`, the default, goes a whole page at a
time. `needed` goes only as far as brings what you moved to on the screen,
as the Xbox Series's Home does: from a carousel at the bottom of page 2,
Down to a carousel at the top of 2a shows the end of one page and the
start of the next together. Widgets on every page stay where they are, and
what scrolls stays between them. Left and right still go a whole column,
and Edit Home always shows whole pages.

**Screen > Page peek** (`home-page-peek:`, a percent of the screen, 0 to
30 in steps of 5) brings the pages beside and under the one you're on
closer, so their edges show at the sides and bottom, as the 360's
dashboard shows the next column's tiles. Leave room at a page's edges:
with a big peek, the next page's widgets can cover your own. The page map
shows pages apart as always. **Peek opacity** (`home-page-peek-opacity:`,
0 to 100, 100 if left out) is how solid those edges are: less fades the
next pages' tiles, widgets and carousels into the background, and they
come up whole as you go to their page. Widgets on every page stay whole. The
page above doesn't peek in: its foot would be behind the profile and the
page buttons.

**Screen > Background > Game art** (`home-background: game`, the default)
shows the focused game's art behind Home. **Without game art**
(`home-wallpaper-fallback: wallpaper`) puts your wallpaper (the
**Wallpaper** row under it) behind a game that has no art of its own, in
place of the theme's background; games with art still show theirs.

**Screen > Background > Other pages** (`home-other-pages:`) is what's
behind Games, the Store, the Queue, Settings and the rest. **Its colours**,
the default, carries Home's wallpaper on behind them as soft colour;
**Plain** (`plain`) is the theme's own background. It's there with **Game
art** or a wallpaper behind Home.

**Screen > Background > Animated** (`home-background: animated`) moves
behind Home rather than standing still. Its **Style** (`home-animated:`):

- **Waves** (`waves`): soft bands of colour drifting across, as behind a
  game with no wallpaper.
- **Aurora** (`aurora`): curtains of light swaying in a night sky.
- **Horizon grid** (`grid`): a glowing grid running to a horizon, under a
  banded setting sun.
- **Starfield** (`starfield`): stars streaming out towards you from the
  middle of the screen.
- **Plasma** (`plasma`): swirling colour, as in the old demos.
- **Ribbons** (`ribbons`): bands of light weaving across, twisting as they
  go.
- **Ocean** (`ocean`): swells rolling in under a low sun, its trail
  shimmering on the water.
- **Warp tunnel** (`tunnel`): a tunnel of glowing panels rushing past, with
  light at its far end.

**Colour** (`home-animated-colour:`) is what moves: the waves, the aurora
at its foot, the grid's lines, the stars' tint, the plasma, the ribbons,
the ocean's swells, the tunnel's lines. The rest is drawn from it: the
quieter waves, the aurora higher up, the grid's and the ocean's sun, the glow
in the starfield's middle, the plasma's and the tunnel's second colour and
the second ribbon are further round the colour wheel.
**Background colour** (`home-animated-background:`) is what it moves over.
Both are hue, colourfulness and brightness (`135,75,55`). **Speed**, **Size**
(how tall the waves or the aurora are, how big the grid's squares, the
stars, the plasma's swirls, the ribbons, the swells or the tunnel's panels) and
**Glow** (how bright) (`home-animated-speed:`, `-size:`, `-glow:`) are 0
to 100.

**Screen > Roll** (`home-fx-roll: on` or `off`) draws the Original Xbox's
grid over whatever is behind Home: squares and a honeycomb in the accent
colour, rolling slowly with a wave of light. **Screen > Roll lines**
(`home-roll-pattern:` `both`, `honeycomb` or `grid`) picks which of the two
line sets show, so the effect can be the honeycomb on its own or the squares
on their own. Left out, it is `both`, as the Original Xbox's wallpaper has
always drawn them.

**Screen > Particles** float over any background. **Particle style**
(`home-particles-style:`) is **Specks** (`specks`, small dots rising),
**Bokeh** (`bokeh`, big soft circles drifting), **Rings** (`rings`, growing
and fading, as on NXE), **Rain** (`rain`, drops falling and splashing in
the lower half of the screen), **Snow** (`snow`, flakes drifting down and
swaying, the bigger ones nearer and faster), **Fireflies** (`fireflies`,
wandering slowly, each lighting up now and then) or **Embers** (`embers`,
sparks rising from the bottom, flickering and cooling as they go).
Fireflies and embers left at **White** (`home-particles-colour:`) glow their
own colours, yellow-green and orange to red; any other colour tints them.

**Screen > Scanlines** (`home-fx-scanlines: on`) lays fine dark lines over
the background, as on an old TV, with a soft band rolling slowly down them.
**Scanline strength** (`home-scanlines-strength:`, 0 to 100, 40 to start)
is how dark the lines are. Like the other effects they're under the tiles
and text.

Five more effects are each on or off with one number, 0 to 100, under them:

| Effect | On | Its number |
|---|---|---|
| **Vignette**: darker towards the edges | `home-fx-vignette:` | **Vignette strength** (`home-vignette-strength:`, 50) |
| **Film grain**: fine moving noise | `home-fx-grain:` | **Grain strength** (`home-grain-strength:`, 30) |
| **CRT curve**: rounded corners and shaded edges, as an old TV's glass | `home-fx-crt:` | **Curve** (`home-crt-curve:`, 50) |
| **Lightning**: now and then a flash lights the screen | `home-fx-lightning:` | **Lightning how often** (`home-lightning-often:`, 40): every half a minute or so at 0, every few seconds at 100 |
| **Light sweep**: now and then a gleam of light passes over | `home-fx-sweep:` | **Sweep how often** (`home-sweep-often:`, 40): every 25 seconds or so at 0, every few seconds at 100 |

The CRT curve doesn't bend the picture, only shades it as curved glass
would. Lightning is the flash alone, with no bolt drawn.

**Screen > Dim background** darkens the background behind the page you're
on, 0 to 100%: `home-dim:` is page 1's, and every page's that hasn't one of
its own; `home-dim-2a:` is page 2a's own. Set it on a page in Edit Home and
it's that page's. As Home moves from page to page, the dim fades from one
page's to the next.

**Screen > Tile entrance** (`home-tiles-entrance:` `off`, `fade` or
`rise`) brings the tiles in when Omni360 starts and when you come back to
Home from another page: **Fade in**, or **Fade in and rise**, coming up
into place as they appear. They come one after another, left to right and
top to bottom; **Delay between tiles** (`home-tiles-delay:`, 0 to 300
milliseconds, 60 unless set) is how long each waits after the one before
it, 0 bringing them all in at once. Closing a dialog over Home doesn't
play it again, and Edit Home shows the tiles where they are.

Home holds up to 48 tiles across all its pages.

Click the right stick on Home to zoom out and see every page at once, laid
out as the grid is. The D-pad (or LB and RB) picks a page; **A**, or the
right stick again, zooms back in to it, and **B** goes back to where you
were. Widgets shown on every page fade out while you're zoomed out, and
come back as you zoom in. The hints stay, and show **A** and **B** here
even if the hints widget leaves them out.

The **Page indicator** widget (`home-page-dots:`) shows which page you're
on: `home-page-dots-style:` `dots`, `lines`, `numbers` (the page shown,
"2a") or `names` (every page's name, or its number with none, the one
shown bright), `-layout:` `map` (laid out as the grid is), `row` or `column`,
`-size:` (a percentage), and `-one:` `shown` or `hidden` with only one page
(hidden by default). It has a background and colour like any widget.

The **Avatar** widget (`home-avatar:`) shows the signed-in profile's
avatar, moving, as the console draws it. `home-avatar-show:` is `all-of-it`
(standing, in a box cut close round it) or `head-and-shoulders`, and
`-size:` is a percentage. Its **Greeting** (`home-avatar-greeting:`) is
what it does when it first appears, each time you come back to Home, when
you select it and when you change the setting in Edit Home: `wave` (the
default), `clap`, `celebrate`, `laugh`, `any-of-them` (a different one
each time) or `nothing`. Selected, **A** opens the console's Avatar
Editor, where you change its look, as the Xbox Dashboard's **Change my
avatar** did; saving or leaving it comes back to Omni360 (through
Omni360's Guide plugin, so it needs DashLaunch, as the plugin does). A
tile can open it too: **Icon and action**, then **Avatar
Editor** (`action=avatar`). It has a background like any widget. With
nobody signed in it's hidden. The **Profile** widget can show the avatar
too, in place of the gamer picture: its **Picture**
(`home-profile-picture:`) is `round`, `square`, `avatar` (head and
shoulders) or `full-avatar`, and with an avatar it has a **Greeting**
(`home-profile-greeting:`) of its own.

Page 1 has Home's carousel. Another page can have one of its own, with
its own **Show**, **Order** and **Limit** - Xbox 360 games on one page and
your favourites on the next, say - in the same place as the first until
you move it: `carousel-page-2a: show=favourites order=played
limit=all` (the words `carousel-show`, `-order` and `-limit` take). A page
can have up to three, each in its own place: your Xbox 360 games with your
favourites under them. A page's second and third are
`carousel-page-2a-2:` and `-3:` (`carousel-page-1-2:` for page 1's), and
their lines add their place on the grid: `row=14 col=-1`, and `ends=` and
`attract=` where they're not as the first's.

Each carousel has a look of its own - its size, shape, art, text, motion,
everything in its options. Page 1's first carousel's look is the `carousel-*` lines
below; another's lines are the same with its own start in place of
`carousel-`, written only where it's not as page 1's first:
`carousel-page-2a-size: 12`, `carousel-page-1-2-art: wallpaper`. A
carousel added with **Add another** starts looking as the one it was added
from. A theme from before then has one look, and every carousel takes it.
Each keeps its own focused game, and on Home the D-pad
goes between them like anything else. `home-carousel: hidden` takes page
1's first away.

A tile's line takes `page=2a` (page 1 is left out). A widget has
`home-<widget>-page:` - a page, or `every` to stay where it is on the
screen as Home moves. By default the game's name is on page 1 with the
carousel, and every other widget is on every page. In Edit Home it's
**Shown on**, under **Pages**, in each tile's and widget's options.

Each widget can be on Home up to four times, say a small clock on page 1
and a big one on page 2 (the button hints only once). A copy's lines have
its number after the widget's word: `home-clock-2: 80,10`,
`home-clock-2-size: 150`, `home-clock-2-page: 2`.

In Edit Home, adding and taking away is the same for everything:

- **Screen > Add a widget** lists the carousel, a tile and every kind of
  widget, A to Z, with how many are on Home. What you pick goes on the
  page you're looking at.
- **Add another**, in a carousel's, tile's or widget's options, adds a copy
  of it on the same page to move and change on its own. A carousel's copy
  goes below it, with its **Show**, **Order** and **Limit**.
- **Remove**, at the bottom of the options, takes it off Home.

The carousel's options go **Games shown** (**Show**, **Order**, **Limit**),
**Browsing** (**Ends**, **Glide when idle**), then its look - **Style**,
**Position**, **Size**, **Shape**, **Look**, **Text** and **Motion** - and
last **This carousel** (**Add another**, **Remove**). Everything there is
that carousel's alone. **Show** is **All games**, **Games and apps** (your
games and your apps, sorted together by **Order**; `games-and-apps`), one
kind of game (**Homebrew** takes in the Homebrew page's apps too), the
**Apps**, **Emulators** or **Ports** page's apps alone (`apps`, `emulators`,
`ports`), your
**Favourites**, or one of your collections (**Y → Add to collection** on a
game; `collection-3` in `settings.txt`, by the collection's number, and
**All games** again if it's deleted). **All games** by **Played lately** takes in the ports you've played
too, in among the games; **Games and apps** by **Played lately** has every app by when you last
started it. A theme from before with `home-view: all` reads its **All
games** carousels as **Games and apps**. **Presets** has a small **A**: step
to one, then press **A** to put it on. In Edit Home, move to a carousel
with the D-pad to pick it, and **X** moves it. With nothing more that way
on the page, the D-pad goes on to the page beside or under it, as on Home.

**Shape > Focus rotation** (`carousel-focus-rotation:`, degrees, -45 to
45) turns the focused game itself a little, left or right, where
**Rotation** turns the others. **Focus rotation delay**
(`carousel-focus-rotation-delay:`, milliseconds, up to 3000) keeps it
square on for that long after you land on it, then it turns. Carousels
not in use show it turned. A column down has neither.

**Games > Case** (`carousel-spine: on|off`) shows each cover as a 3D game
case. A 360 or Original Xbox game's spine is its real one, from the
LaunchBox Games Database or cut from xboxunity.net's case scan, downloaded
the first time a case turned to show it is drawn; until then, and for
Arcade, indie games and apps, the spine shows the game's name. Off, a flat
cover. **Shape >
Corners** rounds a case's front as it does a flat cover.

**Text > Title** (`carousel-title:` `hidden`, `shown` or `with-count`)
puts what each carousel shows over its row: "Xbox 360", "Arcade",
"Recently played" for everything in the order you played it, "Recently
added" for everything in the order it was added. **With how
many** adds how many games it has, smaller, after it. **Title size**
(`carousel-title-size:`, a percentage) sets how big it is. A title lines
up with the row's start, as **Focus position** has it, and a column down
has none.

## Older themes (format 1)

Themes saved before format 2 have no `format:` line. They kept their font,
wallpaper and Image widget picture loose at the top of the folder, not in
`Fonts\`, `Wallpapers\` and `Images\`. Omni360 still finds them there, so
nothing needs moving. Saving the look as a theme again writes format 2.

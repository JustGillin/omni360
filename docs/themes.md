# Making a theme

A theme is a whole look for Omni360: colours, Home's carousel and widgets,
background, wallpapers, fonts, sounds, controller buttons and page icons. It
is one folder in `game:\Themes` (over FTP, `/Game/Themes`). Personalize >
Theme lists every folder there that has a `theme.txt`.

The easiest start is to build the look on the console in Edit Home, then
choose **Save as a theme** when you leave. That writes the folder for you,
with a preview picture taken from Home; add more wallpapers, fonts or sounds
to it afterwards.

To share it, open the theme on the Themes page and press **Y Share**: scan
the QR code with your phone (or open the address on a PC) to get its zip,
then submit it to the Theme Store from there. See
[theme-store.md](theme-store.md) for how submissions are checked.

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
  Icons\       Cogs.png ...
  Images\      Cog.png ...
```

Every folder can hold as many as you like. `theme.txt` says which one the
theme **starts with**; the others are alternates people can switch to:

| Folder | Holds | Switch in |
| --- | --- | --- |
| `Wallpapers\` | PNG or JPEG, ideally 1280x720 or 1920x1080 | Personalize > Wallpaper, **Theme** tab |
| `Fonts\` | TrueType `.ttf`. A bold is found by name beside the regular: `Name-Regular.ttf` + `Name-Bold.ttf` or `Name-SemiBold.ttf`. Without one, the regular is used for bold too. To share the theme, the font must be free to share - Google Fonts' (SIL Open Font License or Apache) are; Windows' own, like Segoe UI, aren't. In Russian, a font without Cyrillic letters is drawn in Open Sans instead. | Edit Home > Style > Font |
| `Sounds\<set>\` | one folder per sound set, WAV files named below | Edit Home > Style > Sounds |
| `Buttons\` | a 256x256 PNG laid out like the built-in button atlas (`tools/make_skin_sample.py` makes a template) | Edit Home > Style > Controller buttons |
| `Icons\` | a 256x512 PNG laid out like the built-in page icons | Edit Home > Style > Page icons |
| `Images\` | PNG or JPEG for the Image widget, up to 512 px a side | Edit Home > Image widget |

Alternates show as "Name (Theme)" in those lists. Nothing is copied out of
the folder when a theme is used, so deleting the folder removes everything.

### Sounds

A sound set is a folder of 16-bit PCM WAV files (mono or stereo, any rate,
keep them short). Only the files you include are used:

| File | When it plays | Without the file |
| --- | --- | --- |
| `move.wav` | focus moves | the built-in tick |
| `select.wav` | A | the built-in sound |
| `back.wav` | B | the built-in sound |
| `page.wav` | moving to another page | `move.wav` |
| `open.wav` | a dialog or list opens | nothing |
| `toast.wav` | a notice appears | nothing |
| `error.wav` | a notice that something went wrong | `toast.wav` |
| `startup.wav` | Omni360 has started | nothing |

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
home-icons: Cogs.png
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
  (Personalize > Theme) beside the preview. `version` is yours: any text,
  for telling your releases apart.
- `tags` - words to find the theme by in the Theme Store, separated by
  commas: its colours (`dark`, `light`, `red`), mood (`minimal`, `retro`,
  `neon`), subject (`anime`, `beach`, `space`) and the game, show or
  character it's about (`naruto`, `halo`). Lowercase, a few words each,
  up to about 10 tags. Kept when you save over the theme from Edit Home.
- `wallpaper`, `font`, `home-sounds`, `home-buttons`, `home-icons`,
  `home-image-file` - what the theme starts with, by file (or sound set
  folder) name inside its own folders. `font` can also be a built-in font:
  `selawik`, `open-sans`, `space-grotesk`, `barlow`, `titillium-web`,
  `chakra-petch`. Buttons and icons can be a built-in style instead: `flat`,
  `jewel`, `original-xbox` (buttons) and `outline`, `filled`,
  `original-xbox` (icons). Sounds can be `soft`, `click` or `classic`.
- Everything else is the look as Edit Home saves it to `settings.txt`
  (`theme`, `accent`, `colors-*`, `carousel-*`, `home-*`). The easiest way
  to get these right is to save from Edit Home and edit the result.

Unknown lines are ignored, and anything left out (or left blank, like
`accent:`) falls back to the default, so a theme keeps working as Omni360
adds settings. Saving from Edit Home writes every setting that has a value,
so the theme stays the same even if a later Omni360 changes a default.

The Themes page also deletes a theme (X): its whole folder. Omni360's own
theme and the one in use can't be deleted.

Omni360 ships one theme of its own, **Omni360**. The Series, Xbox 360,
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
`-background-colour`, `-background-opacity` (0-100), `-corners` (`-1`
its own shape, else 0-30), `-padding` (`-1` its own, else pixels) and
`-text-colour`. A tile has `cols=` (its width in grid columns, 1-60; older
themes' `across=` still reads), `corners=0`-`30` and `fill=` (its opacity,
0-100).

## Older themes (format 1)

Themes saved before format 2 have no `format:` line. They kept their font,
wallpaper and Image widget picture loose at the top of the folder, not in
`Fonts\`, `Wallpapers\` and `Images\`. Omni360 still finds them there, so
nothing needs moving. Saving the look as a theme again writes format 2.

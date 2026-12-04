# Widget audit 2: consistency (2026-12-04)

**Where it stands:** batches 1-4 built (not yet on the console); batch 5
partly done (docs/themes.md). Still open: translations for the new rows,
the carousel's Scroll speed as a number, "Focus position" vs "Alignment".
(Settings > Personalize has no accent row any more - the accent is Edit
Home > Screen > Colours > Accent colour, on the picker.)

The first audit ([ui-audit.md](ui-audit.md)) added what was missing. This one
goes through the options that already exist and makes the same *kind* of
option work the same way everywhere: one colour picker, one way to set a
number, the same words for "off", the same set of options on every widget
that has a background.

Source: the option tables in `src/main.cpp` (`kHomeOptions`, `FillTileRows`,
the Screen panel, `FillCarouselRows`) and the clamps in `src/GameListUI.cpp`
(`~2051`). Nothing here has been looked at on the console yet.

## The rules

Every finding below is "this option breaks rule N".

1. **Colour.** Every colour is one row, showing a swatch and its name. A opens
   one shared colour picker (a modal): **Theme** (follows the theme),
   **Accent**, the presets that make sense there, and **Custom**, which gives
   Hue (0-360, wraps), Colourfulness (0-100%) and Brightness (0-100%) with a
   live swatch. Opacity is a row of its own beside it (rule 4), not part of
   the colour.
2. **Numbers, not steps.** Anything that is really a quantity (radius, size,
   opacity, speed, angle, count, time) is a number row, not a list of 3-4
   named steps. Named steps stay only where they're truly categories (Row /
   Column, Ring / Bar).
3. **As much range as works.** A number's range is what still draws right,
   not what looked tasteful when it was added. Angles wrap all the way round.
   Hue wraps. Percentages go 0-100 unless there's a real reason.
4. **Opacity** is always 0-100% in steps of 5, called "Opacity" (or
   "<Thing> opacity" when a panel has two).
5. **Corner radius** is always a number, 0-30, called "Corners" - the
   carousel's. Never Square / Rounded.
6. **Size** is a number (%) everywhere, 100% being today's Medium, so
   Small / Medium / Large read back as numbers.
7. **Off words.** A part that's on or off is a toggle (Shown / Hidden). A
   choice list whose first option is "nothing" says **None** - not Off, Hidden
   or Hide.
8. **Shared blocks.** Every widget that has a background has the same
   Background block; every widget whose content lines up has Alignment;
   every widget that can be a row or a column has Layout.
9. **Stepping a number.** Left/right steps it; holding speeds up; LT/RT step
   ten times as far. (A to type an exact value with the keyboard - see the
   questions.)

## Colours (rule 1)

| Where | Today | Change |
|---|---|---|
| Tile > Colour | 9 presets (Accent, Dark, Green, Blue, Teal, Purple, Red, Orange, Grey) | picker; keep the presets, add Theme + Custom |
| Tile > Colour opacity | 25 / 50 / 75 / 100% | Opacity 0-100% |
| Name > Background colour | 12 presets, a different list from the tile's (adds Black, Dark grey, Yellow, White; no Theme) | picker, same presets as the tile |
| Name > Background opacity | 25 / 50 / 75 / 100% | 0-100% |
| Carousel > Focus colour | White / Accent | picker (White as a preset) |
| Screen > Particle colour | White / Accent | picker |
| Screen > NXE floor | Off / Grey / Dark / Theme - on/off and colour in one row | toggle + Floor colour (picker) |
| Screen > Solid colour | 3 raw HSB rows, no presets | one picker row |
| Screen > Gradient colours | 9 raw HSB rows (3 per colour) | three picker rows; the panel loses 6 rows |
| Screen > Colours (custom theme) | Background H/S/B, Accent H/S/B as 6 rows | Background colour + Accent colour as picker rows; Surface contrast and Text stay |
| Buttons > One colour | 3 HSB rows | one picker row |
| Buttons > A colour each | A/B/X/Y hue only (colourfulness and brightness fixed at 78/82) | four picker rows: full colour each |
| Buttons > Border colour | Darker / White / Black / Letter's | picker, Darker and Letter's as presets |
| Buttons > Button letters | White / Dark / Black / Button's colour | picker, Button's colour as a preset |
| Settings > Personalize > Accent colour | 8 presets, separate from Edit Home's custom accent | the same picker (one accent, two ways in) |
| Widgets with a Background (8) | on/off only, colour from the theme | picker per widget (rule 8) |
| Temperature / Storage "Colour by heat/fullness" | toggle | stays; fine |

Wrap-around: hue rows today stop at 0 and 360 - they should wrap.

## Numbers and ranges (rules 2, 3, 5, 6)

| Where | Today | Change |
|---|---|---|
| Carousel > Rotation | -90 to 90°, step 2 | -180 to 180°, wraps |
| Carousel > Depth | -75 to 75°, step 5 | -90 to 90° (past 90 the row is edge-on; check) |
| Carousel > Spacing | -80 to 50%, step 5 | -100 to 200% |
| Carousel > Size | 8-60% of the screen's height | 2-100% |
| Carousel > Focus size | 100-200% | 25-400% (a focus smaller than the rest is a look too) |
| Carousel > Focus gap | -50 to 100% | -100 to 200% |
| Carousel > Bounce | 0-50% | 0-100% |
| Carousel > Corners | 0-30, step 2 | 0-30, step 1 (the reference) |
| Carousel > Scroll speed | Slow / Normal / Fast / Instant | ms or % number, 0 = instant |
| Tile > Corners | Square / Rounded (also switches the sheen) | Corners 0-30 + a Sheen toggle |
| Tile > Size | 1-6 across or full width | fine (grid units) |
| Screen > Dim background | 0-90% | 0-100% |
| Screen > Floor height | 20-90% | 0-100% |
| Screen > Gradient angle | 0-360, stops at the ends | wraps |
| Screen > Particle amount / speed, Gradient speed | 0-100% | fine; check if past 100% looks useful (speed especially) |
| Widgets > Size (profile, pages, clock, hints, downloads, storage, temp, disc) | Small / Medium / Large | 25-300%, 100% = Medium |
| Image > Size | 5 steps, Extra small to Extra large | the same number |
| Name > Name size | Medium / Large / Huge (no Small) | Size as a number, like the others |
| Name > Width | Auto / Narrow / Medium / Wide / Full | Auto + a % of the screen |
| Name > Lines, Description | Auto / 1 / 2 / 3; Hidden / 2 / 4 lines | numbers 0-6 (0 = hidden for Description) |
| Name > Padding | Thin / Medium / Thick | number (px-ish, 0-40) |
| Image > Opacity | 25/50/75/100% | 0-100% |
| Image > Ring duration | 1-6 s | 0.5-20 s, step 0.5 |
| Image > Rings | 1-16 | fine |
| Image > Ring size | Small / Medium / Large / Huge | % number |
| Image > Motion | None / Float / Sway / Spin | stays a choice; add Motion speed (%) |
| Image > Pulse | Off / Rings / Glow | stays; "Off" becomes "None" |
| Buttons > Border | None / Thin / Thick | Border width number, 0 = none |
| Edges > Side / top-bottom margin | grid units 0-max | fine |

## Words (rule 7) and labels

- "Off" state spelled five ways: **Hidden** (Description, Clock date, Banner),
  **None** (Name background, Image motion, Focus, Button border/effect),
  **Off** (Pulse, NXE floor), **Hide** (When idle / With no disc: "Hide /
  Say so"), **Never** (Tile name). Pick None for lists, Shown/Hidden for toggles.
- "Corners" means a number on the carousel and Square/Rounded on tiles (fixed
  by rule 5).
- "Spacing" means the gap between games on the carousel and Even/Random on
  the Image's rings - rename the rings' to "Ring timing".
- "Size" on the Name widget is the game's size on the drive, beside "Name
  size". Rename the drive one "Size on drive".
- "Colour opacity" (tile), "Background opacity" (name), "Opacity" (image):
  one pattern - "Opacity" alone where there's one, "Background opacity"
  where the panel has several.
- "Layout" (Row / Column) vs the carousel's "Direction" (Across / Down): same
  idea, two words and two sets of names. Use Layout: Row / Column on both.
- "Focus position" (Left/Centre/Right) vs everyone else's "Alignment".
- Screen > Background "Game art / Solid / Gradient / Wallpaper" uses a modal
  elsewhere for the wallpaper; fine.

## Shared blocks per widget (rule 8)

| Widget | Size | Alignment | Layout | Background | Bg colour | Bg opacity | Corners | Padding |
|---|---|---|---|---|---|---|---|---|
| Profile | S/M/L | yes | yes | - | - | - | - | - |
| Page buttons | S/M/L | - | yes | toggle | - | - | - | - |
| Clock | S/M/L | yes | - | toggle | - | - | - | - |
| Button hints | S/M/L | - | - | toggle | - | - | - | - |
| Game name | Name size | yes | - | None/Plate/Bar | 12 presets | 4 steps | - | 3 steps |
| Downloads | S/M/L | - | - | toggle | - | - | - | - |
| Storage | S/M/L | - | - | toggle | - | - | - | - |
| Temperature | S/M/L | - | yes | toggle | - | - | - | - |
| Disc | S/M/L | - | - | toggle | - | - | - | - |
| Image | 5 steps | - | - | - | - | - | - | - |
| Tile | grid | - | - | (is one) | 9 presets | 4 steps | Sq/Round | - |

Proposal: every widget gets **Size (%), Alignment, Background (None / Plate /
Bar), Background colour, Background opacity, Corners, Padding** - the Name
widget's block, made the standard. Layout where the content can stack
(Profile, Pages, Temperature, plus Clock and Storage with All drives). Profile
and Image get a Background too. That's 7 rows on every widget, 4 of them
hidden while Background is None (as the Name widget does now).

Also worth one block for **text**: Text colour (picker, default Theme) on
every widget with text - today all widget text is the theme's.

## Settings.txt

Every changed option keeps reading what's saved now: `small/medium/large`
become 75/100/130 (whatever the sizes are today), `25%..100%` read as numbers,
preset colour words read as presets, `square/rounded` tiles become 0 / 12 +
sheen. New values are written as numbers (`home-clock-size: 100`) and colours
as `theme`, `accent`, a preset word, or `hsv 210 60 80`. Theme files
(`theme.txt`) carry the same keys, so themes made before still load.

`HomeOptionDef` only holds choice lists today; numbers and colours need a
value type on it (choice / number with lo-hi-step-unit / colour).

## Decisions (2026-12-04)

1. Colour picker: a modal.
2. No keyboard for numbers: hold to speed up, LT/RT big steps.
3. Every widget gets the full Background block.
4. Text colour per widget: now.
5. None for lists, Shown/Hidden for toggles.
6. Size as a percentage.

## Questions (answered above)

1. **Colour picker:** a modal (presets grid + Hue/Colourfulness/Brightness
   in it), or Custom revealing three rows in the panel as the Solid colour
   does now? (I'd go modal - panels like Screen lose ~15 rows, and you've
   asked for modals over pages.)
2. **Exact values:** should A on a number open the keyboard to type one, or
   is hold-to-speed-up + LT/RT big steps enough?
3. **The shared Background block on every widget** (7 rows): yes, or only
   Size + Background colour/opacity on the small ones?
4. **Text colour per widget:** in, or later?
5. **Off word:** "None" for lists, Shown/Hidden for toggles - OK?
6. **Sizes:** Size as a % (100 = today's Medium), or keep words and add more
   steps?

## Batches (once the questions are settled)

1. The plumbing: number and colour option types in `kHomeOptions`, the
   shared colour picker modal, hold/LT/RT stepping, wrap on angles and hues,
   settings.txt reading old words. Then the carousel's ranges and Corners.
2. Colours: every row in the Colours table moved to the picker.
3. Numbers: every widget Size, opacity, padding, lines, rings, border.
4. The shared Background (+ Text colour) block on every widget, words and
   labels.
5. Themes: `theme.txt` keys, docs/themes.md, translations for the new rows.

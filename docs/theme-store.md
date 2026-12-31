# Theme Store

How people share themes, how they're checked, and how Omni360 finds,
downloads and applies them. All three phases below are built: the repo is
[JustGillin/omni360-themes](https://github.com/JustGillin/omni360-themes).

## Decisions (2026-12-03)

- **Hosted on GitHub, free:** a public repo of its own (`omni360-themes`),
  separate from the app.
- **Themes are Release assets**, not folders in the repo. The repo stays
  small (the index, previews, the checking scripts), and GitHub counts each
  asset's downloads for free.
- **One reviewer for now:** the maintainer approves every theme.
- **Fan art is allowed** (game wallpapers, logos), with a takedown process
  for rights holders, as Aurora's skin scene works.
- **No submitting from the app.** The app helps creators get a ready zip
  off the console, with **Y Share** (phase 3); submitting is on GitHub.

## How a theme gets in

Submitting is an **issue form**, not a pull request: creators don't need
git, only a GitHub account and a zip.

1. **Make it** on the console: Edit Home, then "Save as a theme". Get the
   zip onto a phone or PC with **Y Share** on the Themes page (see
   [Sharing from the console](#sharing-from-the-console-phase-3-as-built)).
2. **Submit:** the repo's "Submit a theme" issue form. Fields: the zip
   attached, a category (see [Categories](#categories)), and checkboxes - the art is mine or fan art I'm allowed to
   share as fan art, fonts are free to share, nothing adult or hateful.
   Updating a theme is the same form with "Update to: <id>".
3. **Checks run by themselves** (a GitHub Action on the issue). The Action
   comments with the results and the preview, and labels the issue
   `checks-passed` or `needs-changes`. See [Checks](#checks).
4. **Review:** the maintainer looks at the preview, the pictures and the
   text, and comments `/approve` (or asks for changes, or closes it).
   `/approve <category>` publishes it in a different category from the one
   picked on the form.
5. **Publish** (the Action, on `/approve`):
   - builds the final zip from the cleaned files (not the uploaded zip),
   - makes a Release `<id>-v<version>` with that zip as its asset,
   - writes `previews/<id>.jpg` and regenerates `themes.json` on `main`,
   - closes the issue with a link, and records the submitter as the theme's
     owner.
6. **Updates:** only the owner's GitHub account (or the maintainer) can
   update a theme. Each update is a new Release; the index points at the
   newest.

## Categories

A fixed list, picked on the submit form; each is a row of its own in the
store, in this order: **Dashboards**, **Games**, **Films and TV**,
**Music**, **Anime**, **Art and colour**, **Other**. A theme with none is
Other. The list is `CATEGORIES` in the repo's `tools/themestore.py`; the
console has its own translated name for each, and shows a category it
doesn't know by the index's name.

## Maintainer commands

On a published theme's issue (labelled `published`), the maintainer can
comment:

- `/feature` - adds it to Featured, last; `/unfeature` takes it off. The
  first five are shown, in the order they were featured.
- `/category <name>` - moves it to another category.

Each is the `maintain` workflow: it changes `themes.json`, commits it, and
answers on the issue. Only the repo's owner can run them.

## Checks

Strangers' files are read by decoders on the console, so nothing is
published as uploaded.

**Structure**
- A zip of one theme folder; `theme.txt` at its top, in `format: 2`.
- Only these files: `theme.txt`, `preview.jpg/png`, and `Wallpapers\`
  (JPEG/PNG), `Fonts\` (TTF), `Sounds\<set>\` (WAV), `Buttons\` and
  `Images\` (PNG/JPEG). Anything else is refused. (`Icons\` is from before
  the icons were Phosphor's; Omni360 no longer reads it.)
- No absolute paths, no `..`, nothing nested deeper than the layout allows.
- Every file `theme.txt` names exists, the tiles' pictures (`picture=`,
  `bg-picture=`, in `Images\`) included.
- Size caps: 20 MB per theme, 8 MB per file (to be tuned).

**Cleaning**
- Every image is decoded and re-encoded (drops anything hidden in it);
  wallpapers kept at most 1920x1080, `Images\` and `Buttons\` at most
  512 px a side (the console's limit).
- WAVs must be 16-bit PCM and short; fonts must open as TrueType.

**Content (flags for the maintainer; nothing is decided automatically)**
- Name, description and tags against a bad-word list.
- Each picture given an NSFW score; high scores are pointed out in the
  comment.

**Preview**
- A preview (`preview.png` or `preview.jpg`) is required: a screenshot of
  Home with the theme, which "Save as a theme" takes. Shrunk to 512 px wide
  for the index, as `previews/<id>.jpg`.

## Takedowns and reports

- A "Report a theme" issue form: the theme, the reason (copyright, adult,
  hateful, broken), and for copyright who's asking.
- The maintainer runs the `remove` workflow: the theme leaves the index and
  its Releases are deleted. Consoles that already have it keep it.
- `TAKEDOWN.md` in the repo explains the process for rights holders.

## themes.json

Served from the repo (`raw.githubusercontent.com`), so the console never
calls the GitHub API (60 requests an hour without a login).

```json
{
  "format": 1,
  "updated": "2026-12-03T12:00:00Z",
  "tags": [
    { "tag": "dark", "count": 41 },
    { "tag": "anime", "count": 12 },
    { "tag": "naruto", "count": 3 }
  ],
  "featured": ["gears-of-war"],
  "categories": [
    { "id": "dashboards", "name": "Dashboards", "count": 7 },
    { "id": "games", "name": "Games", "count": 1 }
  ],
  "themes": [
    {
      "id": "gears-of-war",
      "name": "Gears of War",
      "author": "YourGamertag",
      "owner": "github-login",
      "version": "1.2",
      "description": "Gunmetal and embers.",
      "tags": ["dark", "red", "gears of war", "games"],
      "category": "games",
      "has": ["sounds", "wallpaper"],
      "format": 2,
      "minApp": "0.29.0",
      "preview": "previews/gears-of-war.jpg",
      "download": "https://github.com/<org>/omni360-themes/releases/download/gears-of-war-v1.2/gears-of-war.zip",
      "size": 3481233,
      "sha256": "...",
      "downloads": 1520,
      "added": "2026-12-01",
      "updated": "2026-12-03"
    }
  ]
}
```

- `format` (top) is the index's own layout version. Bump it only for changes
  older apps can't read; adding fields doesn't need a bump.
- `tags` (top) lists every tag with how many themes use it, most used first,
  so the console can show the filter list without counting tags itself.
- `featured` is the maintainer's picks, in order, shown first (see
  [Maintainer commands](#maintainer-commands)).
- `categories` (top) lists every category with how many themes are in it,
  in the store's order.
- `category` is one of their ids; `has` says what the theme brings of its
  own: any of `sounds`, `font`, `icons`, `buttons`, `wallpaper`,
  `pictures`, worked out from its files when it's published.
- `id` is the folder name made lowercase with dashes, set at first publish
  and never changed, so "installed" and "update available" match across
  renames.
- `owner` is the GitHub account that may update it; `author` is the credit
  shown (from `theme.txt`).
- `name`, `author`, `version`, `description`, `tags`, `format` and `minApp`
  come straight from `theme.txt`.
- `preview` is relative to the index's URL; `download` is the Release
  asset's URL.
- `size` and `sha256` let the console show the size first and check the
  download after.
- `downloads` is the sum over the theme's Releases, refreshed by a nightly
  Action, for "Popular".
- `added` and `updated` are the first and latest publish dates.

## Tags

- `theme.txt` has `tags: dark, anime, naruto`, comma-separated.
- The Action tidies tags: lowercase, trims spaces, merges duplicates, and
  maps a few spellings to one word, Canadian spelling winning: `gray` →
  `grey`, `color` → `colour`, `favorite` → `favourite`.
- Suggested groups for the filter screen: **Colour** (dark, light, red,
  blue...), **Mood** (minimal, retro, neon, cozy), **Subject** (anime,
  beach, space, nature, cars) and **Game/show** (anything else). Only
  Colour, Mood and Subject need a fixed list; every other tag counts as
  Game/show.
- Search matches name, author, description and tags.

## Console side

Every theme in the store is a community theme, so the store says so: its
title is **Community themes**, "Made and shared by Omni360 players" under
it, "by <author>" on every tile, and a theme's page says who made and
shared it.

- **Store > Themes** (beside Ports), or **Browse community themes** at
  the top of Settings > Home > Theme: Featured across the top, then rows: Popular, Newest,
  Recently updated (only themes updated since they were added), and one
  for each category with themes in it. Each tile is the preview, the name
  and "by <author>", with **Installed** or **Update** on it as fits.
- **Y Search:** the keyboard; matches name, author, description and tags.
- **X Filter:** a modal of switches - Own sounds, font, icons, buttons,
  wallpaper or pictures, and Works on this Omni360 - plus Clear filters.
- A search or a filter shows one grid of the themes that match, the most
  downloaded first. **B** goes back to the whole store, and **B** again
  leaves.
- **A theme's page:** the preview large, the name, "by <author>", version,
  size, downloads and category, the description, what it comes with, and
  its tags. **A** downloads it, updates it, or uses it. **Y More by
  <author>** lists everything they made, when they made more than one.
  Deleting is on Settings > Home > Theme.
- The previews download as the store is browsed; the console keeps the 40
  most recently shown in memory.
- **Testing:** a `game:\Store\themes-test.json` on the console is read in
  place of the published index, and not cached.
- **Installing:** download the zip, check its sha256, unzip with
  ZipExtract (refusing any path outside the folder) into
  `game:\Themes\<id>`, add `store-id:` and `store-version:` lines to its
  `theme.txt`, then offer to use it.
- **Updates:** a theme whose `store-version` differs from the index's shows
  "Update"; Settings > Home > Theme can say so too.
- **minApp** newer than this Omni360: still listed, marked "Needs an
  update", and not installed until then.

## Build order

1. **The repo and its Actions:** issue forms, checks, publish on
   `/approve`, the index, nightly download counts, remove, `TAKEDOWN.md`.
   Seed it with the maintainer's own themes, so phase 2 has something to
   show.
2. **The console:** Store > Themes, a theme's page, install, update,
   delete.
3. **Creators:** "Save as a theme" also takes the preview screenshot and
   writes `<name>.zip`, and hands it to the PC (the helper, or a QR code to
   a page on the phone).

## Sharing from the console (phase 3, as built)

- **Save as a theme** (leaving Edit Home) saves the look, closes Edit Home,
  waits for Home to settle (45 frames), then saves the screen shrunk to 512
  px wide as the theme's `preview.png` - replacing a `preview.jpg` it had -
  and only then shows "Theme saved", so the notice isn't in the picture.
- **Themes > Installed > Y Share**, on a theme of yours (not Omni360's,
  not one downloaded from the store): packs the folder into
  `Themes\.share\<folder>.zip` (stored, one folder at the top; theme.txt
  without its `store-id`/`store-version` lines; refused over 20 MB), then
  serves a one-time page at `http://<console>:36066/<code>`, shown as a QR
  code. The page offers the zip and links the "Submit a theme" form. A
  theme with no preview asks first, since the store needs one.
- Closing the dialog stops the page and deletes the zip. If it was
  downloaded, a notice says to submit it from the page.

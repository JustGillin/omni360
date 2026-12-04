# Theme Store index (draft)

Not built yet. This is the plan for how the Store's Themes section finds,
filters and downloads themes.

## How it fits together

- Each theme is a folder as described in [themes.md](themes.md): `theme.txt`,
  `preview.jpg`, `Wallpapers\` and so on. Creators only ever write
  `theme.txt`, never JSON.
- Themes live in a GitHub repo, one folder each (submitted by pull request).
- A script (later a GitHub Action on every merge) reads each folder's
  `theme.txt`, zips the folder, shrinks the preview, and writes one
  `themes.json` for the whole repo.
- The console downloads `themes.json` (cJSON is already in `src/`), shows
  and filters the list, then downloads a theme's zip into `game:\Themes`.

## themes.json

```json
{
  "format": 1,
  "updated": "2026-12-03T12:00:00Z",
  "tags": [
    { "tag": "dark", "count": 41 },
    { "tag": "anime", "count": 12 },
    { "tag": "naruto", "count": 3 }
  ],
  "themes": [
    {
      "id": "gears-of-war",
      "name": "Gears of War",
      "author": "YourGamertag",
      "version": "1.2",
      "description": "Gunmetal and embers.",
      "tags": ["dark", "red", "gears of war", "games"],
      "format": 2,
      "minApp": "0.29.0",
      "preview": "previews/gears-of-war.jpg",
      "download": "themes/gears-of-war.zip",
      "size": 3481233,
      "sha1": "...",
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
- `id` is the folder name made lowercase with dashes. It's stable, so
  "installed" and "update available" can be matched across renames.
- `name`, `author`, `version`, `description`, `tags`, `format` and `minApp`
  come straight from `theme.txt`.
- `preview` and `download` are relative to the index's URL. Previews are
  shrunk to at most 512 px wide (the console's PNG/JPEG limit) and saved as
  JPEG.
- `size` and `sha1` let the console show the size before downloading and
  check the download afterwards.
- `added` and `updated` come from git, for "New" and "Recently updated"
  sorting.

## Tags

- `theme.txt` has `tags: dark, anime, naruto`, comma-separated.
- The script tidies tags: lowercase, trims spaces, merges duplicates, and
  maps a few spellings to one word, Canadian spelling winning: `gray` →
  `grey`, `color` → `colour`, `favorite` → `favourite`.
- Suggested groups for the filter screen: **Colour** (dark, light, red,
  blue...), **Mood** (minimal, retro, neon, cozy), **Subject** (anime,
  beach, space, nature, cars) and **Game/show** (anything else). Only
  Colour, Mood and Subject need a fixed list; every other tag counts as
  Game/show.
- Search matches name, author, description and tags.

## Console side (later)

- Store > Themes: grid of previews, filter by tag (a modal list from the top
  `tags`), sort by New / Updated / A–Z, search with the keyboard.
- Installed themes show "Installed", or "Update" when the index `version`
  differs from the local `theme.txt`'s.
- `minApp` newer than this Omni360: still listed, marked "Needs an update".
- Download into `game:\Themes\<folder>`, unzip, then offer to use it.

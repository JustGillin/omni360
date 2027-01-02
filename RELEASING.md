# Releasing

How to publish a new version of Omni360 so that people's consoles can update to it from **Settings → System**.

The app checks GitHub's releases for this repository, and will only install a release whose XEX carries a valid signature from the project's key. So every release is the XEX **and** its signature, `Omni360.xex.sig`, made by `tools/sign_release.py`.

## Once: the signing key

The key is made once, ever, and lives outside the repository:

```bash
python tools/sign_release.py --new-key
```

That writes the private key to `%USERPROFILE%\.omni360\release-signing-key.pem` and its public half to `src/UpdateKey.h`, which is compiled into the app. It refuses to replace a key that already exists.

**Back the key file up** somewhere safe and private — a password manager, or an encrypted USB stick. Never commit it, and never attach it to a release.

- **If it leaks,** someone could sign a build that consoles would accept, so move to a new key:
  1. Make it somewhere new: `python tools/sign_release.py --new-key --key <new key path>`. That rewrites `UpdateKey.h`.
  2. Build that, and sign it with the **old** key, so existing installs accept it. The script won't, as the old key no longer matches `UpdateKey.h`, so use `openssl` directly: `openssl dgst -sha256 -sign <old key path> -out Omni360.xex.sig Release/Omni360.xex`.
  3. Release it. Sign every release after it with the new key, and move the new key to the default path (or pass `--key`).
- **If it's lost,** builds signed with a new key won't install over versions that trust the old one. Everyone would have to replace `Omni360.xex` by hand once, to a build carrying the new `UpdateKey.h`; from then on, updates work again.

`openssl` does the signing. Git for Windows includes one, and the script finds it on the `PATH` or in Git's folder.

## Each release

### 1. Set the version

`CURRENT_VERSION` in `src/settings.h`, e.g. `"0.2.4-beta"`.

Versions are compared as `MAJOR.MINOR.PATCH`, then an optional suffix after a `-`: `0.3.0` is newer than `0.3.0-beta`, which is newer than `0.2.9`, and `beta.10` is newer than `beta.2`. The tag is the version with a `v` in front: `v0.2.4-beta`.

### 1b. Bring the languages up to date, then compile them

Every release ships with no language behind, so nothing piles up. If `src/Strings.def` has changed since the last release, start with the template and English (Canada):

```
python tools/make_languages.py --template
```

```
python tools/make_en_ca.py
```

Then list what the languages need. That's all of them except English (Canada), including the ones a person translated:

```
python tools/make_languages.py --todo
```

This writes `Languages/todo/<code>.txt` for each language that's behind. Each file has two parts: lines that are **new**, and lines whose **English changed** since they were translated. A changed line comes with a `# was:` comment showing the old English. Changed lines never show up as missing, because the old translation is still there saying the old thing, so they're found from git history.

Translate the text after each `=` in those files, keeping every `{1}`-style placeholder and the words each language already uses (look at the file for its Store, Queue, title updates and so on). For a changed line whose translation still says the right thing, as when only the English capitalization changed, write the existing translation back. Then:

```
python tools/make_languages.py --merge
```

This puts the lines into each language file in the template's order. A line left as the English is skipped, so nothing goes in untranslated by accident. A changed line given back unchanged is recorded as checked in `tools/data/translations-reviewed.txt`, so it isn't flagged again. If `zh-cn.txt` changed, cut its font again so the new characters are in it: `python tools/make_cjk_font.py <NotoSansSC[wght].ttf>`, then `python tools/make_font_data.py` (`Languages/README.md` says where the font comes from). Run `--todo` once more: every language should say "up to date", and the todo files are removed.

Finally, compile:

```
python tools/make_languages.py
```

This compiles every `Languages/<code>.txt` into `src/LanguagePacks.h`, so the XEX carries them, and prints how many lines each one translates. It ends with a `WARNING` line for any language still behind, or with many lines that are only copies of the English, which should never be there at release time. `Languages/README.md` has the details.

### 2. Build and sign

Build the Release configuration (see `COMPILING.md`), then:

```bash
python tools/sign_release.py Release/Omni360.xex
```

It checks the file is an XEX and that your key matches `UpdateKey.h`, writes `Release/Omni360.xex.sig`, verifies it with the public key alone, and prints the XEX's SHA-256 — handy for telling two builds apart, though nothing needs it in the release itself. The signature is what the app checks, and it covers the same ground: a hash printed beside the file on the release page proves nothing a tampered page couldn't also claim.

Then **set the signed pair aside straight away**, before anything else rebuilds:

```bash
mkdir -p Release/dist/v0.2.4-beta
```

```bash
mv Release/Omni360.xex.sig Release/dist/v0.2.4-beta/ && cp Release/Omni360.xex Release/dist/v0.2.4-beta/
```

A rebuild changes the XEX's bytes even when the source hasn't changed, and the signature would no longer match — the app would refuse the release ("Its signature doesn't match"). `Release/` is ignored by git, so none of this can be committed by accident.

### 3. Commit, tag and push

```bash
git commit -am "Version 0.2.4-beta"
```

```bash
git tag -a v0.2.4-beta -m "Omni360 0.2.4-beta"
```

```bash
git push && git push origin v0.2.4-beta
```

Don't move a tag that's been published, or replace a release's files with a different build: two different builds would then both claim the same version. Fix a bad release with a new version instead.

### 4. Put it up as a draft

Draft first, always. A draft is invisible: it isn't on the releases page, and the update check can't see it, so no console is offered the release while it sits in this state.

```bash
gh release create v0.2.4-beta --draft --title "v0.2.4-beta" --notes-file notes.md Release/dist/v0.2.4-beta/Omni360.xex Release/dist/v0.2.4-beta/Omni360.xex.sig
```

Or in the browser: **Releases → Draft a new release**, choose the tag, attach **both** files from `Release/dist/vX.Y.Z/` — `Omni360.xex` and `Omni360.xex.sig` — and **Save draft** rather than Publish.

### 4b. Attach the PC helper

```bash
sh tools/release_helpers.sh v0.2.4-beta
```

This attaches the helper to the draft: `Omni360Helper.exe`, `Omni360Helper-linux` and `Omni360Helper-macos.zip`, a `.sig` beside each, and `Omni360Helper-version.txt`. Running helpers update themselves from the newest release. They read the version file, and they only install their platform's file if its signature checks out against the release key, the same key as the XEX's. So the script signs with your key and needs it here.

First run `python tools/make_helper_catalog.py`. It writes `helper/catalog.json`, the Store's games that the helper's **Download games on this PC** page lists, and `helper/dash_meta.go`, their Title IDs, regions and LaunchBox art maps in the same order, from the same generated headers the console uses. Commit them if they changed: then the helper changed too, and needs the steps below.

The helper changes far less often than the app. If nothing in `helper/` changed since the last published release, the script copies that release's helper files over and builds nothing. Otherwise:

- **Bump `helperVersion` in `helper/version.go` first.** The script stops if it matches the last release's, because running helpers wouldn't see the update. Bump the two `1.x.0.0` versions in `helper/winres/winres.json` to match and remake the `.syso` (the command is in `tools/build_helper.sh`). The Mac app takes its version from `version.go` by itself.
- It builds Windows and Linux here (`tools/build_helper.sh`, which needs Go: `winget install GoLang.Go`), signs them, and attaches them.
- It starts the **Helper for macOS** workflow, waits for it to attach the zip (a few minutes), then signs that zip and attaches the signature.

If `protocol` in `helper/version.go` changed, change `PC_HELPER_PROTOCOL` in `src/PcHelper.cpp` to match in the same release. Consoles and helpers on different protocols don't use each other: Settings and the helper's tray each say which one needs updating.

### 5. Read the notes, then publish

**The notes are read and approved by you before the release goes out.** They are the one part of a release no script can check and the part everybody sees, so if someone else drafted them — Claude included — they do not go out unread. Read them back as they'll appear:

```bash
gh release view v0.2.4-beta --json body --jq .body
```

Reword until it sounds the way you want (`gh release edit v0.2.4-beta --notes-file notes.md`), then publish:

```bash
gh release edit v0.2.4-beta --draft=false --latest
```

`--latest` puts it on the repository's front page. Don't pass `--prerelease`: a pre-release is only offered to people already running one (a version with a `-` suffix), and never shows as the latest.

Then take the PC helper's files off the release before it:

```bash
sh tools/trim_old_helpers.sh
```

The update check reads GitHub's list of the 20 newest releases, and every attached file makes it longer. Versions up to 0.28.0-beta give up when it passes 256 KB and say they couldn't reach GitHub, so the list has to stay small for them forever. Running helpers only update from the newest release, so older copies of its files aren't needed. The script prints the list's size and warns if it's still too big. Never run it while the new release is a draft: until it's published, running helpers update from the release before it.

The notes themselves stay editable after publishing — they aren't signed, and the console reads them fresh each time it looks. The XEX and its signature don't: see step 3.

### Writing the notes

The app shows a release's notes in **Settings → System → Release notes**, with the Markdown taken out: headings, bold, links (as their text) and `-` lists come through, as plain paragraphs and bullets. So keep them to:

- a heading and a line or two of what's new;
- short paragraphs and `-` bullet points — no tables, images or code blocks;
- what someone on an older version needs to do, if anything;
- a casual voice — the way you'd tell someone what changed, not a formal changelog;
- the features, not how they work. No formats, protocols, size limits, file names or source files: someone reading this in Settings wants to know what's new. The breakdown belongs in the commit messages, where whoever needs it will look.

About sixteen lines fit on the console's screen; the rest is cut off there, though not on GitHub.

## Checking it worked

Running the previous version, **Settings → System** should offer the new one within a few seconds of starting; **Update** should download it, **Restart** should start it, and it should then say *up to date*. The previous XEX is kept beside the new one as `Omni360.xex.old`.

To test before telling anyone, build the same code with `CURRENT_VERSION` set to the previous version, put that on a console, and update from it. Put `settings.h` back afterwards.

If it goes wrong, the screen says which step failed, and `DebugInfo.txt` has an `[update]` line:

| On screen | Usually means |
|---|---|
| *This release isn't signed* | `Omni360.xex.sig` isn't attached. The app still announces the release, but points people to GitHub instead of offering Update. |
| *Its signature doesn't match* | The XEX attached isn't the one that was signed — usually a rebuild. Attach the pair from `Release/dist/`. |
| *It couldn't be downloaded from GitHub* | Either file failed to download, or the XEX's size didn't match what the release lists. |
| *It couldn't replace the current version* | The rename on the console failed; the old version is untouched. |

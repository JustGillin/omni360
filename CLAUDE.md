# Omni360

An Xbox 360 app: a dashboard, store and library in one. C++ for the XDK and Visual Studio 2010, so it can't be built or run here; `COMPILING.md` has the setup. Source is in `src/`; `docs/docs.md` indexes everything else.

## Keep the docs true, in the same commit

A change isn't done while a document still describes the old behaviour. When a change affects what someone sees or does, update the page that describes it in the same commit:

| If the change touches... | Update |
|---|---|
| a feature someone would notice, or its limits | `README.md` (What it does, Known limitations, screenshot captions) |
| setup, folders, settings, sign-in, troubleshooting | `docs/Setup Guide.md` |
| how a feature works underneath, or which files do it | `docs/how-it-works.md` |
| a project, folder or core file added, removed or renamed | `docs/project-layout.md`, and `COMPILING.md` if the build changes |
| themes, `theme.txt`, Edit Home settings | `docs/themes.md` |
| the Theme Store | `docs/theme-store.md` |
| the PC helper (`helper/`) | `docs/pc-helper.md` |
| download speed, or what the speed test says | `docs/download-speed.md` |
| something Omni360 can or can't do that `docs/comparison.md` lists | `docs/comparison.md`'s Omni360 column and section |
| releasing, signing, translations | `RELEASING.md`, `Languages/README.md` |

Search the docs for the feature's name, its setting or its file before finishing: a behaviour is often described in more than one place (the README and the Setup Guide both cover downloads, for example). If a page is wrong about something you didn't change, fix it or say so.

Don't write new documents about how the code works inside. That goes in comments in the source, beside the code, where it stays true: most files open with what they do, and the networking layer is described at the top of `src/downloadFile.h` and `src/XboxTLS.h`. A new page in `docs/` is for people using Omni360, or for an overview the source can't give. Add any new page to `docs/docs.md`.

Notes kept while working (audits, handoffs, snapshots) go in `docs/dev/`; nobody keeps them current.

## Checks

- `python tools/check_doc_links.py` checks every relative link, image and #section in the Markdown. Run it after renaming or deleting a page, a heading or a linked file. The Docs workflow runs it on every pull request.

## Writing

- Canadian spelling: colour, favourite, behaviour.
- Say what the user sees and presses: **Settings → Library**, **Y → Change cover**, the button names as the footer shows them.
- Say only what the code or a test on a console shows. Where something is measured, say when and on what.
- Release notes are read and approved by the maintainer before a release goes out (`RELEASING.md` step 5): draft them, never publish them.

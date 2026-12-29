# Plan: the PC helper makes PC REQUIRED ports

Written 2026-12-28, after bc8000d put 17 ports in `featured.json`'s
`pc_ports`. Each of them shows its steps today. This plan is how the PC
helper does those steps itself, so **A** on one of them offers **Make it on
my PC** while the steps stay as the fallback. Nothing here is built yet.

## What the user sees

1. On the console, a PC REQUIRED port's details offer **Make it on my PC**
   when a helper is paired and the entry has a recipe. With no helper, the
   steps show as they do now.
2. The helper's tray (and its page on the PC) says what it needs: "Omni360
   wants to make Grand Theft Auto 2. Pick your copy's Setup.exe", with a
   file picker. Where it can, it finds the copy itself first (Steam's
   library folders by app id, GOG's install paths), and asks only to
   confirm.
3. Before running a maker's program, the helper asks on the PC: "Run
   Gta2Conv.exe from MDashK/Grand-Theft-Auto-2-Recompiled v1.0?"
4. The console's Queue shows the job: **Waiting for your PC** while the PC
   needs an answer, then the PC's progress (converting, building), then the
   transfer at the helper's usual ~10 MB/s.
5. The finished folder lands in `Ports\<folder>`, and the port shows as
   installed.

## How it works

- **Recipe**: a `recipe` object on a `pc_ports` entry, using a small set of
  step types that the helper implements. Never a shell line from the JSON.
  - `input`: what the user provides: a Steam app id and/or a file pattern
    (`Setup.exe`, `*.cue`, `isaac-ng.exe`), with sizes or hashes where the
    port names one version.
  - `fetch`: the release asset to download on the PC (the converter zip),
    from the entry's own repo only, as the console already insists.
  - `run`: an executable from that zip, with arguments that may name the
    input and the output folder; `copy`: files from the user's copy.
  - `output`: the folder to send, and the files that must be in it, so a
    failed conversion is caught on the PC, not on the console.
- **Transfer**: the console pulls the folder file by file from the helper
  with its pairing token, the way it pulls downloads today, so the console
  still checks and installs and a pause carries on. It's a new queue job
  kind, "from your PC", with its file list and sizes. Pulling instead of the
  helper pushing over Omni360's FTP server means no FTP password on the PC.
- **What stays on the PC**: the helper's work folder sits under its data
  folder and is deleted once the console has everything. Some makers (Isaac)
  ask that the result never be shared, and nothing leaves the local network.
- **Old apps**: an app that doesn't know `recipe` ignores it and shows the
  steps, so recipes can ship before the app does.

## Which ports, in order

| Phase | Ports | What the helper does |
|---|---|---|
| 0: the plumbing | Balatro, S.T.A.L.K.E.R., Undertale | Only `copy`: finds `Balatro.exe`, `gamedata.db0`-`.dbd`, `data.win` in the Steam/GOG folder. Proves the job, the picker and the transfer with no maker's program run. |
| 1: converters | GTA 2, Daytona USA (PC), Sonic R, Rush 2049, Barnyard | Runs the maker's Windows converter. MDashK's four are .NET 8 GUIs, as is Barnyard's `Instalador.exe`: check for command-line options first. Without them, the helper opens the program, names the output folder in its message, and watches for the files. |
| 2: discs and IA | Rush 2049, Chupathingy, NSMBW, Alien Trilogy | The input can come from Internet Archive through the helper, which already downloads from it with the user's keys: Rush 2049's N64 ROM and Dreamcast GDI then need no input at all. Chupathingy's maps from a Halo disc image (xiso), NSMBW's `files`/`sys` with `dolphin-tool extract`, and Alien Trilogy's import script (Python, or rewritten in Go). |
| 3: WSL builds | God of War Collection, Slay the Spire 2 | Windows only. Checks WSL (`wsl -l -q`) and offers to install it (admin, then a restart), runs `installer\install.ps1 -Game -Out` or `Spire360Setup.exe`, shows its progress, and survives the PC sleeping. They take an hour to a few hours and 20-25 GB. |
| Not planned | Isaac, Cuphead, CloverPit, Everything is Crab | Need a full developer toolchain (Visual Studio, LLVM, xsdk, vulkan4xenon). Steps only, unless their makers ship a one-click build like Spire360Setup. |

Also from today's run: **F-Zero X** and **Ibara** fit phase 2 (a build or
`ps2extract.exe` on a ROM or disc that IA has). **Deus Ex** needs Omni360 to
start `DXLauncher.xex` rather than the largest `.xex`: a per-port `xex`
field. That's a small change of its own and is needed before Deus Ex can be
listed at all.

## Questions to settle first

1. Is it all right for the helper to run a maker's program, after a yes on
   the PC each time (or once per version)?
2. Windows first, with Linux where a recipe is only `copy` or `install.sh`,
   and the Mac later?
3. Should we ask the makers to add command-line options to their converters
   (MDashK's four, Barnyard's), and tell them Omni360 lists their ports?
   Either needs your approval before anything is posted.
4. Keep the finished folder on the PC for a reinstall, or always delete it?

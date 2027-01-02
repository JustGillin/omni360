# Files and drives

Copying files, USB drives, memory units, and connecting from a PC.

**On this page:** [Browse files](#browse-files) · [Installing from an ISO](#installing-from-an-iso) · [USB drives](#usb-drives) · [exFAT and NTFS USB drives](#exfat-and-ntfs-usb-drives) · [Memory units](#memory-units) · [Connecting over FTP](#connecting-over-ftp) · [Game names beside title IDs](#game-names-beside-title-ids) · [Omni360's own files](#omni360s-own-files)

## Browse files

**Settings → Storage → Browse files** copies, moves, renames and deletes on any drive.

- **Copies and moves run in the Queue**, one at a time, so you can keep browsing.
- **Copying a folder onto one with the same name merges them.** Anything already there is kept, never overwritten. If you move it, those files stay behind in the old folder.
- **Your library updates itself** when they're done, so a game you copied in shows up.

## Installing from an ISO

Press **A** on an `.iso` in **Browse files**. It installs as that game's disc would, and the ISO stays where it is. Keep the drive plugged in until it's done.

The console's own drives can't hold a file of 4 GB or more, so to install a bigger ISO, put it on an exFAT or NTFS USB drive.

## USB drives

Use a drive formatted **FAT32** to keep games on. It shows up as `Usb0:` or `Usb1:`, as in Aurora. Omni360 can't read one the Xbox Dashboard set up as Xbox storage.

If a third drive doesn't show up, unplug one of the others. The console seems to handle only two USB storage drives at a time.

## exFAT and NTFS USB drives

The console can't use these by itself, so Omni360 reads them. They're marked **Read only** in **Browse files**. You can copy files off one, install an ISO from it, and pick covers, wallpapers, fonts, startup videos, music and trainers from it. You can't write to it, or play games from it.

When you copy from one:

- A file of 4 GB or more isn't copied.
- Names longer than 42 characters are shortened, and characters the hard drive doesn't allow, such as commas, become `_`.
- On NTFS, encrypted files, and ones Windows keeps compressed with `compact /exe` or OneDrive, can't be read. Folders with ordinary NTFS compression are fine.
- A folder of sounds has to be copied to the hard drive before you can use it.

## Memory units

A memory unit shows up in **Browse files** as `Mu0:` or `Mu1:`. Built-in memory, such as a 4 GB Slim's or a drive fitted in its place, is `OnBoardMU:`. You can copy, move, rename and delete on them like on the hard drive, and over FTP they're `/Mu0`, `/Mu1` and `/OnBoardMU`.

**Settings → Storage** lists them as **Memory unit 1**, **Memory unit 2** and **Built-in memory**. To keep games or apps on one, [add its folder](library.md#where-omni360-looks) as you would on a USB drive.

## Connecting over FTP

Turn on **Settings → Internet → FTP server**. It runs while Omni360 is open. In an FTP app such as FileZilla, on a PC on the same network, enter:

| | |
|---|---|
| **Host** | the console's address, shown in that setting, without the `ftp://` |
| **Port** | `21` |
| **Username** | `xboxftp` |
| **Password** | `xboxftp` |

**Only use it on a network you trust**, and never open port 21 to the internet on your router. Everyone knows the default password, and FTP isn't encrypted.

To change the username and password, add these lines to `settings.txt`, beside `Omni360.xex`, and restart Omni360:

```
ftp-user: yourname
ftp-password: yourpassword
```

Each can be 3 to 63 characters, without a colon. Put nothing else on the line.

**Uploads are slower while Omni360 is downloading**, as they share the connection. For a big folder, pause the Queue first.

Two extra commands: `SITE REBOOT` restarts the console, and `SITE EXEC /Hdd1/Homebrew/App/default.xex` closes Omni360 and starts that file, from Hdd1, a USB drive or a memory unit. Both stop downloads and installs first, and wait while a message or menu is open on the console.

## Game names beside title IDs

A folder named with a title ID shows the game's name beside it, like `41560845 (Blur)`. **Settings → Library → Game names in file lists** turns that off.

To add or fix a name, put a `TitleNames.csv` beside `Omni360.xex`, saved as UTF-8, with one game a line:

```
41560845,Blur
4D5307E6,"Halo 3"
```

Lines starting with `#` or `;` are skipped.

## Omni360's own files

Omni360 keeps everything in the folder `Omni360.xex` is in.

- **Yours, so keep them:** `settings.txt`, `GameMarks.txt` (favourites, collections, hidden games), `Wishlist.txt`, `CustomCovers\`, `CustomArt\`, `Music\` and `Videos\`.
- **Private:** `ArchiveOrgKeys.txt` holds your Internet Archive keys as plain text. Don't share it, or a folder with it inside.
- **Safe to delete, as they rebuild:** `Covers\`, `Store\`, `Library.cache` and `Shaders.cache`. Deleting `Recents.txt` empties Home's recent games. Versions up to 0.48.0 also made `Fonts\Built-in\`, which isn't used anymore.

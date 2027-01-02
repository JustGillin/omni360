# Omni360 Setup Guide

From a modded Xbox 360 to your first game.

**Steps:** [What you need](#what-you-need) · [1. Copy it over](#1-copy-omni360-to-the-console) · [2. First setup](#2-go-through-first-setup) · [3. Sign in](#3-sign-in-to-internet-archive) · [4. First game](#4-install-your-first-game) · [5. Dashboard](#5-make-it-your-dashboard-optional) · [6. Aurora](#6-use-it-with-aurora-optional) · [Troubleshooting](#troubleshooting) · [More guides](#more-guides)

## What you need

- **A modded Xbox 360**: RGH, JTAG, BadUpdate, ABadAvatar or PeerPressure.
- **Internet on the console.** Use a cable if you can, as games are several gigabytes.
- **A free [Internet Archive account](https://archive.org/account/signup)**, for downloading. You can browse without one.
- **Room for games.** While one installs, you need space for the download (around 7GB) and the game (3-8GB). The download is removed afterwards.

You don't need Xbox Live, a stealth server, or a PC once Omni360 is on the console.

## 1. Copy Omni360 to the console

1. Download `Omni360.xex` from the [latest release](https://github.com/JustGillin/omni360/releases/latest).
2. Put it in a folder of its own on the console, such as `Hdd1:\Apps\Omni360\`, with no other `.xex` beside it. Use either:
   - **A USB drive.** Copy it to a FAT32 drive, then move it to the hard drive with a file manager, such as Aurora or XeXMenu. You can also run it from the USB drive.
   - **FTP**, through Aurora or whatever your console runs now.
3. Launch it from your file manager or dashboard.

Xbox 360 Neighborhood works too, but it often crashes or fails partway.

## 2. Go through first setup

It opens by itself the first time.

- **How will you use Omni360?** **As my dashboard** starts it with the console and turns on its Guide button and FTP server. **As an app** leaves those off. The next screen lets you change any of them.
- **Network** checks your connection and the services Omni360 uses. If you have a [PC helper](pc-helper.md), you can connect it here.
- **Import** shows if you have Aurora, and brings over your covers, wallpapers, favourites, folders and more. Aurora isn't changed.
- **Storage** lists your drives and the games it found. **Games** and **Apps** say where new downloads go, and **A** changes them.
- **Sign in** is for Internet Archive. See the next step.
- **Extras** checks what Original Xbox and indie games need to start. Press **A** on anything that isn't ready to fix it. Fixing the Original Xbox partition can restart the console once.

If you leave partway, it picks up at the same screen next time. To go through it again, use **Settings → System → First setup → Run again**.

## 3. Sign in to Internet Archive

First setup asks, and so does the Store when you download something. You can change it any time in **Settings → Downloads → Account**.

- **With your phone**: scan the QR code and sign in on the page it opens. Your phone has to be on the same network.
- **With the controller**: type your email and password.
- **With keys**: copy them from [archive.org/account/s3.php](https://archive.org/account/s3.php) and paste them on the phone page, under **Use keys instead**.

**If you use Sign in with Google**, Omni360 can't do that for you. Sign in to archive.org on your phone and use your keys, or add a password in your [account settings](https://archive.org/account/settings).

Your password is only sent to Internet Archive, and never saved. Omni360 keeps your account's keys in `ArchiveOrgKeys.txt`, beside `Omni360.xex`. **That file is plain text, so never share it**, or a folder with it inside. You can also make it yourself on a PC: access key on line 1, secret key on line 2.

## 4. Install your first game

1. Open the **Store** and pick a game.
2. Press **Install**, or **X** on **Install** to get its title update and DLC too.
3. Keep browsing. A popup says when it's done, and the game is in your library.

To install a disc instead, put it in the drive and press **A** on its tile on Home. [Installing from the Store](guides/store.md) covers the rest, including homebrew and ports.

**Already have games?** If first setup didn't find them, add their folder in **Settings → Library → Add a folder**. See [Your library](guides/library.md).

<a id="7-make-it-your-dashboard-optional"></a>

## 5. Make it your dashboard (optional)

This needs DashLaunch. Choose **As my dashboard** in first setup, or turn on **Settings → System → Start Omni360 when the console turns on**.

It changes `Default` in DashLaunch's `launch.ini`, and keeps a copy of the old file beside it as `launch.ini.omni360.bak`. Turning the setting off puts your old dashboard back.

**Keep a second way in**, in case `Omni360.xex` is ever missing or broken. This line in `launch.ini` opens Aurora when you hold **X** while the console starts:

```ini
[Paths]
Default = Hdd:\Apps\Omni360\Omni360.xex
BUT_X = Hdd:\Apps\Aurora\Aurora.xex
```

You can also set `Default` by hand there. DashLaunch calls the hard drive `Hdd:` and the first USB port `Usb:`, and reads the first `launch.ini` it finds, on a USB drive or the hard drive.

- **B on Home** opens a menu with **Xbox Dashboard**, **Restart** and **Turn off**. To change that, use **Settings → Home → B on Home opens**.
- **On a soft-modded console**, run the exploit first each time the console turns on. DashLaunch only loads after that, and PeerPressure's release doesn't run it at all.

## 6. Use it with Aurora (optional)

To see games you install with Omni360 in Aurora, add your games folder in Aurora's **Settings → Content → Path**, with a scan depth of at least 4. Unless you changed it, that's `Hdd1:\Content\0000000000000000`.

To bring Aurora's library into Omni360 later, use **Settings → Library → Aurora library → Import**. See [what it brings over](guides/library.md#bringing-over-auroras-library).

To open Aurora from Omni360, add the folder it's in under **Settings → Library**, and start it from the **Apps** page.

## Troubleshooting

[Troubleshooting](guides/troubleshooting.md) has fixes for the common problems. Omni360's log is `DebugInfo.txt`, beside `Omni360.xex`. Attach it if you [report a bug](https://github.com/JustGillin/omni360/issues).

<a id="connecting-over-ftp"></a>

## More guides

- [Your library](guides/library.md): folders, sorting, collections, hiding games, multi-disc games
- [Installing from the Store](guides/store.md): versions, DLC, title updates, discs, homebrew, ports and the Queue
- [Covers and artwork](guides/covers.md): your own covers, backgrounds, logos and banners
- [Startup animation, sounds and music](guides/startup-and-sound.md): including converting [your own startup video](guides/startup-and-sound.md#your-own-startup-video)
- [While you play](guides/in-game.md): trainers, the Guide, time played and System Link online
- [Profiles](guides/profiles.md): signing in at start, and your profile's page
- [Files and drives](guides/files-and-drives.md): USB drives, memory units and [connecting over FTP](guides/files-and-drives.md#connecting-over-ftp)
- [PC helper](pc-helper.md): faster downloads through your computer
- [Making a theme](themes.md)

Adapted from X-Store's setup guide by 951261.

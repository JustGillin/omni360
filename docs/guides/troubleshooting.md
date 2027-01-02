# Troubleshooting

If yours isn't here, check [Known limitations](../known-limitations.md), then [open an issue](https://github.com/JustGillin/omni360/issues) and attach `DebugInfo.txt`. It's Omni360's log, beside `Omni360.xex`.

**Downloads:** [Keys not accepted](#keys-not-accepted) · [Not enough space](#not-enough-space) · [A download slows down or pauses](#a-download-slows-down-or-pauses) · [Nothing will connect, but Aurora can](#nothing-will-connect-but-aurora-can) · [A homebrew app or port won't unpack](#a-homebrew-app-or-port-wont-unpack)

**Library and Store:** [Games are missing](#games-are-missing) · [Home's recent games are empty](#homes-recent-games-are-empty) · [A game isn't in the Store](#a-game-isnt-in-the-store) · [No DLC or updates for a game](#no-dlc-or-updates-for-a-game) · [No descriptions or wallpapers](#no-descriptions-or-wallpapers) · [Garbled game names](#garbled-game-names)

**Starting games and apps:** [A game freezes when it asks to install HD content](#a-game-freezes-when-it-asks-to-install-hd-content) · [An app says it can't connect, but works from Aurora](#an-app-says-it-cant-connect-but-works-from-aurora) · [An Original Xbox game crashes or stays black](#an-original-xbox-game-crashes-or-stays-black) · [The Original Xbox emulator won't install](#the-original-xbox-emulator-wont-install)

**Xbox Live, the Guide and DashLaunch:** [Friends and Messages are dimmed, or "Cannot connect to Xbox Live"](#friends-and-messages-are-dimmed-or-cannot-connect-to-xbox-live) · ["Turn the console off and on" after an update](#turn-the-console-off-and-on-after-an-update) · [A setting says DashLaunch isn't running](#a-setting-says-dashlaunch-isnt-running)

## Keys not accepted

Internet Archive refused your keys. Sign in again in **Settings → Downloads → Account**. If you made `ArchiveOrgKeys.txt` by hand, check that the access key is on line 1 and the secret key on line 2.

## Not enough space

The drive needs room for the download and the installed game at once. Free some space, point the games folder at a bigger drive, or pick the game's **Smaller download** under **Versions**, which only needs room for the installed game.

## A download slows down or pauses

Internet Archive's servers go quiet now and then. Omni360 drops a stalled connection after a few seconds, carries on where it stopped, and moves to another server if one keeps failing. [Download speed](../download-speed.md) has more.

## Nothing will connect, but Aurora can

Look for `WSA error 10060` in `DebugInfo.txt`. It means every connection is timing out, so something between the console and the internet is dropping them. Open an issue with the log, and say how the console is modded and which plugins it runs.

## A homebrew app or port won't unpack

If its Queue row says it ended before it was all there, press **Install** again. What came down is kept, and only the rest is downloaded.

If it says **Not enough memory to unpack it**, update Omni360. Up to v0.51.0-beta it said that about any `.zip` over 2 GB, and some `.7z` files packed at high settings.

If it says **Refused by ConsoleMods**, something has changed on their site. Please report it.

## Games are missing

- **The list is empty:** it says which folder was searched. Change that in **Settings → Downloads → Where new things go**, or add the folder your games are in under **Settings → Library**. See [Your library](library.md#where-omni360-looks).
- **Only some are missing:** the library lists up to 4096 games, and `DebugInfo.txt` says `[library] full` past that.
- **They're on an exFAT or NTFS drive:** those [can't hold games you play](files-and-drives.md#exfat-and-ntfs-usb-drives).

## Home's recent games are empty

The list fills as you start games from Omni360. Games started from another dashboard aren't recorded, and uninstalled ones drop out.

## A game isn't in the Store

Internet Archive doesn't have every game. A few dozen aren't there at all.

## No DLC or updates for a game

Internet Archive may not have any, or the game's name may be too short or different to match.

## No descriptions or wallpapers

They come from Xbox Live's servers, which DashLaunch's `livestrong` setting blocks. Turn `livestrong` off in `launch.ini` and restart. `liveblock` on its own doesn't block them. Box art and downloads work either way.

## Garbled game names

Please report it, with the game's name and a picture of how it looks.

## A game freezes when it asks to install HD content

Battlefield 3, Need for Speed: Rivals and a few others carry an add-on on their disc, and freeze asking for it if it isn't installed. This happens with games installed before v0.44.0, or made into a package on a PC.

Open the game's page, press **DLC**, pick the add-on under **On the game's disc, not installed**, then press **Install**. This works for Games on Demand packages, not for games installed as folders.

## An app says it can't connect, but works from Aurora

The app doesn't ask the console for internet access, so its connections are refused unless something lets every app online. Aurora's plugin does that while it's loaded, which is why it works from there.

Turn on DashLaunch's `sockpatch` and restart. Omni360 offers to do that when you start one of these apps. Tube360 0.4.1 is one (December 2026).

## An Original Xbox game crashes or stays black

Stealth server plugins, and the HvP2 plugin, can stop Original Xbox games from running, according to [ConsoleMods' guide](https://consolemods.org/wiki/Xbox_360:Original_Xbox_Games).

To find out, turn the console on with its power button and press eject straight away, so the tray opens. A stealth server stays off until the next restart. If the game runs now, that plugin was the cause.

## The Original Xbox emulator won't install

- **Couldn't unpack it:** update Omni360. v0.49.0 and earlier needed about twice the room.
- **The emulator's files couldn't be written:** the part of the hard drive it goes on is full or damaged. Start the game again and choose **Erase and fix**, which erases that part and installs the emulator again. Your games and saves are kept somewhere else.

If you put files of your own there, such as other emulators, they'd be erased too. To keep them, choose **Cancel**, make room in **Browse files** (the drive named **HddX**), then start the game again.

## Friends and Messages are dimmed, or "Cannot connect to Xbox Live"

> **Don't sign in to Microsoft's Xbox Live from a modded console without Insignia or a stealth server.** It's a known way to get the console banned, and no stealth server makes that risk zero.

Those screens need a profile signed in to Xbox Live, and Omni360 only signs you in on the console. If you use **Insignia or a stealth server**:

1. Turn on **Settings → Internet → Sign in to Xbox Live at start**.
2. Make sure `liveblock` is off in DashLaunch's `launch.ini`.

**Error `80151912` with a stealth server**, until you start a game: the server's plugin has to know Omni360's title ID, `FFFF0360`. Ask its makers to add it.

## "Turn the console off and on" after an update

Updating restarts Omni360, but its part of the Guide stays on the old version until the console is turned off. Do it when it suits you, then open Omni360.

## A setting says DashLaunch isn't running

On a soft-modded console, DashLaunch only loads once the exploit has run, so start that first each time. PeerPressure's release doesn't run DashLaunch at all. Without it you can still use Omni360, but not as your dashboard, and the settings in **In game** won't work.

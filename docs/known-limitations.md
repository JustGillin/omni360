# Known limitations

What Omni360 can't do yet, or does in a way that might surprise you. If something isn't working, try the Setup Guide's [Troubleshooting](Setup%20Guide.md#troubleshooting) too. If it's in neither, [open an issue](https://github.com/JustGillin/omni360/issues).

## Downloads

- **Speed depends on where you are.** The console's network port takes about 11 MB/s at most. One on a cable got a whole 5 GB game in 11 minutes, installed as it downloaded (December 2026). Wi-Fi, a slow server or a long way to it takes longer. **Settings → Internet → Speed test** shows what yours gets, and the [PC helper](pc-helper.md) can help, up to about 10 MB/s. [Download speed](download-speed.md) has the measurements.
- **A few dozen games aren't in the Store**, as Internet Archive doesn't have them.
- **About 30 games come only as compressed RARs**, such as the DiRT series and Deadpool. They're unpacked as they download, like any other game. But if you pause one, or turn the console off, with little room left on the drive, the part already unpacked is downloaded again.
- **A smaller download always installs as a folder** (`default.xex`), even with **Install games as** set to Games on Demand. Omni360 checks that it unpacked without damage, but not against the original disc. Games whose discs have add-ons to install, such as Halo 4 and Grand Theft Auto V, don't have one.
- **DLC can be matched to the wrong pack.** Packs are named every which way, so the search is loose on purpose. You always confirm the pack yourself.
- **Ports need an Internet Archive sign-in, and room.** Twilight Princess's and Resident Evil 4's disc images are 1.4 GB each. Some ports build their game data the first time they start, which takes a few minutes.

## Discs

- **A scratched disc can fail partway through an install.** Lower the disc read speed in Settings and try again.
- **"Unrecognized Disc" on BadAvatar/XeUnshackle consoles.** The console checks a disc that's already in the tray while the exploit is starting, and rejects it until it's taken out. Eject it, put it back, and it plays. Omni360 can still read and install it either way.

## Library

- **It lists up to 4096 games.** Each disc of a multi-disc game counts, even when they show as one tile. Past that, the folders listed last in **Settings → Library** aren't all read.
- **A multi-disc game installed some other way**, from real discs or another tool, can't be uninstalled by version from its Store page, since Omni360 can't tell which disc is which. If the Store doesn't have the game, you can still uninstall it from the library.
- **Time played starts counting once Omni360 has opened**, each time the console is turned on. As your dashboard, that's from the start. Turning the console off in the middle of a game loses up to a minute.

## Xbox Live and System Link

- **Descriptions, artwork and wallpapers need Xbox Live's servers.** If DashLaunch's `livestrong` is on, or something else on your network blocks them, those won't load. `liveblock` on its own doesn't block them. Original Xbox icons come from MobCat's list and aren't affected.
- **System Link online hasn't been tried in a match yet.** On one console it starts, connects, and games run with it (January 2027). Aurora's LiNK is a separate system: a friend using LiNK won't see you.

## Screen and keyboard

- **On a 4:3 TV, Home is drawn in a 16:9 band** across the middle, with the wallpaper above and below, so every theme keeps its layout. The rest of the app uses the whole screen.
- **The on-screen keyboard shows what you type**, keys included.

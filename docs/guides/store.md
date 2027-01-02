# Installing from the Store

Games, DLC, title updates, homebrew and ports, and how the Queue works.

**On this page:** [Install a game](#install-a-game) · [Wishlist](#wishlist) · [DLC and title updates](#dlc-and-title-updates) · [Install a disc](#install-a-disc) · [The Queue](#the-queue) · [Uninstall a game](#uninstall-a-game) · [Homebrew](#homebrew) · [Ports](#ports)

Nothing downloads unless you choose it. Downloads come from Internet Archive, so you need to [sign in](../Setup%20Guide.md#3-sign-in-to-internet-archive) first.

## Install a game

1. Open the **Store** and pick a game.
2. Press **Install**. It joins the Queue and installs as it downloads, and you can keep browsing.

A 5 GB game took 11 minutes on one wired console (December 2026). At 2-3 MB/s it's 30-40 minutes. [Download speed](../download-speed.md) has more.

**To get everything at once**, press **X** on **Install**. Omni360 looks for the newest title update for that region and DLC packs named for the whole game, and shows what it found before anything goes in the Queue.

**To get another edition**, pick one under **Versions**. USA and World versions come first, and all the discs of a game count as one version. Each shows its size and languages, and **Y** shows every language and the title ID.

**If your connection is slow**, pick the **Smaller download** at the end of the list, where there is one. It's the same game, usually a bit over half the size, and installs as a folder.

## Wishlist

No room for a game yet? Press **Y** on its page to add it, and **Y** again to take it off. **X** on the Store's front page opens the list.

## DLC and title updates

Open the game's page, from the Store or with **X** on the game in your library, then press **DLC** or **Title updates**.

- **You pick what to download.** Omni360 searches by name and ranks what it finds, and the match can be wrong, so read the name before you confirm. Anything you already have is marked.
- **They go with the version you chose.** Some editions have DLC and updates of their own, such as Batman: Arkham Asylum's Game of the Year Edition. If the game is in your library, its version is already picked.
- **On the game's disc, not installed**: an add-on that came on the disc, such as an HD texture pack. Press **A** to install it from the game you already have, with nothing to download.
- **Installed updates** are listed by number, like **Title Update 27**. If some show no number, **Find more online** looks them up. Press **A** on one for its details and where it is.

## Install a disc

Put the disc in. It shows up as the first tile on Home and in Games, and **A** lets you install it.

- It installs as Games on Demand in your games folder, along with any add-ons on the disc for that game.
- If you already have that disc installed, Omni360 asks first.
- You can also install [from an ISO](files-and-drives.md#installing-from-an-iso).

## The Queue

- **X** stops a download or install, or clears a finished one.
- **Y** turns the console off once everything's done.
- **Games install one at a time.** The next one starts downloading while the last one finishes installing, if there's room for both.
- **DLC, updates and apps** can download alongside a game. To have them take turns instead, turn on **Settings → Downloads → One download at a time**.
- **Recently installed games** sit along the top. Press **A** on one to play it.

**Downloads survive a restart.** If you quit Omni360 or turn the console off, each one carries on from where it stopped next time. A paused one stays paused, and one that failed waits until you start it again from the game's page. **Update** waits until nothing in the Queue is running, because updating restarts Omni360.

## Uninstall a game

Press **Uninstall** on its page. Its DLC and title updates stay.

## Homebrew

**Store → Homebrew** lists apps, homebrew games and emulators from ConsoleMods, the same ones as Aurora's Homebrew Store.

**Featured**, at the top, has apps whose creators agreed to be in the Store. They come from their own GitHub pages and are always the latest release. If one says it's still asking GitHub for its release, try again in a moment.

Press **Install** on an item's page, then **Play**. Each one shows up on the **Apps**, **Homebrew** or **Emulators** page in your library.

**If an app can't get online**, it probably needs DashLaunch's `sockpatch`. Omni360 offers to turn it on when you start one of those apps. [Troubleshooting](troubleshooting.md#an-app-says-it-cant-connect-but-works-from-aurora) explains why.

## Ports

**Store → Ports** has games rebuilt to run on the Xbox 360 itself. [Xbox 360 ports](../ports.md) is the whole list.

**Install** gets the port from its maker's page. Most ports also need the original game, so Omni360 brings that from Internet Archive, checks it's the right version, and puts it where the port looks for it. Everything goes in the port's own folder under `Hdd1:\Ports`, or wherever you chose in **Where new things go**. Installing it again keeps the game you already have.

Some can't be installed straight from the Store, and say so:

### PC REQUIRED

You make these on a PC from your own copy of the game. **Set up on a PC** on the port's page shows the steps and which folder to copy it to, usually `Ports\<its name>`. After that it plays from **Ports** like any other. For some of them, **Install** gets the console's part first. A few are made onto a USB drive and play from there.

### NO RELEASE

The maker hasn't posted a build yet. The page says what it is and where to follow it.

### UNOFFICIAL

Someone else built a copy of a port that has no release: so far, only Tokyo Games. Omni360 doesn't host these or check them. Their downloads sit behind pages full of ads that only a person can get through, so use a browser with an ad blocker. A PC is easiest.

1. Press **Get it from Tokyo Games**. The console shows an address for a PC and a QR code for a phone. Leave it on that screen.
2. On the page that opens, press **Open Tokyo Games** and go through their download pages until MediaFire opens. Download the file there.
3. Go back to the Omni360 tab, choose the file and press **Send to the Xbox**. Leave it zipped.

It takes a `.zip` or `.7z` of up to 4 GB. If you get a `.rar`, unpack it on a PC and put the folder in a `.zip`. If the copy doesn't include the game it needs, Omni360 gets that from Internet Archive afterwards.

On a phone, uBlock Origin in Firefox works on Android. On an iPhone, use an ad-blocking content blocker for Safari, such as AdGuard, or a browser that blocks ads, such as Brave.

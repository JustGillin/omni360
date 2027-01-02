# Omni360 Helper (PC/Mac)

Omni360 works on its own, but if you have a computer on the same network, **Omni360 Helper** can often make Store downloads faster. The computer downloads from Internet Archive and hands the game straight to the console over your network, while the console still checks, installs and manages everything. It works for disc games, Arcade games, DLC and title updates.

The console tops out around 10 MB/s through the helper on a network cable. On its own, one on a cable averaged 8 MB/s from a good server (December 2026), and it can be much less from a slow or distant one. On Wi-Fi, the console's link to your computer is usually the slow part: one console on a Wi-Fi adapter got 0.5-1.7 MB/s from the helper (December 2026), while the computer had the game at full speed. A cable, or a powerline adapter, makes the most difference. How much it helps depends on your internet and on Internet Archive that day: see [Download speed](download-speed.md) for why it's faster and why sometimes it isn't.

## Setting it up

1. Download the helper for your computer from the [latest release](https://github.com/JustGillin/omni360/releases) and run it:
   - **Windows:** `Omni360Helper.exe`. Allow it through Windows Firewall when asked (private networks are enough). It sits in the system tray.
   - **Mac:** `Omni360Helper-macos.zip`, which unzips to *Omni360 Helper*. Move it to **Applications** with Finder before you open it: opened where it unzipped, macOS runs it from a read-only copy that can't update itself. The first time, right-click it and choose **Open**, since it isn't from the App Store. Allow incoming network connections when macOS asks. It sits in the menu bar.
   - **Linux:** `Omni360Helper-linux`. Browsers drop a downloaded file's permission to run, so give it back before starting it: right-click it → **Properties → Permissions → Is executable**, or `chmod +x Omni360Helper-linux` in a terminal. One user had it working on CachyOS with KDE Plasma (issue #83). Linux doesn't ask about its firewall the way Windows and macOS do, so if yours is on, open TCP port 36061 to your local network yourself, or the console finds the computer but can't pair ("check your firewall settings"):
     - ufw (CachyOS, Ubuntu, Mint): `sudo ufw allow from 192.168.0.0/16 to any port 36061 proto tcp` (use `10.0.0.0/8` if your network's addresses start with 10.)
     - firewalld (Fedora, openSUSE): `sudo firewall-cmd --permanent --zone=home --add-port=36061/tcp`, then `sudo firewall-cmd --reload`

     Its icon needs a desktop that shows tray icons. GNOME doesn't without an extension such as AppIndicator, but the pairing question still appears as a dialog if `zenity` or `kdialog` is installed (most GNOME and KDE desktops have one).

     With no desktop, such as on a server or over SSH, start it with `./Omni360Helper-linux -terminal`. It shows no icon or dialogs, and you allow the Xbox by typing the code from your TV into the terminal. Press Ctrl+C to quit. Over SSH, start it inside `tmux` or `screen`, or it stops when you disconnect. Add `-cache <folder>` to choose where downloads go.
2. On the console: **Settings → Downloads → Your PC → Find PC**.
3. Your computer asks whether to allow the Xbox. Check it shows the same code as your TV, and allow it. That turns on **Download through your PC** in **Settings → Downloads**; turn it off there to download on the console instead, and stay paired.

<table>
  <tr>
    <td width="55%"><img src="screenshots/helper-pair.png" alt="The helper asking whether to let the Xbox at 192.168.68.72 download through this PC, with the code 0274"><br><sub><b>Pairing</b>: allow the Xbox once, after checking the code matches your TV.</sub></td>
    <td width="45%"><img src="screenshots/helper-tray.png" alt="The helper's tray menu: connected to the Xbox, downloading 007 - Nightfire at 11.0 MB/s"><br><sub><b>The tray menu</b>: whether your Xbox is connected, and what's downloading.</sub></td>
  </tr>
  <tr>
    <td colspan="2"><img src="screenshots/helper-queue.png" alt="The Queue: 007 - Nightfire downloading through the PC at 10.1 MB/s, its numbers in green with + PC, and a green monitor beside the clock"><br><sub><b>On the console</b>: a download coming through your PC shows its speed in green with <b>+ PC</b>, and the monitor beside the clock says the helper is connected.</sub></td>
  </tr>
</table>

<details>
<summary><b>On a Mac</b></summary>

<table>
  <tr>
    <td width="60%"><img src="screenshots/helper-mac-pair.png" alt="The Mac helper asking whether to let the Xbox at 192.168.68.72 download through this Mac, with the code 1811"><br><sub><b>Pairing</b>: the same check, as a Mac dialog.</sub></td>
    <td width="40%"><img src="screenshots/helper-mac-firewall.png" alt="macOS asking whether Omni360 Helper may accept incoming network connections"><br><sub><b>The firewall</b>: choose Allow, or the Xbox can't reach it.</sub></td>
  </tr>
  <tr>
    <td colspan="2"><img src="screenshots/helper-mac-menu.png" alt="The helper's menu bar menu: connected to the Xbox, downloading 007 - Blood Stone at 7.8 MB/s"><br><sub><b>The menu bar</b>: whether your Xbox is connected, and what's downloading.</sub></td>
  </tr>
</table>

</details>

## While it's running

- A small green monitor sits beside the clock on the console.
- On the Queue, a download coming through your computer shows its speed in green with **+ PC**.
- The helper's icon is a green disc that spins while it downloads, and its menu shows the game and the speed. It turns grey when no Xbox is connected, such as when Omni360 is closed.
- **Console Status** on the helper's local page shows whether the Xbox is connected, its address, what it is doing, the queue, and both the console's speed and this PC's download speed. The page refreshes by itself, so a long download can be watched with the TV off. This status view was suggested by IDIR54. An older Omni360 that does not send a report still shows as connected from its last check-in, with speeds measured from what this PC fetches and serves.

## Downloads the PC fetches ahead

When you queue a game, a DLC pack or a title update, the console tells the helper about it. While the console is downloading, the helper leaves the rest of the queue alone, so the two don't split Internet Archive's speed. Once the console stops downloading, while it installs or **when you switch it off**, the helper fetches what's queued, one file at a time in the order you queued them. The console doesn't wait for its turn to copy the next game over either: once it has all of one, it starts on the next while the first is still being installed, if its drive has room for both. Leave the PC on and they're ready when you come back: when Omni360 starts again with something left in the Queue, it gives the helper up to 15 seconds to answer before it goes to Internet Archive instead. The Queue shows a waiting job as coming from the PC with a percentage, so you can see how far along it is. It works for whole archive.org files (a Store game, a whole DLC pack, a title update); a single file picked out of a pack is read from its own address and isn't fetched ahead.

## Downloading games with the console off

The helper can fetch Store games on the PC before the Xbox is switched on. In the helper's menu choose **Download games on this PC**. A page opens in your browser with the Store's games and a download queue.

With `-terminal` there is no menu, so the helper prints the page's link when it starts. The link changes with every start, including the restart after an update, and works only on that computer. To open it from another one, forward its port over SSH, with the number after `127.0.0.1:` in the link: `ssh -L 41234:127.0.0.1:41234 you@computer`. Then open the link there.

- **Your Internet Archive keys:** Store downloads are private on archive.org, so the helper needs your own access key and secret key (from <https://archive.org/account/s3.php>). Save them on the page. They are kept only on this PC, in the helper's data folder, never shown again, and only sent to archive.org.
- **Pick games:** search the Store's list (Xbox 360, Original Xbox, Xbox Live Arcade and Indie Games) and press **Download**. A game uses the first release the Store lists for it, the same one Install picks by default, and a multi-disc game queues every disc. The PC downloads them one at a time into the same downloads folder the Xbox reads from.
- **When the Xbox comes on:** nothing to press in the Store. Omni360 checks the helper's queue once it's paired and running, queues any of those games that aren't installed yet, and installs them over the network from the PC. They show up on the console's Queue page like any other install, and a game that was already installed is skipped. Arcade and indie games install as they do from the Store (an indie game brings the Indie Games update first, if the console needs it); one that's already on the console still gets a row on the Queue, which finds that out from its file list and says so. Before 0.46, Arcade and indie games from this page downloaded and then failed with "This isn't an Xbox 360 disc image".
- **Once a game is installed on the Xbox:** it disappears from the helper's download queue and its cached file is deleted from the PC.
- **The queue is kept on the PC:** it survives the helper restarting or updating itself. If the helper clears old files to make room for something new, the page shows **No longer on this PC** with **Download again**.

The page listens on `127.0.0.1` only and needs its own random link, so other devices on your network can't open it. Games you pick here are Store games only; DLC packs and title updates still need to be queued on the console. Other regional versions of a game can be installed from Internet Archive on the console as before.

## Sending a game already on this PC

The same page can send a game you already have on the computer. Drop or choose an Xbox 360 or Original Xbox `.iso` / `.xiso`, or paste its path. The helper reads the Title ID, Media ID and name, then converts the image to Games on Demand on the PC, in Data files of about 170 MB so none of them reaches FATX's 4 GB limit. You can also queue a GOD package that is already built, an extracted folder with `default.xex` or `default.xbe`, or an XBLA / indie package. Add-ons and updates in the same kind of package work too. Saved games and profiles don't: those belong to one person on the Xbox.

When the Xbox is on and paired, Omni360 picks the prepared game up in the **Queue** alongside other installs, showing progress and speed and letting you pause or stop it (and keeping Night Mode and app updates from interrupting it). It does this with **Download through your PC** turned off as well, since that's about the Store's downloads. Files are copied over the network and placed where **Settings → Downloads → Where new things go** says:

- Xbox 360 GOD: the games folder, as `<TitleID>\00007000\…`
- Original Xbox GOD: the Original Xbox install folder, as `<TitleID>\00005000\…`
- XBLA / indie: the arcade and indie Content folder
- extracted folder: `<drive>:\Games\<name>` (using a FATX-safe version of the folder's name)

A GOD package's header, or a folder's `default.xex`, is written last, so a copy that stops partway never appears in the library. Sending a game that's on the Xbox already replaces the files it has, so it's also how to put a newer version of a homebrew game on.

- **Stopping one** in the Queue removes what was copied. The page then says **Stopped on your Xbox**, and the game stays on the PC until you choose **Send again** or **Remove**. When the Xbox has no room for it, or couldn't copy it, the page says so and offers the same. If it was replacing an older copy on the Xbox, that copy is left incomplete.
- **If the PC goes away partway**, the copy carries on from where it was once the helper is back.
- **Once it's installed**, the helper's copy is removed from the PC. Until then it's kept, over helper restarts too. Your own file or folder is never touched.

 An older Omni360 ignores this queue; an older helper simply has nothing for a newer console to pick up.

## Companion Android app (OmniDash)

[OmniDash](https://github.com/aRczi137/omnidash) is aRczi137's Android app for Omni360. It works through this helper, over your own network, so the PC has to be on. Phone access is off until you connect a phone.

- **Connect a phone:** choose **Connect phone with QR** in the helper's menu, or **Connect phone with QR** at the top of **Download games on this PC**. Scan the code with OmniDash, from its welcome screen or its Settings. If the PC is on more than one network, pick the one your phone is on above the code.
- **Keep the code to yourself:** a phone that has scanned it can change and delete files on your console.
- **Disconnect it:** choose **Disconnect phone** in the helper's menu or on the QR page. That turns phone access off, and the old code stops working.
- **What it can do:** show what the console is doing, take screenshots, browse the Store and download games to this PC, and look after the games and files on the console: favourites, hidden games, names, collections, and copying, moving or deleting files. The games and files need **FTP server** turned on in Omni360. Screenshots need XBDM loaded on the console. Changes to favourites, names and collections show on the TV once Omni360 restarts, which OmniDash can do for you.
- **Live status, restart and switch off:** turn on **Settings → In game → Live status for OmniDash** in Omni360. The phone then shows the running game, temperatures and time played, and can restart the console or switch it off, in a game or on the dashboard. Time played is saved first; the game's own progress isn't, so save in the game before you do. The phone can't switch the console back on.
- **Internet Archive keys:** keys you enter in OmniDash are kept on this PC, as ones entered on the helper's page are. The console's keys aren't copied here.
- **Helper updates:** OmniDash can ask the helper to update itself. It waits until nothing is downloading, and installs only Omni360's own signed updates, as it does by itself.

## If the computer goes away

If you switch the computer off or close the helper partway through, the download carries on from Internet Archive by itself, and moves back to the computer when the helper returns. Pairing keeps other devices on your network out, since the console passes your Internet Archive keys along with each download.

## Settings and updates

- **Where downloads go:** **Change downloads folder…** in the helper's menu picks another drive or folder. The helper makes an `Omni360Helper` folder inside the one you pick and clears out the old one.
- **Updates:** from version 1.1.0 the helper updates itself. When a new release is out, its menu offers **Update to …**, and it installs the update by itself once nothing has downloaded for a while (untick **Install updates automatically** to stop that). It only installs an update signed with the project's key. If you have an older helper, download the new one from the release page once. On a Mac, if updating says macOS is running a read-only copy of the app, quit the helper, move *Omni360 Helper* to **Applications** with Finder, open it from there and update again.
- If the console and the helper are too far apart in version to work together, **Settings → Downloads** says which one needs updating, and so does the helper's menu.

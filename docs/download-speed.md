# Download speed

What limits downloads on the 360, how Omni360 gets around most of it, and what the optional [PC helper](pc-helper.md) can and can't add. **Settings → Internet → Speed test** checks your own console in about a minute.

## Why one connection is slow over distance

A download connection can only have so much data on its way at once — its *receive buffer* — before it has to wait for the next round trip to the server. So one connection's top speed is that buffer divided by the round trip.

The 360's networking won't give a connection more than **255 KB** of receive buffer, however much an app asks for: the setting is a single byte, counted in KB (`cfgSockDefaultRecvBufsizeInK` in the XDK's `winsockx.h`). Windows grows its buffer to several MB on a long connection, so a PC isn't held back the same way.

Measured on a console with Settings' speed test (October 2026):

| Server | Round trip | 255 KB ÷ round trip | Measured |
|---|---|---|---|
| CacheFly, a nearby CDN, plain HTTP | 4 ms | ~60 MB/s — the 100 Mbit port is the limit instead | 11.1 MB/s |
| thinkbroadband, UK, plain HTTP | 100 ms | ~2.5 MB/s | 2.3 MB/s |
| Internet Archive's storage server | 52 ms | ~4.8 MB/s | 2.2-3.4 MB/s |

What it isn't:

- **Your internet or the console's network port** — the nearby server reaches the 100 Mbit port's full 11 MB/s.
- **The console's processor** — it decrypts HTTPS at about 25 MB/s per core with ChaCha20-Poly1305, which Omni360 asks Internet Archive for. (Internet Archive's servers would otherwise pick AES-GCM, which the console only manages at about 5 MB/s.)

## What Omni360 does about it

Several connections at once, each with a buffer of its own. How many matters less than how much they have on its way **between them**. The console's network port takes about 11 MB/s, so for a server 68 ms away, about 750 KB on its way keeps it busy. With more than that, the rest is lost on the way: every connection goes silent together for about five seconds, then takes another ten to get back up to speed.

Measured on one wired console, 68 ms from the server, on 29 December 2026:

| Connections × buffer | On its way in all | Average | |
|---|---|---|---|
| 3 × 255 KB (Omni360 up to 0.46.1) | 765 KB | 4.3 MB/s over 50 s | silent for 10 of the 50 seconds |
| 8 × 64 KB | 512 KB | 7.2 MB/s over 10 s | steady, but not enough to fill the port |
| 8 × 96 KB | 768 KB | 9.9 MB/s over 50 s | steady |
| 12 × 64 KB | 768 KB | 10.6 MB/s over 50 s | steady |
| 8 × 112 KB | 896 KB | 8.5 MB/s over 50 s | 11 MB/s until it went silent |

Three big connections and eight small ones ask for the same amount, but one lost packet holds up a third of the download with three, and an eighth with eight.

So a download from Internet Archive uses eight connections, and sizes their buffers from how far away the server turns out to be. On the same console and day:

| Download | Before | Now |
|---|---|---|
| A 5.1 GB disc game, start to finish | not measured on this game | 8.1 MB/s, 10:47 |
| A 1.4 GB Arcade game | 2.8 MB/s (one connection, for a minute) | 9.1 MB/s |

Settings' speed test, which now ends with the same eight connections, got 10.8 MB/s that evening, against 4.3 with one and 8.1 with two.

It still goes quiet now and then, four times in that 5.1 GB. On Wi-Fi, the eight ask for no more between them than the three did. That hasn't been measured, and nor have servers much further away.

**A slow line gets fewer.** Eight connections sized for the network port are too many for a line that can't fill it, such as a phone's USB tethering: they keep going silent, and each has to be opened again. When that happens twice within a minute and a half on a download slower than 3 MB/s, Omni360 goes down to four connections, then two, and waits longer before giving up on one. After five steady minutes it goes back up a step.

**The server matters as much.** Most files are on two or three of Internet Archive's servers, and they can be ten times apart: for one file that day, 0.2 MB/s a connection from the one Internet Archive suggested and 1.8 from another. Some files have another copy kept elsewhere, often far quicker: for one game on 30 December 2026, 8.8 MB/s on one connection from a PC, against 0.3 and 0.5 from its usual pair. Omni360 asks for all of them. (Up to 0.47.0, a disc game only got that copy when Internet Archive happened to suggest it.) Disc games try each first and start on the fastest. Anything else of 32 MB or more tries them on its first few blocks and takes the rest from the quickest.

If the fastest stops answering, a disc game carries on from the next, and tries the fastest again after half a minute. Some servers start quickly and then crawl, so when a whole disc game is coming in under 5 MB/s, one of its connections tries another server for about 20 seconds. If that goes at least twice as fast as the others, they all move there. If it doesn't, it's probably your line, and the download stays put.

**They pause as well.** A busy server can go silent on every connection at once and then carry on: for 2 to 4 seconds at a time on one, measured from a PC on 30 December 2026, while another site answered normally. So a connection is only given up on after 6 seconds of nothing (10 on Wi-Fi). Omni360 0.47.0 gave up after 3, and a new connection to that server could wait another 4 for its first answer.

## Installing

A disc game has to be unpacked and written out as Games on Demand, and that's now done while it downloads. One 5.1 GB game, on the same wired console:

| | Download | Then installing | In all |
|---|---|---|---|
| Omni360 0.46.1 and older | not measured | about 14 minutes (worked out from part of it) | |
| Installing after, with bigger reads and writes (29 December 2026) | 10:47 | 6:16 | 17:03 |
| Installing while it downloads (30 December 2026) | about 9:30 | about 1:15 | 10:44 |

How long the download takes varies from one run to the next, but the install no longer adds much to it. Compilations and add-on discs still install once they've downloaded, and so does every game when **Install games as** is set to folders.

Compressed RARs, which some games and most DLC come as, are unpacked as they download too. That was slower than the download until the console's unpacking was rewritten: from about 2.6 MB of RAR a second to between 15 and 19 (30 December 2026). From the start of the download to the last file unpacked, on the same console:

| | Size | Before | Now | Of that, the download |
|---|---|---|---|---|
| DiRT 2, a disc | 5.2 GB | 50:13 | 10:27 | 9:03 |
| PocketBike Racer, a folder of files | 0.7 GB | 7:10 | 1:28 | 1:13 |
| LEGO Rock Band's DLC | 1.2 GB | 7:26 | 2:23 | 2:04 |

The DLC's earlier time is from November 2026, on a download that was slower as well.

Some DLC packs have every file packed as a continuation of the one before, so none can be unpacked without everything ahead of it: 42 of the collection's 866 RARs, such as Skate 3's, Sleeping Dogs' and Forza Motorsport 4's. Each file of one used to be downloaded with everything before it, every time; for all 23 of Sleeping Dogs' files that came to 73.7 GB, out of a 6.8 GB pack. Now the pack downloads once and its files are unpacked in order as it arrives. Skate 3's ten files, 0.5 GB to download and 1.5 GB installed, take 1:33, of which the download is 1:03 (31 December 2026). Sleeping Dogs' pack, paused at 1.6 GB and resumed, took 12:40 from there, of which the download was 9:08: after a pause or a restart the unpacking starts again from the beginning, and only the download carries on. These packs are RAR 5, which the console now unpacks at 12 to 16 MB a second, counted as it comes out, instead of 6.

**The next game doesn't wait for the last one's install.** Once a game has downloaded, the next one in the Queue starts downloading, if the drive has room for both.

## Why the PC helper can be faster

On your home network the round trip is about a millisecond, so the console can take data almost as fast as its 100 Mbit network port allows, around 10 MB/s, and nothing between it and your computer goes quiet. Your computer's own buffers grow to several MB, so distance costs it far less: that's measured at 9 MB/s with four connections and 12 MB/s with eight, which keeps it ahead of the console.

A wired console that gets 8-9 MB/s on its own has little to gain. It helps most when Internet Archive's servers are far away, or keep going quiet.

From 1.4.2 the helper compares a game's servers before it starts, and again if the download slows to a crawl. Before that it used whichever one Internet Archive sent it to. Made to start on a slow one on 30 December 2026, 1.4.2 averaged 18 MB/s over 47 seconds on a PC, and 1.4.1 averaged 5 MB/s over 21.

The helper also keeps recent downloads (50 GB by default, oldest removed first), so installing the same game on a second console is just the copy over your network.

## Why isn't the helper faster?

The helper can only pass the game on as fast as your computer gets it from Internet Archive, and as fast as your network carries it to the console. A few things can make that no faster than the console on its own:

- **Internet Archive has slowed your connection down.** After a lot of downloading in one day, Internet Archive limits a household's speed, and that limit covers your computer and your console alike. Downloads often start fast and then drop off. It usually lifts by the next day.
- **That game's servers are slow.** Each game is on two or three of Internet Archive's servers, and some are much slower than others on a given day. The helper (1.4.2 and later) and the console both compare them and use the fastest, but sometimes they're all slow.
- **Your console was already doing well.** The console tops out around 10 MB/s through the helper. If it was already getting 8 MB/s on its own, there's little room to gain.
- **Your computer's connection.** A computer on weak Wi-Fi may not get much more than the console does on its cable.
- **The console is on Wi-Fi.** The game still goes from your computer to the console over your home network, and the console's Wi-Fi is slow at that: one console on a Wi-Fi adapter got 0.5-1.7 MB/s from the helper (December 2026), while the computer had the whole game at full speed. A network cable, or a powerline adapter, fixes it. The helper's menu showing a fast download while the Queue shows a slow one is the sign.

If it stays slow, look under **Versions** on the game's page for a **Smaller download**: the same game, usually a bit over half the size.

A good check: download the same game in your computer's web browser. If that's slow too, it's Internet Archive or your internet, not the helper. The helper's menu shows the speed it's getting, and the Queue shows the console's, so you can see which side is slower.

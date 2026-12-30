# Download speed

Why downloads on the 360 are slower than on a PC, and what the optional [PC helper](pc-helper.md) can and can't do about it. **Settings → General → Speed test** checks your own console in about a minute.

## Why the 360 is slower over distance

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
- **Something more connections would fix** — each connection gets its own buffer, but Internet Archive drops or stalls extra parallel requests from one console. Game installs use three: on one console in December 2026, three beat two (about 3.0 MB/s against 2.6), and four were slower than either (2.4), with connections cut off four times as often.

## Why the PC helper can be faster

The 360 gives each connection a fixed 255 KB receive buffer (see above), so from Internet Archive's servers, tens of milliseconds away, each connection tops out around 3.5 MB/s. On your home network the round trip is about a millisecond, so the console can take data almost as fast as its 100 Mbit network port allows, around 10 MB/s.

Your computer has no such limit: it downloads with several connections at once. On a good day that's measured at 9 MB/s with four connections and 12 MB/s with eight, which keeps it ahead of the console, so the console's network port becomes the limit instead.

The helper also keeps recent downloads (50 GB by default, oldest removed first), so installing the same game on a second console is just the copy over your network.

## Why isn't the helper faster?

The helper can only pass the game on as fast as your computer gets it from Internet Archive, and as fast as your network carries it to the console. A few things can make that no faster than the console on its own:

- **Internet Archive has slowed your connection down.** After a lot of downloading in one day, Internet Archive limits a household's speed, and that limit covers your computer and your console alike. Downloads often start fast and then drop off. It usually lifts by the next day.
- **That game's server is slow.** Each game lives on one of Internet Archive's servers, and some are much slower than others on a given day. Neither your computer nor your console can do anything about it.
- **Your console was already doing well.** The console tops out around 10 MB/s through the helper. If it was already getting 6-7 MB/s on its own, there's less room to gain.
- **Your computer's connection.** A computer on weak Wi-Fi may not get much more than the console does on its cable.
- **The console is on Wi-Fi.** The game still goes from your computer to the console over your home network, and the console's Wi-Fi is slow at that: one console on a Wi-Fi adapter got 0.5-1.7 MB/s from the helper (December 2026), while the computer had the whole game at full speed. A network cable, or a powerline adapter, fixes it. The helper's menu showing a fast download while the Queue shows a slow one is the sign.

A good check: download the same game in your computer's web browser. If that's slow too, it's Internet Archive or your internet, not the helper. The helper's menu shows the speed it's getting, and the Queue shows the console's, so you can see which side is slower.

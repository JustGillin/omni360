# Startup animation, sounds and music

**On this page:** [Startup animation](#startup-animation) · [Your own startup video](#your-own-startup-video) · [Sounds](#sounds) · [Background music](#background-music)

## Startup animation

**Settings → Customization → Startup animation** sets what shows while Omni360 starts. **Y** previews the one you have.

- **Omni360**: the logo forming.
- **Terminal**: each real startup step, typed out. It takes about ten seconds (December 2026), where the logo adds a second or two.
- **Orbit**: the logo on black, with an arc circling it.
- **Phosphor**: an old green screen, in your accent colour.
- **Video**: one of your own.
- **Off**: a plain screen, then straight to Home.

To see it only when the console is turned on, and not each time you leave a game, set **Play it** to **Only at power-on**.

## Your own startup video

The Xbox 360 only plays one kind of video file: WMV9 (Main profile) with a sound track. Most videos aren't, and online converters' "Xbox 360" presets make older kinds that don't work, so convert yours on a Windows 10 or 11 PC first:

1. Download [`make_startup_video.ps1`](../../tools/make_startup_video.ps1) from this repository and put it beside your video.
2. In PowerShell, in that folder, run:

   ```
   powershell -ExecutionPolicy Bypass -File make_startup_video.ps1 -In yourvideo.mp4
   ```

3. It makes `yourvideo.wmv`. Copy that to a USB drive, or to the `Videos` folder beside `Omni360.xex`.
4. On the console, pick **Video** in **Startup animation**. For one on a USB drive, choose **Find a video on a drive**.

The video needs a sound track, even a silent one. It plays once, then holds its last picture until Omni360 is ready. **A** or **B** skips to the end. If it won't play, you get the logo instead.

## Sounds

**Edit Home → Screen → Style → Sounds** has six sets: **Felt** (the default), **Glass** and **Deep** have a sound for everything you do, and **Soft**, **Click** and **Classic** only tick as you move and press A or B. **Sound volume** is just below.

- **To turn them off**, use **Settings → Customization → Sounds**. Night mode silences them too.
- **To add your own set**, see [Making a theme](../themes.md#sounds).

## Background music

Turn it on in **Settings → Customization → Background music**. Omni360 comes with three tracks (**Bounce**, **Drift** and **Float**) and has seven more to download, about 1 MB each.

- **Music** picks one track to loop, or **All, shuffled**.
- **To add your own MP3s**, choose **Find music on a drive**, or copy them into `Music\` beside `Omni360.xex`.
- **Music volume** goes from 10% to 100%. Even 100% is quieter than a normal song, so it doesn't drown everything else on a TV turned up for games.

It stops when a game or app starts, and goes quiet while you play music from the Guide.

**To make a track that loops with no gap**, export it as a WAV and run [`make_music_loop.py`](../../tools/make_music_loop.py). Its first lines say how.

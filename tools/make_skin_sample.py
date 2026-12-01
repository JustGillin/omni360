"""A sample of a theme's own buttons, icons and sounds - and the layout each
needs - made from the built-in art:

    python tools/make_skin_sample.py Media <out folder>

  <out>/Buttons/Red.png        the flat button atlas (256x256), recoloured red:
                               each sprite must stay in its cell, as
                               src/ButtonAtlas.h's kButtonSprites lays them out
  <out>/Icons/Boxed.png        the outline page icons (256x512, white on clear,
                               64px cells as src/NavIcons.h's kNavIconXY), boxed
  <out>/Sounds/Retro/*.wav     move, select and back: 16-bit PCM, mono or
                               stereo, up to 48 kHz and two seconds

Copy the three folders into a theme's folder (game:\Themes\<name>) and they
travel with it, or into game: itself to pick them in Edit Home."""
import sys, os, struct, math
from PIL import Image, ImageDraw
media, out = sys.argv[1], sys.argv[2]
os.makedirs(os.path.join(out, 'Buttons'), exist_ok=True)
os.makedirs(os.path.join(out, 'Icons'), exist_ok=True)
os.makedirs(os.path.join(out, 'Sounds', 'Retro'), exist_ok=True)

# Buttons: the flat atlas with every coloured pixel turned red.
im = Image.open(os.path.join(media, 'ButtonAtlas-flat.png')).convert('RGBA')
px = im.load()
for y in range(im.height):
    for x in range(im.width):
        r, g, b, a = px[x, y]
        if a and max(r, g, b) - min(r, g, b) > 30:  # coloured, not the white letters
            v = max(r, g, b)
            px[x, y] = (v, int(v * 0.12), int(v * 0.12), a)
im.save(os.path.join(out, 'Buttons', 'Red.png'))

# Icons: the outline icons, each in a white box.
im = Image.open(os.path.join(media, 'NavIcons.png')).convert('RGBA')
d = ImageDraw.Draw(im)
for cy in range(0, im.height, 64):
    for cx in range(0, im.width, 64):
        d.rectangle([cx + 2, cy + 2, cx + 61, cy + 61], outline=(255, 255, 255, 255), width=4)
im.save(os.path.join(out, 'Icons', 'Boxed.png'))

# Sounds: square-wave blips, 22050 Hz mono 16-bit.
def blip(path, freqs, ms):
    rate = 22050
    n = int(rate * ms / 1000)
    data = bytearray()
    for i in range(n):
        f = freqs[min(len(freqs) - 1, i * len(freqs) // n)]
        v = 0.25 if math.sin(2 * math.pi * f * i / rate) >= 0 else -0.25
        v *= 1 - i / n
        data += struct.pack('<h', int(v * 32767))
    hdr = b'RIFF' + struct.pack('<I', 36 + len(data)) + b'WAVE'
    hdr += b'fmt ' + struct.pack('<IHHIIHH', 16, 1, 1, rate, rate * 2, 2, 16)
    hdr += b'data' + struct.pack('<I', len(data))
    open(path, 'wb').write(hdr + data)
blip(os.path.join(out, 'Sounds', 'Retro', 'move.wav'), [880], 40)
blip(os.path.join(out, 'Sounds', 'Retro', 'select.wav'), [660, 990], 90)
blip(os.path.join(out, 'Sounds', 'Retro', 'back.wav'), [440, 220], 120)
print('ok')

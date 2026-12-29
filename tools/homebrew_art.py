"""Makes and checks Omni360's own homebrew art, in art/homebrew.

  python tools/homebrew_art.py status                    which Store homebrew has art, and which hasn't
  python tools/homebrew_art.py make <name> --icon icon.png
  python tools/homebrew_art.py make <name> --icon icon.png --wallpaper shot.jpg
  python tools/homebrew_art.py make <name> --cover box.jpg --wallpaper shot.jpg
  python tools/homebrew_art.py make <name> --box box.png
  python tools/homebrew_art.py make <name> --box box.png --wallpaper fanart.jpg
  python tools/homebrew_art.py check                     every file the console will fetch, checked

<name> is the folder it installs as - the catalog's (src/HomebrewCatalog.h) or
featured.json's "folder", a port's too - which is also what the Apps,
Homebrew, Emulators and Ports pages call an installed one. Its art goes in art/homebrew/<slug>/, the slug
being the name's letters and digits in lower case ("GamePad 36ster" is
gamepad36ster), as CoverArt.cpp's HomebrewArtUrl asks for it:

  cover.jpg      the tile: a case front, 418x512 - the rest of the 512 square
                 is the homebrew banner the console draws beside it
  wallpaper.jpg  the Store's featured tiles and Wide tiles: 1280x720

--cover and --wallpaper are cut to fit, from the middle. --icon is square art -
a logo, an app icon - and stands in for whichever of the two isn't given: the
icon, large, over a blurred and darkened copy of itself. --box is a game's
box front, any shape - a port's, the Nintendo 64's wide boxes among them:
the whole of it on both, as large as it fits, over a blurred copy of
itself, with nothing cut off; with --wallpaper, the box makes only the
cover. For a port, LaunchBox's "Box - Front" (North America's) and a
"Fanart - Background" are the ones to use. Keep the original
files beside the made ones as source.* so they can be made again.

The console keeps what it fetched, so art changed later reaches a console
only once its cached copy is cleared. Get it right the first time.
"""
import argparse
import json
import os
import re
import sys

from PIL import Image, ImageFilter, ImageEnhance

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
ART = os.path.join(ROOT, 'art', 'homebrew')
CATALOG = os.path.join(ROOT, 'src', 'HomebrewCatalog.h')
FEATURED = os.path.join(ROOT, 'featured.json')

COVER_W, COVER_H = 418, 512        # CoverArt.h: COVER_FRONT_W x COVER_SIZE
WALL_W, WALL_H = 1280, 720
MAX_BYTES = 1024 * 1024            # StoreArt.cpp's IMAGE_MAX_BYTES; the cover's limit is larger
BACKDROP = (17, 17, 17)

ITEM = re.compile(r'^\s*\{ "((?:[^"\\]|\\.)*)", "(?:[^"\\]|\\.)*", "(?:[^"\\]|\\.)*", "(?:[^"\\]|\\.)*", '
                  r'"(?:[^"\\]|\\.)*", "((?:[^"\\]|\\.)*)", \d+, \d+, HOMEBREW_KIND_(\w+) \},', re.M)


def slug(name):
    """As HomebrewArtUrl: the last part of a path-like name, letters and digits, lower case."""
    last = name.replace('\\\\', '\\').split('\\')[-1]
    return ''.join(c.lower() for c in last if c.isalnum())


def store_homebrew():
    """(title, folder, where) for every homebrew the Store lists."""
    items = []
    with open(CATALOG, encoding='utf-8') as f:
        for title, folder, kind in ITEM.findall(f.read()):
            items.append((title, folder.replace('\\\\', '\\'), kind.lower()))
    with open(FEATURED, encoding='utf-8') as f:
        for hb in json.load(f).get('homebrew', []):
            items.append((hb.get('name', ''), hb.get('folder', ''), 'featured'))
    with open(FEATURED, encoding='utf-8') as f:
        data = json.load(f)
        for port in data.get('ports', []) + data.get('pc_ports', []) + data.get('listed_ports', []):
            items.append((port.get('name', ''), port.get('folder', ''), 'port'))
    return items


def fill(image, w, h):
    """image scaled to cover w x h and cut from the middle."""
    scale = max(w / image.width, h / image.height)
    resized = image.resize((max(w, round(image.width * scale)), max(h, round(image.height * scale))), Image.LANCZOS)
    x = (resized.width - w) // 2
    y = (resized.height - h) // 2
    return resized.crop((x, y, x + w, y + h))


def flat(image):
    """RGB, anything see-through laid on the backdrop colour."""
    image = image.convert('RGBA')
    base = Image.new('RGBA', image.size, BACKDROP + (255,))
    return Image.alpha_composite(base, image).convert('RGB')


def from_icon(icon, w, h, size, centre_y):
    """The icon, `size` across, over a blurred, darkened copy of itself filling w x h."""
    back = fill(flat(icon), w, h).filter(ImageFilter.GaussianBlur(radius=max(w, h) / 25))
    back = ImageEnhance.Brightness(back).enhance(0.45).convert('RGBA')
    icon = icon.convert('RGBA')
    scale = size / max(icon.width, icon.height)
    icon = icon.resize((round(icon.width * scale), round(icon.height * scale)), Image.LANCZOS)
    back.alpha_composite(icon, ((w - icon.width) // 2, round(h * centre_y - icon.height / 2)))
    return back.convert('RGB')


def from_box(box, w, h, margin):
    """The whole box, as large as fits inside w x h less margin a side, over a blurred, darkened copy."""
    box = flat(box)
    scale = min((w - 2 * margin) / box.width, (h - 2 * margin) / box.height)
    return from_icon(box, w, h, round(max(box.width, box.height) * scale), 0.5)


def save_jpeg(image, path):
    for quality in (90, 85, 80, 75, 70):
        image.save(path, 'JPEG', quality=quality, optimize=True, progressive=False)
        if os.path.getsize(path) <= MAX_BYTES:
            return
    raise SystemExit('%s is still over %d bytes' % (path, MAX_BYTES))


def make(args):
    if args.box:
        if args.icon or args.cover:
            raise SystemExit('--box makes the cover: give it alone, or with --wallpaper.')
    elif not (args.icon or args.cover) or not (args.icon or args.wallpaper):
        raise SystemExit('Give --icon or --box, or both --cover and --wallpaper.')
    folder = os.path.join(ART, slug(args.name))
    if not slug(args.name):
        raise SystemExit('"%s" has no letters or digits to name its folder by.' % args.name)
    known = {slug(folder_name) for _, folder_name, _ in store_homebrew()}
    if slug(args.name) not in known:
        print('warning: no Store homebrew installs as "%s" - check the name' % args.name)
    os.makedirs(folder, exist_ok=True)
    icon = Image.open(args.icon) if args.icon else None

    box = Image.open(args.box) if args.box else None
    if box is not None:
        cover = from_box(box, COVER_W, COVER_H, 0)
    else:
        cover = fill(flat(Image.open(args.cover)), COVER_W, COVER_H) if args.cover \
            else from_icon(icon, COVER_W, COVER_H, round(COVER_W * 0.72), 0.46)
    save_jpeg(cover, os.path.join(folder, 'cover.jpg'))

    # The large featured tile's name sits on its lower left, so an icon goes
    # a little above the middle.
    if box is not None and not args.wallpaper:
        wall = from_box(box, WALL_W, WALL_H, 60)
    else:
        wall = fill(flat(Image.open(args.wallpaper)), WALL_W, WALL_H) if args.wallpaper \
            else from_icon(icon, WALL_W, WALL_H, 300, 0.42)
    save_jpeg(wall, os.path.join(folder, 'wallpaper.jpg'))

    # The originals, to make them again from.
    for given, base in ((args.icon, 'source-icon'), (args.cover, 'source-cover'), (args.wallpaper, 'source-wallpaper'),
                        (args.box, 'source-box')):
        if given:
            ext = os.path.splitext(given)[1].lower()
            with open(given, 'rb') as src, open(os.path.join(folder, base + ext), 'wb') as dst:
                dst.write(src.read())
    print('Made %s/cover.jpg and wallpaper.jpg' % os.path.relpath(folder, ROOT).replace('\\', '/'))


def check():
    errors = 0
    if not os.path.isdir(ART):
        print('No art yet.')
        return 0
    for name in sorted(os.listdir(ART)):
        folder = os.path.join(ART, name)
        if not os.path.isdir(folder):
            continue
        if name != slug(name):
            print('ERROR: %s: folder names are lower-case letters and digits only' % name)
            errors += 1
        for file, size in (('cover.jpg', (COVER_W, COVER_H)), ('wallpaper.jpg', (WALL_W, WALL_H))):
            path = os.path.join(folder, file)
            if not os.path.exists(path):
                print('ERROR: %s: no %s' % (name, file))
                errors += 1
                continue
            with Image.open(path) as image:
                if image.format != 'JPEG' or image.size != size or image.mode != 'RGB':
                    print('ERROR: %s/%s: %s %dx%d %s - want a %dx%d RGB JPEG' %
                          (name, file, image.format, image.width, image.height, image.mode, size[0], size[1]))
                    errors += 1
            if os.path.getsize(path) > MAX_BYTES:
                print('ERROR: %s/%s is over %d bytes' % (name, file, MAX_BYTES))
                errors += 1
    print('%d error(s)' % errors)
    return 1 if errors else 0


def status():
    have = 0
    items = store_homebrew()
    for title, folder, where in items:
        s = slug(folder)
        done = os.path.exists(os.path.join(ART, s, 'cover.jpg'))
        have += done
        print('%-4s %-9s %-34s %s' % ('yes' if done else '-', where, s, title))
    print('%d of %d have art' % (have, len(items)))


if __name__ == '__main__':
    sys.stdout.reconfigure(encoding='utf-8')
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='command')
    sub.add_parser('status')
    sub.add_parser('check')
    m = sub.add_parser('make')
    m.add_argument('name')
    m.add_argument('--icon')
    m.add_argument('--cover')
    m.add_argument('--wallpaper')
    m.add_argument('--box')
    args = parser.parse_args()
    if args.command == 'make':
        make(args)
    elif args.command == 'check':
        sys.exit(check())
    elif args.command == 'status':
        status()
    else:
        parser.print_help()

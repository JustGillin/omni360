"""Writes docs/ports.md, every Xbox 360 port Omni360 knows of, from featured.json and ports.json.

    python tools/make_ports_page.py           write docs/ports.md
    python tools/make_ports_page.py --check   fail if docs/ports.md isn't what the lists make

The page is three tables, one for each port list: featured.json's ports the
Store installs with their game (`ports`), ports made on a PC from your own copy
(ports.json's `pc_ports`), and ports with no release to install yet (`listed_ports`). Each
links its maker's own page only - their GitHub repo, Internet Archive item, itch.io or Game Jolt
page, or their own post or video -
never a repost. Run it after changing any of those lists; the Docs workflow
checks the page matches.
"""
import json
import os
import re
import sys
import store_lists  # featured.json and ports.json

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
FEATURED = os.path.join(ROOT, 'featured.json')
PAGE = os.path.join(ROOT, 'docs', 'ports.md')

INTRO = """# Xbox 360 ports

Every port of a game to the Xbox 360 that Omni360 knows of: games rebuilt to
run on the console itself, not emulated. They all need a console that runs
homebrew (RGH, JTAG or a softmod such as ABadAvatar). The list is made from
[`featured.json`](../featured.json) and [`ports.json`](../ports.json), the
files the Store's **Ports** page reads, by `tools/make_ports_page.py`.

Each port is its maker's work, and links to its maker's own page. Omni360
never hosts a port or a game. Know of one that's missing? Open an issue with
a link to its maker's page.

- [In the Store](#in-the-store): **Install** brings the port and, for most,
  the game it plays from Internet Archive.
- [Made on a PC](#made-on-a-pc): made from your own copy of the game with
  its maker's converter, installer or build. The Store shows the steps.
- [No release yet](#no-release-yet): no build to install yet, only its
  source or its maker's progress. The Store lists them so you know they're
  coming.
"""


def cell(text):
    return text.replace('|', '\\|').replace('\n', ' ')


def link(p):
    """The maker's own page: their repo, their Internet Archive item, or the entry's page."""
    if p.get('page'):
        return p['page']
    if p.get('repo'):
        return 'https://github.com/' + p['repo']
    m = re.match(r'https://archive\.org/download/([^/]+)/', p.get('url', ''))
    return 'https://archive.org/details/%s' % m.group(1) if m else ''


def plays(p):
    game = p.get('game')
    if game is None:
        return 'Comes with its game\'s files'
    first = game[0] if isinstance(game, list) else game
    return 'Brings %s from Internet Archive' % first.get('name', 'its game')


def table(rows, columns):
    out = ['| ' + ' | '.join(columns) + ' |', '|' + '---|' * len(columns)]
    for r in rows:
        out.append('| ' + ' | '.join(cell(c) for c in r) + ' |')
    return out


def make():
    data = store_lists.load()
    by_name = lambda p: p.get('name', '').lower()
    lines = [INTRO]

    ports = sorted(data.get('ports', []), key=by_name)
    lines.append('## In the Store\n')
    lines.append('%d ports. **Store → Ports**, then **Install**.\n' % len(ports))
    lines += table([('[%s](%s)' % (p['name'], link(p)), p.get('author', ''), plays(p)) for p in ports],
                   ('Port', 'Made by', 'Its game'))

    pc = sorted(data.get('pc_ports', []), key=by_name)
    lines.append('\n## Made on a PC\n')
    lines.append('%d ports, marked **PC REQUIRED** in the Store. For some, **Install** brings the console\'s part '
                 'first, and you add the files from your own copy.\n' % len(pc))
    lines += table([('[%s](%s)' % (p['name'], link(p)), p.get('author', ''),
                     'Install, then add your files' if p.get('installs') else 'Made on your PC')
                    for p in pc], ('Port', 'Made by', 'In the Store'))

    listed = sorted(data.get('listed_ports', []), key=by_name)
    lines.append('\n## No release yet\n')
    copies = sum(1 for p in listed if p.get('copy'))
    lines.append('%d ports, marked **NO RELEASE** in the Store, or **UNOFFICIAL** for the %d the Store can get a copy of '
                 'that someone else built. Follow them on their makers\' pages.\n' % (len(listed), copies))
    # One with a copy someone else shares says so, and that it isn't official.
    def what(p):
        copy = p.get('copy')
        if not copy:
            return p.get('description', '')
        return '%s The Store can get a copy %s built, which isn\'t an official release.' % (
            p.get('description', ''), copy.get('by', ''))
    lines += table([('[%s](%s)' % (p['name'], link(p)), p.get('author', ''), what(p))
                    for p in listed], ('Port', 'Made by', 'What it is'))
    return '\n'.join(lines) + '\n'


def main():
    text = make()
    if '--check' in sys.argv:
        try:
            with open(PAGE, encoding='utf-8') as f:
                current = f.read()
        except OSError:
            current = ''
        if current.replace('\r\n', '\n') != text:  # a Windows checkout's line endings aside
            print('docs/ports.md is out of date: run python tools/make_ports_page.py')
            return 1
        print('docs/ports.md matches featured.json and ports.json.')
        return 0
    with open(PAGE, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)
    print('Wrote docs/ports.md')
    return 0


if __name__ == '__main__':
    sys.exit(main())

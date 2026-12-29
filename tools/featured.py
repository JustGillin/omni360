"""Looks up games for featured.json, and checks the file.

  python tools/featured.py search "gears of war"   title IDs for a name
  python tools/featured.py check                   check featured.json
  python tools/featured.py check --art             ...and that each game has a wallpaper (asks Xbox Live)
  python tools/featured.py check --releases        ...and that each featured homebrew's latest release
                                                   has its file (asks GitHub)
  python tools/featured.py show 2026-11-02         what the Store features that day

Reads the Store's own lists (src/StoreTitles.h, src/XboxTitles.h), so a title
ID it finds is one the Store can open. Original Xbox games are listed but
can't be featured: Xbox Live has no wallpaper for any of them.
"""
import datetime
import json
import os
import re
import sys
import urllib.error
import urllib.request
import store_lists  # featured.json and ports.json

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
FEATURED = os.path.join(ROOT, 'featured.json')
MAX_GAMES = 5
LABEL_BYTES = 63  # FeaturedSet::label, less its terminator
HOMEBREW_MAX = 160    # FEATURED_HOMEBREW_MAX: the homebrew and all the ports together
PAGE_BYTES = 199      # FeaturedHomebrew::pc.page, less its terminator
HOMEBREW_MAX_045 = 64 # what 0.45.0 and older read (and no pc_ports)
PC_STEPS_BYTES = 999  # FeaturedHomebrew::pcSteps, less its terminator
HOMEBREW_MAX_OLD = 24 # what apps before 0.42 read
FEATURED_BYTES = 60 * 1024  # 0.45.0 and older fetch featured.json into 64 KB (Featured.cpp's FEATURED_MAX)
PORTS_BYTES = 200 * 1024    # room to spare under the app's buffer for ports.json
HOMEBREW_FIELDS = {'name': 63, 'author': 63, 'description': 599, 'repo': 95, 'asset': 47, 'folder': 41}
HOMEBREW_KINDS = ('app', 'homebrew', 'emulator')
PORT_FIELDS = {'unpack': 47, 'xex': 47, 'url': 255, 'version': 47, 'date': 11}
PORT_GAME_FILES_MAX = 8  # Featured.h (0.45.0 and older read 4)
GAME_FIELDS = {'name': 95, 'url': 299, 'take': 23, 'save_as': 47}
GAME_URL = 'https://archive.org/download/'


def asset_matches(name, asset):
    """As Featured.cpp's AssetMatches: how it ends, or with one '*', how it starts and ends."""
    name, asset = name.lower(), asset.lower()
    if '*' not in asset:
        return name.endswith(asset)
    head, tail = asset.split('*', 1)
    return len(name) >= len(head) + len(tail) and name.startswith(head) and name.endswith(tail)
REPO = re.compile(r'^[A-Za-z0-9._-]+/[A-Za-z0-9._-]+$')
ART_URL = 'http://download.xbox.com/content/images/66acd000-77fe-1000-9115-d802%s/1033/background.jpg'

ROW = re.compile(r'^\s*\{ "((?:[^"\\]|\\.)*)", 0x([0-9A-F]{8}), 0x[0-9A-F]+, \d+, \d+, \'.\'(, STORE_SYSTEM_XBOX)? \},')


def c_string(text):
    """A C string literal's contents - \\xNN escapes are UTF-8 bytes - as text."""
    raw = text.encode('latin-1').decode('unicode_escape').encode('latin-1')
    return raw.decode('utf-8', 'replace')


def load_games():
    """[(title ID, name, system)] in the Store's order: 360 discs, then Original Xbox."""
    games = []
    for header, system in (('StoreTitles.h', '360'), ('XboxTitles.h', 'Original Xbox')):
        with open(os.path.join(ROOT, 'src', header), encoding='latin-1') as f:
            for line in f:
                m = ROW.match(line)
                if m and m.group(2) != '00000000':
                    games.append((m.group(2), c_string(m.group(1)), system))
    return games


def by_id(games):
    """The game the Store shows for each title ID - the first with it, as StoreGameByTitleId."""
    out = {}
    for tid, name, system in games:
        out.setdefault(tid, (name, system))
    return out


def normalise(text):
    return re.sub(r'[^a-z0-9]+', ' ', text.lower().replace("'", '')).strip()


def search(words):
    games = load_games()
    shown = by_id(games)
    query = normalise(' '.join(words))
    found = 0
    for tid, name, system in games:
        if all(w in normalise(name) for w in query.split()):
            note = ''
            if system != '360':
                note = '   (Original Xbox - no wallpaper, can\'t be featured)'
            elif shown[tid][0] != name:
                note = '   (shows as "%s")' % shown[tid][0]
            print('%s  %s%s' % (tid, name, note))
            found += 1
    if found == 0:
        print('No Store game matches. Try fewer or shorter words.')


def parse_date(text, where, errors):
    try:
        return datetime.date.fromisoformat(text)
    except (TypeError, ValueError):
        errors.append('%s: "%s" isn\'t a date like 2026-11-02' % (where, text))
        return None


def check_games(games, where, shown, errors, warnings, ids):
    if not isinstance(games, list) or not 1 <= len(games) <= MAX_GAMES:
        errors.append('%s: needs 1 to %d games' % (where, MAX_GAMES))
        return
    if len(set(games)) != len(games):
        errors.append('%s: a game is in it twice' % where)
    for tid in games:
        if not isinstance(tid, str) or not re.fullmatch(r'[0-9A-F]{8}', tid):
            errors.append('%s: "%s" isn\'t a title ID like 4D5307E6 (8 hex digits, capitals)' % (where, tid))
        elif tid not in shown:
            errors.append('%s: %s isn\'t a game the Store has - the set would be skipped' % (where, tid))
        elif shown[tid][1] != '360':
            errors.append('%s: %s (%s) is Original Xbox - no wallpaper' % (where, tid, shown[tid][0]))
        else:
            ids.add(tid)


def plain(name):
    return not name.startswith('.') and not any(c in name for c in '\\/:*?"<>|')


def check_xex(item, where, errors):
    """A port's "xex": the file to start when it has several, a plain name ending .xex."""
    xex = item.get('xex', '')
    if xex and (not plain(xex) or len(xex) <= 4 or not xex.lower().endswith('.xex')):
        errors.append('%s: xex should be a file name ending .xex' % where)
    if len(xex.encode('utf-8')) > 47:
        errors.append('%s: xex is longer than 47 bytes' % where)


def check_port(item, where, errors):
    """A port's own fields and its game, as Featured.cpp's ReadPortGame takes them."""
    for field, most in PORT_FIELDS.items():
        if len(item.get(field, '').encode('utf-8')) > most:
            errors.append('%s: %s is longer than %d bytes' % (where, field, most))
    if item.get('unpack') and not plain(item['unpack'][:-1] if item['unpack'].endswith('*') and len(item['unpack']) > 1 else item['unpack']):
        errors.append('%s: unpack should be a plain folder name' % where)
    check_xex(item, where, errors)
    # Several loose files instead of one asset (Featured.h's PORT_FILES_MAX):
    # plain names, each taken from the newest release that has it.
    files = item.get('files')
    if files is not None:
        if not isinstance(files, list) or not 1 <= len(files) <= 4:
            errors.append('%s: files is a list of 1 to 4 file names' % where)
        else:
            for name in files:
                if not isinstance(name, str) or not plain(name) or len(name.encode('utf-8')) > 31:
                    errors.append('%s: files: "%s" should be a plain name of up to 31 bytes' % (where, name))
        for field in ('asset', 'url', 'unpack'):
            if item.get(field):
                errors.append('%s: a port with files has no %s' % (where, field))
    url = item.get('url', '')
    if url:
        # Kept on Internet Archive rather than GitHub: its own .zip or .7z.
        if not url.startswith(GAME_URL) or not url.lower().endswith(('.zip', '.7z')):
            errors.append('%s: its url is a .zip or .7z under %s' % (where, GAME_URL))
        if item.get('repo') or item.get('asset'):
            errors.append('%s: a port with a url has no repo or asset' % where)
        if item.get('date') and not re.match(r'^\d{4}-\d{2}-\d{2}$', item['date']):
            errors.append('%s: its date is YYYY-MM-DD' % where)
    game = item.get('game')
    if game is None:
        return  # a port that brings its own game
    # One object, or a list of them for a game of several files (Omni360
    # 0.43 and newer; older apps leave a port with a list out).
    files = game if isinstance(game, list) else [game]
    if not files or len(files) > PORT_GAME_FILES_MAX or not all(isinstance(f, dict) for f in files):
        errors.append('%s: its "game" is an object, or a list of 1 to %d' % (where, PORT_GAME_FILES_MAX))
        return
    for n, game in enumerate(files):
        check_port_game(game, where if len(files) == 1 else '%s, game file %d' % (where, n + 1), n == 0, errors)


def check_port_game(game, where, first_file, errors):
    """One file of a port's game, as Featured.cpp's ReadPortGameFile takes it."""
    for field, most in GAME_FIELDS.items():
        value = game.get(field, '')
        if field in ('url', 'take') and not value or field == 'name' and first_file and not value:
            errors.append('%s: its game needs a %s' % (where, field))
        if len(value.encode('utf-8')) > most:
            errors.append('%s: its game\'s %s is longer than %d bytes' % (where, field, most))
    url = game.get('url', '')
    first = game.get('take', '').split(';')[0].lower()
    bare = not url.lower().endswith('.zip') or first == '.zip'  # a MAME set, kept as a zip
    if not url.startswith(GAME_URL) or (bare and not (first and url.lower().endswith(first))):
        errors.append('%s: its game is a .zip, or a file of its first type, under %s' % (where, GAME_URL))
    if bare and not game.get('save_as'):
        errors.append('%s: its game is a file of its own, so it needs a save_as' % where)
    if not game.get('take', '').startswith('.'):
        errors.append('%s: its game\'s take is file types, ".z64" or ".bin;.cue"' % where)
    save_as = game.get('save_as', '')
    parts = save_as.split('\\')
    if save_as and not (plain(save_as) or (bare and len(parts) == 2 and all(plain(p) for p in parts))):
        errors.append('%s: its game\'s save_as should be a plain file name, or for a file of its own, '
                      'one folder and a name ("roms\\\\vf.zip")' % where)
    crc = game.get('crc', '')
    if crc and not re.match(r'^[0-9A-Fa-f]{8}$', str(crc)):
        errors.append('%s: its game\'s crc is 8 hex digits' % where)


def check_homebrew(items, releases, errors, warnings):
    """The featured homebrew and ports: what Featured.cpp's ReadHomebrew takes,
    and with releases, that GitHub's latest release has a file it would install."""
    if len(items) > HOMEBREW_MAX:
        errors.append('homebrew and ports: only the first %d are shown' % HOMEBREW_MAX)
    elif len([i for i in items if not i.get('_pc') and not i.get('_listed')]) > HOMEBREW_MAX_045:
        warnings.append('homebrew and ports: 0.45.0 and older show only the first %d' % HOMEBREW_MAX_045)
    elif len(items) > HOMEBREW_MAX_OLD:
        warnings.append('homebrew and ports: apps before 0.42 show only the first %d' % HOMEBREW_MAX_OLD)
    for n, item in enumerate(items, 1):
        port = item.get('_port', False)
        pc = item.get('_pc', False)
        where = '%s %d (%s)' % ('listed port' if item.get('_listed') else 'PC port' if pc else 'port' if port else 'homebrew',
                                n, item.get('name', 'no name'))
        if item.get('_listed'):
            # Nothing to install: a name, a folder for its art, what it is,
            # and its maker's own page - never a repost's.
            page = item.get('page', '')
            if not page.startswith('https://'):
                errors.append('%s: needs its maker\'s page, an https:// address' % where)
            if len(page.encode('utf-8')) > PAGE_BYTES:
                errors.append('%s: page is longer than %d bytes' % (where, PAGE_BYTES))
            for field in ('name', 'folder', 'description'):
                if not item.get(field):
                    errors.append('%s: needs a %s' % (where, field))
            # A copy someone else built (Featured.h): who, their page for
            # it, the zip's folder, and what to know - each within the app's
            # room, or the app leaves the copy out.
            copy = item.get('copy')
            if copy is not None:
                if not isinstance(copy, dict):
                    errors.append('%s: copy must be an object' % where)
                else:
                    if not copy.get('by'):
                        errors.append('%s: copy needs a by' % where)
                    post = copy.get('post', '')
                    if not post.startswith('https://') or any(c in post for c in '"<>'):
                        errors.append('%s: copy needs its post, an https:// address' % where)
                    unpack = copy.get('unpack', '').rstrip('*')
                    if any(c in unpack for c in '\\/:*?"<>|') or unpack.startswith('.'):
                        errors.append('%s: copy unpack must be a plain folder name, with * only at the end' % where)
                    for field, most in (('by', 31), ('post', 199), ('note', 119), ('unpack', 47)):
                        if len(copy.get(field, '').encode('utf-8')) > most:
                            errors.append('%s: copy %s is longer than %d bytes' % (where, field, most))
                    for field in copy:
                        if field not in ('by', 'post', 'unpack', 'note', 'xex', 'game'):
                            errors.append('%s: copy has an unknown field "%s"' % (where, field))
                    # The game it plays, when the copy leaves it out (Pokémon
                    # Stadium's ROM), and its xex: as a port's own.
                    check_port({k: copy[k] for k in ('unpack', 'xex', 'game') if k in copy}, where + ' copy', errors)
            for field, most in HOMEBREW_FIELDS.items():
                if len(item.get(field, '').encode('utf-8')) > most:
                    errors.append('%s: %s is longer than %d bytes' % (where, field, most))
            for field in ('asset', 'game', 'url', 'unpack', 'xex', 'pc_steps', 'installs', 'usb'):
                if field in item:
                    errors.append('%s: a listed port has no %s' % (where, field))
            folder = item.get('folder', '')
            if folder.startswith('.') or any(c in folder for c in '\\/:*?"<>|'):
                errors.append('%s: folder should be a plain folder name' % where)
            continue
        if pc:
            # Made on a PC: only what to do there, and no game or url - an
            # optional asset only finds the release's version and date, but
            # with "installs" it's the console's part, which Install brings.
            steps = item.get('pc_steps', '')
            if not steps:
                errors.append('%s: needs its pc_steps' % where)
            if len(steps.encode('utf-8')) > PC_STEPS_BYTES:
                errors.append('%s: pc_steps is longer than %d bytes' % (where, PC_STEPS_BYTES))
            for field in ('game', 'url') + (() if item.get('installs') else ('unpack', 'xex')):
                if field in item:
                    errors.append('%s: a PC port has no %s' % (where, field))
            if item.get('installs') and not item.get('asset'):
                errors.append('%s: a PC port that installs needs its asset' % where)
            if 'usb' in item and (item['usb'] is not True or item.get('installs')):
                errors.append('%s: "usb" is true or left out, and not with "installs"' % where)
            if item.get('unpack') and not plain(item['unpack'][:-1] if item['unpack'].endswith('*') and len(item['unpack']) > 1 else item['unpack']):
                errors.append('%s: unpack should be a plain folder name' % where)
            check_xex(item, where, errors)
        elif port:
            check_port(item, where, errors)
        hosted = port and bool(item.get('url'))
        for field, most in HOMEBREW_FIELDS.items():
            value = item.get(field, '')
            if (field != 'author' and not value and not (hosted and field in ('repo', 'asset')) and not (pc and field == 'asset')
                    and not (port and item.get('files') and field == 'asset')):
                errors.append('%s: needs a %s' % (where, field))
            if len(value.encode('utf-8')) > most:
                errors.append('%s: %s is longer than %d bytes' % (where, field, most))
        if item.get('repo') and not REPO.match(item['repo']):
            errors.append('%s: repo should be "owner/name"' % where)
        folder = item.get('folder', '')
        if folder.startswith('.') or any(c in folder for c in '\\/:*?"<>|'):
            errors.append('%s: folder should be a plain folder name' % where)
        if not port and item.get('kind', 'app') not in HOMEBREW_KINDS:
            errors.append('%s: kind is one of %s' % (where, ', '.join(HOMEBREW_KINDS)))
        if releases and hosted:
            try:
                request = urllib.request.Request(item['url'], method='HEAD')
                with urllib.request.urlopen(request, timeout=30) as r:
                    size = int(r.headers.get('Content-Length', 0))
            except Exception as e:
                errors.append('%s: Internet Archive: %s' % (where, e))
                continue
            print('%s: %s, %s (%.1f MB)' % (where, item.get('version', ''), item['url'].rsplit('/', 1)[-1], size / 1e6))
            if item.get('size') and size != item['size']:
                errors.append('%s: the file is %d bytes, not the %d its size says' % (where, size, item['size']))
        if releases and port and item.get('files') and REPO.match(item.get('repo', '')):
            # As Featured.cpp's ReadReleaseFiles: each file from the newest
            # full release, of the ten newest, that has it.
            try:
                request = urllib.request.Request('https://api.github.com/repos/%s/releases?per_page=10' % item['repo'],
                                                 headers={'Accept': 'application/vnd.github+json'})
                with urllib.request.urlopen(request, timeout=15) as r:
                    listed = [x for x in json.load(r) if not x.get('prerelease') and not x.get('draft')]
            except Exception as e:
                errors.append('%s: GitHub: %s' % (where, e))
                continue
            for name in item['files']:
                tag = next((x['tag_name'] for x in listed
                            if any(a['name'].lower() == name.lower() for a in x.get('assets', []))), None)
                if tag is None:
                    errors.append('%s: no release of the ten newest has %s' % (where, name))
                else:
                    print('%s: %s from %s' % (where, name, tag))
            continue
        if releases and REPO.match(item.get('repo', '')):
            # As Featured.cpp: the latest release, or where every release is
            # a pre-release, and there's no latest, the newest of any kind.
            url = 'https://api.github.com/repos/%s/releases/latest' % item['repo']
            try:
                try:
                    request = urllib.request.Request(url, headers={'Accept': 'application/vnd.github+json'})
                    with urllib.request.urlopen(request, timeout=15) as r:
                        release = json.load(r)
                except urllib.error.HTTPError as e:
                    if e.code != 404:
                        raise
                    request = urllib.request.Request(url.replace('/latest', '?per_page=1'),
                                                     headers={'Accept': 'application/vnd.github+json'})
                    with urllib.request.urlopen(request, timeout=15) as r:
                        newest = json.load(r)
                    if not newest:
                        raise
                    release = newest[0]
            except Exception as e:
                (warnings if pc else errors).append('%s: GitHub: %s' % (where, e))
                continue
            prefix = 'https://github.com/%s/releases/download/' % item['repo']
            files = [a for a in release.get('assets', [])
                     if asset_matches(a['name'], item.get('asset', ''))
                     and a['browser_download_url'].startswith(prefix)]
            if not files and pc and not item.get('installs'):
                warnings.append('%s: %s has no file, so no version shows' % (where, release.get('tag_name')))
            elif not files:
                errors.append('%s: %s has no file ending "%s"' % (where, release.get('tag_name'), item.get('asset')))
            else:
                print('%s: %s, %s (%.1f MB)' % (where, release.get('tag_name'), files[0]['name'],
                                               files[0]['size'] / 1e6))
                if len(files[0]['browser_download_url']) >= 256:
                    errors.append("%s: the file's address is longer than 255 characters" % where)


def check(art, releases=False):
    shown = by_id(load_games())
    errors, warnings, ids = [], [], set()
    try:
        data = store_lists.load()
        with open(store_lists.FEATURED, encoding='utf-8') as f:
            own = json.load(f)
        with open(store_lists.PORTS, encoding='utf-8') as f:
            ports_own = json.load(f)
    except (OSError, ValueError) as e:
        print('ERROR: featured.json or ports.json won\'t load: %s' % e)
        return 1

    # featured.json as GitHub serves it (LF endings): 0.45.0 and older keep
    # their last copy when it's over 64 KB, and the Store stops changing.
    for path, limit in ((store_lists.FEATURED, FEATURED_BYTES), (store_lists.PORTS, PORTS_BYTES)):
        with open(path, 'rb') as f:
            size = len(f.read().replace(b'\r\n', b'\n'))
        name = os.path.basename(path)
        if size > limit:
            errors.append('%s is %d bytes, over the %d it must stay under' % (name, size, limit))
        elif size > limit * 0.9:
            warnings.append('%s is %d bytes, near its limit of %d' % (name, size, limit))
    for key in store_lists.PORTS_KEYS:
        if key in own:
            errors.append('featured.json has "%s": it belongs in ports.json, which 0.45.0 and older never read' % key)
    for key in ports_own:
        if key not in store_lists.PORTS_KEYS:
            errors.append('ports.json has "%s": only %s go there' % (key, ' and '.join(store_lists.PORTS_KEYS)))

    events = data.get('events', [])
    spans = []
    for n, event in enumerate(events, 1):
        where = 'event %d (%s)' % (n, event.get('label', 'no label'))
        start = parse_date(event.get('from'), where, errors)
        end = parse_date(event.get('to'), where, errors)
        if start and end and end < start:
            errors.append('%s: ends before it starts' % where)
        label = event.get('label', '')
        if len(label.encode('utf-8')) > LABEL_BYTES:
            errors.append('%s: the label is longer than %d bytes - keep it short' % (where, LABEL_BYTES))
        check_games(event.get('games'), where, shown, errors, warnings, ids)
        if start and end:
            for other_start, other_end, other in spans:
                if start <= other_end and other_start <= end:
                    warnings.append('%s overlaps %s - the earlier one in the file wins those days' % (where, other))
            spans.append((start, end, where))

    rotation = data.get('rotation', [])
    if not rotation:
        errors.append('rotation: needs at least one set, for weeks with no event')
    for n, games in enumerate(rotation, 1):
        check_games(games, 'rotation set %d' % n, shown, errors, warnings, ids)

    # The weeks ahead with no event, so they're easy to spot.
    today = datetime.date.today()
    monday = today - datetime.timedelta(days=today.weekday())
    gaps = []
    for w in range(12):
        day = monday + datetime.timedelta(weeks=w)
        if not any(s <= day + datetime.timedelta(days=d) <= e for s, e, _ in spans for d in range(7)):
            gaps.append(day.isoformat())
    if gaps:
        warnings.append('weeks starting %s have no event - the rotation fills them' % ', '.join(gaps))

    if art:
        for tid in sorted(ids):
            try:
                with urllib.request.urlopen(ART_URL % tid.lower(), timeout=10) as r:
                    ok = r.status == 200
            except Exception:
                ok = False
            if not ok:
                errors.append('%s (%s) has no wallpaper on Xbox Live - pick another game' % (tid, shown[tid][0]))

    ports = [dict(p, _port=True) for p in data.get('ports', [])]
    ports += [dict(p, _port=True, _pc=True) for p in data.get('pc_ports', [])]
    ports += [dict(p, _port=True, _listed=True) for p in data.get('listed_ports', [])]
    check_homebrew(data.get('homebrew', []) + ports, releases, errors, warnings)

    for w in warnings:
        print('warning: ' + w)
    for e in errors:
        print('ERROR: ' + e)
    print('%d error(s), %d warning(s); %d events, %d rotation sets' % (len(errors), len(warnings), len(events), len(rotation)))
    return 1 if errors else 0


def show(day_text):
    """What Featured.cpp picks for a day: an event running then, else the week's rotation set."""
    shown = by_id(load_games())
    day = datetime.date.fromisoformat(day_text)
    data = store_lists.load()
    for event in data.get('events', []):
        if datetime.date.fromisoformat(event['from']) <= day <= datetime.date.fromisoformat(event['to']):
            print('Event: %s' % event.get('label', 'Featured'))
            for tid in event['games']:
                print('  %s  %s' % (tid, shown.get(tid, ('NOT IN THE STORE',))[0]))
            return
    rotation = data.get('rotation', [])
    week = ((day - datetime.date(1970, 1, 5)).days) // 7
    n = week % len(rotation)
    print('Rotation set %d of %d (Featured)' % (n + 1, len(rotation)))
    for tid in rotation[n]:
        print('  %s  %s' % (tid, shown.get(tid, ('NOT IN THE STORE',))[0]))


if __name__ == '__main__':
    sys.stdout.reconfigure(encoding='utf-8')
    if len(sys.argv) >= 3 and sys.argv[1] == 'search':
        search(sys.argv[2:])
    elif len(sys.argv) >= 2 and sys.argv[1] == 'check':
        sys.exit(check('--art' in sys.argv, '--releases' in sys.argv))
    elif len(sys.argv) == 3 and sys.argv[1] == 'show':
        show(sys.argv[2])
    else:
        print(__doc__)

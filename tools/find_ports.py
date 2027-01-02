"""Finds new Xbox 360 ports that could go in the Store's Ports list.

    python tools/find_ports.py                 # print the report
    python tools/find_ports.py --days 365      # look further back (default 120)
    python tools/find_ports.py --issue         # keep the "Port candidates" issue up to date
    python tools/find_ports.py --repo a/b      # check one repo, known or not

Nothing here changes the Store. It finds leads and sorts them, and a person
picks which ones get an entry in featured.json. The Port candidates workflow
(.github/workflows/port-candidates.yml) runs it with --issue once a day.

Where leads come from:
  - GitHub: repositories that talk about running on the Xbox 360, searched
    several ways and pushed to in the last --days days.
  - The makers already in featured.json: every repo of theirs pushed to in
    the last --days days, since a description often says only "X360", or
    nothing about the console at all.
  - Internet Archive: software items uploaded in the last --days days that
    talk about the Xbox 360 and a port, a recomp or a xex. Internet Archive
    lists what's inside a .zip, .7z or .rar itself, so those are looked in.
  - Tokyo Games (tokyogamesrgh.com), a Brazilian site that builds and shares
    others' ports: its list of posts, and the page of each one not looked at
    yet for who it credits. Any GitHub repository credited is a lead of its
    own. The post is listed apart, as its file is a copy behind link
    shorteners: an entry's "copy" (docs/featured-instructions.md), never its
    release.
  - Reddit, only when REDDIT_CLIENT_ID and REDDIT_CLIENT_SECRET are set (a
    "script" app from reddit.com/prefs/apps): new posts in r/360hacks
    and r/x360ports that mention a port, and any GitHub repository they link to. Reddit refuses
    scripts that don't sign in, and approves new apps one by one, so without
    a key it's skipped. Most posts link to GitHub or Internet Archive anyway.

Each lead's latest GitHub release, or an Internet Archive item's files, is
looked at to sort it:
  - Ready to add: the release has a .xex, loose or in a .zip (the zip's file
    list is read from its last few KB, without downloading it), and its README
    doesn't ask for a step on a PC.
  - Needs a PC step: it has a .xex, but its README talks about running a tool
    on a PC first (an .exe, an asset extractor, a baserom...). The phrase that
    gave it away is shown, since this is a guess from the wording.
  - No console build yet: no .xex in a release, but the README is about the
    console (xex, libxenon, RGH...). Worth watching.
Projects going the other way - an Xbox 360 game recompiled for PC, Android or
Switch, which is most of what "Xbox 360 port" finds - are left out unless a
release really has a .xex in it.

Already known, and not listed again: every repo and Internet Archive item in
featured.json's ports and homebrew, and every one in tools/data/ports-seen.txt
(one "owner/repo  decision  note" or "ia:identifier  decision  note" a line,
for ones looked at and turned down). A Tokyo Games post is known once an
entry's "copy" has it, or it's in tools/data/tokyo-seen.txt. A lead whose text names a game already
in Ports is listed, marked "maybe already in Ports".

GitHub is asked with GITHUB_TOKEN or GH_TOKEN, else `gh auth token`.
"""

import argparse
import base64
import datetime
import html
import json
import os
import re
import struct
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import store_lists  # featured.json and ports.json

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FEATURED = os.path.join(ROOT, 'featured.json')
SEEN = os.path.join(ROOT, 'tools', 'data', 'ports-seen.txt')
TOKYO_SEEN = os.path.join(ROOT, 'tools', 'data', 'tokyo-seen.txt')
ISSUE_TITLE = 'Port candidates'
UA = 'omni360-port-finder/1.0'

# Searches for projects that run on the console. GitHub's search matches
# words anywhere in the name, description and topics (and README with
# in:readme), so these overlap on purpose.
GITHUB_QUERIES = [
    '"xbox 360" port',
    'xbox360 port',
    'xenon port',
    'libxenon',
    '"xbox 360" homebrew game',
    'topic:xbox360-homebrew',
    'topic:xbox-360-homebrew',
    '"running natively on the xbox 360" in:readme',
    '"rgh" "xex" port in:readme',
    'x360',
    'xbox360 in:name',
    # Named for the console alone - gow-collection-x360, ctr360, journey360 -
    # and in C or C++, as a port is; the sorting below throws the rest out.
    '360 in:name language:C',
    '360 in:name language:C++',
    # No "port" anywhere: TalkingCap-xenon is "an enhancement of TLOZ: The
    # Minish Cap for Xbox 360". "para" is Portuguese and Spanish.
    '"for xbox 360"',
    '"on xbox 360"',
    '"para xbox 360"',
    'para xbox360',
    'xenon in:name language:C',
    'topic:recomp xbox360',
]

REDDIT_SUBS = ['360hacks', 'x360ports']
REDDIT_WORDS = re.compile(r'\b(port|ported|recomp|decomp|native|xex)\b', re.I)

# A project that turns a 360 game into something for another machine.
AWAY = re.compile(r'\b(pc|windows|linux|macos|android|ios|iphone|switch|nx|vita|ps3|ps4|ps5|wii ?u|3ds|steam ?deck)\b', re.I)
# "Condemned (Xbox 360)": the 360 game is where it comes from...
FROM_360 = re.compile(r'\(xbox ?360\)|xbox ?360 version of|from (?:the|an?) xbox ?360|of the xbox ?360'
                      r'|xbox ?360,? (?:statically )?recompiled|native (?:windows )?pc ports?\b'
                      r'|xenon ?recomp|rex ?glue', re.I)  # XenonRecomp and ReXGlue take 360 games to PCs and phones
# ...unless it also says it runs there.
TO_360 = re.compile(r'\b(?:for|on|to|para|pra|no|en) (?:the |a |your |o |el |la )?(?:modded |real )?xbox ?360|xbox ?360 port|\b(?:rgh|jtag|xenon|libxenon|xex)\b', re.I)
# Plainly to the console: what can outweigh AWAY. Not "xbox 360 port" or
# "xenon", which a Switch port of a 360 game or a XenonRecomp build says too.
TO_360_PLAIN = re.compile(r'\b(?:for|on|to|para|pra|no|en) (?:the |a |your |o |el |la )?(?:modded |real )?xbox ?360\b(?! (?:game|version|xbla|\(\d{4}\)))'
                          r'|\b(?:rgh|jtag|libxenon)\b|\bnative xbox ?360 port|\bnative \.?xex\b', re.I)
# Homebrew that isn't a game: listed apart, since Ports is for games.
TOOL = re.compile(r'\b(plugins?|dashlaunch|emulators?|dashboard|dash|xbdm|rpc|sdk|adk|template|kit|library|lib\w*|'
                  r'exploit|flasher|manager|client|apps?|browser|patch\w*|youtube|stream\w*|skin|launcher|'
                  r'player|media|tool\w*|parser|extractor|server|framework|engine|hypervisor|usb|bluetooth|'
                  r'emulador\w*|cliente|trainers?|recompiler|xenonrecomp|fork of|issues|list|files|portfolio)\b', re.I)
NOT_INCLUDED = re.compile(r'\b(?:game |rom |iso )?(?:files?|data|assets) (?:are |is )?not included\b', re.I)
# Nor does "not an emulator", "no game files or SDK included", "1-4 players",
# "built with the Xbox 360 SDK" or a game whose name has one of TOOL's words
# (Mario Kart: Double Dash).
NOT_A_TOOL = re.compile(r"\b(?:not|without|no|isn'?t|never) (?:an? |any )?emulat\w*|"
                        r"\bno (?:game |rom |iso )?(?:files?|data|assets)(?: or \w+)? (?:are |is )?included\b|"
                        r"\bdouble ?dash\b|\b\d+(?: ?[-–] ?\d+)? players?\b|"
                        r"\b(?:with|using|on) (?:the |microsoft'?s )?(?:xbox ?360 )?(?:sdk|xdk)\b", re.I)
# "Native Xbox 360 (RGH) port of Mario Kart: Double Dash!!" is a game, whatever
# TOOL's words come later ("a custom movie player"). Emulators say "a port of".
NATIVE_PORT = re.compile(r"\bnative (?:xbox ?360 |x360 )?(?:\([\w/ ]+\) )?port of\b", re.I)
PORT_WORD = re.compile(r'\b(port(?:s|ed|ing)?\b|recomp\w*|decomp\w*|reimplementation|source port)\b', re.I)
# A README about the console itself.
CONSOLE = re.compile(r'\b(xex|libxenon|xenon|xdk|rgh|jtag|aurora|freestyle dash|xbox 360 console|on (?:your|the|a) (?:xbox 360|360))\b', re.I)
# Words that usually mean something has to be done on a PC first: a tool run
# on the game's files. Not looked for in the README's sections on building or
# other machines (SKIP_SECTION), nor in a sentence that makes it optional.
PC_STEP = re.compile(
    r'((?:run|open|start|use|extract|convert|install|copy|put|builds?|compiles?)\b[^.\n]{0,50}\bon (?:your|a|the) (?:pc|computer)\b|(?:asset|rom|data) extract(?:or|ion)\b|extract_assets|baserom'
    r'|run (?:the )?(?:python|script|\S+\.exe|\S+\.py)\b|python \S+\.py|pip install)', re.I)
OPTIONAL = re.compile(r'(than on (?:a|the|your) (?:pc|computer)|\b(?:instead|optional\w*|if you (?:want|prefer|like)|texture pack|for (?:the )?pc (?:build|version))\b)', re.I)
# Release files built for the console, by their names.
CONSOLE_ASSET = re.compile(r'(xbox[ ._-]?360|x360|xenon|\b360\b|xex)', re.I)
OTHER_ASSET = re.compile(r'(\bpc\b|win(?:dows|64|32)?\b|linux|mac|android|switch|xsx|series|vita|\.apk$|\.exe$)', re.I)
# Words that usually mean the port needs a game's own files.
GAME_FILES = re.compile(
    r'(\.z64|\.n64|\.v64|\.sfc|\.smc|\.nes|\.gba|\.nds|\.iso\b|\.bin\b|\.cue\b|\.chd\b|\.gcm\b|\.rvz\b|\.wad\b|pak0'
    r'|\brom\b|game files|game data|data files|your own copy|legally (?:obtained|owned|dumped))', re.I)


def log(msg):
    print(msg, file=sys.stderr)


# ---- GitHub

def github_token():
    for name in ('GITHUB_TOKEN', 'GH_TOKEN'):
        if os.environ.get(name):
            return os.environ[name]
    try:
        return subprocess.check_output(['gh', 'auth', 'token'], text=True, stderr=subprocess.DEVNULL).strip()
    except Exception:
        return ''


TOKEN = github_token()


def http(url, headers=None, data=None, method=None):
    req = urllib.request.Request(url, data=data, method=method, headers={'User-Agent': UA, **(headers or {})})
    for attempt in range(3):
        try:
            with urllib.request.urlopen(req, timeout=60) as r:
                return r.status, dict(r.headers), r.read()
        except urllib.error.HTTPError as e:
            if e.code in (403, 429) and attempt < 2 and 'api.github.com' in url:
                # Out of requests for the hour: wait for the reset, however long.
                wait = int(e.headers.get('Retry-After') or 0)
                reset = int(e.headers.get('X-RateLimit-Reset') or 0)
                if e.headers.get('X-RateLimit-Remaining') == '0' and reset:
                    wait = max(wait, min(reset - int(time.time()) + 5, 3700))
                wait = wait or 30
                log('  rate limited; waiting %d s' % wait)
                time.sleep(max(wait, 1))
                continue
            return e.code, dict(e.headers), e.read()
        except Exception as e:
            if attempt == 2:
                log('  %s: %s' % (url, e))
                return 0, {}, b''
            time.sleep(3)
    return 0, {}, b''


def gh(path, params=None):
    url = 'https://api.github.com' + path
    if params:
        url += '?' + urllib.parse.urlencode(params)
    headers = {'Accept': 'application/vnd.github+json'}
    if TOKEN:
        headers['Authorization'] = 'Bearer ' + TOKEN
    status, _, body = http(url, headers)
    if status != 200:
        return None
    return json.loads(body)


def search_github(days):
    since = (datetime.date.today() - datetime.timedelta(days=days)).isoformat()
    found = {}
    for q in GITHUB_QUERIES:
        for page in (1, 2):
            res = gh('/search/repositories', {'q': '%s pushed:>%s fork:true' % (q, since),
                                              'sort': 'updated', 'per_page': 50, 'page': page})
            time.sleep(2.2)   # search allows 30 a minute
            if not res:
                break
            for item in res.get('items', []):
                found.setdefault(item['full_name'].lower(), item)
            if len(res.get('items', [])) < 50:
                break
    log('GitHub: %d repositories' % len(found))
    return found


def makers_repos(owners, days):
    """Every repo pushed to lately by someone who already has a port in the
    Store: they make more, and don't always say "Xbox 360" in the name."""
    since = (datetime.datetime.utcnow() - datetime.timedelta(days=days)).strftime('%Y-%m-%dT%H:%M:%SZ')
    found = {}
    for owner in sorted(owners):
        repos = gh('/users/%s/repos' % owner, {'sort': 'pushed', 'per_page': 100}) or []
        for item in repos:
            if (item.get('pushed_at') or '') >= since:
                found.setdefault(item['full_name'].lower(), item)
    log('Makers already in Ports: %d repositories from %d makers' % (len(found), len(owners)))
    return found


# ---- Tokyo Games

TOKYO = 'https://www.tokyogamesrgh.com'
TOKYO_MAX = 25    # pages read in a run, at over 1 MB each: normally one or two
TOKYO_UA = {'User-Agent': 'port-finder/1.0'}


def tokyo_slug(url):
    return urllib.parse.unquote(url.rstrip('/').rsplit('/', 1)[-1]).lower()


def tokyo_known():
    """The posts an entry's copy has, and the ones looked at and left."""
    slugs = {tokyo_slug(p['copy']['post']) for p in store_lists.load().get('listed_ports', [])
             if p.get('copy', {}).get('post')}
    if os.path.exists(TOKYO_SEEN):
        with open(TOKYO_SEEN, encoding='utf-8') as f:
            slugs |= {line.split('#', 1)[0].strip().lower() for line in f}
    return slugs - {''}


def tokyo_credits(page):
    """(who made it, the GitHub repos credited) from a post's Creditos."""
    text = re.sub(r'<(script|style)\b.*?</\1>', '', page, flags=re.S | re.I)
    text = html.unescape(re.sub(r'<[^>]+>', '\n', text))
    m = re.search(r'\bcr[\u00e9e]ditos?\b', text, re.I)
    if not m:
        return None, []
    block = re.split(r'Breve Resumo|Considera\S+ Final', text[m.end():], maxsplit=1)[0][:3000]
    block = re.sub(r'\s+', ' ', block).strip()
    repos = []
    for r in re.findall(r'github\.com/([\w.-]+/[\w.-]+)', block):
        r = re.sub(r'(?:\.git)?\.?$', '', r)
        if r not in repos:
            repos.append(r)
    made = re.search(r'([^.|]{2,80}?) \S (?:Cria\S+|Cr\S+) do port', block)
    return (made.group(1).strip() if made else None), repos


def search_tokyo(ported):
    """Posts of ports not looked at yet, and every repo they credit. ported is
    the repos already in Ports, by what the Store calls each."""
    status, _, body = http(TOKYO + '/blog-posts-sitemap.xml', TOKYO_UA)
    if status != 200:
        log('Tokyo Games: no list of posts (HTTP %s)' % status)
        return [], []
    posts = re.findall(r'<loc>([^<]+)</loc>\s*(?:<lastmod>([^<]*)</lastmod>)?', body.decode('utf-8', 'replace'))
    known_slugs = tokyo_known()
    # "-port" as a word: a slug with "sports" or "portal" is a retail game.
    new = [(u, d[:10]) for u, d in posts
           if re.search(r'(?:^|-)port(?:-|$)', tokyo_slug(u)) and tokyo_slug(u) not in known_slugs]
    new.sort(key=lambda p: p[1], reverse=True)
    log('Tokyo Games: %d posts, %d new ports' % (len(posts), len(new)))
    cands, leads = [], []
    for url, date in new[:TOKYO_MAX]:
        key = 'tokyo:' + tokyo_slug(url)
        hit = CACHE.get(key)
        if hit and hit.get('pushed_at') == date:
            made, repos = hit['result']
        else:
            status, _, page = http(url, TOKYO_UA)
            if status != 200:
                continue
            made, repos = tokyo_credits(page.decode('utf-8', 'replace'))
            CACHE[key] = {'pushed_at': date, 'result': [made, repos]}
            time.sleep(1)
        leads += repos
        have = [ported[r.lower()] for r in repos if r.lower() in ported]
        name = re.sub(r'(?:-legendado|-pt-br|-rgh|-xbox-360|-port|-\d{4})+(?=-|$)', '', tokyo_slug(url)).replace('-', ' ')
        desc = ('made by %s' % made) if made else 'see its credits for who made it'
        if repos:
            desc += '; credits ' + ', '.join(repos)
        if have:
            desc += '. **Already in Ports** (%s): add this as its `copy`' % ', '.join(have)
        cands.append({'repo': 'Tokyo Games: ' + name.strip(), 'url': url, 'desc': desc, 'stars': 0,
                      'pushed': date, 'group': 'tokyo', 'release': None, 'xex': [], 'unread': [],
                      'pc': None, 'game': None})
    return cands, leads


# ---- Reddit (optional)

def search_reddit(days):
    cid, secret = os.environ.get('REDDIT_CLIENT_ID'), os.environ.get('REDDIT_CLIENT_SECRET')
    if not cid or not secret:
        log('Reddit: skipped (no REDDIT_CLIENT_ID / REDDIT_CLIENT_SECRET)')
        return {}
    auth = base64.b64encode(('%s:%s' % (cid, secret)).encode()).decode()
    status, _, body = http('https://www.reddit.com/api/v1/access_token',
                           {'Authorization': 'Basic ' + auth, 'Content-Type': 'application/x-www-form-urlencoded'},
                           b'grant_type=client_credentials', 'POST')
    if status != 200:
        log('Reddit: sign-in refused (%d)' % status)
        return {}
    token = json.loads(body)['access_token']
    cutoff = time.time() - days * 86400
    links = {}   # owner/repo -> post URL
    for sub in REDDIT_SUBS:
        after = None
        for _ in range(5):
            url = 'https://oauth.reddit.com/r/%s/new?limit=100' % sub + ('&after=' + after if after else '')
            status, _, body = http(url, {'Authorization': 'Bearer ' + token})
            if status != 200:
                break
            data = json.loads(body)['data']
            old = False
            for child in data['children']:
                p = child['data']
                if p['created_utc'] < cutoff:
                    old = True
                    continue
                text = p.get('title', '') + '\n' + p.get('selftext', '') + '\n' + p.get('url', '')
                if not REDDIT_WORDS.search(text):
                    continue
                for owner, repo in re.findall(r'github\.com/([\w.-]+)/([\w.-]+)', text):
                    repo = re.sub(r'\.git$', '', repo)
                    links.setdefault(('%s/%s' % (owner, repo)).lower(), 'https://www.reddit.com' + p['permalink'])
            after = data.get('after')
            if old or not after:
                break
            time.sleep(1)
    log('Reddit: %d GitHub links' % len(links))
    return links


# ---- Internet Archive

IA_QUERY = ('(xbox360 OR "xbox 360" OR x360 OR xenon OR xex) AND (port OR ported OR recomp OR recompiled '
            'OR recompilation OR decomp OR homebrew OR xex) AND mediatype:(software OR data) '
            'AND publicdate:[%s TO null]')
# Mirrors of GitHub repos and YouTube videos: GitHub is searched itself.
IA_SKIP = re.compile(r'^(github\.com-|youtube-)', re.I)
# A recomp for PC ships the game's own default.xex beside its program, so a
# .xex only counts where nothing built for a PC is with it. Not .dll: Unity's
# 360 builds carry Mono's.
PC_FILE = re.compile(r'\.(exe|apk|so|dylib|appimage|vpk)$', re.I)
# Dumps and backups of 360 games, which have a default.xex of their own.
GAME_DUMP = re.compile(r'\b(backups?|dumps?|iso|god|ntsc|pal|usa|europe|jtag ?games|all games|collection)\b', re.I)
# A description that says it's a port to the console, not from it.
PORT_TO_360 = re.compile(r'\bport(?:s|ed|ing)?\b[^.\n]{0,80}\b(?:to|for|on) (?:the |a |your )?(?:modded )?xbox ?360|xbox ?360 port|360 port', re.I)


def ia_get(url):
    status, _, body = http(url)
    return body if status == 200 else None


def search_ia(days):
    since = (datetime.date.today() - datetime.timedelta(days=days)).isoformat()
    params = [('q', IA_QUERY % since), ('fl[]', 'identifier'), ('fl[]', 'title'), ('fl[]', 'publicdate'),
              ('fl[]', 'item_size'), ('sort[]', 'publicdate desc'), ('rows', '1000'), ('output', 'json')]
    body = ia_get('https://archive.org/advancedsearch.php?' + urllib.parse.urlencode(params))
    if not body:
        log('Internet Archive: search failed')
        return {}
    found = {}
    for doc in json.loads(body)['response']['docs']:
        title = doc.get('title') or doc['identifier']
        if isinstance(title, list):
            title = title[0]
        if IA_SKIP.search(doc['identifier']) or AWAY.search(title) or (FROM_360.search(title) and not TO_360.search(title)):
            continue
        found['ia:' + doc['identifier'].lower()] = dict(doc, title=title)
    log('Internet Archive: %d items' % len(found))
    return found


def archive_names(ident, name):
    """What's inside one of an item's archives, as Internet Archive lists it."""
    body = ia_get('https://archive.org/download/%s/%s/' % (ident, urllib.parse.quote(name)))
    if not body:
        return None
    return [html.unescape(n) for n in re.findall(r'<a href="[^"]*">([^<]+)</a>', body.decode('utf-8', 'replace'))]


def examine_ia(doc):
    key = 'ia:' + doc['identifier'].lower()
    stamp = '%s %s' % (doc.get('publicdate'), doc.get('item_size'))
    hit = CACHE.get(key)
    if hit and hit.get('pushed_at') == stamp:
        return hit.get('result')
    result = sort_ia(doc)
    CACHE[key] = {'pushed_at': stamp, 'result': result}
    return result


def sort_ia(doc):
    ident = doc['identifier']
    body = ia_get('https://archive.org/metadata/' + ident)
    if not body:
        return None
    meta = json.loads(body)
    md = meta.get('metadata', {})
    desc = md.get('description') or ''
    if isinstance(desc, list):
        desc = '\n'.join(desc)
    desc = html.unescape(re.sub(r'<[^>]+>', ' ', desc))
    files = [f['name'] for f in meta.get('files', []) if f.get('source') == 'original']
    title = doc['title']
    text = '%s %s %s' % (title, ident.replace('-', ' ').replace('_', ' '), desc)
    if AWAY.search(title) and not TO_360.search(title):
        return None
    # A game's own dump has a default.xex too, so it has to say it's a port.
    if not (PORT_WORD.search(title) or PORT_TO_360.search(text) or PORT_WORD.search(ident.replace('-', ' ')) or re.search(r'homebrew', title, re.I)):
        return None
    if GAME_DUMP.search(title) and not PORT_WORD.search(title):
        return None
    loose_pc = any(PC_FILE.search(n) for n in files)
    xex = [] if loose_pc else [n for n in files if n.lower().endswith('.xex')]
    unread = []
    archives = [n for n in files if n.lower().endswith(('.zip', '.7z', '.rar'))]
    archives.sort(key=lambda n: not CONSOLE_ASSET.search(n))
    for name in archives[:4]:
        names = archive_names(ident, name)
        found = [] if names is None or any(PC_FILE.search(n) for n in names) else \
            ['%s: %s' % (name, n) for n in names if n.lower().endswith('.xex')]
        xex += found
        # Its .7z listings can be a few files of hundreds, so a .7z with no
        # .xex listed hasn't really been looked in.
        if names is None or (not found and name.lower().endswith('.7z')
                             and not any(PC_FILE.search(n) for n in names)):
            unread.append(name)
    tars = [n for n in files if n.lower().endswith(('.tar', '.tar.gz', '.tgz'))]
    # Only source to download: every archive is named for it, or the text says so.
    source = (unread and all(re.search(r'source|src', n, re.I) for n in unread)) or \
        re.search(r'must be compiled|compile it yourself', text, re.I)
    if xex:
        group = 'ready'
    elif unread and not loose_pc and not source and (CONSOLE_ASSET.search(title) or PORT_TO_360.search(text)):
        group = 'ready'
    elif (unread or tars) and not loose_pc and (CONSOLE_ASSET.search(title) or PORT_TO_360.search(text)):
        group = 'nobuild'    # source only, or nothing to look in
        unread += tars
    else:
        return None
    if TOOL.search(title) and not PORT_WORD.search(title):
        group = 'tool'
    pc = pc_step(desc)
    if group == 'ready' and pc:
        group = 'pc'
    game = GAME_FILES.search(desc)
    short = re.sub(r'\s+', ' ', desc).strip()
    return {
        'repo': title,
        'url': 'https://archive.org/details/' + ident,
        'desc': short[:160] + ('...' if len(short) > 160 else ''),
        'stars': 0,
        'pushed': (doc.get('publicdate') or '')[:10],
        'group': group,
        'release': {'tag': 'Internet Archive', 'date': (doc.get('publicdate') or '')[:10],
                    'url': 'https://archive.org/download/' + ident},
        'xex': xex[:3],
        'unread': unread[:3],
        'pc': pc,
        'game': game and snippet(desc, game),
    }


# ---- Looking at one repo

def zip_names(url):
    """The file names in a remote zip, read from its central directory with two
    Range requests, or None when the server won't or it isn't a zip."""
    # GitHub's file server refuses a suffix range ("the last N bytes"), so ask
    # for one byte first to learn the size.
    status, headers, _ = http(url, {'Range': 'bytes=0-0'})
    total = int((headers.get('Content-Range') or '/0').rsplit('/', 1)[-1] or 0)
    if status != 206 or total < 22:
        return None
    status, headers, tail = http(url, {'Range': 'bytes=%d-%d' % (max(0, total - 65558), total - 1)})
    if status != 206:
        return None
    eocd = tail.rfind(b'PK\x05\x06')
    if eocd < 0:
        return None
    count, cd_size, cd_offset = struct.unpack('<HII', tail[eocd + 10:eocd + 20])
    if cd_offset == 0xFFFFFFFF or cd_size == 0xFFFFFFFF:   # ZIP64: find its own record
        loc = tail.rfind(b'PK\x06\x07')
        if loc < 0:
            return None
        rec_off = struct.unpack('<Q', tail[loc + 8:loc + 16])[0]
        start = total - len(tail)
        rec = tail[rec_off - start:] if rec_off >= start else None
        if not rec or rec[:4] != b'PK\x06\x06':
            return None
        cd_size, cd_offset = struct.unpack('<QQ', rec[40:56])
    start = total - len(tail)
    if cd_offset >= start:
        cd = tail[cd_offset - start:cd_offset - start + cd_size]
    else:
        status, _, cd = http(url, {'Range': 'bytes=%d-%d' % (cd_offset, cd_offset + cd_size - 1)})
        if status != 206:
            return None
    names, i = [], 0
    while i + 46 <= len(cd) and cd[i:i + 4] == b'PK\x01\x02':
        n, e, c = struct.unpack('<HHH', cd[i + 28:i + 34])
        names.append(cd[i + 46:i + 46 + n].decode('utf-8', 'replace'))
        i += 46 + n + e + c
    return names


def readme_text(full):
    res = gh('/repos/%s/readme' % full)
    if not res or 'content' not in res:
        return ''
    try:
        return base64.b64decode(res['content']).decode('utf-8', 'replace')
    except Exception:
        return ''


# README sections not about playing it on the console: building it, other
# machines, optional extras.
SKIP_SECTION = re.compile(r'build|compil|develop|contribut|windows|linux|mac ?os|\bpc\b|switch|android|steam|'
                          r'texture|\bmods?\b|optional|extra|credit|licen[cs]e|thanks|faq|known issues|changelog', re.I)


def console_part(readme):
    """The README without its sections on building, other machines and extras."""
    keep, skip_level = [], None
    for part in re.split(r'(?m)^(?=#{1,6} )', readme):
        head = part.split('\n', 1)[0]
        level = len(head) - len(head.lstrip('#')) if head.startswith('#') else 0
        if skip_level is not None and level and level <= skip_level:
            skip_level = None
        if skip_level is None and level and SKIP_SECTION.search(head):
            skip_level = level
        if skip_level is None:
            keep.append(part)
    return ''.join(keep)


def pc_step(readme):
    text = console_part(readme)
    for m in PC_STEP.finditer(text):
        a = max(text.rfind('.', 0, m.start()), text.rfind('\n', 0, m.start()))
        b = min([i for i in (text.find('.', m.end()), text.find('\n', m.end())) if i >= 0] or [len(text)])
        if not OPTIONAL.search(text[a + 1:b]):
            return snippet(text, m)
    return None


def snippet(text, m, width=60):
    a, b = max(0, m.start() - width), min(len(text), m.end() + width)
    s = re.sub(r'\s+', ' ', text[a:b]).strip()
    return ('...' if a else '') + s + ('...' if b < len(text) else '')


CACHE = {}
# Bump when the sorting changes, so a cache made by the old rules is dropped.
CACHE_VERSION = 5


def examine(full, meta=None):
    """Sorts one repo: returns a dict, or None when it's not a console port.
    Kept in CACHE by when it was last pushed to (a release's tag is a push),
    so a repo that hasn't changed isn't asked about again."""
    meta = meta or gh('/repos/' + full)
    if not meta:
        return None
    key = meta['full_name'].lower()
    hit = CACHE.get(key)
    if hit and hit.get('pushed_at') == meta.get('pushed_at'):
        return hit.get('result')
    # An empty repo (size 0) is a name and nothing more: Doom-64---Xbox-360-Port.
    result = None if meta.get('archived') or meta.get('size') == 0 else sort_repo(meta)
    CACHE[key] = {'pushed_at': meta.get('pushed_at'), 'result': result}
    return result


def sort_repo(meta):
    full = meta['full_name']
    desc = meta.get('description') or ''
    rel = gh('/repos/%s/releases' % full, {'per_page': 5}) or []
    rel = [r for r in rel if not r.get('draft')]
    latest = rel[0] if rel else None
    xex, checked, unread = [], [], []
    if latest:
        assets = [a for a in latest.get('assets', []) if not OTHER_ASSET.search(a['name'])
                  or CONSOLE_ASSET.search(a['name'])]
        assets.sort(key=lambda a: not CONSOLE_ASSET.search(a['name']))
        for a in assets[:4]:
            name = a['name']
            low = name.lower()
            if low.endswith('.xex'):
                xex.append(name)
            elif low.endswith('.zip'):
                names = zip_names(a['browser_download_url'])
                if names is None:
                    unread.append(name)
                else:
                    checked.append(name)
                    xex += ['%s: %s' % (name, n) for n in names if n.lower().endswith('.xex')]
            elif low.endswith(('.7z', '.rar')):
                unread.append(name)
    readme = readme_text(full)
    text = '%s\n%s\n%s' % (meta.get('name', ''), desc, readme)
    title = meta.get('name', '').replace('-', ' ').replace('_', ' ') + ' ' + desc
    # "PS Vita port to Xbox 360" comes from the Vita and goes to the 360.
    away = FROM_360.search(title) or (AWAY.search(title) and not TO_360_PLAIN.search(title))
    # A repo with no README says what it is in its name alone
    # (SuperMarioStrikers-X360). With a README, the README has to say it: a
    # macOS port "of Naruto: Rise of a Ninja for Xbox 360" names the 360 too.
    console = CONSOLE.search(text) or (not readme.strip() and TO_360.search(title))
    # "Game files not included" says nothing about it being a tool.
    tool = None if NATIVE_PORT.search(title) else TOOL.search(NOT_A_TOOL.sub('', NOT_INCLUDED.sub('', title)))

    if xex:
        group = 'ready'
    elif any(CONSOLE_ASSET.search(n) for n in unread) or (unread and console and not away):
        group = 'ready'      # an archive we can't look in, from a console project
    elif (console and not away and not tool and not meta.get('fork') and PORT_WORD.search(title)
          and TO_360.search(title)):
        group = 'nobuild'
    else:
        return None
    if group == 'ready' and tool and not PORT_WORD.search(title):
        group = 'tool'

    pc = pc_step(readme)
    if group in ('ready', 'tool') and pc and group != 'tool':
        group = 'pc'
    elif group == 'nobuild' and latest and (pc or pc_step(latest.get('body') or '')):
        # A release that builds the game on a PC - God of War Collection's
        # installer, whose notes say so rather than its README.
        pc = pc or pc_step(latest.get('body') or '')
        group = 'pc'
    game = GAME_FILES.search(readme)
    return {
        'repo': meta['full_name'],
        'url': meta['html_url'],
        'desc': desc,
        'stars': meta.get('stargazers_count', 0),
        'pushed': (meta.get('pushed_at') or '')[:10],
        'group': group,
        'release': latest and {'tag': latest.get('tag_name'), 'date': (latest.get('published_at') or '')[:10],
                               'url': latest.get('html_url')},
        'xex': xex[:3],
        'unread': unread[:3],
        'pc': pc,
        'game': game and snippet(readme, game),
    }


# ---- What's already known

def known():
    data = store_lists.load()
    ports = data.get('ports', []) + data.get('pc_ports', []) + data.get('listed_ports', [])
    # Listed with no release yet: looked at again every run, and shown
    # only once one has a release to install.
    listed = {p['repo'].lower() for p in data.get('listed_ports', []) if p.get('repo')}
    homebrew = data.get('homebrew', [])
    repos = {p['repo'].lower() for p in ports + homebrew if p.get('repo') and '://' not in p['repo']}
    global MAKERS
    MAKERS = {r.split('/')[0] for r in repos if '/' in r}
    for p in ports + homebrew:
        for url in (p.get('repo', ''), p.get('url', '')):
            m = re.search(r'archive\.org/(?:download|details)/([^/?#]+)', url or '')
            if m:
                repos.add('ia:' + urllib.parse.unquote(m.group(1)).lower())
    names = []
    for p in ports:
        name = p.get('name', '')
        names.append(name.split(':', 1)[-1].strip() if ':' in name else name)
    seen = {}
    if os.path.exists(SEEN):
        with open(SEEN, encoding='utf-8') as f:
            for line in f:
                line = line.split('#', 1)[0].strip()
                if line:
                    parts = line.split(None, 2)
                    seen[parts[0].lower()] = ' '.join(parts[1:])
    return repos - listed, names, seen, listed


def already_named(c, names):
    text = (c['repo'] + ' ' + c['desc']).lower()
    for n in names:
        if len(n) > 5 and n.lower() in text:
            return n
    return None


# ---- Report

GROUPS = [
    ('ready', 'Ready to add', 'A release with a .xex; the README asks for nothing on a PC.'),
    ('pc', 'Needs a PC step', 'A release with a .xex, or one that builds it, but the README or the release notes mention a step on a PC (a guess from their wording: see the quote).'),
    ('nobuild', 'No console build yet', 'A port for the console, but no .xex in a release yet. Worth watching.'),
    ('tokyo', 'On Tokyo Games', 'Posts not looked at yet. Their files are copies: an entry links the maker\'s own page, with the post as its `copy`. Left out? Add the post\'s last part to `tools/data/tokyo-seen.txt`.'),
    ('tool', 'Homebrew, apps and tools', 'Not games, so not for Ports, but maybe for the Homebrew page: only creators who said yes go there.'),
]


def report(cands, reddit, old_repos=frozenset()):
    today = datetime.date.today().isoformat()
    out = ['Leads for the Store\'s **Ports** list from GitHub, Internet Archive and Tokyo Games, found by '
           '`tools/find_ports.py` (updated %s). Nothing is added by itself: tick one and ask for its '
           '`featured.json` entry, or add it to `tools/data/ports-seen.txt` to stop it coming back.' % today, '']
    for key, title, about in GROUPS:
        items = [c for c in cands if c['group'] == key]
        out.append('## %s (%d)' % (title, len(items)))
        out.append('')
        out.append('_%s_' % about)
        out.append('')
        for c in sorted(items, key=lambda c: (c['url'].lower() in old_repos, -c['stars'], c['repo'].lower())):
            new = '' if c['url'].lower() in old_repos else ' 🆕'
            stars = '' if c['url'].startswith(('https://archive.org/', TOKYO)) else ' ★%d' % c['stars']
            line = '- [ ] **[%s](%s)**%s%s - %s' % (c['repo'].replace(']', ')'), c['url'], new, stars,
                                                   c['desc'] or '(no description)')
            out.append(line)
            bits = []
            if c['release'] and c['release']['tag'] == 'Internet Archive':
                bits.append('[Internet Archive](%s), uploaded %s' % (c['release']['url'], c['release']['date']))
            elif c['release']:
                bits.append('release [%s](%s), %s' % (c['release']['tag'], c['release']['url'], c['release']['date']))
            elif c['group'] == 'tokyo':
                bits.append('posted or changed %s' % c['pushed'])
            else:
                bits.append('no release; pushed %s' % c['pushed'])
            if c['xex']:
                bits.append('xex: `%s`' % '`, `'.join(c['xex']))
            elif c['unread']:
                bits.append('archive not looked in: `%s`' % '`, `'.join(c['unread']))
            if c.get('listed'):
                bits.append('**listed with no release, and now has one**: move it to `ports` or `pc_ports`')
            if c.get('maybe'):
                bits.append('**maybe already in Ports** (%s)' % c['maybe'])
            if c.get('reddit'):
                bits.append('[on Reddit](%s)' % c['reddit'])
            out.append('  - ' + '; '.join(bits))
            if c['pc']:
                out.append('  - PC: "%s"' % c['pc'].replace('|', '\\|'))
            if c['game']:
                out.append('  - Game: "%s"' % c['game'].replace('|', '\\|'))
        out.append('')
    body = '\n'.join(out)
    if len(body) > 60000:   # an issue body holds 65,536 characters
        body = body[:60000].rsplit('\n- [ ]', 1)[0] + '\n\n_Cut short: too many to list._'
    return body


# ---- The issue

def gh_cli(*args, input=None):
    return subprocess.run(['gh', *args], input=input, text=True, capture_output=True, check=True).stdout


def update_issue(body, cands):
    found = json.loads(gh_cli('issue', 'list', '--state', 'open', '--search', '"%s" in:title' % ISSUE_TITLE,
                              '--json', 'number,title,body'))
    issue = next((i for i in found if i['title'] == ISSUE_TITLE), None)
    if not issue:
        gh_cli('issue', 'create', '--title', ISSUE_TITLE, '--body-file', '-', input=body)
        log('Opened the issue')
        return
    old = {m.lower() for m in re.findall(r'\*\*\[[^\]]*\]\((https://[^)\s]+)\)', issue['body'] or '')}
    body = report(cands, REDDIT_USED, old)
    gh_cli('issue', 'edit', str(issue['number']), '--body-file', '-', input=body)
    new = [c for c in cands if c['url'].lower() not in old and c['group'] != 'nobuild']
    if new:
        lines = ['%d new:' % len(new)] + ['- %s (%s)' % (c['repo'], dict((g[0], g[1]) for g in GROUPS)[c['group']]) for c in new]
        gh_cli('issue', 'comment', str(issue['number']), '--body-file', '-', input='\n'.join(lines))
    log('Updated issue #%d; %d new' % (issue['number'], len(new)))


REDDIT_USED = False
MAKERS = set()


def main():
    global REDDIT_USED
    ap = argparse.ArgumentParser(description='Find new Xbox 360 ports for the Store.')
    ap.add_argument('--days', type=int, default=120, help='how far back to look (default 120)')
    ap.add_argument('--issue', action='store_true', help='update the "%s" issue' % ISSUE_TITLE)
    ap.add_argument('--repo', action='append', default=[], help='check this owner/repo (can repeat)')
    ap.add_argument('--out', help='write the report here as well')
    ap.add_argument('--only', choices=['github', 'ia', 'tokyo'], help='search only GitHub, Internet Archive or Tokyo Games')
    ap.add_argument('--cache', help='a JSON file of what each repo was found to be, kept between runs')
    args = ap.parse_args()
    if not TOKEN:
        log('No GitHub token: set GITHUB_TOKEN or sign in with gh. Searches will be slow or refused.')

    repos, names, seen, listed = known()
    cands = []
    if args.cache and os.path.exists(args.cache):
        with open(args.cache, encoding='utf-8') as f:
            saved = json.load(f)
        if saved.get('version') == CACHE_VERSION:
            CACHE.update(saved.get('repos', {}))
    if args.repo:
        leads = {r.lower(): None for r in args.repo}
        reddit = {}
    else:
        hub = args.only in (None, 'github')
        leads = search_github(args.days) if hub else {}
        if hub:
            for r, item in makers_repos(MAKERS, args.days).items():
                leads.setdefault(r, item)
        reddit = search_reddit(args.days) if hub else {}
        REDDIT_USED = bool(os.environ.get('REDDIT_CLIENT_ID'))
        for r in reddit:
            leads.setdefault(r, None)
        if args.only in (None, 'ia'):
            leads.update(search_ia(args.days))
        if args.only in (None, 'tokyo'):
            data = store_lists.load()
            cands, credited = search_tokyo({p['repo'].lower(): p['name'] for k in ('ports', 'pc_ports', 'listed_ports')
                                            for p in data.get(k, []) if p.get('repo')})
            for r in credited:
                leads.setdefault(r.lower(), None)
        for r in list(leads):
            if r in repos or r in seen:
                del leads[r]
        for r in listed:
            leads.setdefault(r, None)
    log('Looking at %d leads (%d known from the cache)' % (len(leads), sum(1 for r in leads if r in CACHE)))

    for c in cands:
        c['maybe'] = already_named(c, names) if '**Already in Ports**' not in c['desc'] else None
        log('  %-45s %s' % (c['repo'][:45], c['group']))
    for full, meta in sorted(leads.items()):
        if full.startswith('ia:'):
            c = examine_ia(meta)
        else:
            c = examine(meta['full_name'] if meta else full, meta)
        if not c:
            continue
        c = dict(c)
        if full in listed:
            if c['group'] == 'nobuild':
                continue  # still nothing to install: it's on the Ports page already
            c['listed'] = True
        c['maybe'] = already_named(c, names) if full not in listed else None
        c['reddit'] = reddit.get(full)
        cands.append(c)
        log('  %-45s %s' % (c['repo'], c['group']))
    if args.cache:
        with open(args.cache, 'w', encoding='utf-8') as f:
            json.dump({'version': CACHE_VERSION, 'repos': CACHE}, f)
    body = report(cands, REDDIT_USED)
    if args.out:
        with open(args.out, 'w', encoding='utf-8') as f:
            f.write(body)
    if args.issue:
        update_issue(body, cands)
    else:
        sys.stdout.reconfigure(encoding='utf-8')
        print(body)


if __name__ == '__main__':
    main()

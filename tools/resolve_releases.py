"""Looks up the latest GitHub release of every Store entry in featured.json, so the console needn't.

    python tools/resolve_releases.py --out releases.json [--previous old.json]

The Store's homebrew, ports and PC ports name a GitHub repo and how their
file's name ends ("asset"), not the file itself. Omni360 used to ask GitHub
for each repo's latest release at every start: one request per entry, about
50, when GitHub lets a console that doesn't sign in make 60 an hour. The
Releases workflow runs this every hour instead, signed in, and puts the
answers on the store-data branch as releases.json; the console fetches that
one file (Featured.cpp, LookUpEntry) and asks GitHub itself only about an
entry the file doesn't have.

It picks the file the way the console does (ReadRelease, AssetMatches):
`releases/latest`, else the newest release of any kind when every one is a
pre-release; then the first file whose name ends with "asset", or with one
'*', starts and ends with its two halves; only a file of the repo's own
releases. An entry with no release, or no file that matches, is written with
"none": true. A lookup that fails keeps what --previous said, else is left
out, so the console asks for it itself.

Needs GITHUB_TOKEN (or gh signed in) to stay under GitHub's limits.
"""
import argparse
import datetime
import json
import os
import subprocess
import sys
import urllib.error
import urllib.request
import store_lists  # featured.json and ports.json

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
FEATURED = os.path.join(ROOT, 'featured.json')
API = 'https://api.github.com/repos/%s/releases'
# The console's room for each (FeaturedHomebrew in Featured.h), less the '\0'.
URL_MAX, VERSION_MAX = 255, 47


def token():
    if os.environ.get('GITHUB_TOKEN'):
        return os.environ['GITHUB_TOKEN']
    try:
        return subprocess.run(['gh', 'auth', 'token'], capture_output=True, text=True).stdout.strip()
    except OSError:
        return ''


TOKEN = token()


def get(url):
    """(status, parsed JSON or None)."""
    req = urllib.request.Request(url, headers={'User-Agent': 'omni360-releases/1.0',
                                               'Accept': 'application/vnd.github+json'})
    if TOKEN:
        req.add_header('Authorization', 'Bearer ' + TOKEN)
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            return r.status, json.load(r)
    except urllib.error.HTTPError as e:
        return e.code, None
    except (urllib.error.URLError, OSError, ValueError):
        return 0, None


def matches(name, asset):
    name, asset = name.lower(), asset.lower()
    if '*' not in asset:
        return name.endswith(asset)
    head, tail = asset.split('*', 1)
    return len(name) >= len(head) + len(tail) and name.startswith(head) and name.endswith(tail)


def entries():
    """(repo, asset) for every entry the console asks GitHub about, once each."""
    data = store_lists.load()
    seen = []
    for key in ('homebrew', 'ports', 'pc_ports'):
        for p in data.get(key, []):
            repo = p.get('repo', '')
            # An Internet Archive port has its file in "url"; a listed port has no release.
            if not repo or '://' in repo or '/' not in repo:
                continue
            # A port of several files asks GitHub itself: each file may be
            # in a different release (Featured.cpp's ReadReleaseFiles).
            if p.get('files'):
                continue
            pair = (repo, p.get('asset', ''))
            if pair not in seen:
                seen.append(pair)
    return seen


def resolve(repo, asset):
    """The entry for releases.json, or None when GitHub couldn't be asked."""
    status, rel = get(API % repo + '/latest')
    if status == 404:
        status, rel = get(API % repo + '?per_page=1')
        if status == 200:
            if not rel:
                return {'repo': repo, 'asset': asset, 'none': True}
            rel = rel[0]
    if status == 404:
        return {'repo': repo, 'asset': asset, 'none': True}
    if status != 200 or not isinstance(rel, dict):
        return None
    prefix = ('https://github.com/%s/releases/download/' % repo).lower()
    for a in rel.get('assets', []):
        url = a.get('browser_download_url', '')
        if not matches(a.get('name', ''), asset) or not url.lower().startswith(prefix) or len(url) > URL_MAX:
            continue
        return {'repo': repo, 'asset': asset, 'version': (rel.get('tag_name') or '')[:VERSION_MAX],
                'published': (rel.get('published_at') or '')[:10], 'url': url, 'size': a.get('size') or 0}
    return {'repo': repo, 'asset': asset, 'none': True}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--out', required=True)
    ap.add_argument('--previous', help='the last releases.json, kept for lookups that fail')
    args = ap.parse_args()

    before = {}
    if args.previous and os.path.exists(args.previous):
        try:
            with open(args.previous, encoding='utf-8') as f:
                for r in json.load(f).get('releases', []):
                    before[(r['repo'].lower(), r['asset'].lower())] = r
        except (ValueError, KeyError):
            pass

    out, failed = [], 0
    for repo, asset in entries():
        r = resolve(repo, asset)
        if r is None:
            failed += 1
            r = before.get((repo.lower(), asset.lower()))
            print('  %-45s failed%s' % (repo, ', kept the last answer' if r else ''))
            if r is None:
                continue
        else:
            print('  %-45s %s' % (repo, 'none' if r.get('none') else r['version']))
        out.append(r)

    now = datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')
    text = json.dumps({'updated': now, 'releases': out}, indent=1, ensure_ascii=False) + '\n'
    with open(args.out, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)
    print('%d releases, %d failed, %d bytes' % (len(out), failed, len(text.encode())))
    # Every lookup failing means GitHub wasn't reachable: don't publish that.
    return 1 if out == [] or failed == len(out) + failed else 0


if __name__ == '__main__':
    sys.exit(main())

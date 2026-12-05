"""
Checks every relative link and image in the repository's Markdown: that the
file it points at exists, and that a #section exists in the file it names.
Web links (http, https, mailto) aren't fetched.

    python tools/check_doc_links.py

Prints one line per broken link and exits 1 if there are any, so the "Docs"
workflow fails on a pull request that breaks one - a page renamed or deleted,
or a heading reworded that something links to.

Anchors follow GitHub's rule: the heading in lowercase, punctuation dropped
except hyphens and underscores, spaces as hyphens, and "-1", "-2"... on
repeats. An HTML id="..." or name="..." in a page counts as an anchor too.
Code blocks and `inline code` are skipped, so examples aren't checked.

Vendored folders (their own docs, not ours) are left out: see SKIP_DIRS.
"""

import os
import re
import subprocess
import sys
import urllib.parse

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

SKIP_DIRS = ('SSL/', 'zlib/', 'lzma/', 'dmc_unrar/', 'Common/', 'InputBridgePlugin/xkelib/')

FENCE = re.compile(r'^(```|~~~).*?^\1[^\n]*$', re.M | re.S)
INLINE_CODE = re.compile(r'`[^`\n]*`')
HEADING = re.compile(r'^#{1,6}[ \t]+(.+?)[ \t#]*$', re.M)
HTML_ID = re.compile(r'<[^>]+\s(?:id|name)="([^"]+)"', re.I)
LINK = re.compile(r'!?\[[^\]]*\]\(\s*<?([^)\s>]+)>?(?:\s+"[^"]*")?\s*\)'
                  r'|\b(?:src|href)="([^"]+)"', re.I)


def markdown_files():
    out = subprocess.run(['git', 'ls-files', '*.md'], cwd=ROOT,
                         capture_output=True, text=True, check=True).stdout
    return [f for f in out.splitlines() if not f.startswith(SKIP_DIRS)]


def blank(m):
    # Keeps the newlines, so line numbers still match the file.
    return re.sub(r'[^\n]', ' ', m.group(0))


def strip_code(text):
    return INLINE_CODE.sub(blank, FENCE.sub(blank, text))


def slug(heading):
    heading = re.sub(r'<[^>]+>', '', heading)            # tags in a heading
    heading = re.sub(r'\[([^\]]*)\]\([^)]*\)', r'\1', heading)  # links: their text
    heading = heading.replace('`', '').strip().lower()
    heading = ''.join(c for c in heading if c.isalnum() or c in ' -_')
    return heading.replace(' ', '-')


_anchor_cache = {}


def anchors(path):
    if path not in _anchor_cache:
        with open(path, encoding='utf-8', errors='replace') as f:
            text = FENCE.sub(blank, f.read())
        found, seen = set(), {}
        for h in HEADING.findall(text):
            s = slug(h)
            n = seen.get(s, 0)
            found.add(s if n == 0 else '%s-%d' % (s, n))
            seen[s] = n + 1
        found.update(HTML_ID.findall(text))
        _anchor_cache[path] = found
    return _anchor_cache[path]


def check(md):
    problems = []
    with open(os.path.join(ROOT, md), encoding='utf-8', errors='replace') as f:
        text = strip_code(f.read())
    for m in LINK.finditer(text):
        target = m.group(1) or m.group(2)
        if re.match(r'^[a-z][a-z0-9+.-]*:', target, re.I):  # http:, mailto: ...
            continue
        path, _, fragment = target.partition('#')
        path = urllib.parse.unquote(path)
        here = os.path.dirname(os.path.join(ROOT, md))
        dest = os.path.normpath(os.path.join(here, path)) if path else os.path.join(ROOT, md)
        line = text.count('\n', 0, m.start()) + 1
        if not os.path.exists(dest):
            problems.append('%s:%d: no such file: %s' % (md, line, target))
        elif fragment and dest.endswith('.md') and \
                urllib.parse.unquote(fragment) not in anchors(dest):
            problems.append('%s:%d: no such section: %s' % (md, line, target))
    return problems


def main():
    problems = []
    files = markdown_files()
    for md in files:
        problems += check(md)
    for p in problems:
        print(p)
    if problems:
        print('%d broken link(s) in %d Markdown files.' % (len(problems), len(files)))
        return 1
    print('All links in %d Markdown files resolve.' % len(files))
    return 0


if __name__ == '__main__':
    sys.exit(main())

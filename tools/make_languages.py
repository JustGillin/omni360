"""Builds src/LanguagePacks.h from Languages/*.txt, and the files translators use.

    python tools/make_languages.py             # compile Languages/*.txt into the XEX
    python tools/make_languages.py --template  # rewrite Languages/TEMPLATE.txt from Strings.def
    python tools/make_languages.py --check fr  # what fr.txt is missing, extra or wrong
    python tools/make_languages.py --pseudo    # Languages/pseudo/xx.txt - see below
    python tools/make_languages.py --todo      # Languages/todo/<code>.txt: what each language
                                               # needs, new and changed
    python tools/make_languages.py --merge fr  # put todo/fr.txt's translations into fr.txt

Each language is one UTF-8 file, Languages/<code>.txt, of "KEY = text" lines
with an "@name" line naming it in its own language. Strings.cpp reads the
same format from game:\\Languages\\ beside the XEX, so a file can be tried on
the console before it is compiled in. Languages/README.md says how to write
one.

The pseudo language is English with accents on every letter and a third
again on its length, in [brackets]. It shows, on the console, any text still
hardcoded in English (it has no accents and no brackets) and any label too
narrow for German or Russian (its end is cut off). It goes in a folder of
its own so the normal build never compiles it in; copy it to
game:\\Languages\\ to use it.

Run from the repo root.
"""

import codecs
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEF = os.path.join(ROOT, 'src', 'Strings.def')
LANG_DIR = os.path.join(ROOT, 'Languages')
OUTPUT = os.path.join(ROOT, 'src', 'LanguagePacks.h')
SKIP = {'TEMPLATE.txt', 'README.md'}

STR_LINE = re.compile(r'^STR\((\w+),\s*"((?:[^"\\]|\\.)*)"\)')
PLACEHOLDER = re.compile(r'\{[1-4]\}')


def c_string_to_text(s):
    """A C string literal's body (as written in Strings.def) to real text."""
    raw = codecs.escape_decode(s.encode('latin-1'))[0]
    return raw.decode('utf-8')


def read_def():
    entries = []
    for line in open(DEF, encoding='utf-8'):
        m = STR_LINE.match(line.strip())
        if m:
            entries.append((m.group(1), c_string_to_text(m.group(2))))
    return entries


def escape_value(text):
    return text.replace('\\', '\\\\').replace('\n', '\\n')


def unescape_value(text):
    out, i = [], 0
    while i < len(text):
        if text[i] == '\\' and i + 1 < len(text) and text[i + 1] in 'n\\':
            out.append('\n' if text[i + 1] == 'n' else '\\')
            i += 2
        else:
            out.append(text[i])
            i += 1
    return ''.join(out)


def read_language(path):
    """(name, {key: text}) - the same rules Strings.cpp parses by."""
    name, values = '', {}
    text = open(path, encoding='utf-8-sig').read()
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith('#') or '=' not in line:
            continue
        key, value = line.split('=', 1)
        key, value = key.strip(), value.strip()
        if key == '@name':
            name = value
        elif not key.startswith('@'):
            values[key] = unescape_value(value)
    return name, values


def language_files():
    if not os.path.isdir(LANG_DIR):
        return []
    return sorted(f for f in os.listdir(LANG_DIR)
                  if f.endswith('.txt') and f not in SKIP and os.path.isfile(os.path.join(LANG_DIR, f)))


def check(code, entries, quiet=False):
    """Prints what's wrong with a language; returns how many lines it translates."""
    path = os.path.join(LANG_DIR, code + '.txt')
    name, values = read_language(path)
    english = dict(entries)
    good = 0
    missing = [k for k, _ in entries if k not in values]
    extra = [k for k in values if k not in english]
    bad = [k for k in values if k in english and
           sorted(set(PLACEHOLDER.findall(values[k]))) != sorted(set(PLACEHOLDER.findall(english[k])))]
    good = len([k for k in values if k in english and k not in bad])
    if not quiet:
        print('%s (%s): %d of %d lines translated' % (code, name or 'no @name line', good, len(entries)))
        if not name:
            print('  no "@name = ..." line - the Settings list will show "%s"' % code)
        for k in bad:
            print('  placeholders differ, stays English: %s\n    en: %s\n    %s: %s' % (k, english[k], code, values[k]))
        for k in extra:
            print('  not a string Omni360 has (renamed or removed?): %s' % k)
        if missing:
            print('  %d missing, shown in English:' % len(missing))
            for k in missing:
                print('    %s = %s' % (k, escape_value(english[k])))
    return good


def write_template(entries):
    os.makedirs(LANG_DIR, exist_ok=True)
    path = os.path.join(LANG_DIR, 'TEMPLATE.txt')
    lines = [
        '# Omni360 - every string, in English. Copy this to <code>.txt (fr.txt,',
        '# de.txt, pt-br.txt...) and translate the text after each "=". See',
        '# README.md in this folder. Generated by tools/make_languages.py --template.',
        '',
        '@name = English',
        '',
    ]
    # Strings.def's section comments, carried over so the file reads by screen.
    section_re = re.compile(r'^// ---- (.*?) -*$')
    by_key = dict(entries)
    for line in open(DEF, encoding='utf-8'):
        s = line.strip()
        m = section_re.match(s)
        if m:
            lines += ['', '# ---- ' + m.group(1)]
            continue
        m = STR_LINE.match(s)
        if m:
            lines.append('%s = %s' % (m.group(1), escape_value(by_key[m.group(1)])))
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')
    print('wrote %s (%d strings)' % (os.path.relpath(path, ROOT), len(entries)))


ACCENTS = dict(zip('aceinousyACEINOUSYdDgGlLrRzZ',
                   'àçéîñöüšýÀÇÉÎÑÖÜŠÝđĐğĞłŁřŘžŽ'))


def pseudo(text):
    out, i = [], 0
    while i < len(text):
        m = PLACEHOLDER.match(text, i)
        if m:
            out.append(m.group(0))
            i = m.end()
            continue
        out.append(ACCENTS.get(text[i], text[i]))
        i += 1
    body = ''.join(out)
    pad = '~' * max(1, len(text) // 3)
    return '[' + body + pad + ']'


def write_pseudo(entries):
    folder = os.path.join(LANG_DIR, 'pseudo')
    os.makedirs(folder, exist_ok=True)
    path = os.path.join(folder, 'xx.txt')
    lines = ['# Pseudo language for testing - see tools/make_languages.py', '@name = [Pšéüđö]', '']
    lines += ['%s = %s' % (k, escape_value(pseudo(v))) for k, v in entries]
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')
    print('wrote %s - copy it to game:\\Languages\\xx.txt' % os.path.relpath(path, ROOT))


def c_bytes(text):
    """UTF-8 text, NUL-terminated, as a C array initialiser. A byte array
    rather than a string literal: the compiler caps literals at 64 KB, which
    a long translation in Cyrillic or CJK could pass."""
    data = text.encode('utf-8') + b'\0'
    rows = []
    for i in range(0, len(data), 24):
        rows.append('    ' + ','.join('0x%02X' % b for b in data[i:i + 24]) + ',')
    return '\n'.join(rows)


def write_header(entries):
    files = language_files()
    packs = []
    for f in files:
        code = f[:-4]
        good = check(code, entries, quiet=True)
        text = open(os.path.join(LANG_DIR, f), encoding='utf-8-sig').read()
        packs.append((code, text))
        print('  %s: %d of %d lines' % (code, good, len(entries)))

    out = [
        '// Generated by tools/make_languages.py from Languages/*.txt - do not edit.',
        '// Each is the language file as it is, parsed at run time by Strings.cpp.',
        '#pragma once',
        '',
        'struct LanguagePack',
        '{',
        '    const char *code;',
        '    const char *text;',
        '};',
        '',
        '#define LANGUAGE_PACK_COUNT %d' % len(packs),
        '',
    ]
    if packs:
        for n, (code, text) in enumerate(packs):
            out.append('// Languages/%s.txt' % code)
            out.append('static const char kLanguagePack%d[] =' % n)
            out.append('{')
            out.append(c_bytes(text))
            out.append('};')
            out.append('')
        out.append('static const LanguagePack kLanguagePacks[LANGUAGE_PACK_COUNT] =')
        out.append('{')
        for n, (code, _) in enumerate(packs):
            out.append('    { "%s", kLanguagePack%d },' % (code, n))
        out.append('};')
    else:
        out.append('static const LanguagePack kLanguagePacks[1] = { { "", "" } }; // none yet')
    with open(OUTPUT, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(out) + '\n')
    print('wrote %s (%d language%s)' % (os.path.relpath(OUTPUT, ROOT), len(packs), '' if len(packs) == 1 else 's'))


# --- Keeping the languages up to date ---------------------------------------
#
# A language falls behind two ways: lines Strings.def gained since it was
# translated (missing - shown in English), and lines whose English changed
# after they were translated (stale - still shown, but saying the old thing).
# The second never shows up as missing, so it is found from git: for each
# line, the English as it was when the language's text for it last changed,
# against the English now. The working tree counts as the newest commit, so
# a line fixed but not yet committed isn't stale.

TODO_DIR = os.path.join(LANG_DIR, 'todo')
# Changed lines whose translation was checked and still says the right thing
# - "Add Folder" becoming "Add folder" changes no German - so nothing in the
# language's file changed to show it was looked at. A tab-separated line
# each: code, key, the English it was checked against.
REVIEWED = os.path.join(ROOT, 'tools', 'data', 'translations-reviewed.txt')


def read_reviewed():
    seen = {}
    if os.path.exists(REVIEWED):
        for line in open(REVIEWED, encoding='utf-8'):
            parts = line.rstrip('\n').split('\t')
            if len(parts) == 3:
                seen[(parts[0], parts[1])] = unescape_value(parts[2])
    return seen


def write_reviewed(seen):
    os.makedirs(os.path.dirname(REVIEWED), exist_ok=True)
    rows = ['%s\t%s\t%s' % (c, k, escape_value(e)) for (c, k), e in sorted(seen.items())]
    open(REVIEWED, 'w', encoding='utf-8', newline='\n').write('\n'.join(rows) + '\n')


def kept_languages():
    """The codes of the languages a release brings up to date: all of them,
    a person's translation (Danish) as well as the "@machine = yes" ones, but
    not en-ca, which make_en_ca.py writes."""
    return [f[:-4] for f in language_files() if f != 'en-ca.txt']


def git_show(rev, path):
    import subprocess
    out = subprocess.run(['git', '-C', ROOT, 'show', '%s:%s' % (rev, path)], capture_output=True)
    return out.stdout.decode('utf-8-sig', 'replace') if out.returncode == 0 else None


def def_entries_from(text):
    d = {}
    for line in text.splitlines():
        m = STR_LINE.match(line.strip())
        if m:
            d[m.group(1)] = c_string_to_text(m.group(2))
    return d


def language_values_from(text):
    d = {}
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith('#') or '=' not in line:
            continue
        key, value = line.split('=', 1)
        key = key.strip()
        if not key.startswith('@'):
            d[key] = unescape_value(value.strip())
    return d


def stale_lines(code, entries):
    """{key: English it was translated from} for lines whose English changed since."""
    import subprocess
    path = 'Languages/%s.txt' % code
    log = subprocess.run(['git', '-C', ROOT, 'log', '--format=%H', '--reverse', 'HEAD', '--', path],
                         capture_output=True).stdout.decode().split()
    states = []
    for rev in log:
        lang, eng = git_show(rev, path), git_show(rev, 'src/Strings.def')
        if lang is not None and eng is not None:
            states.append((language_values_from(lang), def_entries_from(eng)))
    states.append((read_language(os.path.join(LANG_DIR, code + '.txt'))[1], dict(entries)))

    translated_from = {}
    previous = {}
    for values, english in states:
        for k, v in values.items():
            if previous.get(k) != v:
                translated_from[k] = english.get(k)
        previous = values
    now = dict(entries)
    reviewed = read_reviewed()
    return {k: e for k, e in translated_from.items()
            if k in now and k in previous and e is not None and e != now[k] and reviewed.get((code, k)) != now[k]}


def write_todo(codes, entries):
    """Languages/todo/<code>.txt: every line to translate, as English."""
    os.makedirs(TODO_DIR, exist_ok=True)
    english = dict(entries)
    for code in codes:
        _, values = read_language(os.path.join(LANG_DIR, code + '.txt'))
        missing = [k for k, _ in entries if k not in values]
        stale = stale_lines(code, entries)
        path = os.path.join(TODO_DIR, code + '.txt')
        if not missing and not stale:
            if os.path.exists(path):
                os.remove(path)
            print('%s: up to date' % code)
            continue
        lines = ['# %s: translate the text after each "=", then run' % code,
                 '#   python tools/make_languages.py --merge %s' % code,
                 '# Keep every {1}-style placeholder. Lines left as the English are not merged.', '']
        if missing:
            lines.append('# ---- New')
            lines += ['%s = %s' % (k, escape_value(english[k])) for k in missing]
            lines.append('')
        if stale:
            lines.append('# ---- English changed since these were translated')
            for k, _ in entries:
                if k in stale:
                    lines.append('# was: %s' % escape_value(stale[k]))
                    lines.append('%s = %s' % (k, escape_value(english[k])))
        open(path, 'w', encoding='utf-8', newline='\n').write('\n'.join(lines) + '\n')
        print('%s: %d new, %d changed - %s' % (code, len(missing), len(stale), os.path.relpath(path, ROOT)))


def merge(code, source, entries):
    """Puts source's lines into Languages/<code>.txt, rewritten in the template's order."""
    english = dict(entries)
    path = os.path.join(LANG_DIR, code + '.txt')
    _, values = read_language(path)
    _, new = read_language(source)
    stale = stale_lines(code, entries)
    reviewed = read_reviewed()
    took, kept, same, bad = 0, 0, [], []
    for k, v in new.items():
        if k not in english:
            bad.append('not a string Omni360 has: ' + k)
        elif k in stale and values.get(k) == v:
            # Checked, and the translation already said it.
            reviewed[(code, k)] = english[k]
            kept += 1
        elif v == english[k]:
            same.append(k)
        elif sorted(set(PLACEHOLDER.findall(v))) != sorted(set(PLACEHOLDER.findall(english[k]))):
            bad.append('placeholders differ, left out: %s' % k)
        else:
            values[k] = v
            took += 1

    # The file's own header (everything before the first section), then the
    # template's sections with this language's text.
    header = []
    for line in open(path, encoding='utf-8-sig').read().splitlines():
        if line.strip().startswith('# ----'):
            break
        header.append(line)
    while header and not header[-1].strip():
        header.pop()
    out = header + ['', '']
    started = False
    for line in template_lines(entries):
        s = line.strip()
        if s.startswith('# ----'):
            started = True
        if not started:
            continue
        if not s or s.startswith('#'):
            out.append(line)
            continue
        k = s.split('=', 1)[0].strip()
        if k in values:
            out.append('%s = %s' % (k, escape_value(values[k])))
    while out and not out[-1].strip():
        out.pop()
    open(path, 'w', encoding='utf-8', newline='\n').write('\n'.join(out) + '\n')
    if kept:
        write_reviewed(reviewed)
    print('%s: merged %d lines%s' % (code, took, ', %d checked and unchanged' % kept if kept else ''))
    if same:
        print('  %d still the English, left out (add any that really are the same by hand): %s' %
              (len(same), ', '.join(same)))
    for b in bad:
        print('  ' + b)


def template_lines(entries):
    path = os.path.join(LANG_DIR, 'TEMPLATE.txt')
    if not os.path.exists(path):
        write_template(entries)
    return open(path, encoding='utf-8').read().splitlines()


def warn_behind(entries):
    """After compiling: a line for each language that's behind."""
    for code in kept_languages():
        _, values = read_language(os.path.join(LANG_DIR, code + '.txt'))
        missing = len([k for k, _ in entries if k not in values])
        stale = len(stale_lines(code, entries))
        if missing or stale:
            print('  WARNING %s: %d new and %d changed lines to translate - run with --todo' % (code, missing, stale))
        # Sentences that are only a copy of the English count as translated above.
        # French had 319 of Edit Home's for three weeks (2026-12-09 to 12-30).
        copies = [k for k, text in entries if values.get(k) == text and len(re.findall(r'[A-Za-z]{2,}', text)) >= 4]
        if len(copies) > 20: # a few are names, or the same in both
            print('  WARNING %s: %d lines are still the English, %s first' % (code, len(copies), copies[0]))


def main():
    # A Windows console's code page can't print most languages' text.
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    entries = read_def()
    args = sys.argv[1:]
    if '--template' in args:
        write_template(entries)
    elif '--pseudo' in args:
        write_pseudo(entries)
    elif '--check' in args:
        codes = args[args.index('--check') + 1:] or [f[:-4] for f in language_files()]
        for c in codes:
            check(c, entries)
    elif '--todo' in args:
        write_todo(args[args.index('--todo') + 1:] or kept_languages(), entries)
    elif '--merge' in args:
        rest = args[args.index('--merge') + 1:]
        codes = rest[:1] or [f[:-4] for f in os.listdir(TODO_DIR) if f.endswith('.txt')]
        for c in codes:
            source = rest[1] if len(rest) > 1 else os.path.join(TODO_DIR, c + '.txt')
            merge(c, source, entries)
    else:
        write_header(entries)
        warn_behind(entries)


if __name__ == '__main__':
    main()

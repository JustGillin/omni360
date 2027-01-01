"""PC test for src/SharedTitle.cpp: which game a name is, of those that share
a title ID. Every such title ID in src/StoreTitles.h and src/XboxTitles.h, each
by its own names, then names people really use.

    python tools/test_shared_title/run_test.py

Needs Visual Studio 2010, as the app does.
"""
import collections
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))


def shared(path, table):
    """{title ID: the names of the Store games with it}, where that's several."""
    text = open(os.path.join(ROOT, "src", path), encoding="utf-8").read()

    def rows(name):
        at = text.index("k%s%s[" % (table, name))
        return [l for l in text[at:text.index("\n};", at)].split("\n")[1:] if l.strip() not in ("", "{")]
    discs = [int(re.search(r"0x([0-9A-F]{8})", l).group(1), 16) for l in rows("Discs")]
    places = [int(x) for l in rows("ReleaseDiscs") for x in re.findall(r"\b\d+\b", l.split("//")[0])]
    releases = [tuple(map(int, re.search(r"ULL, (\d+), (\d+)", l).groups())) for l in rows("Releases")]
    games = collections.defaultdict(list)
    for l in rows("Games"):
        name, title, first, count = re.match(r'\s*\{ "(.*)", 0x([0-9A-F]{8}), 0x\w+, (\d+), (\d+),', l).groups()
        ids = {int(title, 16)}
        for at, n in releases[int(first):int(first) + int(count)]:
            ids.update(discs[p] for p in places[at:at + n])
        for i in ids - {0}:
            games[i].append(name)
    return {i: n for i, n in games.items() if len(n) > 1}


# A name, and which game or edition it is; None: it doesn't say.
GTA = ["Grand Theft Auto: Episodes from Liberty City", "Grand Theft Auto IV"]
HALO = ["Halo 3", "Halo 3: ODST"]
BY_HAND = [
    (GTA, "GTA IV", 1), (GTA, "GTA 4", 1), (GTA, "GTA4", 1), (GTA, "gta_iv", 1), (GTA, "GRAND THEFT AUTO IV", 1),
    (GTA, "Grand.Theft.Auto.4.EUR.X360-ZTM", 1), (GTA, "Grand Theft Auto", None), (GTA, "Title 545407F2", None),
    (GTA, "GTA EFLC", 0), (GTA, "EFLC", 0), (GTA, "GTA: Episodes From Liberty City", 0),
    (GTA, "GTA IV - Episodes from Liberty City", 0), (GTA, "Grand Theft Auto - Episodes", 0), (GTA, "", None),
    (HALO, "Halo 3", 0), (HALO, "HALO3", 0), (HALO, "Halo 3 ODST", 1), (HALO, "Halo Reach", None),
    (["ABC Wipeout 2", "Wipeout 2"], "Wipeout 2", 1), (["ABC Wipeout 2", "Wipeout 2"], "abc wipeout ii", 0),
    (["Super Street Fighter IV", "Ultra Street Fighter IV"], "Street Fighter IV", None),
    (["Dragon's Dogma", "Dragon's Dogma: Dark Arisen"], "Dragons Dogma Dark Arisen", 1),
    (["Dragon's Dogma", "Dragon's Dogma: Dark Arisen"], "DRAGON'S DOGMA", 0),
    (["Borderlands", "Borderlands Game of the Year Edition"], "Borderlands GOTY", 1),
    (["Borderlands", "Borderlands Game of the Year Edition"], "Borderlands GOTY Edition", 1),
    (["Borderlands", "Borderlands Game of the Year Edition"], "Borderlands", 0),
]

cases = list(BY_HAND)
for path, table in (("StoreTitles.h", "Store"), ("XboxTitles.h", "Xbox")):
    found = shared(path, table)
    print("%s: %d title IDs are more than one game's" % (path, len(found)))
    for title, names in found.items():
        for i, name in enumerate(names):
            for way in (name, name.upper(), name.replace(":", " -"), re.sub(r"[^\w]+", ".", name)):
                cases.append((names, way, i))

with tempfile.TemporaryDirectory() as work:
    with open(os.path.join(work, "test.cpp"), "w", encoding="utf-8") as f:
        def text(s):
            return '"%s"' % "".join(c if 32 <= ord(c) < 127 and c not in '"\\?' else
                                    "".join("\\%03o" % b for b in c.encode("utf-8")) for c in s)
        f.write('#include "SharedTitle.h"\n#include <stdio.h>\nint main() {\n')
        for names, name, _ in cases:
            f.write("    { const char *n[] = { %s }; printf(\"%%d\\n\", ClosestName(%s, n, %d)); }\n" % (
                ", ".join(map(text, names)), text(name), len(names)))
        f.write("    return 0;\n}\n")
    with open(os.path.join(work, "build.bat"), "w") as f:
        f.write('@call "%ProgramFiles(x86)%\\Microsoft Visual Studio 10.0\\VC\\vcvarsall.bat" x86 >nul\n@cl /nologo /EHsc /W3 /D_CRT_SECURE_NO_WARNINGS /I "{0}" '
                '/Fetest.exe test.cpp "{0}\\SharedTitle.cpp"\n'.format(os.path.join(ROOT, "src")))
    built = subprocess.run(["cmd", "/c", os.path.join(work, "build.bat")], cwd=work, capture_output=True, text=True)
    if built.returncode != 0:
        sys.exit(built.stdout + built.stderr)
    exe = os.path.join(work, "test.exe")
    got = [int(x) for x in subprocess.run([exe], capture_output=True, text=True, check=True).stdout.split()]

wrong = [(names, name, want, g) for (names, name, want), g in zip(cases, got) if g != (-1 if want is None else want)]
for names, name, want, g in wrong:
    print("FAILED: %r of %r: got %s, not %s" % (name, names, names[g] if g >= 0 else None, names[want] if want is not None else None))
print("%d names, %d wrong" % (len(cases), len(wrong)))
sys.exit(1 if wrong else 0)

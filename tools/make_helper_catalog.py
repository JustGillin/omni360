"""
Builds helper/catalog.json: the games the Store lists (Xbox 360 and Original
Xbox discs, Xbox Live Arcade and Indie Games), packed small enough to embed in
the PC helper. The helper's local page searches it so games can be queued
with the console off (issue #157).

It reads the generated headers the console already uses, so the helper offers
the same names and the same files as the Store - no second catalog to keep.

    python tools/make_helper_catalog.py
"""
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "helper", "catalog.json")
STRING = re.compile(r'"(?:\\.|[^"\\])*"')
ENTRY = re.compile(r"\{([^{}]*)\}")


def header(name):
    with open(os.path.join(ROOT, "src", name), encoding="utf-8") as f:
        return f.read()


def block(text, array):
    m = re.search(r"static const [^;=]*?\b" + re.escape(array) + r"\[\]\s*=\s*\{(.*?)\};", text, re.S)
    if not m:
        raise SystemExit("could not find %s" % array)
    return re.sub(r"//[^\n]*", "", m.group(1))


def decode_c(literal):
    """A C string literal's bytes, UTF-8 decoded (octal escapes and all)."""
    raw = literal[1:-1]
    out = bytearray()
    i = 0
    while i < len(raw):
        c = raw[i]
        if c != "\\":
            out.extend(c.encode("utf-8"))
            i += 1
            continue
        i += 1
        e = raw[i]
        if e in "01234567":
            j = i
            while j < len(raw) and j < i + 3 and raw[j] in "01234567":
                j += 1
            out.append(int(raw[i:j], 8))
            i = j
        elif e == "x":
            out.append(int(raw[i + 1:i + 3], 16))
            i += 3
        else:
            out.extend({"n": b"\n", "r": b"\r", "t": b"\t"}.get(e, e.encode("latin-1")))
            i += 1
    return out.decode("utf-8")


def strings(text):
    return [decode_c(s) for s in STRING.findall(text)]


def entries(text, array):
    return ENTRY.findall(block(text, array))


def nums(text):
    text = STRING.sub("", text)
    text = re.sub(r"'(?:\\.|[^'\\])'", "", text)
    return [int(x, 0) for x in re.findall(r"0[xX][0-9A-Fa-f]+|\d+", text)]


def count(text, define):
    m = re.search(r"#define\s+%s\s+(\d+)" % re.escape(define), text)
    return int(m.group(1)) if m else None


def disc_games(name, platform, items_array, discs_array, release_discs_array, releases_array, games_array,
               game_count_define, text=None):
    text = text if text is not None else header(name)
    items = strings(block(text, items_array))
    discs = []
    for body in entries(text, discs_array):
        s = strings(body)
        n = nums(body)
        discs.append((n[0], s[0]))
    release_discs = nums(block(text, release_discs_array))
    releases = []
    for body in entries(text, releases_array):
        s = strings(body)
        n = nums(body)
        releases.append((n[0], n[1], n[2]))  # size, first disc index, disc count
    games = []
    for body in entries(text, games_array):
        s = strings(body)
        n = nums(body)
        games.append((s[0], n[2], n[3]))  # name, first release, release count
    want = count(text, game_count_define)
    if want is not None and len(games) != want:
        raise SystemExit("%s: read %d games, header says %d" % (name, len(games), want))
    out = []
    for game_name, first_release, release_count in games:
        if release_count == 0:
            continue
        size, first_disc, disc_count = releases[first_release]
        files = []
        for d in range(disc_count):
            item_i, file_name = discs[release_discs[first_disc + d]]
            files.append([items[item_i], file_name, "" if disc_count == 1 else "Disc %d" % (d + 1)])
        out.append({"n": game_name, "p": platform, "f": files, "s": size})
    return out


def arcade_games(name, platform, items_array, games_array, count_define):
    text = header(name)
    items = strings(block(text, items_array))
    games = []
    for body in entries(text, games_array):
        s = strings(body)
        n = nums(body)
        games.append({"n": s[0], "p": platform, "f": [[items[n[4]], s[1], ""]], "s": n[0]})
    want = count(text, count_define)
    if want is not None and len(games) != want:
        raise SystemExit("%s: read %d games, header says %d" % (name, len(games), want))
    return games


def main():
    games = disc_games("StoreTitles.h", "x360", "kStoreItems", "kStoreDiscs", "kStoreReleaseDiscs",
                       "kStoreReleases", "kStoreGames", "STORE_GAME_COUNT")
    games += disc_games("XboxTitles.h", "xbox", "kXboxItems", "kXboxDiscs", "kXboxReleaseDiscs",
                        "kXboxReleases", "kXboxGames", "XBOX_GAME_COUNT")
    games += arcade_games("XblaTitles.h", "xbla", "kXblaItems", "kXblaGames", "XBLA_GAME_COUNT")
    games += arcade_games("XbligTitles.h", "xblig", "kXbligItems", "kXbligGames", "XBLIG_GAME_COUNT")
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        json.dump({"games": games}, f, ensure_ascii=False, separators=(",", ":"))
        f.write("\n")
    print("%s: %d games, %d bytes" % (os.path.relpath(OUT, ROOT), len(games), os.path.getsize(OUT)))


if __name__ == "__main__":
    sys.exit(main())

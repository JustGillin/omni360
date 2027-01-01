"""
Builds helper/catalog.json and helper/dash_meta.go: the games the Store lists
(Xbox 360 and Original Xbox discs, Xbox Live Arcade and Indie Games), packed
small enough to embed in the PC helper. The helper's local page searches the
catalog so games can be queued with the console off (issue #157).

The same pass writes dash_meta.go's Title IDs and regions in the exact order of
catalog.json, plus the LaunchBox art maps. It reads the generated headers the
console already uses, so the helper offers the same names and the same files as
the Store - no second catalog to keep.

    python tools/make_helper_catalog.py
"""
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "helper", "catalog.json")
META_OUT = os.path.join(ROOT, "helper", "dash_meta.go")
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
        # title ID, regions, first release, release count
        games.append((s[0], n[0], n[1], n[2], n[3]))
    want = count(text, game_count_define)
    if want is not None and len(games) != want:
        raise SystemExit("%s: read %d games, header says %d" % (name, len(games), want))
    out = []
    metas = []
    for game_name, title_id, regions, first_release, release_count in games:
        if release_count == 0:
            continue
        size, first_disc, disc_count = releases[first_release]
        files = []
        for d in range(disc_count):
            item_i, file_name = discs[release_discs[first_disc + d]]
            files.append([items[item_i], file_name, "" if disc_count == 1 else "Disc %d" % (d + 1)])
        out.append({"n": game_name, "p": platform, "f": files, "s": size})
        metas.append((title_id, regions))
    return out, metas


def arcade_games(name, platform, items_array, games_array, count_define):
    text = header(name)
    items = strings(block(text, items_array))
    games = []
    metas = []
    for body in entries(text, games_array):
        s = strings(body)
        n = nums(body)
        games.append({"n": s[0], "p": platform, "f": [[items[n[4]], s[1], ""]], "s": n[0]})
        metas.append((n[1], 0))
    want = count(text, count_define)
    if want is not None and len(games) != want:
        raise SystemExit("%s: read %d games, header says %d" % (name, len(games), want))
    return games, metas


def launchbox_art(name):
    """Title ID -> LaunchBox image file from a generated header."""
    out = []
    for title_id, file_name in re.findall(r'\{\s*(0x[0-9A-Fa-f]+)\s*,\s*"([^"]+)"\s*\}', header(name)):
        out.append((int(title_id, 0), file_name))
    return out


def write_meta(metas):
    catalog_tids = {title_id for title_id, _ in metas}
    backgrounds = [(t, f) for t, f in launchbox_art("LaunchBoxBackgrounds.h") if t in catalog_tids]
    fronts = [(t, f) for t, f in launchbox_art("LaunchBoxFronts.h") if t in catalog_tids]
    lines = [
        "// Code generated by tools/make_helper_catalog.py from Omni360 store tables. DO NOT EDIT.",
        "package main",
        "",
        "// dashCatalogMeta is parallel to embeddedCatalog.Games (same index as enqueueGame).",
        "type dashCatalogMeta struct {",
        "\tTitleID uint32",
        "\tRegions uint32",
        "}",
        "",
        "var dashCatalogMetas = []dashCatalogMeta{",
    ]
    for title_id, regions in metas:
        lines.append("\t{0x%08X, 0x%X}," % (title_id, regions))
    lines += ["}", "", "var dashLBBackgrounds = map[uint32]string{"]
    for title_id, file_name in backgrounds:
        lines.append('\t0x%08X: "%s",' % (title_id, file_name))
    lines += ["}", "", "var dashLBFronts = map[uint32]string{"]
    for title_id, file_name in fronts:
        lines.append('\t0x%08X: "%s",' % (title_id, file_name))
    lines += ["}", ""]
    with open(META_OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))
    print("%s: %d games, %d backgrounds, %d fronts, %d bytes" %
          (os.path.relpath(META_OUT, ROOT), len(metas), len(backgrounds), len(fronts),
           os.path.getsize(META_OUT)))


def main():
    games = []
    metas = []
    for name, platform, items, discs, release_discs, releases, games_array, count_define in [
        ("StoreTitles.h", "x360", "kStoreItems", "kStoreDiscs", "kStoreReleaseDiscs",
         "kStoreReleases", "kStoreGames", "STORE_GAME_COUNT"),
        ("XboxTitles.h", "xbox", "kXboxItems", "kXboxDiscs", "kXboxReleaseDiscs",
         "kXboxReleases", "kXboxGames", "XBOX_GAME_COUNT"),
    ]:
        g, m = disc_games(name, platform, items, discs, release_discs, releases, games_array, count_define)
        games += g
        metas += m
    for name, platform, items, games_array, count_define in [
        ("XblaTitles.h", "xbla", "kXblaItems", "kXblaGames", "XBLA_GAME_COUNT"),
        ("XbligTitles.h", "xblig", "kXbligItems", "kXbligGames", "XBLIG_GAME_COUNT"),
    ]:
        g, m = arcade_games(name, platform, items, games_array, count_define)
        games += g
        metas += m
    if len(games) != len(metas):
        raise SystemExit("catalog has %d games but %d metadata rows" % (len(games), len(metas)))
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        json.dump({"games": games}, f, ensure_ascii=False, separators=(",", ":"))
        f.write("\n")
    print("%s: %d games, %d bytes" % (os.path.relpath(OUT, ROOT), len(games), os.path.getsize(OUT)))
    write_meta(metas)


if __name__ == "__main__":
    sys.exit(main())

"""
Builds src/LaunchBoxSpines.h: each game's "Box - Spine" from the LaunchBox
Games Database, by title ID, for the spine down a 3D case's side.

    python tools/make_launchbox_spines.py [--refresh]

Reads tools/cache/launchbox-metadata.zip (make_xbox_info.py fetches it) and
matches games by name to the title IDs the app knows, as
make_launchbox_fronts.py does. North America's or the world's spine first.

Each spine's size is asked of images.launchbox-app.com once - the first 64 KB
of it, which is where its dimensions are - and kept in
tools/cache/launchbox_spines.json (--refresh asks again). A spine the console
couldn't decode (over 2560 pixels a side), one too big to be worth the
download, or one that isn't spine-shaped is left out, so the console goes
straight to xboxunity's insert for that game instead.
"""
import concurrent.futures
import io
import json
import os
import sys
import urllib.request
import xml.etree.ElementTree as ET
import zipfile

from PIL import Image

from make_xbox_info import METADATA_ZIP, norm
from make_launchbox_logos import titles, X360, XBOX, REGION_RANK

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "src", "LaunchBoxSpines.h")
SIZES = os.path.join(ROOT, "tools", "cache", "launchbox_spines.json")
URL = "https://images.launchbox-app.com/%s"

MAX_SIDE = 2560          # DecodeImageToArgb's limit
MAX_BYTES = 768 * 1024   # SPINE_BUFFER_BYTES in CoverArt.cpp
MAX_ASPECT = 0.2         # short side over long side: a spine is ~0.08


def launchbox():
    """{platform: {normalised name: spine file}}, names seen twice left out."""
    games, spines = {}, {}
    with zipfile.ZipFile(METADATA_ZIP) as z, z.open("Metadata.xml") as f:
        depth = 0
        for ev, el in ET.iterparse(f, events=("start", "end")):
            if ev == "start":
                depth += 1
                continue
            depth -= 1
            if depth != 1:
                continue
            if el.tag == "Game" and el.findtext("Platform") in (X360, XBOX):
                games[el.findtext("DatabaseID")] = (el.findtext("Platform"), el.findtext("Name") or "")
            elif el.tag == "GameImage" and el.findtext("Type") == "Box - Spine":
                gid = el.findtext("DatabaseID")
                rank = REGION_RANK.get(el.findtext("Region") or "", 3)
                file = el.findtext("FileName") or ""
                if file.lower().endswith((".jpg", ".png")) and (gid not in spines or rank < spines[gid][0]):
                    spines[gid] = (rank, file)
            el.clear()
    byName, twice = {X360: {}, XBOX: {}}, set()
    for gid, (platform, name) in games.items():
        if gid not in spines:
            continue
        key = norm(name)
        if key in byName[platform] and byName[platform][key] != spines[gid][1]:
            twice.add((platform, key))
        byName[platform][key] = spines[gid][1]
    for platform, key in twice:
        del byName[platform][key]
    return byName


def probe(file):
    """[width, height, bytes] of a spine, or None if it couldn't be read."""
    req = urllib.request.Request(URL % file, headers={"Range": "bytes=0-65535", "User-Agent": "Omni360-tools"})
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            head = r.read()
            total = r.headers.get("Content-Range", "").rpartition("/")[2]
            size = int(total) if total.isdigit() else int(r.headers.get("Content-Length") or len(head))
        w, h = Image.open(io.BytesIO(head)).size
        return [w, h, size]
    except Exception as e:
        print("  %s: %s" % (file, e), file=sys.stderr)
        return None


def main():
    byName = launchbox()
    found, seen = {}, set()
    for tid, name, platform in titles():
        seen.add(tid)
        if tid in found:
            continue
        file = byName[platform].get(norm(name))
        if file is not None:
            found[tid] = file

    sizes = {}
    if os.path.exists(SIZES) and "--refresh" not in sys.argv:
        with open(SIZES, encoding="utf-8") as f:
            sizes = json.load(f)
    todo = sorted(set(found.values()) - set(sizes))
    if todo:
        print("asking LaunchBox the size of %d spines..." % len(todo))
        with concurrent.futures.ThreadPoolExecutor(8) as pool:
            for file, size in zip(todo, pool.map(probe, todo)):
                if size is not None:
                    sizes[file] = size
        with open(SIZES, "w", encoding="utf-8") as f:
            json.dump(sizes, f, indent=0, sort_keys=True)

    kept, left = {}, {"unread": 0, "too big": 0, "not a spine": 0}
    for tid, file in found.items():
        size = sizes.get(file)
        if size is None:
            left["unread"] += 1
            continue
        w, h, n = size
        if max(w, h) > MAX_SIDE or n > MAX_BYTES:
            left["too big"] += 1
        elif min(w, h) > max(w, h) * MAX_ASPECT:
            left["not a spine"] += 1
        else:
            kept[tid] = file

    L = ["// GENERATED by tools/make_launchbox_spines.py - do not edit by hand.",
         "//",
         "// Each game's Box - Spine from the LaunchBox Games Database, by title ID,",
         "// for a 3D case's spine. %d of the %d title IDs the app knows a name for;" % (len(kept), len(seen)),
         "// left out: %s." % ", ".join("%d %s" % (v, k) for k, v in left.items()),
         "",
         "#ifndef LAUNCHBOX_SPINES_H",
         "#define LAUNCHBOX_SPINES_H",
         "",
         "struct LaunchBoxSpine",
         "{",
         "    unsigned long titleId;",
         "    const char *file; // under https://images.launchbox-app.com/",
         "};",
         "",
         "// Sorted by title ID.",
         "static const LaunchBoxSpine kLaunchBoxSpines[] =",
         "{"]
    for tid in sorted(kept):
        L.append('    { 0x%08X, "%s" },' % (tid, kept[tid]))
    L += ["};", "", "#endif", ""]
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(L))
    print("%d spines for %d title IDs -> %s (left out: %s)" % (len(kept), len(seen), OUT, left))


if __name__ == "__main__":
    main()

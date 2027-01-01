"""
PC test for the RAR unpacker: dmc_unrar with Omni360's faster decoders
(dmc_unrar/rar30_fast.h and rar50_fast.h), and RarUnpackAll and RarUnpackMember, which unpack a
folder game and a DLC package as they download (src/RarUnpack.cpp).

    python tools/test_rar/run_test.py folder-of-rars

There are no RARs here: nothing free makes them in the RAR 4 format the
Store's games come in. Give it a folder of real ones, each up to a few tens of
megabytes - WinRAR's "rar a -ma4", or single files cut out of bigger archives.

  1. Each is unpacked by dmc_unrar as it is and as it was, whole and through
     small buffers, and damaged in places: the same bytes, and the same end.
     RAR 5 ones are made here for it with WinRAR, if it's installed.
  2. Their files, put together into folder games' RARs - one top folder, two,
     none - are unpacked as an install does, and compared with what Windows' own
     tar.exe makes of them. Cut short, damaged and solid ones have to fail, or
     be read twice, rather than come out wrong.
  3. Each is unpacked as a DLC package is, and compared with tar.exe's again.
  4. Solid RARs, made here with WinRAR if it's installed, are unpacked as a
     solid pack's DLC is: all of their files or some, in pieces, picked up
     where a download stopped, cut short and damaged.

A few of over 4 MB should be among them, unpacked, for the writing of those.

Needs Visual Studio 2010. A PC runs the decoder little-endian; the console's
big-endian build is only checked on the console.
"""
import binascii, filecmp, glob, os, random, shutil, struct, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
BUILD = os.path.join(HERE, "build")
WORK = os.path.join(BUILD, "work")
BEFORE = "c79406e"  # the last commit with dmc_unrar as it was
END = bytes.fromhex("c43d7b00400700")
WINRAR = r"C:\Program Files\WinRAR\Rar.exe"
failures = []


def run(*args):
    return subprocess.run(list(args), capture_output=True, text=True, errors="replace").stdout.strip()


def check(ok, what):
    if not ok:
        failures.append(what)
        print("FAILED:", what)


def compare(rar):
    """dmc_unrar as it is against as it was."""
    new, old = (os.path.join(BUILD, "unpack_%s.exe" % w) for w in ("new", "old"))
    damaged = 0
    for chunk in ("4194304", "777"):
        a, b = run(new, rar, chunk), run(old, rar, chunk)
        check(a == b and a.startswith("OK"), "%s through %s: %s, was %s" % (os.path.basename(rar), chunk, a, b))
    for seed in range(1, 4 if os.path.getsize(rar) > 1 << 20 else 13):
        a, b = run(new, rar, "100000", str(seed)), run(old, rar, "100000", str(seed))
        check(a == b and a != "", "%s damaged %d: %s, was %s" % (os.path.basename(rar), seed, a, b))
        damaged += 1
    return damaged


def block(rar, name):
    """A one-file RAR 4's file, header and data, under another name."""
    d = open(rar, "rb").read()
    at = 7 + struct.unpack("<H", d[12:14])[0]
    flags, size = struct.unpack("<HH", d[at + 3:at + 7])
    fixed = 32 + (8 if flags & 0x100 else 0)
    packed = struct.unpack("<I", d[at + 7:at + 11])[0]
    head = bytearray(d[at + 2:at + fixed]) + name.encode("ascii")
    flags &= ~(0x200 | 0x400 | 0x1000)  # no Unicode name, salt or extra times
    struct.pack_into("<HH", head, 1, flags, len(head) + 2)
    struct.pack_into("<H", head, 24, len(name))
    data = d[at + size:at + size + packed]
    return struct.pack("<H", binascii.crc32(bytes(head)) & 0xFFFF) + bytes(head) + data


def folder_entry(name):
    head = struct.pack("<BHHIIBIIBBHI", 0x74, 0x80E0, 32 + len(name), 0, 0, 2, 0, 0, 20, 0x30, len(name), 0x10) + name.encode("ascii")
    return struct.pack("<H", binascii.crc32(head) & 0xFFFF) + head


def main_header(solid=False):
    head = struct.pack("<BHHHI", 0x73, 8 if solid else 0, 13, 0, 0)
    return b"Rar!\x1a\x07\x00" + struct.pack("<H", binascii.crc32(head) & 0xFFFF) + head


def tree(root):
    return sorted(os.path.relpath(os.path.join(d, n), root) for d, ds, fs in os.walk(root) for n in ds + fs)


def install(name, data, expect, here=None, reads=1):
    rar, out, want = (os.path.join(WORK, name + s) for s in (".rar", "", ".tar"))
    open(rar, "wb").write(data)
    os.makedirs(out)
    said = run(os.path.join(BUILD, "all.exe"), rar, out, *([str(here)] if here is not None else []))
    result = said.splitlines()[-1].split() if said else ["", "nothing"]
    check(result[1] == expect and ("twice" in result) == (reads == 2) and "BEHIND" not in said, "%s: %s" % (name, said))
    if expect == "OK":
        # Never back past a header, but for a solid one.
        check(reads == 2 or int(result[-1]) <= 64 * 1024, "%s went back %s bytes" % (name, result[-1]))
        os.makedirs(want)
        subprocess.run([r"C:\Windows\System32\tar.exe", "-xf", rar, "-C", want], check=True)
        tops = os.listdir(want)
        root = os.path.join(want, tops[0]) if len(tops) == 1 and os.path.isdir(os.path.join(want, tops[0])) else want
        a, b = tree(out), tree(root)
        check(a == b, "%s: %s, not %s" % (name, a[:6], b[:6]))
        check(all(filecmp.cmp(os.path.join(out, n), os.path.join(root, n), False) for n in a if n in b
                  and os.path.isfile(os.path.join(out, n))), name + ": a file differs")
    return "%-22s %s" % (name, " ".join(result[1:]))


def dlc(rar):
    name = os.path.basename(rar)[:-4]
    data = open(rar, "rb").read()
    head = 7 + struct.unpack("<H", data[12:14])[0]
    one, rest, out, want = (os.path.join(WORK, "dlc_" + name + s) for s in (".rar", ".rest", ".bin", ".tar"))
    open(one, "wb").write(data[:head] + block(rar, "4D5307E6\\00000002\\PACK") + END)
    open(rest, "wb").write(open(one, "rb").read()[head:])
    said = run(os.path.join(BUILD, "all.exe"), one, out, "member", "4D5307E6/00000002/PACK", str(head), rest)
    os.makedirs(want)
    subprocess.run([r"C:\Windows\System32\tar.exe", "-xf", one, "-C", want], check=True)
    ok = os.path.isfile(out) and filecmp.cmp(out, os.path.join(want, "4D5307E6", "00000002", "PACK"), False)
    check(said.endswith("result OK") and ok, "%s as DLC: %s" % (name, said))


def solid_files():
    """A DLC pack's worth of files, much of each one repeated in the next."""
    r = random.Random(223)
    code = open(WINRAR, "rb").read()[:600000]  # RAR 5 has a filter for these
    words = [r.randbytes(r.randrange(3, 40)) for _ in range(4000)]
    last, files = b"", []
    for i, size in enumerate([120000, 90, 3 << 20, 700000, 6 << 20, 0, 5000, (4 << 20) + 1, 1 << 20, 2500000, 33, 4 << 20]):
        data = bytearray(last[: size // 3] + code[i * 9000 : i * 9000 + size // 5])
        while len(data) < size:
            data += r.choice(words) if r.random() < 0.97 else r.randbytes(400)
        last = bytes(data[:size])
        kind = "00009000" if i in (1, 2) else "00000002"
        files.append(("53510811\\%s\\%040X53" % (kind, r.getrandbits(160)), last))
    return files


def rar5s(files):
    """RARs of those, packed in different ways, for compare()."""
    src, out = os.path.join(WORK, "rar5src"), os.path.join(WORK, "rar5")
    os.makedirs(src), os.makedirs(out)
    r = random.Random(5)
    sound = bytearray()  # RAR 5 has filters for this kind too, if there's enough of it
    left, right = 0, 9000
    while len(sound) < 2 << 20:
        left, right = (left + r.randrange(-40, 44)) % 30000, (right + r.randrange(-44, 40)) % 30000
        sound += struct.pack("<HH", left, right)
    data = {"f%02d.bin" % i: d for i, (_, d) in enumerate(files)}
    data.update({"code.exe": open(WINRAR, "rb").read(), "sound.wav": bytes(sound), "noise.bin": r.randbytes(900000),
                 "blank.bin": bytes(3 << 20), "pattern.bin": bytes(range(1, 8)) * 200000})
    for n, d in data.items():
        open(os.path.join(src, n), "wb").write(d)
    groups = {"all": list(data), "sound": ["sound.wav", "blank.bin"], "code": ["code.exe", "pattern.bin"], "noise": ["noise.bin", "f02.bin"]}
    kinds = [(g, m, d, s) for g in groups for m, d, s in (("-m1", "-md128k", "-s-"), ("-m3", "-md1m", "-s"), ("-m5", "-md32m", "-s"), ("-m5", "-md4m", "-s-"))]

    def make(k):
        rar = os.path.join(out, "%s%s%s%s.rar" % k)
        subprocess.run([WINRAR, "a", "-idq", "-ma5", k[1], k[2], k[3], rar, *groups[k[0]]], cwd=src, check=True)
        return rar
    with ThreadPoolExecutor(6) as pool:
        return list(pool.map(make, kinds))


def solid(name, switches, files):
    src, rar = os.path.join(WORK, "solid_" + name), os.path.join(WORK, "solid_" + name + ".rar")
    for n, data in files:
        os.makedirs(os.path.dirname(os.path.join(src, n)), exist_ok=True)
        open(os.path.join(src, n), "wb").write(data)
    # In this order, not WinRAR's own.
    open(src + ".lst", "w").write("\n".join(n for n, _ in files))
    subprocess.run([WINRAR, "a", "-idq", "-ma5", "-m5", "-md32m", "-ds", *switches, rar, "@" + src + ".lst"], cwd=src, check=True)
    size = os.path.getsize(rar)

    def unpack(case, wanted, piece, stop=0, before=0, expect="OK", source=rar, out=None):
        what = "solid %s, %s" % (name, case)
        out = out or os.path.join(WORK, "solid_%s_%s" % (name, case.replace(" ", "_")))
        os.makedirs(out, exist_ok=True)
        said = run(os.path.join(BUILD, "all.exe"), source, out, "block", str(piece), "-", str(stop), str(before),
                   *[files[i][0] for i in wanted])
        last = said.splitlines()[-1].split() if said else ["", "nothing"]
        done = [int(d) for d in last[last.index("done") + 1:]] if "done" in last else []
        check(last[1] == expect, "%s: %s" % (what, said))
        check(expect != "OK" or done == list(range(len(wanted))), "%s: only %s came out" % (what, done))
        for d in done:
            path = os.path.join(out, "%d.bin" % d)
            check(os.path.isfile(path) and open(path, "rb").read() == files[wanted[d]][1], "%s: file %d differs" % (what, d))
        for d in set(range(len(wanted))) - set(done):
            check(not os.path.exists(os.path.join(out, "%d.bin" % d)), "%s: half of file %d was left" % (what, d))
        return len(done), int(last[3]) if len(last) > 5 else 0, int(last[5]) if len(last) > 5 else 0

    wanted = [i for i, (n, _) in enumerate(files) if "00009000" not in n]
    for piece in (1 << 30, 1 << 20, 65536 + 7):
        unpack("everything in pieces of %d" % piece, wanted, piece)
    unpack("picked from the middle", [4, 7], 1 << 20)
    unpack("the last one alone", [len(files) - 1], 1 << 20)
    _, start, end = unpack("all there already", wanted, 1 << 20, 0, size)
    half = (end - start) // 2
    unpack("picked up halfway", wanted, 1 << 20, 0, half)
    n, _, _ = unpack("cut off", wanted, 1 << 20, half, 0, "BAD_DATA")
    check(0 < n < len(wanted), "solid %s, cut off: %d of %d came out" % (name, n, len(wanted)))
    bad = bytearray(open(rar, "rb").read())
    bad[start + half] ^= 0x10
    open(rar + ".bad", "wb").write(bad)
    unpack("damaged", wanted, 1 << 20, 0, 0, "BAD_DATA", rar + ".bad")
    return "  solid %-12s %d bytes, from %d to %d; cut off halfway, %d of %d were out" % (name, size, start, end, n, len(wanted))


def main():
    rars = sorted(glob.glob(os.path.join(sys.argv[1], "*.rar")))
    shutil.rmtree(BUILD, ignore_errors=True)
    os.makedirs(WORK)
    old = subprocess.run(["git", "show", BEFORE + ":dmc_unrar/dmc_unrar.c"], cwd=HERE, capture_output=True, check=True)
    open(os.path.join(BUILD, "old.c"), "wb").write(old.stdout)
    built = subprocess.run(["cmd", "/c", os.path.join(HERE, "build.bat")], capture_output=True, text=True)
    if built.returncode:
        sys.exit(built.stdout + built.stderr)

    files = solid_files() if os.path.isfile(WINRAR) else []
    for kind in (rars, rar5s(files) if files else []):
        with ThreadPoolExecutor(6) as pool:
            damaged = sum(pool.map(compare, kind))
        print("%d RARs the same as before, whole and in small pieces; %d damaged ones too" % (len(kind), damaged))

    small = [r for r in rars if os.path.getsize(r) < 4 << 20][:12]
    if len(small) < 5:
        sys.exit("the folder games need five RARs under 4 MB")
    ext = lambda i: "f%02d.bin" % i
    one = [block(r, "Game\\%s%s" % ("" if i % 3 else "media\\deep\\", ext(i))) for i, r in enumerate(small)]
    top = main_header()
    whole = top + b"".join(one) + folder_entry("Game\\empty") + folder_entry("Game") + END
    # Files of several chunks (FileWriter), and their ends.
    large = [r for r in rars if os.path.getsize(r) >= 1 << 20][-8:]
    mixed = top + b"".join(block(r, "Game\\big%d.bin" % i) + one[i % len(one)] for i, r in enumerate(large)) + END
    cases = [
        ("one-top", whole, "OK"),
        ("no-end-marker", whole[:-len(END)], "OK"),
        ("folders-first", top + folder_entry("Game") + b"".join(one) + END, "OK"),
        ("two-tops", top + b"".join(one[:4]) + block(small[4], "Other\\x.bin") + b"".join(one[5:]) + END, "OK"),
        ("top-named-the-same", top + block(small[0], "Game\\Game\\a.bin") + one[1] + block(small[2], "b.bin") + END, "OK"),
        ("no-top", top + block(small[0], "a.bin") + block(small[1], "Game\\b.bin") + END, "OK"),
        ("large-files", mixed, "OK"),
        ("one-file", top + block(small[0], "Game\\default.xex") + END, "OK"),
        ("climbs-out", top + one[0] + block(small[1], "Game\\..\\..\\b.bin") + END, "UNSUPPORTED"),
        ("name-too-long", top + one[0] + block(small[1], "Game\\" + "n" * 60 + ".bin") + END, "UNSUPPORTED"),
        ("not-a-rar", b"PK\x03\x04" + whole[4:], "BAD_DATA"),
        ("nonsense-after", top + one[0] + b"\x55" * 9000, "BAD_DATA"),
        ("damaged-comment", top + one[0] + struct.pack("<HBHHI", 0x1234, 0x7A, 0x8000, 11, 40) + b"c" * 40 + one[1] + END, "BAD_DATA"),
        ("last-file-short", top + one[0] + one[1][:-500], "BAD_DATA"),
    ]
    cut = len(top + b"".join(one[:3]))
    with ThreadPoolExecutor(6) as pool:
        jobs = [pool.submit(install, *c) for c in cases]
        jobs.append(pool.submit(install, "stops-in-a-file", whole, "BAD_DATA", cut + 1500))
        jobs.append(pool.submit(install, "stops-at-a-header", whole, "READ_FAILED", cut))
        jobs.append(pool.submit(install, "nothing-comes", whole, "READ_FAILED", 0))
        jobs.append(pool.submit(install, "marked-solid", main_header(True) + whole[len(top):], "OK", None, 2))
        for j in jobs:
            print("  " + j.result())
    with ThreadPoolExecutor(6) as pool:
        list(pool.map(dlc, rars))
    print("%d files unpacked as DLC" % len(rars))
    if files:
        with ThreadPoolExecutor(3) as pool:
            kinds = [("whole", ["-s"]), ("three-at-a-time", ["-s3"]), ("fast", ["-s", "-m1"])]
            for line in pool.map(lambda k: solid(k[0], k[1], files), kinds):
                print(line)
    else:
        print("no WinRAR: the solid RARs weren't tried")
    print("%d failed" % len(failures) if failures else "all passed")
    sys.exit(1 if failures else 0)


main()

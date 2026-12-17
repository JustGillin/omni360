"""Fills a mounted NTFS volume with what's hard to read, for run_test.sh."""
import os, random, sys

root, name = sys.argv[1], sys.argv[2]
rnd = random.Random(name)


def put(path, data):
    path = os.path.join(root, path)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


blob = rnd.randbytes(3 << 20)

if name == "broken_table":
    # Filled to the brim, every other file taken out again, then thousands
    # that need only a record each: the file table has to grow into the gaps.
    n = 0
    try:
        while True:
            put("fill/%d/%05d.bin" % (n % 20, n), blob[n:n + 4096 + n % 900])
            n += 1
    except OSError:
        pass
    for i in range(0, n, 2):
        try:
            os.remove(os.path.join(root, "fill/%d/%05d.bin" % (i % 20, i)))
        except FileNotFoundError:
            pass
    try:
        for i in range(12000):
            put("later/%d/%05d.txt" % (i % 20, i), b"%d" % i * (i % 60))
    except OSError:
        pass
    sys.exit()

put("small.txt", b"held in its own record")
put("empty.bin", b"")
put("one block.bin", blob[:4096])
put("odd size.bin", blob[:1000003])
put("Games/Halo 3/default.xex", blob[:777777])
put("Games/Halo 3/media/deep/er/still/file.dat", blob[5:99999])
put("Café/日本語.txt", b"accents")
put("names/emoji \U0001F3AE.txt", b"two halves")
put("names/" + "n" * 251 + ".txt", b"255 characters")
put("names/" + "日" * 250 + ".txt", b"three bytes each")
os.makedirs(os.path.join(root, "nothing in here"))

# A folder too big for its record, with gaps where some were deleted.
for i in range(3000):
    put("many/file number %05d of a lot.txt" % i, b"%d" % i * (i % 300))
for i in range(0, 3000, 7):
    os.remove(os.path.join(root, "many/file number %05d of a lot.txt" % i))

# A hole, and an end that's only zeros.
with open(os.path.join(root, "holes.bin"), "wb") as f:
    f.write(blob[:70000])
    f.seek(5 << 20)
    f.write(blob[:70001])
    f.truncate(9 << 20)

# Fragments: two files grown in turn with the space between them taken up,
# enough pieces that one record can't hold where they all are.
pad = open(os.path.join(root, "pad.bin"), "wb", buffering=0)
frag = open(os.path.join(root, "fragments.bin"), "wb", buffering=0)
for i in range(4000):
    frag.write(blob[i * 512:i * 512 + 4096])
    pad.write(b"x" * 4096)
    if i % 50 == 0:
        os.fsync(frag.fileno())
        os.fsync(pad.fileno())
pad.close()
frag.close()

# The file table in pieces: more files, once the volume is broken up.
for i in range(1500):
    put("later/%d/%04d.bin" % (i % 10, i), blob[i:i + i % 2000])

# Compressed: in a folder marked so, everything made in it is. Only with
# clusters of 4 KB or less.
if os.statvfs(root).f_bsize <= 4096:
    folder = os.path.join(root, "squeezed")
    os.makedirs(folder)
    try:
        have = int.from_bytes(os.getxattr(folder, "system.ntfs_attrib_be"), "big")
        os.setxattr(folder, "system.ntfs_attrib_be", (have | 0x800).to_bytes(4, "big"))
        text = b"".join(b"line %d of a file that packs well, mostly\r\n" % (i % 977) for i in range(60000))
        put("squeezed/text.txt", text)
        put("squeezed/noise.bin", blob[:500001])
        put("squeezed/zeros.bin", bytes(1 << 20))
        mix = b"".join(rnd.choice((blob[i:i + 9000], bytes(30000), text[i:i + 20000])) for i in range(0, 2000000, 25000))
        put("squeezed/mixed.bin", mix)
        put("squeezed/tiny.txt", b"aaaa")
    except OSError as e:
        print("no compression here:", e)

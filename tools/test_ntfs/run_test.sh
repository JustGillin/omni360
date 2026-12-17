#!/bin/bash
# PC test for src/NtfsReader.cpp, on Linux or in WSL: makes NTFS volumes with
# ntfs-3g, fills them with the things that are hard to read - fragments,
# compression, holes, thousands of files in a folder, long and accented
# names, a file table in pieces - and checks every file NtfsReader gives
# back against what ntfs-3g says is there. Then damages copies at random, to
# see that none crash it.
#
#     wsl bash tools/test_ntfs/run_test.sh [an image of a real drive]
#
# Needs g++, ntfs-3g and python3; no root, as it mounts in a namespace of its
# own. The PC runs it little-endian; the console's big-endian build is only
# checked on the console.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
if [ "$1" != "--inside" ]; then
    exec unshare -Urm "$0" --inside "$@"
fi
shift
WORK="$(mktemp -d)"
trap 'fusermount -u "$WORK/m" 2>/dev/null || umount "$WORK/m" 2>/dev/null || true; rm -rf "$WORK"' EXIT
mkdir "$WORK/m"
g++ -std=gnu++98 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -o "$WORK/test_ntfs" "$HERE/test_ntfs.cpp" "$HERE/../../src/NtfsReader.cpp"
T="$WORK/test_ntfs"
# ntfs-3g clears its groups as it starts, which a namespace like this one
# refuses; there are none to clear, so it's told it worked.
echo 'int setgroups(unsigned long n, const unsigned *g) { (void)n; (void)g; return 0; }' > "$WORK/groups.c"
gcc -shared -fPIC -o "$WORK/groups.so" "$WORK/groups.c"

if [ -n "$1" ]; then
    "$T" "$1"
    exit 0
fi

FAIL=0
# name, size, partition table ("" for none), mkntfs options
check() {
    local name=$1 size=$2 table=$3; shift 3
    local img="$WORK/$name.img" start=0
    truncate -s "$size" "$WORK/vol"
    mkntfs -F -q "$@" "$WORK/vol" >/dev/null 2>&1
    LD_PRELOAD="$WORK/groups.so" ntfs-3g -o compression,big_writes "$WORK/vol" "$WORK/m"
    python3 "$HERE/fill.py" "$WORK/m" "$name"
    python3 "$HERE/manifest.py" "$WORK/m" > "$WORK/want"
    sync; fusermount -u "$WORK/m" 2>/dev/null || umount "$WORK/m"
    if [ -n "$table" ]; then
        python3 "$HERE/partition.py" "$table" "$WORK/vol" "$img"
        rm "$WORK/vol"
    else
        mv "$WORK/vol" "$img"
    fi
    echo "--- $name"
    "$T" "$img" | LC_ALL=C sort > "$WORK/got"
    LC_ALL=C sort -o "$WORK/want" "$WORK/want"
    if cmp -s "$WORK/want" "$WORK/got"; then
        echo "ok: $(wc -l < "$WORK/got") files and folders the same"
    else
        echo "DIFFERENT:"; diff "$WORK/want" "$WORK/got" | head -20; FAIL=1
    fi
    LAST="$img"
}

check plain      300M ""  -c 4096
"$T" -fuzz 400 "$LAST"; rm "$LAST"
check mbr        300M mbr -c 4096
rm "$LAST"
check gpt        300M gpt -c 512
"$T" -fuzz 400 "$LAST"; rm "$LAST"
check big_clusters 300M mbr -c 65536
rm "$LAST"
check sectors_4k 300M ""  -s 4096 -c 4096
rm "$LAST"
check broken_table 48M ""  -c 4096
"$T" -fuzz 400 "$LAST"; rm "$LAST"
[ $FAIL = 0 ] && echo "ALL OK" || { echo "FAILED"; exit 1; }

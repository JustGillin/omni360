#!/bin/bash
# Host test for multi-disc grouping, disc-name parsing, GameMarks preferred
# discs and Library.cache round-trip. No Xbox headers: MultiDisc.cpp is
# portable, and GameMarks / LibraryCache compile against the shims here.
#
#     bash tools/test_multidisc/run_test.sh
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

# Quoted includes look beside the .cpp first, so compile copies next to the
# shims rather than the console sources, whose folder holds the real headers.
# -iquote: on a Windows drive, -I would find src/Strings.h for <strings.h>.
cp "$ROOT/src/GameMarks.cpp" "$ROOT/src/GameMarks.h" "$ROOT/src/LibraryCache.cpp" \
   "$ROOT/src/LibraryCache.h" "$ROOT/src/StfsParser.h" "$ROOT/src/MultiDisc.h" "$WORK/"
cp "$HERE/shim/xtl.h" "$HERE/shim/OutputConsole.h" "$WORK/"

g++ -std=gnu++98 -O1 -g -Wall -Wextra -Wno-unused-parameter \
    -I "$WORK" -iquote "$ROOT/src" \
    -DGAME_MARKS_FILE="\"$WORK/GameMarks.txt\"" \
    -DLIBRARY_CACHE_FILE="\"$WORK/Library.cache\"" \
    -DLIBRARY_CACHE_TEMP_FILE="\"$WORK/Library.cache.tmp\"" \
    -o "$WORK/test_multidisc" \
    "$HERE/test_multidisc.cpp" \
    "$ROOT/src/MultiDisc.cpp" \
    "$WORK/GameMarks.cpp" \
    "$WORK/LibraryCache.cpp"

"$WORK/test_multidisc"

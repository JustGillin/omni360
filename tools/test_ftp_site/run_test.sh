#!/bin/sh
# Builds and runs the SITE command checks with the PC's own compiler.
set -e
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
${CXX:-g++} -std=c++98 -Wall -Wextra -Werror test_ftp_site.cpp -o "$out/test"
"$out/test"

#!/bin/sh
# Offline host test: sh test/reader_themes/run.sh (native or WSL).
set -eu
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -Isrc test/reader_themes/test.cpp -o "$out/themes"
"$out/themes"

#!/bin/sh
# From the repository root: sh test/poster_fill/run.sh
set -eu
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I src test/poster_fill/test.cpp -o "$tmp/test"
"$tmp/test"

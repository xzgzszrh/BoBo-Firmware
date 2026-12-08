#!/bin/sh
# From the repository root: sh test/aa_catchup/run.sh
set -eu
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I src test/aa_catchup/test.cpp -o "$tmp/test"
"$tmp/test"

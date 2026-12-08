#!/bin/sh
# From the repository root: sh test/store_paging/run.sh
set -eu
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I src test/store_paging/test.cpp -o "$tmp/test"
"$tmp/test"

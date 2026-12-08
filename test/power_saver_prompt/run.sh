#!/bin/sh
# From the repository root: sh test/power_saver_prompt/run.sh
set -eu
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I src test/power_saver_prompt/test.cpp -o "$tmp/test"
"$tmp/test"

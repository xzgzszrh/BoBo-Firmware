#!/bin/sh
# Offline host test for src/components/Frost.cpp: sh test/frost/run.sh (native or WSL).
#   FROST_OUT=<dir>        also write inspection PNGs (synthetic page, frosted, with a card) there
#   FROST_PAGE=<page.pgm>  with FROST_OUT: frost that 8-bit page too
#   FROST_SANITIZE=1       run a second build under AddressSanitizer / UBSan
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
[ -f "$root/src/components/Frost.cpp" ] || root=$(pwd)  # a copy of this script run from the repository root
cd "$root"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
set --
if [ -n "${FROST_OUT:-}" ]; then
  mkdir -p "$FROST_OUT"
  set -- --out "$FROST_OUT"
  if [ -n "${FROST_PAGE:-}" ]; then set -- "$@" --page "$FROST_PAGE"; fi
fi
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -Isrc -Itest/frost/stubs test/frost/frost_test.cpp \
  src/components/Frost.cpp -o "$out/frost"
"$out/frost" "$@"
if [ "${FROST_SANITIZE:-0}" = 1 ]; then
  "${CXX:-c++}" -std=c++17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror \
    -Isrc -Itest/frost/stubs test/frost/frost_test.cpp src/components/Frost.cpp -o "$out/frost-san"
  "$out/frost-san"
fi

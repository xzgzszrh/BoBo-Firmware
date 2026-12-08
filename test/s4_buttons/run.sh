#!/bin/sh
# Independent host suite; no firmware headers, HAL, serial port or PIO.
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
core="$here/../../src/services"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
set -- -Os
if [ "${SANITIZE:-0}" = 1 ]; then set -- -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer; fi
"${CXX:-c++}" -std=c++17 "$@" -Wall -Wextra -Wpedantic -Werror -I"$core" \
  "$core/ButtonService.cpp" "$here/ButtonServiceTest.cpp" -o "$out/buttons"
"$out/buttons"
"${CXX:-c++}" -std=c++17 "$@" -Wall -Wextra -Wpedantic -Werror -I"$core" \
  "$core/ButtonService.cpp" "$here/BoardButtonMapTest.cpp" -o "$out/board-map"
"$out/board-map"

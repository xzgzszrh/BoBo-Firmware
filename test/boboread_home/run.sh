#!/bin/sh
# Offline host test: sh test/boboread_home/run.sh (native or WSL).
set -eu
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
for plus in 0 1; do
  "${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -DFREEINK_DEVICE_METALIO_EINK4PLUS=$plus \
    -Isrc test/boboread_home/home_test.cpp -o "$out/home"
  "$out/home"
  "${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -DFREEINK_DEVICE_METALIO_EINK4PLUS=$plus \
    -Isrc test/boboread_home/kit_test.cpp -o "$out/kit"
  "$out/kit"
done
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -Isrc test/boboread_home/visible_covers_test.cpp \
  src/activities/boboread/VisibleBookCovers.cpp -o "$out/covers"
"$out/covers"

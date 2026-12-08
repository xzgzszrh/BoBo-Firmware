#!/bin/sh
# From the repository root, with this commit's SDK checkout (or FREEINK_SDK): sh test/touch_interrupt/run.sh
set -eu
sdk=${FREEINK_SDK:-freeink-sdk}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I src -I "$sdk/libs/ui/FreeInkUI/include" \
  test/touch_interrupt/test.cpp src/components/ArcMenu.cpp -o "$tmp/test"
"$tmp/test"

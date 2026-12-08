#!/bin/sh
# Thumb-arc quick menu host test. Run from the repository root:
#   sh test/arc_menu_host/run.sh [dump-dir]
# FREEINK_SDK: the freeink-sdk checkout at this commit's gitlink (default ./freeink-sdk) - the test checks the
# recognizer against the SDK's own edge classifier (FreeInkUICore.h), not a copy.
# With dump-dir: also writes arc-<s3|plus>-G[-left].pgm (band raster + 团子 from the firmware sprites) for
# test/arc_menu_host/compare_mockup.py.
set -e
SDK=${FREEINK_SDK:-freeink-sdk}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for s in c++17 c++20; do
  g++ -std=$s -O1 -Wall -Wextra -Werror -I test/arc_menu_host/stubs -I src -I lib/bobo-hal/include \
    -I lib/bobo-hal/host -I "$SDK/libs/ui/FreeInkUI/include" \
    test/arc_menu_host/ArcMenuHostTest.cpp src/components/ArcMenu.cpp src/pet/PetArt.cpp src/pet/DangoArt.cpp \
    src/pet/SpriteArt.cpp -o "$tmp/arc"
  if [ -n "$1" ] && [ "$s" = c++17 ]; then "$tmp/arc" --dump "$1"; else "$tmp/arc"; fi
done

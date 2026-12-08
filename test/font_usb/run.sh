#!/bin/sh
# USB font transfer host test (native or WSL): src/debug/FontUsbLogic.h, and FontInstaller's name and
# format checks built against stubs/. Run from anywhere: sh test/font_usb/run.sh
set -eu
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
# A copy, so that its "CrossPointSettings.h" resolves to the stub and not the header next to it.
cp src/FontInstaller.cpp "$out/FontInstaller.cpp"
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -Itest/font_usb/stubs -Isrc -Ilib/Memory -Ilib/hal \
  test/font_usb/FontUsbTest.cpp "$out/FontInstaller.cpp" -o "$out/font_usb"
"$out/font_usb"

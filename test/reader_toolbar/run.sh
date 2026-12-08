#!/bin/sh
# From the repository root, with this commit's SDK checkout (or FREEINK_SDK).
set -eu
sdk=${FREEINK_SDK:-freeink-sdk}
fui="$sdk/libs/ui/FreeInkUI"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# Only replace the firmware/device dependencies; use the actual SDK layout,
# action table, sheet and touch router, and the actual ReaderToolbarUi.cpp.
mkdir -p "$tmp/components"
for h in FreeInkUIGfxRenderer components/UITheme GfxRenderer I18n MappedInputManager; do
  printf '#include "host.h"\n' > "$tmp/$h.h"
done
for plus in 0 1; do
  "${CXX:-c++}" -std=c++17 -Wall -Wextra -DFREEINK_DEVICE_METALIO_EINK4PLUS=$plus \
    -I "$tmp" -I test/reader_toolbar -I src -isystem "$fui/include" -I "$sdk/libs/assets/Icons/include" \
    "$fui/src/FreeInkUI.cpp" src/activities/reader/ReaderToolbarUi.cpp test/reader_toolbar/test.cpp -o "$tmp/test"
  "$tmp/test"
done

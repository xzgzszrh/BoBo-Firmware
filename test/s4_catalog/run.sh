#!/bin/sh
set -eu
: "${ARDUINOJSON_INCLUDE:?Set to the installed ArduinoJson 7 src directory}"
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -fno-sanitize-recover=all -fno-omit-frame-pointer -I"$root/src" -I"$ARDUINOJSON_INCLUDE" \
  "$root/src/media/PublicCatalog.cpp" "$root/test/s4_catalog/catalog_test.cpp" -o "$build/test"
"$build/test"
for h in HalMemory HalStorage SdPaths esp_heap_caps; do printf '#include "fixture.h"\n' > "$build/$h.h"; done
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -fno-sanitize-recover=all -fno-omit-frame-pointer -I"$build" -I"$root/test/s4_podcast" -I"$root/test/s4_media_ui" \
  -I"$root/src" -I"$root/lib/bobo-hal/include" -I"$root/lib/bobo-hal/host" -I"$ARDUINOJSON_INCLUDE" \
  "$root/src/media/PublicCatalog.cpp" "$root/src/media/CatalogCard.cpp" "$root/test/s4_podcast/bobo_hal_bridge.cpp" \
  "$root/test/s4_catalog/card_test.cpp" -o "$build/card"
"$build/card"

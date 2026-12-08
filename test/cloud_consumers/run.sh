#!/bin/sh
# Offline host regression: run with sh test/cloud_consumers/run.sh (WSL is OK).
set -eu
cd "$(dirname "$0")/../.."
b=$(mktemp -d test/cloud_consumers/.check.XXXXXX)
trap 'rm -rf "$b"' EXIT
# Exercise the actual store request functions; no SD card, HTTP server, JSON
# dependency or deployment config needed. JSON and hash handling have separate tests.
sed -n '/^bool fetchCatalog(/,/^}/p' src/apps/AppStore.cpp > "$b/catalog.inc"
sed -n '/^std::string hex(/,/^}/p; /^bool download(/,/^}/p' src/apps/AppStore.cpp > "$b/download.inc"
sed -n '/^uint32_t FontCatalog::startFetch(/,/^}/p' src/fonts/FontCatalog.cpp > "$b/font-start.inc"
for mode in offline offline-override enabled; do
  origin=''; host=''; port=443
  if [ "$mode" = enabled ]; then host=cloud.example.test; port=8443; origin="https://$host:$port"; fi
  cat > "$b/BoboCloudConfig.h" <<EOF
#pragma once
#define BOBO_CLOUD_URL "$origin"
#define BOBO_CLOUD_HOST "$host"
#define BOBO_CLOUD_PORT $port
#define BOBO_CLOUD_KV_NAMESPACE "sample"
#define BOBO_CLOUD_MEDIA_RESOLVE 0
EOF
  if [ "$mode" = offline-override ]; then
    printf '#define FONT_MANIFEST_URL "https://fonts.example.test/list"\n' >> "$b/BoboCloudConfig.h"
  fi
  "${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -DBOBO_REQUIRE_CLOUD_CONFIG \
    -I"$b" -Isrc -Ilib/bobo-hal/include -Ilib/bobo-hal/host -Itest/font_usb/stubs \
    test/cloud_consumers/host.cpp -o "$b/check"
  "$b/check" "$mode"
done

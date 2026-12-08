#!/bin/sh
# Offline only. Reuse the installed ESP-IDF HTTP parser and s4_radio's fake network/backend.
set -eu
cd "$(dirname "$0")/../.."
b=$(mktemp -d)
trap 'rm -rf "$b"' EXIT
p=${HTTP_PARSER_DIR:-${IDF_PATH:-/mnt/c/bobo-build/platformio/packages/framework-espidf}/components/http_parser}
[ -f "$p/http_parser.c" ] || { echo 'Set HTTP_PARSER_DIR to the installed ESP-IDF components/http_parser' >&2; exit 1; }
mkdir -p "$b/lwip" "$b/mbedtls"
for h in TrustedTime.h esp_crt_bundle.h esp_heap_caps.h esp_netif.h esp_timer.h esp_tls.h lwip/inet.h lwip/netdb.h lwip/sockets.h mbedtls/ssl.h mbedtls/x509_crt.h; do : > "$b/$h"; done
printf 'class JsonDocument;\n' > "$b/ArduinoJson.h"
printf 'class String;\n' > "$b/WString.h"
# Include the actual production method, not a reimplementation of its request/ACL logic. Leave
# unrelated BoBoCloud services, real NVS, account mutation and Wi-Fi outside the host executable.
sed -n '/^\/\/ Fixed-origin transport for one explicit media action/,/^int readingStatsUpload(/{ /^int readingStatsUpload(/!p; }' src/network/BoBoCloud.cpp > "$b/cloud-transaction.inc"
s='-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer'
"${CC:-cc}" $s -O1 -I"$p" -c "$p/http_parser.c" -o "$b/parser.o"
cxx=${CXX:-c++}
flags="-std=c++17 -Wall -Wextra -Werror -O1 -g -pthread $s"
hal='-Ilib/bobo-hal/include -Ilib/bobo-hal/host'
"$cxx" $flags $hal -Isrc -I"$b" -include test/s4_radio/platform.h -c src/media/RadioWire.cpp -o "$b/wire.o"
"$cxx" $flags $hal -include test/s4_radio/platform.h -c test/s4_radio/bobo_hal_bridge.cpp -o "$b/bridge.o"
for mode in listed listed-noexcept unlisted; do
  eh=-fexceptions; host=resolve.example.test; media=1; ns=bobo
  case $mode in
    listed-noexcept) eh=-fno-exceptions ;;
    unlisted) host=selfhost.example.test; media=0; ns=testselfhost ;;
  esac
  # Model generated policy in this test only; never load deployment settings or override production headers with -D.
  cat > "$b/BoboCloudConfig.h" <<EOF
#pragma once
#define BOBO_CLOUD_HOST "$host"
#define BOBO_CLOUD_URL "https://$host"
#define BOBO_CLOUD_PORT 443
#define BOBO_CLOUD_KV_NAMESPACE "$ns"
#define BOBO_CLOUD_MEDIA_RESOLVE $media
EOF
  "$cxx" $flags "$eh" -no-pie -I"$b" -I"$p" -Isrc -Ilib/hal $hal src/services/PlaybackService.cpp src/media/RadioProtocol.cpp \
    src/media/ResolvedSource.cpp test/s4_resolve/host.cpp "$b/wire.o" "$b/bridge.o" "$b/parser.o" -o "$b/check"
  "$b/check" "$mode"
done

#!/bin/sh
# Build the real worker, protocol, ESP adapter and system PCM pipe. Replace only platform calls.
set -eu
cd "$(dirname "$0")/../.."
build=$(mktemp -d test/s4_radio/.host-XXXXXXXX)
trap 'rm -rf "$build"' EXIT
inc=$build/include
mkdir -p "$inc/lwip" "$inc/mbedtls"
for h in TrustedTime.h esp_crt_bundle.h esp_heap_caps.h esp_netif.h esp_timer.h esp_tls.h lwip/inet.h lwip/netdb.h lwip/sockets.h mbedtls/ssl.h mbedtls/x509_crt.h; do : > "$inc/$h"; done
flags='-std=c++17 -O1 -g -pthread -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -no-pie'
"${CXX:-c++}" $flags -Isrc -I"$inc" -Ilib/bobo-hal/include -Ilib/bobo-hal/host -include test/s4_radio/platform.h -c src/media/RadioWire.cpp -o "$build/wire.o"
"${CXX:-c++}" $flags -Isrc -I"$inc" -Ilib/bobo-hal/include -Ilib/bobo-hal/host -include test/s4_radio/platform.h -c test/s4_radio/bobo_hal_bridge.cpp -o "$build/bridge.o"
"${CXX:-c++}" $flags -Isrc src/media/RadioProtocol.cpp src/media/RadioStream.cpp src/media/RadioPcmPipe.cpp \
  src/services/PlaybackService.cpp src/audio/LocalDecoder.cpp test/s4_radio/host.cpp "$build/wire.o" "$build/bridge.o" -o "$build/test"
"$build/test" test/s4_playback/tone.mp3

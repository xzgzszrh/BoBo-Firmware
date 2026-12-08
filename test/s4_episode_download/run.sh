#!/bin/sh
# Offline Linux/WSL host, C++17 + OpenSSL 3 runtime; no firmware link or device.
set -eu
cd "$(dirname "$0")/../.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
i=$t/inc
mkdir -p "$i/network" "$i/lwip" "$i/mbedtls" "$i/freertos"
for h in CryptoPsa.h SdPaths.h HalStorage.h nvs.h network/BoBoCloud.h NetworkStartup.h freertos/FreeRTOS.h freertos/task.h TrustedTime.h esp_crt_bundle.h esp_heap_caps.h esp_netif.h esp_timer.h esp_tls.h lwip/inet.h lwip/netdb.h lwip/sockets.h mbedtls/ssl.h mbedtls/x509_crt.h; do : > "$i/$h"; done
flags='-std=c++17 -fno-exceptions -g -O1 -pthread -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -no-pie'
"${CXX:-c++}" $flags -I"$i" -Isrc -Ilib/bobo-hal/include -Ilib/bobo-hal/host -include test/s4_episode_download/platform.h \
  src/media/EpisodeDownload.cpp src/media/EpisodeCache.cpp src/media/RadioProtocol.cpp src/media/RadioWire.cpp \
  test/s4_radio/bobo_hal_bridge.cpp \
  src/media/ResolvedSource.cpp src/services/PlaybackService.cpp test/s4_episode_download/host.cpp -l:libcrypto.so.3 -o "$t/test"
for case in transaction protocol space fence-setup fence-body fence-read; do "$t/test" "$case" test/s4_playback/tone.mp3; done

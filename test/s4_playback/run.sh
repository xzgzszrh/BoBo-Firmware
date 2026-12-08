#!/bin/sh
# No PlatformIO/device/global build directory.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
cd "$root"
flags='-std=c++17 -Wall -Wextra -Wpedantic -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -no-pie'
"${CXX:-c++}" $flags -Isrc/services src/services/PlaybackService.cpp test/s4_playback/playback_test.cpp -o "$build/core"
"$build/core"
"${CXX:-c++}" $flags -Isrc -c src/audio/LocalDecoder.cpp -o "$build/decoder.o"
"${CXX:-c++}" $flags -Isrc "$build/decoder.o" test/s4_playback/decoder_test.cpp -o "$build/decode"
"$build/decode" test/s4_playback/tone.mp3
# sim.h supplies just the platform boundary for the adapter (including a clocked short-write TX port).
mkdir -p "$build/inc/ai" "$build/inc/freertos" "$build/inc/mbedtls"
for h in HalStorage.h SdPaths.h esp_heap_caps.h esp_timer.h freertos/task.h freertos/queue.h freertos/semphr.h freertos/FreeRTOS.h freertos/idf_additions.h ai/VoiceAudio.h mbedtls/base64.h; do
  : > "$build/inc/$h"
done
"${CXX:-c++}" $flags -pthread -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$build/inc" -Isrc -Ilib/bobo-hal/include -Ilib/bobo-hal/host \
  -include test/s4_playback/sim.h "$build/decoder.o" src/services/PlaybackService.cpp src/ai/AudioUtil.cpp \
  src/audio/LocalMediaCatalog.cpp src/audio/LocalPlayback*.cpp test/s4_playback/bobo_hal_bridge.cpp test/s4_playback/host_test.cpp -o "$build/local"
"$build/local" "$build/sd" test/s4_playback/tone.mp3

#!/bin/sh
# Real synchronous entry, system audio executor, MP3 stream/pipe/resampler. Offline host ports only.
set -eu
cd "$(dirname "$0")/../.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
inc=$build/inc
mkdir -p "$inc/ai" "$inc/freertos" "$inc/network" "$inc/media" "$inc/mbedtls"
for h in NetworkStartup.h HalStorage.h SdPaths.h esp_heap_caps.h esp_timer.h freertos/task.h freertos/queue.h freertos/semphr.h freertos/FreeRTOS.h freertos/idf_additions.h ai/VoiceAudio.h mbedtls/base64.h media/PodcastCard.h network/BoBoCloud.h; do : > "$inc/$h"; done
flags="-std=c++17 -O1 -g -pthread -Wall -Wextra -Werror -fsanitize=${SANITIZERS:-address,undefined} -fno-sanitize-recover=all -fno-omit-frame-pointer -no-pie -ffunction-sections -fdata-sections -Wl,--gc-sections"
"${CXX:-c++}" $flags -I"$inc" -Isrc -Ilib/bobo-hal/include -Ilib/bobo-hal/host -include test/s4_radio_playback/port.h \
  src/media/RadioPlayback.cpp src/media/RadioPcmPipe.cpp src/media/RadioStream.cpp src/media/RadioProtocol.cpp src/media/ResolvedSource.cpp \
  src/services/PlaybackService.cpp src/audio/LocalDecoder.cpp src/audio/LocalMediaCatalog.cpp src/audio/LocalPlayback*.cpp \
  src/ai/AudioUtil.cpp test/s4_playback/bobo_hal_bridge.cpp test/s4_radio_playback/host.cpp -o "$build/radio"
"$build/radio" "$build/sd" test/s4_playback/tone.mp3

#!/usr/bin/env sh
# Host tests for bobo::net / bobo::ota. Run from the repository root:
#   sh test/bobo_net_host/run.sh            (CXX defaults to g++)
# lease: the firmware's src/NetworkStartup.cpp, copied unchanged, -DSIMULATOR, through the bobo-hal host backend
#        (bridge mode) - lease refcount, linger, shutdown, wait() timeout / cancel / unavailable, offline retry,
#        the 10-minute pause, Transfer, the job slot, generations, the picker.
# http:  freeink-sdk SecureNet (SecureHttpClient / fetchResumable) through bobo::net::HttpClient / fetch over a
#        scripted transport - pinned roots and fail-closed trust, timeouts, cancel, redirects, credentials, Range.
# ota:   bobo::ota's host model (bobo_hal_host.cpp) - A/B, trial boot, automatic rollback, confirmRunning.
set -eu
CXX=${CXX:-g++}
ROOT=$(pwd)
HERE=$ROOT/test/bobo_net_host
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
FLAGS="-std=c++20 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -pthread"
HAL="-I $ROOT/lib/bobo-hal/include -I $ROOT/lib/bobo-hal/host"

# --- lease -----------------------------------------------------------------------------------------------
mkdir -p "$W/lease/activities" "$W/lease/mcp" "$W/lease/network" "$W/lease/power"
cp "$ROOT/src/NetworkStartup.cpp" "$ROOT/src/NetworkStartup.h" "$W/lease/"
cp "$ROOT/src/power/SaverPermit.h" "$W/lease/power/"  # the real 超省电模式 gate, not a stand-in
for h in WiFi.h Logging.h HalDisplay.h CrossPointSettings.h WifiCredentialStore.h FontCacheManager.h GfxRenderer.h \
         SdCardFontSystem.h TrustedTime.h activities/RenderLock.h mcp/McpHttp.h network/WifiDiag.h; do
  printf '#pragma once\n#include <stand_ins.h>\n' > "$W/lease/$h"
done
cp "$HERE/stubs/network/Cellular.h" "$W/lease/network/Cellular.h"
# NetworkStartup.cpp under -DSIMULATOR leaves its radio-task helpers unused: only those warnings are relaxed, and
# only for that file (the test itself builds with every warning an error).
$CXX $FLAGS -Wno-unused-variable -Wno-unused-function -DSIMULATOR -I "$W/lease" -I "$HERE/stubs" $HAL \
  -c "$W/lease/NetworkStartup.cpp" -o "$W/NetworkStartup.o"
$CXX $FLAGS -DSIMULATOR -I "$W/lease" -I "$HERE/stubs" $HAL "$HERE/lease_test.cpp" "$W/NetworkStartup.o" \
  -o "$W/lease_test"
for t in refcount hold-only shutdown-waits linger wait-timeout wait-cancel wait-unavailable offline-retry pause \
         even-ms-pause transfer-busy jobs generation picker; do
  "$W/lease_test" "$t"
done

# --- http ------------------------------------------------------------------------------------------------
$CXX $FLAGS -I "$HERE/http_stubs" -I "$ROOT/freeink-sdk/libs/network/SecureNet/include" $HAL \
  "$HERE/http_test.cpp" -o "$W/http_test"
"$W/http_test"

# --- ota -------------------------------------------------------------------------------------------------
$CXX $FLAGS $HAL "$HERE/ota_test.cpp" "$ROOT/lib/bobo-hal/host/bobo_hal_host.cpp" -o "$W/ota_test"
"$W/ota_test"

echo "bobo_net_host: all passed"

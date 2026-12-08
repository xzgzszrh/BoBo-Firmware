#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
mkdir -p build/app_auth_inbox/tmp
export TMPDIR="$PWD/build/app_auth_inbox/tmp"
export ASAN_OPTIONS="detect_leaks=1:halt_on_error=1"
export UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1"
"${CXX:-g++}" -std=c++20 -O1 -g -Wall -Wextra -Werror -fno-exceptions -fno-rtti -fno-omit-frame-pointer \
  -fsanitize=address,undefined -I src \
  src/apps/AuthCallbackParser.cpp src/apps/AuthCallbackSession.cpp src/apps/AuthCallbackMdns.cpp \
  test/app_auth_inbox/test_main.cpp -o build/app_auth_inbox/test_auth_inbox
build/app_auth_inbox/test_auth_inbox
for linger in 0 1; do
  "${CXX:-g++}" -std=c++20 -O1 -g -Wall -Wextra -Werror -fno-exceptions -fno-rtti -fno-omit-frame-pointer \
    -fsanitize=address,undefined -DLWIP_SO_LINGER="$linger" -I test/app_auth_inbox/stubs -I src -I lib/bobo-hal/include -I lib/bobo-hal/host \
    src/apps/AuthCallbackParser.cpp src/apps/AuthCallbackSession.cpp src/apps/AuthCallbackMdns.cpp \
    src/apps/AppAuthInbox.cpp src/network/LocalMdns.cpp test/app_auth_inbox/test_platform.cpp \
    -o "build/app_auth_inbox/test_platform_$linger"
  "build/app_auth_inbox/test_platform_$linger"
done

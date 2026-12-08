#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
c++ -std=c++17 -Itest/weread_private/stubs -Ilib/WeReadWebApi/src -Ilib/bobo-hal/include -Ilib/bobo-hal/host \
  test/weread_private/test_cache.cpp lib/WeReadWebApi/src/WeReadPrivateCache.cpp lib/WeReadWebApi/src/WeReadMultipart.cpp \
  -o "$work/test-cache"
"$work/test-cache" "$work/cache"

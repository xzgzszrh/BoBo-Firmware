#!/usr/bin/env bash
# Run with bash under Linux/WSL. No firmware SDK, network, or SD card required.
set -euo pipefail
cd -- "$(dirname -- "$0")/../.."
work=$(mktemp -d /tmp/bobo-sync-sd.XXXXXXXX)
trap 'rm -rf -- "$work"' EXIT
export TMPDIR="$work"
g++ -std=c++17 -O1 -g -Wall -Wextra -Wpedantic \
  -Itest/sync_sd/stubs -Isrc -Ilib/sync -Ilib/hal -Ilib/bobo-hal/include -Ilib/bobo-hal/host \
  test/sync_sd/SyncSdStoreTest.cpp src/sync/SyncSdStore.cpp lib/sync/SyncJournal.cpp \
  -o "$work/sync-sd-test"
"$work/sync-sd-test"

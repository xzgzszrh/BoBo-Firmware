#!/bin/sh
# bobo::audio / bobo::usb host backend test. Run from the repository root: sh test/bobo_audio_host/run.sh
set -e
tmp=$(mktemp -d)
for s in c++17 c++20; do
  g++ -std=$s -Wall -Wextra -Werror -pedantic -pthread -I lib/bobo-hal/include -I lib/bobo-hal/host \
    test/bobo_audio_host/AudioHostTest.cpp lib/bobo-hal/host/bobo_hal_host.cpp -o "$tmp/audio"
  (cd "$tmp" && ./audio)
done
# the codemod is idempotent on this tree (its output is committed)
python3 -I scripts/bobo_audio_codemod.py . --dry-run | tail -1 | grep -q '^audio_codemod: 0 file(s) changed, 0 change(s) (dry run)$'
echo "codemod re-run: 0 changes"
rm -rf "$tmp"

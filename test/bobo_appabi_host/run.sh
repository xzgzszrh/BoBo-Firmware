#!/bin/sh
# bobo::appabi host backend test (STEP9). Run from the repository root: sh test/bobo_appabi_host/run.sh
set -e
tmp=$(mktemp -d)
for s in c++17 c++20; do
  g++ -std=$s -Wall -Wextra -Werror -pedantic -pthread -I lib/bobo-hal/include -I lib/bobo-hal/host \
    test/bobo_appabi_host/AppabiHostTest.cpp lib/bobo-hal/host/bobo_hal_host.cpp -o "$tmp/appabi"
  (cd "$tmp" && ./appabi)
done
# the codemod is idempotent on this tree (its output is committed)
python3 -I scripts/bobo_appabi_codemod.py . --dry-run | tail -1 | grep -q '^0 file(s) changed$'
echo "codemod re-run: 0 changes"
rm -rf "$tmp"

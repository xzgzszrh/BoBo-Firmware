#!/bin/sh
# Run on a POSIX host (or local WSL): sh test/s4_reader/run.sh [--sanitize]
set -eu
testdir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
src="$testdir/../../src/services"
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
case ${1-} in
  '') set -- -Os ;;
  --sanitize) set -- -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all ;;
  *) echo 'Usage: run.sh [--sanitize]' >&2; exit 2 ;;
esac
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti "$@" \
  -I"$src" "$src/ReaderService.cpp" "$testdir/reader_test.cpp" -o "$build/reader_test"
"$build/reader_test"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti "$@" \
  -I"$testdir/stubs" -I"$src" -I"$testdir/../../lib/hal" -I"$testdir/../../lib/bobo-hal/include" \
  -I"$testdir/../../lib/bobo-hal/host" "$src/ReaderService.cpp" \
  "$src/ReaderNavigation.cpp" "$src/ReaderTicketCard.cpp" "$testdir/navigation_test.cpp" -o "$build/navigation_test"
(cd "$build" && ./navigation_test)

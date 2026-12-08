#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
lib="$here/../../lib/sync"
build=$(mktemp -d "$here/host.XXXXXX")
trap 'rm -rf -- "$build"' EXIT
mkdir "$build/storage"
"${CXX:-c++}" -std=c++17 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
  -Wall -Wextra -Werror -I"$lib" "$lib/SyncJournal.cpp" "$here/JournalTest.cpp" -o "$build/test"
"$build/test" "$build/storage"

#!/bin/sh
# Board tag host test: src/network/FirmwareBoardTag.cpp built as each board - 3.97", 4.7" and the
# SiFli SF32LB57 (BOBO_PLATFORM_SIFLI with the 4.7" device flag, as bobo-sifli builds it). Each accepts its own image
# and an untagged one and rejects the others'. Run from the repository root: sh test/board_tag_host/run.sh
set -e
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/inc"
: > "$tmp/inc/BoardConfig.h"
build() {  # build <expected name> <flags...>
  name=$1
  shift
  g++ -std=c++17 -Wall -Wextra -Werror -I "$tmp/inc" -I src "-DEXPECT_NAME=\"$name\"" "$@" \
    test/board_tag_host/BoardTagTest.cpp src/network/FirmwareBoardTag.cpp -o "$tmp/tag"
  "$tmp/tag"
}
build metalio_eink4 -DFREEINK_DEVICE_METALIO_EINK4=1
build metalio_eink4plus -DFREEINK_DEVICE_METALIO_EINK4PLUS=1
build sifli_gyd7n6 -DFREEINK_DEVICE_METALIO_EINK4PLUS=1 -DBOBO_PLATFORM_SIFLI=1

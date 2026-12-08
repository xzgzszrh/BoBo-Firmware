#!/bin/sh
# bobo::input host test: portable classifiers, EventPump, EventFrame and the host backend.
set -e
cd "$(dirname "$0")/../.."
out=${TMPDIR:-/tmp}/bobo_input_host
for std in c++17 c++20; do
  ${CXX:-g++} -std=$std -Wall -Wextra -Werror -pedantic -pthread -I lib/bobo-hal/include -I lib/bobo-hal/host \
    test/bobo_input_host/InputHostTest.cpp lib/bobo-hal/host/bobo_hal_host.cpp lib/bobo-hal/host/bobo_input_host.cpp \
    -o "$out"
  "$out"
done

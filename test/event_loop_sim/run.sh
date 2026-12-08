#!/bin/sh
# Event-loop simulation: today's fixed loop vs BOBO_EVENT_LOOP=1 on the
# ESP32 (sampled keys, Wake-only poll) and on an event-queue backend (SiFli), over three random key traces.
# Exit status != 0 when an acceptance check fails (latency higher, a press lost, a timer late, a pass gap longer).
set -e
cd "$(dirname "$0")/../.."
out=${TMPDIR:-/tmp}/bobo_event_loop_sim
${CXX:-g++} -std=c++17 -O2 -Wall -Wextra -Werror -pthread -I lib/bobo-hal/include -I lib/bobo-hal/host -I src \
  test/event_loop_sim/EventLoopSim.cpp lib/bobo-hal/host/bobo_hal_host.cpp lib/bobo-hal/host/bobo_input_host.cpp \
  -o "$out"
for seed in 5 11 23; do
  "$out" "$seed" 3000
done

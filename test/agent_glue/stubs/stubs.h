#pragma once
// Host stand-ins for test/agent_glue: Arduino time, logging, randomness, heap caps,
// settings, the account, reading stats and the network switch. The test drives them
// through the `glue` namespace below.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace glue {
inline uint32_t nowMs = 1000;
inline bool bound = false;
inline std::string ownerId;
inline uint32_t generation = 1;
inline bool online = false;
// Signs `id` in ("" signs out); every change moves the account generation.
inline void signIn(const std::string& id) {
  bound = !id.empty();
  ownerId = id;
  ++generation;
}
}  // namespace glue

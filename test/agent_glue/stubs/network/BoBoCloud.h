#pragma once
#include <cstdint>
#include <string>

#include "../stubs.h"
namespace bobocloud {
struct Status {
  bool bound = false;
  std::string ownerId;
};
inline Status status() { return Status{glue::bound, glue::ownerId}; }
inline uint32_t accountGeneration() { return glue::generation; }
}  // namespace bobocloud

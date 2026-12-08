#pragma once

// Host stand-in: these tests have no WeRead native chapters, so the private-cache reader never opens.
#include <cstddef>
#include <cstdint>
#include <string>

namespace WeReadPrivateCache {
class Reader {
 public:
  bool open(const std::string&) { return false; }
  int read(void*, size_t) { return -1; }
  size_t size() const { return 0; }
  bool available() const { return false; }
};
}  // namespace WeReadPrivateCache

#pragma once
// Host double: PSRAM allocation for ui::frost::frostScreen, with a switch to make it fail.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>

class HalMemory {
 public:
  inline static bool failPsram = false;
  inline static size_t lastPsramRequest = 0;

  struct PsramDeleter {
    void operator()(uint8_t* p) const { std::free(p); }
  };
  using PsramBuffer = std::unique_ptr<uint8_t[], PsramDeleter>;
  static PsramBuffer allocatePsram(const size_t bytes) {
    lastPsramRequest = bytes;
    return PsramBuffer(failPsram ? nullptr : static_cast<uint8_t*>(std::malloc(bytes)));
  }
};

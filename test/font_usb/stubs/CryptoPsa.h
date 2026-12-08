#pragma once
// Stand-in for lib/CryptoPsa (FontInstaller.cpp links; hashing is not under test here).
#include <cstddef>
#include <cstdint>

namespace crypto {
constexpr size_t SHA256_SIZE = 32;
class Sha256 {
 public:
  bool update(const void*, size_t) { return true; }
  bool finish(uint8_t*) { return false; }
};
}  // namespace crypto

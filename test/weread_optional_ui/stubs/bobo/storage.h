#pragma once
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string>
namespace bobo::storage {
struct File {
  const std::string* bytes = nullptr;
  size_t pos = 0;
  explicit operator bool() const { return bytes != nullptr; }
  size_t fileSize64() const { return bytes->size(); }
  size_t size() const { return fileSize64(); }
  size_t position() const { return pos; }
  bool seek64(size_t n) { if (n > size()) return false; pos = n; return true; }
  int read(void* out, size_t n) {
    n = std::min(n, size() - pos);
    std::memcpy(out, bytes->data() + pos, n);
    pos += n;
    return static_cast<int>(n);
  }
};
bool exists(const char* path);
File open(const char* path);
bool readFileToString(const char*, const std::string&, size_t cap, std::string& out);
}

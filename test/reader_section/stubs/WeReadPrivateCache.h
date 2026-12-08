#pragma once

// Host stand-in for lib/WeReadWebApi's private-cache reader: a plain file on the host card (the
// chapter parser reads the section's cached HTML through it).
#include <HalStorage.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace WeReadPrivateCache {
class Reader {
 public:
  Reader() = default;
  ~Reader() { close(); }
  Reader(const Reader&) = delete;
  Reader& operator=(const Reader&) = delete;
  bool open(const std::string& path) {
    close();
    file_ = std::fopen(Storage.host(path).c_str(), "rb");
    if (!file_) return false;
    std::fseek(file_, 0, SEEK_END);
    size_ = static_cast<uint32_t>(std::ftell(file_));
    std::fseek(file_, 0, SEEK_SET);
    return true;
  }
  int read(void* buffer, size_t size) { return file_ ? static_cast<int>(std::fread(buffer, 1, size, file_)) : -1; }
  uint32_t size() const { return size_; }
  uint32_t position() const { return file_ ? static_cast<uint32_t>(std::ftell(file_)) : 0; }
  int available() const { return file_ ? static_cast<int>(size_ - position()) : 0; }
  bool isOpen() const { return file_ != nullptr; }
  explicit operator bool() const { return isOpen(); }
  void close() {
    if (file_) std::fclose(file_);
    file_ = nullptr;
    size_ = 0;
  }

 private:
  std::FILE* file_ = nullptr;
  uint32_t size_ = 0;
};
}  // namespace WeReadPrivateCache

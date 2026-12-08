#pragma once
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <string>

#include "Print.h"
class HalFile : public Print {
 public:
  FILE* file = nullptr;
  bool initialized = false;
  ~HalFile() {
    if (file) close();
  }
  bool isOpen() const { return file; }
  explicit operator bool() const { return file; }
  void close() {
    assert(initialized);
    if (file) {
      std::fclose(file);
      file = nullptr;
    }
  }
  bool seek(uint32_t n) { return file && std::fseek(file, n, SEEK_SET) == 0; }
  uint32_t position() const { return file ? std::ftell(file) : 0; }
  uint32_t size() const {
    if (!file) return 0;
    auto at = std::ftell(file);
    std::fseek(file, 0, SEEK_END);
    auto n = std::ftell(file);
    std::fseek(file, at, SEEK_SET);
    return n;
  }
  uint64_t fileSize64() const { return size(); }
  bool available() const { return file && position() < size(); }
  int read(void* b, size_t n) { return file ? std::fread(b, 1, n, file) : -1; }
  size_t write(uint8_t b) override { return write(&b, 1); }
  size_t write(const uint8_t* b, size_t n) override { return file ? std::fwrite(b, 1, n, file) : 0; }
  size_t write(const void* b, size_t n) { return write(static_cast<const uint8_t*>(b), n); }
  void flush() {
    if (file) std::fflush(file);
  }
};
struct HostStorage {
  bool ensureDirectoryExists(const char* p) {
    std::filesystem::create_directories(p);
    return true;
  }
  bool exists(const char* p) { return std::filesystem::exists(p); }
  bool remove(const char* p) { return std::filesystem::remove(p); }
  bool openFileForRead(const char*, const std::string& p, HalFile& f) {
    if (f.isOpen()) f.close();
    f.initialized = true;
    f.file = std::fopen(p.c_str(), "rb");
    return !!f;
  }
  bool openFileForWrite(const char*, const std::string& p, HalFile& f) {
    if (f.isOpen()) f.close();
    f.initialized = true;
    std::filesystem::create_directories(std::filesystem::path(p).parent_path());
    f.file = std::fopen(p.c_str(), "wb+");
    return !!f;
  }
};
inline HostStorage Storage;

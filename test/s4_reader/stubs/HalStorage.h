#pragma once

// Host filesystem in the test runner's empty temp directory, not an in-memory ticket mock.
#include <cstdio>
#include <filesystem>

struct HalFile {
  std::FILE* fp = nullptr;
  ~HalFile() { if (fp) close(); }
  size_t write(const void* ptr, size_t n) { return std::fwrite(ptr, 1, n, fp); }
  int read(void* ptr, size_t n) { return int(std::fread(ptr, 1, n, fp)); }
  uint64_t fileSize64() {
    std::fseek(fp, 0, SEEK_END);
    const auto n = std::ftell(fp);
    std::rewind(fp);
    return n;
  }
  bool close() { const int rc = std::fclose(fp); fp = nullptr; return rc == 0; }
};
struct TestStorage {
  bool mounted = true, failRemove = false, failReplace = false;
  bool ready() { return mounted; }
  bool exists(const char* p) { return std::filesystem::exists(p + 1); }
  bool remove(const char* p) { return !failRemove && std::remove(p + 1) == 0; }
  bool replaceFile(const char* a, const char* b) { return !failReplace && std::rename(a + 1, b + 1) == 0; }
  bool openFileForWrite(const char*, const char* p, HalFile& f) { return mounted && (f.fp = std::fopen(p + 1, "wb")); }
  bool openFileForRead(const char*, const char* p, HalFile& f) { return mounted && (f.fp = std::fopen(p + 1, "rb")); }
};
inline TestStorage Storage;

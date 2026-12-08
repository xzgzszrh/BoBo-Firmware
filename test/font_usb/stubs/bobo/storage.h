#pragma once
// Stand-in for <bobo/storage.h>: FontInstaller.cpp links, the tests use only its name and format checks.
#include <cstddef>
#include <cstdint>
#include <string>

namespace bobo::storage {

class File {
 public:
  explicit operator bool() const { return false; }
  bool isOpen() const { return false; }
  bool isDirectory() const { return false; }
  File openNextFile() { return {}; }
  size_t getName(char* name, size_t size) { if (size) name[0] = '\0'; return 0; }
  int read(void*, size_t) { return 0; }
  size_t write(const uint8_t*, size_t) { return 0; }
  bool close() { return true; }
  size_t fileSize() { return 0; }
};

inline File open(const char*) { return {}; }
inline bool exists(const char*) { return false; }
inline bool mkdir(const char*, bool = true) { return false; }
inline bool remove(const char*) { return false; }
inline bool rename(const char*, const char*) { return false; }
inline bool replaceFile(const char*, const char*) { return false; }
inline bool removeDir(const char*) { return false; }
inline bool openFileForRead(const char*, const char*, File&) { return false; }
inline bool openFileForWrite(const char*, const char*, File&) { return false; }
inline bool readFileToString(const char*, const std::string&, size_t, std::string&) { return false; }

}  // namespace bobo::storage

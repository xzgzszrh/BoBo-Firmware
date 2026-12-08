#pragma once
// Host stand-in for the SD card (test/agent_glue): files in a map, atomic replace.
#include <cstddef>
#include <map>
#include <string>

enum class UsbDriveState { Unsupported, Mounted };

class HalFile {
 public:
  size_t write(const void* data, size_t size) {
    data_.append(static_cast<const char*>(data), size);
    return size;
  }
  bool close();
  std::string path_, data_;
};

struct FakeStorage {
  std::map<std::string, std::string> files;
  bool cardIn = true;
  bool ready() const { return cardIn; }
  UsbDriveState usbDriveState() const { return UsbDriveState::Unsupported; }
  bool exists(const char* path) const { return files.count(path) != 0; }
  bool readFileToString(const char*, const std::string& path, size_t maxBytes, std::string& out) const {
    const auto it = files.find(path);
    if (it == files.end() || it->second.size() > maxBytes) return false;
    out = it->second;
    return true;
  }
  bool remove(const char* path) { return files.erase(path) != 0; }
  bool rename(const char* from, const char* to) {
    const auto it = files.find(from);
    if (it == files.end()) return false;
    files[to] = it->second;
    files.erase(from);
    return true;
  }
  bool ensureDirectoryExists(const char*) { return true; }
  bool openFileForWrite(const char*, const std::string& path, HalFile& file) {
    file.path_ = path;
    file.data_.clear();
    return true;
  }
  bool replaceFile(const char* from, const char* to) { return rename(from, to); }
};
inline FakeStorage Storage;

inline bool HalFile::close() {
  Storage.files[path_] = data_;
  return true;
}

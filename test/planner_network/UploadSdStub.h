#pragma once
// In-memory SD card for the capsule upload suite (installed as HalStorage.h):
// the HalStorage/HalFile calls Planner, bobocloud::plannerUpload and
// voice::capsule make, with the same open/close/rename semantics they rely on.
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

class HalFile;

namespace sd {
inline std::recursive_mutex mutex;
inline std::map<std::string, std::shared_ptr<std::string>> files;
inline std::set<std::string> dirs{"/"};
inline std::atomic<bool> failOpenRead{false};

inline std::string parentOf(const std::string& path) {
  const auto slash = path.rfind('/');
  return slash == 0 || slash == std::string::npos ? "/" : path.substr(0, slash);
}
inline void put(const std::string& path, std::string data) {
  std::lock_guard<std::recursive_mutex> lock(mutex);
  files[path] = std::make_shared<std::string>(std::move(data));
}
inline void append(const std::string& path, const std::string& data) {
  std::lock_guard<std::recursive_mutex> lock(mutex);
  files.at(path)->append(data);
}
inline bool openPath(const std::string& path, HalFile& out);
}  // namespace sd

class HalFile {
 public:
  HalFile() = default;
  HalFile(HalFile&&) = default;
  HalFile& operator=(HalFile&&) = default;
  HalFile(const HalFile&) = delete;
  HalFile& operator=(const HalFile&) = delete;

  operator bool() const { return open_; }
  bool isOpen() const { return open_; }
  bool isDirectory() const { return open_ && directory_; }
  size_t getName(char* name, size_t len) {
    const std::string base = path_.substr(path_.rfind('/') + 1);
    if (!open_ || base.size() + 1 > len) return 0;
    std::memcpy(name, base.c_str(), base.size() + 1);
    return base.size();
  }
  size_t size() {
    std::lock_guard<std::recursive_mutex> lock(sd::mutex);
    return open_ && data_ ? data_->size() : 0;
  }
  size_t fileSize() { return size(); }
  int read(void* buf, size_t count) {
    std::lock_guard<std::recursive_mutex> lock(sd::mutex);
    if (!open_ || !data_) return -1;
    const size_t n = std::min(count, data_->size() - std::min(pos_, data_->size()));
    if (n) std::memcpy(buf, data_->data() + pos_, n);
    pos_ += n;
    return static_cast<int>(n);
  }
  bool seek(size_t pos) {
    std::lock_guard<std::recursive_mutex> lock(sd::mutex);
    if (!open_ || !data_ || pos > data_->size()) return false;
    pos_ = pos;
    return true;
  }
  size_t write(uint8_t b) { return write(&b, 1); }
  size_t write(const uint8_t* buf, size_t n) {
    std::lock_guard<std::recursive_mutex> lock(sd::mutex);
    if (!open_ || !data_) return 0;
    data_->append(reinterpret_cast<const char*>(buf), n);
    return n;
  }
  bool close() {
    open_ = false;
    data_.reset();
    return true;
  }
  HalFile openNextFile() {
    HalFile next;
    // Entries removed since the directory was opened are skipped, as on FAT.
    while (open_ && directory_ && index_ < entries_.size()) {
      const std::string path = (path_ == "/" ? "" : path_) + "/" + entries_[index_++];
      if (sd::openPath(path, next)) break;
    }
    return next;
  }

  bool open_ = false;
  bool directory_ = false;
  std::string path_;
  std::shared_ptr<std::string> data_;
  size_t pos_ = 0;
  std::vector<std::string> entries_;
  size_t index_ = 0;
};

inline bool sd::openPath(const std::string& path, HalFile& out) {
  std::lock_guard<std::recursive_mutex> lock(mutex);
  HalFile file;
  file.path_ = path;
  if (const auto found = files.find(path); found != files.end()) {
    file.data_ = found->second;
  } else if (dirs.count(path)) {
    file.directory_ = true;
    for (const auto& entry : files)
      if (parentOf(entry.first) == path) file.entries_.push_back(entry.first.substr(entry.first.rfind('/') + 1));
    for (const auto& dir : dirs)
      if (dir != "/" && dir != path && parentOf(dir) == path) file.entries_.push_back(dir.substr(dir.rfind('/') + 1));
  } else {
    return false;
  }
  file.open_ = true;
  out = std::move(file);
  return true;
}

struct TestStorage {
  using Lock = std::lock_guard<std::recursive_mutex>;
  HalFile open(const char* path, int = 0) {
    HalFile file;
    sd::openPath(path, file);
    return file;
  }
  bool openFileForRead(const char*, const char* path, HalFile& out) {
    HalFile file;
    if (sd::failOpenRead || !sd::openPath(path, file) || file.directory_) return false;
    out = std::move(file);
    return true;
  }
  bool openFileForRead(const char* module, const std::string& path, HalFile& out) {
    return openFileForRead(module, path.c_str(), out);
  }
  bool openFileForWrite(const char*, const std::string& path, HalFile& out) {
    Lock lock(sd::mutex);
    if (!sd::dirs.count(sd::parentOf(path))) return false;
    auto data = std::make_shared<std::string>();
    sd::files[path] = data;
    HalFile file;
    file.open_ = true;
    file.path_ = path;
    file.data_ = data;
    out = std::move(file);
    return true;
  }
  bool ensureDirectoryExists(const char* path) {
    Lock lock(sd::mutex);
    std::string dir;
    for (const char* p = path; *p; ++p) {
      if (*p == '/' && !dir.empty()) sd::dirs.insert(dir);
      dir.push_back(*p);
    }
    sd::dirs.insert(dir);
    return true;
  }
  bool mkdir(const char* path, bool = true) { return ensureDirectoryExists(path); }
  bool exists(const char* path) {
    Lock lock(sd::mutex);
    return sd::files.count(path) || sd::dirs.count(path);
  }
  bool remove(const char* path) {
    Lock lock(sd::mutex);
    return sd::files.erase(path) > 0;
  }
  bool rename(const char* from, const char* to) {
    Lock lock(sd::mutex);
    const auto found = sd::files.find(from);
    if (found == sd::files.end() || sd::files.count(to) || !sd::dirs.count(sd::parentOf(to))) return false;
    sd::files[to] = found->second;
    sd::files.erase(from);
    return true;
  }
  bool replaceFile(const char* tmpPath, const char* path) {
    Lock lock(sd::mutex);
    const auto found = sd::files.find(tmpPath);
    if (found == sd::files.end()) return false;
    sd::files[path] = found->second;
    sd::files.erase(tmpPath);
    return true;
  }
  bool readFileToString(const char*, const std::string& path, size_t cap, std::string& out) {
    Lock lock(sd::mutex);
    const auto found = sd::files.find(path);
    if (found == sd::files.end() || found->second->empty() || found->second->size() > cap) return false;
    out = *found->second;
    return true;
  }
};
inline TestStorage Storage;

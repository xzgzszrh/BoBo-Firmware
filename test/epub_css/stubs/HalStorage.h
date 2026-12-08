#pragma once

// Host card for the Epub tests: card paths ("/books/a.epub") live under a temporary directory, read and
// written through stdio. Counts the opens of each path so a test can prove what a load touched.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <system_error>

#include "Print.h"

class HalFile : public Print {
 public:
  HalFile() = default;
  ~HalFile() override { close(); }
  HalFile(const HalFile&) = delete;
  HalFile& operator=(const HalFile&) = delete;
  HalFile(HalFile&& other) noexcept : file_(other.file_) { other.file_ = nullptr; }
  HalFile& operator=(HalFile&& other) noexcept {
    close();
    file_ = other.file_;
    other.file_ = nullptr;
    return *this;
  }

  bool openPath(const std::string& hostPath, const char* mode) {
    close();
    file_ = std::fopen(hostPath.c_str(), mode);
    return file_ != nullptr;
  }
  int read(void* buffer, size_t count) { return file_ ? static_cast<int>(std::fread(buffer, 1, count, file_)) : -1; }
  int read() {
    uint8_t b;
    return read(&b, 1) == 1 ? b : -1;
  }
  size_t write(const void* buffer, size_t count) { return file_ ? std::fwrite(buffer, 1, count, file_) : 0; }
  size_t write(const uint8_t* buffer, size_t count) override {
    return write(static_cast<const void*>(buffer), count);
  }
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  void flush() {
    if (file_) std::fflush(file_);
  }
  bool close() {
    if (!file_) return false;
    const bool ok = std::fclose(file_) == 0;
    file_ = nullptr;
    return ok;
  }
  bool isOpen() const { return file_ != nullptr; }
  explicit operator bool() const { return isOpen(); }
  size_t position() const { return file_ ? static_cast<size_t>(std::ftell(file_)) : 0; }
  size_t size() const {
    if (!file_) return 0;
    const long offset = std::ftell(file_);
    std::fseek(file_, 0, SEEK_END);
    const long end = std::ftell(file_);
    std::fseek(file_, offset, SEEK_SET);
    return end > 0 ? static_cast<size_t>(end) : 0;
  }
  size_t fileSize() const { return size(); }
  uint64_t fileSize64() const { return size(); }
  int available() const { return file_ ? static_cast<int>(size() - position()) : 0; }
  bool seek(size_t offset) { return file_ && std::fseek(file_, static_cast<long>(offset), SEEK_SET) == 0; }
  bool seekSet(size_t offset) { return seek(offset); }
  bool seekCur(int64_t offset) { return file_ && std::fseek(file_, static_cast<long>(offset), SEEK_CUR) == 0; }

 private:
  std::FILE* file_ = nullptr;
};

class HalStorage {
 public:
  static HalStorage& getInstance() {
    static HalStorage instance;
    return instance;
  }

  std::string root = (std::filesystem::temp_directory_path() / "bobo-epub-test").string();
  std::map<std::string, int> opens;

  std::string host(const std::string& path) const { return root + path; }

  bool openFileForRead(const char*, const std::string& path, HalFile& file) {
    opens[path]++;
    return file.openPath(host(path), "rb");
  }
  bool openFileForWrite(const char*, const std::string& path, HalFile& file) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(host(path)).parent_path(), ec);
    return file.openPath(host(path), "wb+");  // O_RDWR, as on the card: a build reads its pages back
  }
  bool exists(const char* path) const { return std::filesystem::exists(host(path)); }
  bool mkdir(const char* path, bool = true) {
    std::error_code ec;
    std::filesystem::create_directories(host(path), ec);
    return !ec;
  }
  bool ensureDirectoryExists(const char* path) { return mkdir(path); }
  bool remove(const char* path) {
    std::error_code ec;
    return std::filesystem::remove(host(path), ec);
  }
  bool rename(const char* from, const char* to) {
    if (std::filesystem::exists(host(to))) return false;
    std::error_code ec;
    std::filesystem::rename(host(from), host(to), ec);
    return !ec;
  }
  bool removeDir(const char* path) {
    std::error_code ec;
    std::filesystem::remove_all(host(path), ec);
    return !ec;
  }
};

#define Storage HalStorage::getInstance()

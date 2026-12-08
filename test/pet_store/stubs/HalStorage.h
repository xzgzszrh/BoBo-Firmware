#pragma once
// POSIX host backing files in the runner's temporary cwd. Rename follows
// SdFat's no-overwrite rule. The injected failures do not undo partial IO.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>
namespace host {
namespace fs = std::filesystem;
inline fs::path disk(const std::string& path) { return fs::path(path).relative_path(); }
inline int shortWrite = -1;  // selected write call (header/rows/CRC)
inline bool shortRead = false, failClose = false, failPublish = false, failRotate = false, failRemove = false;
inline unsigned writes = 0;
inline void (*onStaged)() = nullptr;
}  // namespace host

enum class UsbDriveState { Unsupported, Connected };
struct HalFile {
  FILE* fp = nullptr;
  bool writer = false;
  HalFile() = default;
  HalFile(const HalFile&) = delete;
  HalFile& operator=(const HalFile&) = delete;
  ~HalFile() {
    if (fp) std::fclose(fp);
  }
  bool isDirectory() const { return false; }
  size_t position() { return std::ftell(fp); }
  uint64_t fileSize64() {
    auto pos = std::ftell(fp);
    std::fseek(fp, 0, SEEK_END);
    auto size = std::ftell(fp);
    std::fseek(fp, pos, SEEK_SET);
    return size;
  }
  int read(void* p, size_t len) { return static_cast<int>(std::fread(p, 1, len - (len && host::shortRead), fp)); }
  size_t write(const void* p, size_t len) {
    ++host::writes;
    if (host::shortWrite >= 0 && host::shortWrite-- == 0 && len) --len;
    return std::fwrite(p, 1, len, fp);
  }
  bool close() {
    const bool ok = std::fclose(std::exchange(fp, nullptr)) == 0;
    if (writer && host::onStaged) std::exchange(host::onStaged, nullptr)();
    return ok && !(writer && host::failClose);
  }
};
struct HostStorage {
  bool mounted = true;
  UsbDriveState usb = UsbDriveState::Unsupported;
  bool ready() { return mounted; }
  UsbDriveState usbDriveState() { return usb; }
  bool exists(const char* path) { return host::fs::exists(host::disk(path)); }
  bool ensureDirectoryExists(const char* path) {
    const auto dir = host::disk(path);
    return host::fs::is_directory(dir) || host::fs::create_directories(dir);
  }
  bool remove(const char* path) { return !host::failRemove && host::fs::remove(host::disk(path)); }
  bool rename(const char* src, const char* dst) {
    const auto from = host::disk(src), to = host::disk(dst);
    if ((host::failPublish && from.extension() == ".tmp") || (host::failRotate && from.extension() == ".bin") ||
        host::fs::exists(to))
      return false;
    std::error_code ec;
    host::fs::rename(from, to, ec);
    return !ec;
  }
  bool openFileForRead(const char*, const std::string& path, HalFile& f) {
    f.fp = std::fopen(host::disk(path).c_str(), "rb");
    return f.fp != nullptr;
  }
  bool openFileForWrite(const char*, const std::string& path, HalFile& f) {
    f.writer = true;
    f.fp = std::fopen(host::disk(path).c_str(), "wb");
    return f.fp != nullptr;
  }
};
inline HostStorage Storage;

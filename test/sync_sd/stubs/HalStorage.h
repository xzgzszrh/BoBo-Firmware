#pragma once

// Linux host only. Paths name entries on a private mkdtemp card, never on the host root.
// POSIX file contents survive reopening; this does not model SD controller caches or FAT power loss.
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <utility>

using oflag_t = int;

namespace sdhost {
namespace fs = std::filesystem;
inline fs::path root;
inline bool mounted = false;

enum class Op { None, ReadError, ShortRead, WriteLimit, ReadClose, WriteClose, CreateCollision, ExistsMiss };
struct Fault {
  Op op = Op::None;
  fs::path path;
  size_t left = 0;  // cumulative write budget; short writes really change the file
  size_t hits = 0;
  bool matches(Op which, const fs::path& p) const { return op == which && p == path; }
};
inline Fault fault;
inline fs::path local(const char* name) {
  const fs::path p(name);
  if (root.empty() || !p.is_absolute() || std::find(p.begin(), p.end(), "..") != p.end())
    throw std::runtime_error("invalid test SD path: " + p.string());
  return root / p.relative_path();
}
}  // namespace sdhost

class HalFile {
  friend class HalStorage;
  int fd_ = -1;
  sdhost::fs::path path_;
  bool read_ = false, wrote_ = false;
  HalFile(int fd, sdhost::fs::path p) : fd_(fd), path_(std::move(p)) {}

 public:
  HalFile() = default;
  ~HalFile() { if (fd_ >= 0) ::close(fd_); }
  HalFile(const HalFile&) = delete;
  HalFile& operator=(const HalFile&) = delete;
  HalFile(HalFile&& other) noexcept { *this = std::move(other); }
  HalFile& operator=(HalFile&& other) noexcept {
    if (this != &other) {
      if (fd_ >= 0) ::close(fd_);
      fd_ = std::exchange(other.fd_, -1);
      path_ = std::move(other.path_);
      read_ = other.read_;
      wrote_ = other.wrote_;
    }
    return *this;
  }
  operator bool() const { return fd_ >= 0; }
  bool isDirectory() const {
    struct stat st{};
    return !::fstat(fd_, &st) && S_ISDIR(st.st_mode);
  }
  uint64_t fileSize64() {
    struct stat st{};
    return ::fstat(fd_, &st) ? 0 : static_cast<uint64_t>(st.st_size);
  }
  size_t fileSize() { return static_cast<uint32_t>(fileSize64()); }  // emulate narrow size_t on ESP
  bool seekSet(size_t pos) { return pos <= fileSize64() && ::lseek(fd_, pos, SEEK_SET) >= 0; }
  int read(void* out, size_t n) {
    using namespace sdhost;
    read_ = true;
    if (fault.matches(Op::ReadError, path_)) { ++fault.hits; return -1; }
    if (fault.matches(Op::ShortRead, path_) && n) { ++fault.hits; n /= 2; }
    return static_cast<int>(::read(fd_, out, n));
  }
  size_t write(const void* src, size_t n) {
    using namespace sdhost;
    // Never pass the synthetic SIZE_MAX bounds probe to a host syscall on a regression.
    if (n == SIZE_MAX) throw std::runtime_error("unchecked SIZE_MAX write reached HAL");
    wrote_ = true;
    if (fault.matches(Op::WriteLimit, path_)) {
      ++fault.hits;
      n = std::min(n, fault.left);
      fault.left -= n;
    }
    const auto done = ::write(fd_, src, n);
    return done < 0 ? 0 : static_cast<size_t>(done);
  }
  size_t write(const uint8_t* src, size_t n) { return write(static_cast<const void*>(src), n); }
  bool close() {
    using namespace sdhost;
    const bool ok = fd_ >= 0 && ::close(std::exchange(fd_, -1)) == 0;
    if ((read_ && fault.matches(Op::ReadClose, path_)) || (wrote_ && fault.matches(Op::WriteClose, path_))) {
      ++fault.hits;
      return false;  // bytes may already have landed despite a reported error
    }
    return ok;
  }
};

class HalStorage {
 public:
  static HalStorage& getInstance() { static HalStorage s; return s; }
  bool ready() const { return sdhost::mounted; }
  bool exists(const char* path) {
    const auto p = sdhost::local(path);
    auto& f = sdhost::fault;
    if (f.matches(sdhost::Op::ExistsMiss, p)) { ++f.hits; return false; }
    return ready() && sdhost::fs::exists(p);
  }
  bool mkdir(const char* path, bool parents = true) {
    if (!ready()) return false;
    const auto p = sdhost::local(path);
    std::error_code ec;
    // For the non-recursive call EEXIST is failure, even if this is a directory.
    return parents ? sdhost::fs::create_directories(p, ec) : sdhost::fs::create_directory(p, ec);
  }
  bool ensureDirectoryExists(const char* path) {
    const auto p = sdhost::local(path);
    return ready() && (sdhost::fs::is_directory(p) || mkdir(path));
  }
  HalFile open(const char* path, oflag_t flags = O_RDONLY) {
    if (!ready()) return {};
    const auto p = sdhost::local(path);
    auto& f = sdhost::fault;
    if ((flags & O_CREAT) && f.matches(sdhost::Op::CreateCollision, p) && !f.hits++) {
      const int fd = ::open(p.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
      if (fd < 0 || ::write(fd, "winner", 6) != 6 || ::close(fd)) throw std::runtime_error("collision setup");
    }
    return HalFile(::open(p.c_str(), flags, 0600), p);
  }
};
#define Storage HalStorage::getInstance()

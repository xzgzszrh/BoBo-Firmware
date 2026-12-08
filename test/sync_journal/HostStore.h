#pragma once

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <string>

#include "SyncJournal.h"

// POSIX host reference port (single writer, trusted private test directory). NOT linked on ESP.
namespace sync_test {
namespace fs = std::filesystem;
using namespace bobosync;
struct Fd {
  int fd;
  explicit Fd(int v = -1) : fd(v) {}
  ~Fd() {
    if (fd >= 0) close(fd);
  }
  Fd(const Fd&) = delete;
};
inline bool barrier(const fs::path& p) {
  Fd f(::open(p.c_str(), O_RDONLY));
  return f.fd >= 0 && fsync(f.fd) == 0;
}
inline bool replace(const fs::path& path, const void* data, size_t n) {
  const std::string tmp = path.string() + ".tmp";
  Fd f(::open(tmp.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0600));
  return f.fd >= 0 && write(f.fd, data, n) == static_cast<ssize_t>(n) && !fsync(f.fd) &&
         !rename(tmp.c_str(), path.c_str()) && barrier(path.parent_path());
}
struct HostStore : Store {
  fs::path root, dir;
  Fd ring;
  enum Fault { None, ShortPayload, Flush, OldMeta, NewMeta } fault = None;
  size_t writes = 0;
  explicit HostStore(const fs::path& r) : root(r) { fs::create_directories(root); }
  Result open(const char* owner, void* meta, size_t n) override {
    dir = root / owner;
    std::error_code ec;
    const bool fresh = fs::create_directory(dir, ec);
    if (ec || (fresh && !barrier(root))) return Result::Io;
    if (ring.fd >= 0) close(ring.fd);
    ring.fd = ::open((dir / "ring").c_str(), O_RDWR | (fresh ? O_CREAT | O_EXCL : 0), 0600);
    if (ring.fd < 0) return Result::Io;
    if (fresh) return Result::Empty;
    Fd f(::open((dir / "meta").c_str(), O_RDONLY));
    char extra;
    if (f.fd < 0 || ::read(f.fd, meta, n) != static_cast<ssize_t>(n) || ::read(f.fd, &extra, 1) != 0)
      return Result::Corrupt;
    return Result::Ok;
  }
  bool readAt(uint32_t off, void* out, size_t n) override {
    return pread(ring.fd, out, n, off) == static_cast<ssize_t>(n);
  }
  bool writeAt(uint32_t off, const void* src, size_t n) override {
    ++writes;
    if (fault == ShortPayload && n > 8) {
      fault = None;
      if (pwrite(ring.fd, src, n / 2, off) != static_cast<ssize_t>(n / 2)) std::abort();
      return false;
    }
    return pwrite(ring.fd, src, n, off) == static_cast<ssize_t>(n);
  }
  bool flush() override {
    if (fault == Flush) {
      fault = None;
      return false;
    }
    return fsync(ring.fd) == 0;
  }
  bool replaceMeta(const void* meta, size_t n) override {
    if (fault == OldMeta) {
      fault = None;
      return false;
    }
    const bool ok = replace(dir / "meta", meta, n);
    if (fault == NewMeta) {
      fault = None;
      return false;
    }
    return ok;
  }
};
}  // namespace sync_test

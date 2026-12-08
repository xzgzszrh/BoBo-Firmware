// Read-only TF card access for ELF apps (bobo_sd_*, app-sdk/include/bobo_app.h).
// Handles are small table slots; the app task is the only caller, and
// ElfAppActivity closes what is left open when the app stops.
#include <bobo/storage.h>
#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <SdPaths.h>
#include <strings.h>

#include <cstring>

#include "ElfHost.h"
#include "network/ProtectedPaths.h"

namespace apps::elfhost {
namespace {

constexpr int kMaxFiles = 8;
constexpr int kMaxDirs = 4;
constexpr int kDirBase = 100;  // dir handles: kDirBase + 1 .. kDirBase + kMaxDirs
constexpr size_t kMaxPath = 255;

bobo::storage::File files[kMaxFiles];
bobo::storage::File dirs[kMaxDirs];
bool dirIsRoot[kMaxDirs] = {};

bobo::storage::File* fileSlot(const int handle) {
  return handle >= 1 && handle <= kMaxFiles && files[handle - 1].isOpen() ? &files[handle - 1] : nullptr;
}

int dirIndex(const int handle) {
  const int i = handle - kDirBase - 1;
  return i >= 0 && i < kMaxDirs && dirs[i].isOpen() ? i : -1;
}

// The first path part names system storage (case-insensitive, FAT is): the
// data folder, the one it replaced, or an 8.3 alias (BOBO~1), which no name
// check maps back to its long name. SdFat skips leading spaces and drops
// trailing dots and spaces when it opens a name, so the name it opens is compared.
bool privateRoot(const char* part, const size_t len) {
  const char* first = part;
  const char* last = part + len;
  while (first < last && *first == ' ') ++first;
  while (last > first && (last[-1] == '.' || last[-1] == ' ')) --last;
  const size_t n = static_cast<size_t>(last - first);
  for (const char* dir : {sdpaths::kDataDir, sdpaths::kLegacyDataDir}) {
    const char* name = dir + 1;  // without the leading '/'
    if (n == strlen(name) && strncasecmp(first, name, n) == 0) return true;
  }
  return protectedpaths::isShortAlias(first, last);
}

}  // namespace

bool cardPath(const char* path, std::string& out) {
  if (!path || path[0] != '/') return false;
  const size_t len = strlen(path);
  if (len > kMaxPath) return false;
  out.clear();
  out.reserve(len);
  const char* p = path;
  bool first = true;
  while (*p) {
    while (*p == '/') ++p;  // "//" and a trailing "/" collapse
    if (!*p) break;
    const char* part = p;
    while (*p && *p != '/') {
      const unsigned char c = static_cast<unsigned char>(*p);
      if (c < 0x20 || c == 0x7f || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
          c == '>' || c == '|')
        return false;
      ++p;
    }
    const size_t n = static_cast<size_t>(p - part);
    if ((n == 1 && part[0] == '.') || (n == 2 && part[0] == '.' && part[1] == '.')) return false;
    if (first && privateRoot(part, n)) return false;
    first = false;
    out += '/';
    out.append(part, n);
  }
  if (out.empty()) out = "/";
  return true;
}

int sdOpen(const char* path) {
  std::string resolved;
  if (!cardPath(path, resolved) || resolved == "/") return -1;
  for (int i = 0; i < kMaxFiles; ++i) {
    if (files[i].isOpen()) continue;
    bobo::storage::File file = bobo::storage::open(resolved.c_str(), O_RDONLY);
    if (!file || file.isDirectory()) return -1;
    files[i] = std::move(file);
    return i + 1;
  }
  LOG_ERR("ELFSD", "too many open files");
  return -1;
}

int sdRead(const int handle, void* buf, const size_t size) {
  bobo::storage::File* file = fileSlot(handle);
  if (!file || !buf) return -1;
  if (!size) return 0;
  const int n = file->read(buf, size);
  return n < 0 ? -1 : n;
}

bool sdSeek(const int handle, const uint32_t offset) {
  bobo::storage::File* file = fileSlot(handle);
  return file && offset <= file->fileSize() && file->seek(offset);
}

int32_t sdSize(const int handle) {
  bobo::storage::File* file = fileSlot(handle);
  return file ? static_cast<int32_t>(file->fileSize()) : -1;
}

void sdClose(const int handle) {
  if (bobo::storage::File* file = fileSlot(handle)) file->close();
}

int sdDirOpen(const char* path) {
  std::string resolved;
  if (!cardPath(path, resolved)) return -1;
  for (int i = 0; i < kMaxDirs; ++i) {
    if (dirs[i].isOpen()) continue;
    bobo::storage::File dir = bobo::storage::open(resolved.c_str(), O_RDONLY);
    if (!dir || !dir.isDirectory()) return -1;
    dirs[i] = std::move(dir);
    dirIsRoot[i] = resolved == "/";
    return kDirBase + i + 1;
  }
  LOG_ERR("ELFSD", "too many open folders");
  return -1;
}

bool sdDirNext(const int handle, bobo_sd_entry_t* entry) {
  const int i = dirIndex(handle);
  if (i < 0 || !entry) return false;
  for (;;) {
    bobo::storage::File next = dirs[i].openNextFile();
    if (!next) return false;
    char name[BOBO_SD_NAME_MAX];
    name[0] = '\0';
    const size_t n = next.getName(name, sizeof(name));
    const bool isDir = next.isDirectory();
    const uint32_t size = isDir ? 0 : static_cast<uint32_t>(next.fileSize());
    next.close();
    if (n == 0 || !name[0] || strlen(name) >= sizeof(name) - 1) continue;  // empty or possibly cut short
    if (dirIsRoot[i] && privateRoot(name, strlen(name))) continue;
    entry->size = size;
    entry->is_dir = isDir;
    memcpy(entry->name, name, strlen(name) + 1);
    return true;
  }
}

void sdDirClose(const int handle) {
  const int i = dirIndex(handle);
  if (i >= 0) dirs[i].close();
}

void sdCloseAll() {
  for (auto& file : files)
    if (file.isOpen()) file.close();
  for (auto& dir : dirs)
    if (dir.isOpen()) dir.close();
}

}  // namespace apps::elfhost

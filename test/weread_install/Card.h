#pragma once
// Host HAL: the generated synthetic card under the test temp dir. Deliberately no access to absolute OS paths.
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <memory>
#include <vector>
#include <fcntl.h>
#include <Arduino.h>
namespace bobo::storage {
namespace osfs = std::filesystem;
inline int calls;
inline bool mounted = true;
inline std::string fail;
inline bool fault(const std::string& op) { ++calls; return fail == op || !mounted; }
inline osfs::path host(const std::string& path) {
  assert(path.starts_with('/') && path.find("/../") == path.npos && path.find('\\') == path.npos);
  return osfs::path("card") / path.substr(1);
}
struct File {
  std::string p;
  std::shared_ptr<FILE> fp;
  std::shared_ptr<std::vector<std::string>> entries;
  size_t i = 0;
  explicit operator bool() const { return fp || entries; }
  bool isOpen() const { return bool(*this); }
  bool isDirectory() const { return bool(entries); }
  int read(void* out, size_t n) { return fp ? fread(out, 1, n, fp.get()) : 0; }
  size_t write(const void* in, size_t n) { return fp && !fault("write:" + p) ? fwrite(in, 1, n, fp.get()) : 0; }
  bool close() { fp.reset(); entries.reset(); return !fault("close:" + p); }
  void flush() { fflush(fp.get()); }
  size_t fileSize64() const { return osfs::file_size(host(p)); }
  size_t fileSize() const { return fileSize64(); }
  size_t size() const { return fileSize64(); }
  size_t position() const { return ftell(fp.get()); }
  bool seek(size_t n) { return fseek(fp.get(), n, SEEK_SET) == 0; }
  bool seek64(size_t n) { return seek(n); }
  size_t getName(char* b, size_t n) { auto leaf = host(p).filename().string(); snprintf(b, n, "%s", leaf.c_str()); return leaf.size(); }
  File openNextFile();
};
inline bool ready() { ++calls; return mounted; }
inline bool exists(const char* p) { ++calls; return mounted && osfs::exists(host(p)); }
inline bool mkdir(const char* p) { return !fault(std::string("mkdir:") + p) && (osfs::create_directories(host(p)) || osfs::is_directory(host(p))); }
inline bool ensureDirectoryExists(const char* p) { return mkdir(p); }
inline File open(const char* p, int flags = O_RDONLY) {
  File f;
  if (fault(std::string("open:") + p) || !exists(p)) return f;
  f.p = p;
  if (osfs::is_directory(host(p))) {
    f.entries = std::make_shared<std::vector<std::string>>();
    for (auto&& e : osfs::directory_iterator(host(p))) f.entries->push_back(f.p + '/' + e.path().filename().string());
  } else if (auto* h = fopen(host(p).c_str(), flags == O_RDONLY ? "rb" : "rb+")) f.fp.reset(h, fclose);
  return f;
}
inline File File::openNextFile() { return entries && i < entries->size() ? open((*entries)[i++].c_str()) : File{}; }
inline bool openFileForRead(const char*, const std::string& path, File& f) { f = open(path.c_str()); return f.fp != nullptr; }
inline bool openFileForWrite(const char*, const std::string& path, File& f) {
  f = {}; f.p = path;
  if (fault("create:" + path)) return false;
  if (auto* h = fopen(host(path).c_str(), "wb")) f.fp.reset(h, fclose);
  return bool(f.fp);
}
inline bool rename(const char* a, const char* b) {
  if (fault(std::string("rename:") + b) || exists(b) || !exists(a)) return false;
  osfs::rename(host(a), host(b)); return true;
}
inline bool remove(const char* p) { return !fault(std::string("remove:") + p) && !osfs::is_directory(host(p)) && osfs::remove(host(p)); }
inline bool removeDir(const char* p) { return !fault(std::string("tree:") + p) && osfs::is_directory(host(p)) && osfs::remove_all(host(p)) != 0; }
inline bool rmdir(const char* p) { return osfs::is_empty(host(p)) && osfs::remove(host(p)); }
inline bool readFileToString(const char*, const std::string& path, size_t cap, std::string& out) {
  File f;
  if (!openFileForRead("test", path, f) || f.size() > cap) return false;
  out.resize(f.size()); return f.read(out.data(), out.size()) == int(out.size());
}
inline String readFile(const char* p) { std::string s; readFileToString("test", p, 1024*1024, s); return String(s); }
inline bool writeFile(const char* p, const String& text) { File f; return openFileForWrite("test", p, f) && f.write(text.data(), text.size()) == text.size() && f.close(); }
}  // namespace bobo::storage

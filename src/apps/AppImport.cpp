#include "AppImport.h"

#include <ArduinoJson.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <SdPaths.h>
#include <ZipFile.h>
#include <bobo/mem.h>
#include <esp_rom_crc.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <new>

#include "AppGrants.h"
#include "AppRegistry.h"
#include "ElfHost.h"
#include "ReaderEngines.h"
#include "util/PsramJson.h"

namespace apps::import {
namespace {

// The rest of the store's limits (PLATFORM_LIMITS) and the device's own.
constexpr size_t kManifestCap = 8 * 1024;  // AppRegistry kManifestCap
constexpr size_t kUiCap = 64 * 1024;
constexpr size_t kMcpCap = 32 * 1024;
constexpr size_t kIconCap = 1024;
constexpr size_t kMaxDataFiles = 16;
constexpr size_t kMaxDevicePath = 64;
constexpr size_t kMaxZipEntries = 200;
constexpr uint32_t kMaxUnzippedBytes = 8 * 1024 * 1024;
constexpr size_t kMaxProblems = 4;
constexpr size_t kCopyChunk = 4096;

#if CONFIG_IDF_TARGET_ESP32S3
constexpr uint16_t kMachine = 94;  // EM_XTENSA
constexpr const char* kTarget = "s3";
constexpr int kIconPx = 40;
// Relocation types lib/elf_loader/src/arch/esp_elf_xtensa.c applies (app-sdk/tools/elfcheck.py RELOC_OK).
constexpr uint8_t kRelocOk[] = {0, 2, 3, 4, 5};  // R_XTENSA_NONE: harmless (the store warns)
#else
constexpr uint16_t kMachine = 243;  // EM_RISCV
constexpr const char* kTarget = "s31";
constexpr int kIconPx = 56;
constexpr uint8_t kRelocOk[] = {0, 1, 3, 5};
#endif

uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

bool endsWithNoCase(const std::string& s, const char* suffix) {
  const size_t n = strlen(suffix);
  if (s.size() < n) return false;
  for (size_t i = 0; i < n; ++i)
    if (tolower(static_cast<unsigned char>(s[s.size() - n + i])) != tolower(static_cast<unsigned char>(suffix[i])))
      return false;
  return true;
}

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
  return s;
}

// One path segment as the store accepts it (layout.ts DEVICE_SEGMENT).
bool segmentOk(const std::string& s) {
  if (s.empty() || !isalnum(static_cast<unsigned char>(s[0]))) return false;
  for (const char c : s)
    if (!isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '_' && c != '-') return false;
  return s.find("..") == std::string::npos;
}

// The store slug: [a-z0-9][a-z0-9-]{1,38}[a-z0-9], and not a reserved id.
bool storeId(const std::string& id) {
  if (id.size() < 3 || id.size() > 40 || id.front() == '-' || id.back() == '-') return false;
  for (const char c : id)
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
  return validId(id.c_str());
}

bool semver(const char* v) {
  int parts = 0;
  const char* p = v;
  while (*p) {
    if (!isdigit(static_cast<unsigned char>(*p))) return false;
    while (isdigit(static_cast<unsigned char>(*p))) ++p;
    ++parts;
    if (*p == '.') {
      ++p;
      if (!*p) return false;
    } else if (*p) {
      return false;
    }
  }
  return parts == 3;
}

void* psramAlloc(size_t size) {
  void* p = bobo::mem::alloc(size ? size : 1, bobo::mem::Psram | bobo::mem::Byte);
  return p ? p : malloc(size ? size : 1);
}

struct Freer {
  void operator()(uint8_t* p) const { free(p); }
};
using Buffer = std::unique_ptr<uint8_t, Freer>;

// Counts and CRCs what a zip entry inflates to while it is written out.
class CheckedSink final : public Print {
 public:
  explicit CheckedSink(bobo::storage::File& file) : file_(file) {}
  size_t write(uint8_t b) override { return write(&b, 1); }
  size_t write(const uint8_t* buf, size_t len) override {
    const size_t n = file_.write(buf, len);
    crc_ = esp_rom_crc32_le(crc_, buf, n);
    bytes_ += n;
    return n;
  }
  uint32_t crc() const { return crc_; }
  uint32_t bytes() const { return bytes_; }

 private:
  bobo::storage::File& file_;
  uint32_t crc_ = 0;
  uint32_t bytes_ = 0;
};

struct SourceFile {
  std::string rel;  // path in the package (root folder stripped)
  uint32_t size = 0;
  uint32_t crc = 0;
};

// A package's files: a zip or a folder on the card.
class Source {
 public:
  virtual ~Source() = default;
  virtual bool open(std::string& problem) = 0;
  // The whole file in PSRAM (freed with free()), at most `cap` bytes.
  virtual Buffer read(const SourceFile& f, size_t cap) = 0;
  virtual bool copy(const SourceFile& f, const std::string& dest) = 0;
  const SourceFile* find(const std::string& rel) const {
    for (const auto& f : files)
      if (f.rel == rel) return &f;
    return nullptr;
  }
  std::vector<SourceFile> files;
  uint32_t bytes = 0;  // the package on the card
};

bool ignoredName(const std::string& name) {
  if (name.empty() || name.back() == '/') return true;  // folders
  if (name.rfind("__MACOSX/", 0) == 0) return true;
  const size_t slash = name.rfind('/');
  const std::string base = slash == std::string::npos ? name : name.substr(slash + 1);
  return base == ".DS_Store" || base.rfind("._", 0) == 0 || base == "Thumbs.db" || base == "desktop.ini";
}

bool unsafePath(const std::string& name) {
  return name[0] == '/' || name.find("..") != std::string::npos || name.find('\\') != std::string::npos ||
         name.find(':') != std::string::npos;
}

// Drops the one folder a whole package may sit in (like the store's stripRoot).
std::string commonRoot(const std::vector<SourceFile>& files) {
  if (files.empty()) return {};
  const size_t slash = files[0].rel.find('/');
  if (slash == std::string::npos) return {};
  const std::string root = files[0].rel.substr(0, slash + 1);
  for (const auto& f : files)
    if (f.rel.compare(0, root.size(), root) != 0) return {};
  return root;
}

class ZipSource final : public Source {
 public:
  explicit ZipSource(std::string path) : path_(std::move(path)), zip_(path_) {}

  bool open(std::string& problem) override {
    bobo::storage::File f;
    if (bobo::storage::openFileForRead("IMPORT", path_, f)) {
      bytes = static_cast<uint32_t>(f.fileSize());
      f.close();
    }
    std::vector<SourceFile> all;
    bool unsafe = false;
    std::string firstUnsafe;
    const bool listed = zip_.enumerateFileEntries([&](std::string_view path, uint32_t crc, uint32_t) {
      std::string name(path);
      if (ignoredName(name)) return;
      if (unsafePath(name)) {
        if (!unsafe) firstUnsafe = name;
        unsafe = true;
        return;
      }
      all.push_back(SourceFile{std::move(name), 0, crc});
    });
    if (!listed || !zip_.loadAllFileStatSlims()) {
      problem = tr(STR_IMPORT_ERR_ZIP);
      return false;
    }
    if (unsafe) {
      char text[160];
      snprintf(text, sizeof(text), tr(STR_IMPORT_ERR_PATH_FMT), firstUnsafe.c_str());
      problem = text;
      return false;
    }
    uint64_t total = 0;
    for (auto& f : all) {
      size_t size = 0;
      if (!zip_.getInflatedFileSize(f.rel.c_str(), &size)) {
        problem = tr(STR_IMPORT_ERR_ZIP);
        return false;
      }
      f.size = static_cast<uint32_t>(size);
      total += size;
    }
    if (all.size() > kMaxZipEntries || total > kMaxUnzippedBytes) {
      problem = tr(STR_IMPORT_ERR_TOO_MANY);
      return false;
    }
    prefix_ = commonRoot(all);
    for (auto& f : all) {
      SourceFile out = f;
      out.rel = f.rel.substr(prefix_.size());
      files.push_back(std::move(out));
    }
    return true;
  }

  Buffer read(const SourceFile& f, const size_t cap) override {
    if (f.size > cap) return nullptr;
    size_t size = 0;
    return Buffer(zip_.readFileToMemory((prefix_ + f.rel).c_str(), &size, true));
  }

  bool copy(const SourceFile& f, const std::string& dest) override {
    bobo::storage::File out;
    if (!bobo::storage::openFileForWrite("IMPORT", dest, out)) return false;
    CheckedSink sink(out);
    const bool ok = zip_.readFileToStream((prefix_ + f.rel).c_str(), sink, kCopyChunk);
    out.close();
    if (!ok || sink.bytes() != f.size || sink.crc() != f.crc) {
      LOG_ERR("IMPORT", "%s: %s (%u/%u bytes, crc %08x/%08x)", path_.c_str(), f.rel.c_str(),
              static_cast<unsigned>(sink.bytes()), static_cast<unsigned>(f.size), static_cast<unsigned>(sink.crc()),
              static_cast<unsigned>(f.crc));
      return false;
    }
    return true;
  }

 private:
  std::string path_;  // before zip_: ZipFile keeps a reference to it
  ZipFile zip_;
  std::string prefix_;
};

class FolderSource final : public Source {
 public:
  explicit FolderSource(std::string path) : path_(std::move(path)) {}

  bool open(std::string& problem) override {
    walk("", 0);
    if (files.size() > kMaxZipEntries || bytes > kMaxUnzippedBytes) {
      problem = tr(STR_IMPORT_ERR_TOO_MANY);
      return false;
    }
    return true;
  }

  Buffer read(const SourceFile& f, const size_t cap) override {
    if (f.size > cap) return nullptr;
    bobo::storage::File in;
    if (!bobo::storage::openFileForRead("IMPORT", path_ + "/" + f.rel, in)) return nullptr;
    Buffer data(static_cast<uint8_t*>(psramAlloc(f.size + 1)));
    size_t got = 0;
    while (data && got < f.size) {
      const int n = in.read(data.get() + got, f.size - got);
      if (n <= 0) break;
      got += static_cast<size_t>(n);
    }
    in.close();
    if (!data || got != f.size) return nullptr;
    data.get()[f.size] = 0;
    return data;
  }

  bool copy(const SourceFile& f, const std::string& dest) override {
    bobo::storage::File in;
    bobo::storage::File out;
    if (!bobo::storage::openFileForRead("IMPORT", path_ + "/" + f.rel, in)) return false;
    if (!bobo::storage::openFileForWrite("IMPORT", dest, out)) {
      in.close();
      return false;
    }
    Buffer chunk(static_cast<uint8_t*>(psramAlloc(kCopyChunk)));
    uint32_t done = 0;
    bool ok = static_cast<bool>(chunk);
    while (ok && done < f.size) {
      const int n = in.read(chunk.get(), kCopyChunk);
      if (n <= 0) break;
      ok = out.write(chunk.get(), static_cast<size_t>(n)) == static_cast<size_t>(n);
      done += static_cast<uint32_t>(n);
    }
    in.close();
    out.close();
    return ok && done == f.size;
  }

 private:
  void walk(const std::string& rel, const int depth) {
    bobo::storage::File dir = bobo::storage::open((rel.empty() ? path_ : path_ + "/" + rel).c_str());
    if (!dir || !dir.isDirectory()) return;
    for (bobo::storage::File entry = dir.openNextFile(); entry && files.size() <= kMaxZipEntries; entry = dir.openNextFile()) {
      char name[96];
      if (entry.getName(name, sizeof(name)) == 0 || name[0] == '.') continue;
      const std::string child = rel.empty() ? std::string(name) : rel + "/" + name;
      if (entry.isDirectory()) {
        // The store layout is at most elf/<target>/app.elf and files/<dir>/<file> deep.
        if (depth < 2 && strcmp(name, "user") != 0) walk(child, depth + 1);
        continue;
      }
      if (ignoredName(child)) continue;
      const uint32_t size = static_cast<uint32_t>(entry.fileSize());
      files.push_back(SourceFile{child, size, 0});
      bytes += size;
    }
    dir.close();
  }

  std::string path_;
};

std::unique_ptr<Source> makeSource(const std::string& path, const bool zip) {
  if (zip) return std::unique_ptr<Source>(new (std::nothrow) ZipSource(path));
  return std::unique_ptr<Source>(new (std::nothrow) FolderSource(path));
}

struct Delivery {
  const SourceFile* from;
  std::string to;  // path in the installed folder
};

class Checker {
 public:
  Checker(Source& src, Package& pkg) : src_(src), pkg_(pkg) {}

  void fail(const char* text) {
    if (pkg_.problems.size() < kMaxProblems) pkg_.problems.emplace_back(text);
  }
  void failf(const char* fmt, const char* a) {
    char text[200];
    snprintf(text, sizeof(text), fmt, a);
    fail(text);
  }
  void failf(const char* fmt, int a, int b) {
    char text[200];
    snprintf(text, sizeof(text), fmt, a, b);
    fail(text);
  }

  // Fills pkg_ and the files this board installs; pkg_.problems says why not.
  void run(std::vector<Delivery>& out) {
    const SourceFile* manifestFile = src_.find("app.json");
    if (!manifestFile) {
      fail(tr(STR_IMPORT_ERR_NO_MANIFEST));
      return;
    }
    JsonDocument manifest(psramJson());
    {
      Buffer text = src_.read(*manifestFile, kManifestCap);
      if (!text || deserializeJson(manifest, reinterpret_cast<const char*>(text.get()), manifestFile->size) ||
          !manifest.is<JsonObjectConst>()) {
        fail(tr(STR_IMPORT_ERR_MANIFEST));
        return;
      }
    }
    pkg_.id = manifest["id"] | "";
    pkg_.name = manifest["name"] | "";
    pkg_.nameEn = manifest["name_en"] | "";
    pkg_.version = manifest["version"] | "";
    if (!storeId(pkg_.id)) failf(tr(STR_IMPORT_ERR_ID_FMT), pkg_.id.c_str());
    if (!semver(pkg_.version.c_str())) fail(tr(STR_IMPORT_ERR_VERSION));
    JsonVariantConst api = manifest["api"];
    pkg_.api = api.isNull() ? 1 : (api.is<int>() ? api.as<int>() : 0);
    if (pkg_.api < 1) fail(tr(STR_IMPORT_ERR_MANIFEST));
    else if (pkg_.api > kApiLevel) failf(tr(STR_IMPORT_ERR_API_FMT), pkg_.api, kApiLevel);
    if (manifest["cloud_only"] | false) fail(tr(STR_IMPORT_ERR_CLOUD_ONLY));
    // API 8: what the app asks for (granted when the user installs it), and the install rules
    // for permission names and the reading-engine block.
    {
      perms::Declared declared;
      perms::classify(manifest["permissions"], declared);
      pkg_.permissions.clear();
      perms::describe(declared, pkg_.permissions);
      std::string why;
      if (pkg_.api >= 8 && !declared.unknown.empty())
        failf(tr(STR_IMPORT_ERR_PERMISSION_FMT), declared.unknown.front().c_str());
      else if (!apps::manifest::check(manifest, why))
        failf(tr(STR_IMPORT_ERR_MANIFEST_FMT), why.c_str());
    }

    // A store package (bobo pack) or an install folder (build.py dist/<target>/<id>/).
    bool storeLayout = false;
    for (const auto& f : src_.files)
      if (f.rel.rfind("elf/", 0) == 0 || f.rel.rfind("files/", 0) == 0 || f.rel.rfind("icon-", 0) == 0)
        storeLayout = true;

    add(out, "app.json", "app.json");
    const std::string ui = manifest["ui"] | "";
    checkUi(out, ui);
    checkMcp(out, !std::string(manifest["mcp"] | "").empty());
    const bool wantsElf = !std::string(manifest["elf"] | "").empty();
    // API7.md §1: "runtime" names the loader; an unknown one is refused, never
    // installed as something else. A light app is main.lua only.
    const std::string runtime = manifest["runtime"] | "";
    if (!runtime.empty() && runtime != "lua" && runtime != "elf" && runtime != "ui")
      failf(tr(STR_IMPORT_ERR_RUNTIME_FMT), runtime.c_str());
    if (runtime == "lua") {
      if (wantsElf || !ui.empty()) failf(tr(STR_IMPORT_ERR_RUNTIME_FMT), "lua + elf/ui");
      checkLua(out);
    }
    if (storeLayout) {
      if (const SourceFile* icon = src_.find(iconName())) checkIcon(out, *icon);
      if (wantsElf) checkElf(out, src_.find(std::string("elf/") + kTarget + "/app.elf"));
      checkDataFiles(out, ui, true);
    } else {
      if (const SourceFile* icon = src_.find("icon.bin")) checkIcon(out, *icon);
      if (wantsElf) checkElf(out, src_.find("app.elf"));
      checkDataFiles(out, ui, false);
    }

    for (const auto& d : out) pkg_.installBytes += d.from->size;
    pkg_.fileCount = static_cast<uint16_t>(out.size());
    if (pkg_.installBytes > kMaxInstallBytes) {
      char size[24];
      snprintf(size, sizeof(size), "%.1f MB", pkg_.installBytes / (1024.0 * 1024.0));
      failf(tr(STR_IMPORT_ERR_SIZE_FMT), size);
    }
    if (pkg_.zip && pkg_.packageBytes > kMaxPackageBytes) {
      char size[24];
      snprintf(size, sizeof(size), "%.1f MB", pkg_.packageBytes / (1024.0 * 1024.0));
      failf(tr(STR_IMPORT_ERR_SIZE_FMT), size);
    }
  }

 private:
  static std::string iconName() { return "icon-" + std::to_string(kIconPx) + ".bin"; }

  bool add(std::vector<Delivery>& out, const std::string& from, const std::string& to) {
    const SourceFile* f = src_.find(from);
    if (!f) return false;
    for (const auto& d : out)
      if (lower(d.to) == lower(to)) return false;
    out.push_back(Delivery{f, to});
    return true;
  }

  bool jsonFile(const SourceFile& f, const size_t cap) {
    Buffer text = src_.read(f, cap);
    if (!text) return false;
    JsonDocument doc(psramJson());
    return !deserializeJson(doc, reinterpret_cast<const char*>(text.get()), f.size,
                            DeserializationOption::NestingLimit(24)) &&
           doc.is<JsonObjectConst>() && (doc["schema"].isNull() || (doc["schema"] | 0) == 1);
  }

  void checkUi(std::vector<Delivery>& out, const std::string& ui) {
    if (ui.empty()) {
      add(out, "ui.json", "ui.json");  // an old package that ships ui.json without naming it
      return;
    }
    if (!segmentOk(ui) || ui.size() > kMaxDevicePath) {
      failf(tr(STR_IMPORT_ERR_UI_FMT), ui.c_str());
      return;
    }
    const SourceFile* f = src_.find(ui);
    if (!f || !jsonFile(*f, kUiCap)) {
      failf(tr(STR_IMPORT_ERR_UI_FMT), ui.c_str());
      return;
    }
    pkg_.hasUi = true;
    add(out, ui, ui);
  }

  void checkMcp(std::vector<Delivery>& out, const bool declared) {
    const SourceFile* f = src_.find("mcp.json");
    if (!f) {
      if (declared) fail(tr(STR_IMPORT_ERR_MCP));
      return;
    }
    if (!jsonFile(*f, kMcpCap)) {
      fail(tr(STR_IMPORT_ERR_MCP));
      return;
    }
    pkg_.hasMcp = true;
    add(out, "mcp.json", "mcp.json");
  }

  // BOBOICN1 + u16 w + u16 h + rows: the launcher size of this board (build.py icon_bin).
  void checkIcon(std::vector<Delivery>& out, const SourceFile& f) {
    Buffer data = src_.read(f, kIconCap);
    const uint8_t* d = data.get();
    const bool good = d && f.size >= 12 && memcmp(d, "BOBOICN1", 8) == 0 && rd16(d + 8) == kIconPx &&
                      rd16(d + 10) == kIconPx && f.size == 12u + kIconPx * ((kIconPx + 7) / 8);
    if (!good) {
      failf(tr(STR_IMPORT_ERR_ICON_FMT), f.rel.c_str());
      return;
    }
    pkg_.hasIcon = true;
    add(out, f.rel, "icon.bin");
  }

  // main.lua at the package root (both layouts): 1..65536 bytes of source
  // text, no NUL, no precompiled chunk.
  void checkLua(std::vector<Delivery>& out) {
    const SourceFile* f = src_.find("main.lua");
    if (!f || f->size == 0 || f->size > 64 * 1024) {
      failf(tr(STR_IMPORT_ERR_LUA_FMT), f ? "1..65536 B" : "main.lua?");
      return;
    }
    Buffer text = src_.read(*f, 64 * 1024);
    if (!text) {
      failf(tr(STR_IMPORT_ERR_LUA_FMT), "unreadable");
      return;
    }
    if (memchr(text.get(), 0, f->size) || (f->size >= 4 && memcmp(text.get(), "\x1bLua", 4) == 0)) {
      failf(tr(STR_IMPORT_ERR_LUA_FMT), "not Lua source text");
      return;
    }
    pkg_.hasLua = true;
    add(out, f->rel, "main.lua");
  }

  void checkElf(std::vector<Delivery>& out, const SourceFile* f) {
    if (!f) {
      failf(tr(STR_IMPORT_ERR_NO_ELF_FMT), kTarget);
      return;
    }
    pkg_.elfBytes = f->size;
    if (f->size > kMaxElfBytes) {
      failf(tr(STR_IMPORT_ERR_ELF_FMT), "app.elf > 512 KB");
      return;
    }
    Buffer image = src_.read(*f, kMaxElfBytes);
    if (!image) {
      failf(tr(STR_IMPORT_ERR_ELF_FMT), "unreadable");
      return;
    }
    std::string why;
    std::string symbol;
    const int needs = elfVerdict(image.get(), f->size, why, symbol);
    if (!symbol.empty()) {
      failf(tr(STR_IMPORT_ERR_SYMBOL_FMT), symbol.c_str());
      return;
    }
    if (!why.empty()) {
      failf(tr(STR_IMPORT_ERR_ELF_FMT), why.c_str());
      return;
    }
    pkg_.elfApi = needs;
    if (needs > kApiLevel)
      failf(tr(STR_IMPORT_ERR_API_FMT), needs, kApiLevel);
    else if (needs > pkg_.api)
      failf(tr(STR_IMPORT_ERR_ELF_API_FMT), needs, pkg_.api);
    pkg_.hasElf = true;
    add(out, f->rel, "app.elf");
  }

  // files/<rel> (store layout) or the other files of an install folder: at
  // most one folder deep, 64 characters, safe segments, never one of the
  // folder's own files (layout.ts dataFilePath, build.py data_files).
  void checkDataFiles(std::vector<Delivery>& out, const std::string& ui, const bool storeLayout) {
    static const char* const kSystem[] = {"app.json", "app.elf",   "mcp.json",      "icon.bin",
                                          "state.json", "main.lua", "mcp-tools.json"};
    size_t count = 0;
    for (const auto& f : src_.files) {
      std::string rel;
      if (storeLayout) {
        if (f.rel.rfind("files/", 0) != 0) continue;  // README, sources, icon.png...: not installed
        rel = f.rel.substr(6);
      } else {
        // An install folder holds only what build.py put there; sources that
        // came along by mistake (an app's source folder) are not data.
        const std::string low = lower(f.rel);
        bool known = low == "ui.json" || low == lower(ui) || low == "icon.png" || low.rfind("src/", 0) == 0 ||
                     low.rfind("dist/", 0) == 0 || endsWithNoCase(low, ".md") || endsWithNoCase(low, ".c") ||
                     endsWithNoCase(low, ".h");
        for (const char* s : kSystem) known = known || low == s;
        if (known) continue;
        rel = f.rel;
      }
      const size_t slash = rel.find('/');
      const bool deep = slash != std::string::npos && rel.find('/', slash + 1) != std::string::npos;
      const bool segments = segmentOk(slash == std::string::npos ? rel : rel.substr(0, slash)) &&
                            (slash == std::string::npos || segmentOk(rel.substr(slash + 1)));
      const std::string low = lower(rel);
      bool reserved = low == lower(ui) || low.rfind("user/", 0) == 0 || low.rfind(".new-", 0) == 0;
      for (const char* s : kSystem) reserved = reserved || low == s;
      if (rel.empty() || deep || rel.size() > kMaxDevicePath || !segments || reserved) {
        failf(tr(STR_IMPORT_ERR_FILES_FMT), f.rel.c_str());
        continue;
      }
      if (++count > kMaxDataFiles) {
        failf(tr(STR_IMPORT_ERR_FILES_FMT), "> 16");
        return;
      }
      add(out, f.rel, rel);
    }
  }

  // The device loader's view of an app.elf (app-sdk/tools/elfcheck.py, in the
  // order the load fails): header for this CPU, section table, relocation
  // types, imports against the export table. Returns the highest API level
  // among the imports; `why` / `symbol` say what is wrong.
  static int elfVerdict(const uint8_t* d, const size_t n, std::string& why, std::string& symbol) {
    char text[96];
    if (n < 52 || memcmp(d, "\x7f" "ELF", 4) != 0) {
      why = "not an ELF file";
      return 0;
    }
    if (d[4] != 1 || d[5] != 1) {
      why = "not a 32-bit little-endian ELF";
      return 0;
    }
    const uint16_t type = rd16(d + 16);
    const uint16_t machine = rd16(d + 18);
    const uint32_t flags = rd32(d + 36);
    const uint32_t shoff = rd32(d + 32);
    const uint16_t shentsize = rd16(d + 46);
    const uint16_t shnum = rd16(d + 48);
    const uint16_t shstrndx = rd16(d + 50);
    if (machine != kMachine) {
      snprintf(text, sizeof(text), "e_machine %u, this board needs a --target %s build", machine, kTarget);
      why = text;
      return 0;
    }
    if (kMachine == 243 && (flags & 0x6) != 0x2) {
      why = "not built for the ilp32f float ABI";
      return 0;
    }
    if (type != 3) {
      why = "not a shared object (ET_DYN)";
      return 0;
    }
    if (shentsize != 40 || shnum == 0 || shstrndx >= shnum || shoff > n || static_cast<size_t>(shnum) * 40 > n - shoff) {
      why = "section headers outside the file";
      return 0;
    }
    struct Sec {
      uint32_t type, off, size, link;
    };
    std::vector<Sec> secs(shnum);
    for (unsigned i = 0; i < shnum; ++i) {
      const uint8_t* h = d + shoff + 40 * i;
      secs[i] = Sec{rd32(h + 4), rd32(h + 16), rd32(h + 20), rd32(h + 24)};
      if (secs[i].type != 8 /* NOBITS */ && (secs[i].off > n || secs[i].size > n - secs[i].off)) {
        why = "a section lies outside the file";
        return 0;
      }
    }
    for (const auto& s : secs) {
      if (s.type != 4 /* SHT_RELA */) continue;
      for (uint32_t i = 0; i + 12 <= s.size; i += 12) {
        const uint8_t rel = static_cast<uint8_t>(rd32(d + s.off + i + 4) & 0xFF);
        if (std::find(std::begin(kRelocOk), std::end(kRelocOk), rel) == std::end(kRelocOk)) {
          snprintf(text, sizeof(text), "relocation type %u the loader cannot apply (non-PIC code)", rel);
          why = text;
          return 0;
        }
      }
    }
    int needs = 1;
    for (const auto& s : secs) {
      if (s.type != 11 /* SHT_DYNSYM */ || s.link >= shnum) continue;
      const Sec& strtab = secs[s.link];
      if (strtab.type == 8 /* NOBITS: not in the file */) {
        why = "a symbol table without its strings";
        return 0;
      }
      for (uint32_t i = 0; i + 16 <= s.size; i += 16) {
        const uint8_t* sym = d + s.off + i;
        const uint32_t name = rd32(sym);
        if (rd16(sym + 14) != 0 || name == 0) continue;  // defined, or the null symbol
        if (name >= strtab.size) {
          why = "a symbol name lies outside its table";
          return 0;
        }
        const char* start = reinterpret_cast<const char*>(d + strtab.off + name);
        const size_t room = strtab.size - name;
        const size_t len = strnlen(start, room);
        if (len == room) {
          why = "a symbol name lies outside its table";
          return 0;
        }
        const std::string imported(start, len);
        const int level = elfhost::exportedSymbolApi(imported.c_str());
        if (level == 0) {
          symbol = imported;
          return 0;
        }
        needs = std::max(needs, level);
      }
    }
    return needs;
  }

  Source& src_;
  Package& pkg_;
};

bool examine(Source& src, Package& pkg, std::vector<Delivery>& out) {
  std::string problem;
  if (!src.open(problem)) {
    pkg.problems.push_back(problem);
    return false;
  }
  pkg.packageBytes = src.bytes;
  Checker(src, pkg).run(out);
  return pkg.ok();
}

void parentDirs(const std::string& root, const std::string& rel) {
  const size_t slash = rel.rfind('/');
  if (slash != std::string::npos) bobo::storage::ensureDirectoryExists((root + "/" + rel.substr(0, slash)).c_str());
}

}  // namespace

const char* Package::label() const {
  if (!nameEn.empty() && !I18N.isChinese()) return nameEn.c_str();
  if (!name.empty()) return name.c_str();
  if (!id.empty()) return id.c_str();
  return file.c_str();
}

bool inspect(const std::string& path, const bool zip, Package& out) {
  out = Package{};
  out.path = path;
  const size_t slash = path.rfind('/');
  out.file = slash == std::string::npos ? path : path.substr(slash + 1);
  out.zip = zip;
  auto src = makeSource(path, zip);
  if (!src) {
    out.problems.emplace_back(tr(STR_MEMORY_ERROR));
    return false;
  }
  std::vector<Delivery> files;
  return examine(*src, out, files);
}

std::vector<Package> scan() {
  std::vector<Package> out;
  bobo::storage::File dir = bobo::storage::open(sdpaths::kAppImportDir);
  if (!dir || !dir.isDirectory()) return out;
  std::vector<std::pair<std::string, bool>> names;  // name, zip
  for (bobo::storage::File entry = dir.openNextFile(); entry && names.size() < kMaxPackages * 2; entry = dir.openNextFile()) {
    char name[96];
    if (entry.getName(name, sizeof(name)) == 0 || name[0] == '.') continue;
    const std::string n(name);
    if (entry.isDirectory())
      names.emplace_back(n, false);
    else if (endsWithNoCase(n, ".zip"))
      names.emplace_back(n, true);
  }
  dir.close();
  std::sort(names.begin(), names.end());
  for (const auto& [name, zip] : names) {
    if (out.size() >= kMaxPackages) break;
    Package pkg;
    inspect(std::string(sdpaths::kAppImportDir) + "/" + name, zip, pkg);
    out.push_back(std::move(pkg));
  }
  LOG_INF("IMPORT", "%u package(s) in %s", static_cast<unsigned>(out.size()), sdpaths::kAppImportDir);
  return out;
}

bool install(const Package& pkg, std::string& error, const Progress& progress) {
  const auto generation = readerInstallGeneration();
  error = tr(STR_IMPORT_FAILED);
  auto src = makeSource(pkg.path, pkg.zip);
  if (!src) return false;
  Package fresh;
  fresh.path = pkg.path;
  fresh.file = pkg.file;
  fresh.zip = pkg.zip;
  std::vector<Delivery> files;
  if (!examine(*src, fresh, files)) {  // changed on the card since it was listed
    if (!fresh.problems.empty()) error = fresh.problems.front();
    return false;
  }
  const std::string staging = std::string(sdpaths::kAppsDir) + "/.imp-" + fresh.id;
  bobo::storage::ensureDirectoryExists(sdpaths::kAppsDir);
  if (bobo::storage::exists(staging.c_str())) bobo::storage::removeDir(staging.c_str());
  if (!bobo::storage::ensureDirectoryExists(staging.c_str())) return false;
  uint32_t done = 0;
  for (const auto& d : files) {
    parentDirs(staging, d.to);
    if (!src->copy(*d.from, staging + "/" + d.to)) {
      LOG_ERR("IMPORT", "%s: copying %s failed", fresh.file.c_str(), d.from->rel.c_str());
      bobo::storage::removeDir(staging.c_str());
      return false;
    }
    done += d.from->size;
    if (progress) progress(done, fresh.installBytes);
  }
  std::string why;
  if (!installStaged(fresh.id, staging, "import", why, generation)) {
    LOG_ERR("IMPORT", "%s: %s", fresh.id.c_str(), why.c_str());
    bobo::storage::removeDir(staging.c_str());
    return false;
  }
  LOG_INF("IMPORT", "installed %s %s from %s (%u files, %u bytes)", fresh.id.c_str(), fresh.version.c_str(),
          fresh.file.c_str(), static_cast<unsigned>(files.size()), static_cast<unsigned>(done));
  error.clear();
  return true;
}

bool removePackage(const Package& pkg) {
  if (pkg.path.rfind(std::string(sdpaths::kAppImportDir) + "/", 0) != 0) return false;
  return pkg.zip ? bobo::storage::remove(pkg.path.c_str()) : bobo::storage::removeDir(pkg.path.c_str());
}

bool validPackageName(const char* name) {
  const size_t len = name ? strlen(name) : 0;
  if (len < 5 || len > 64 || name[0] == '.' || !endsWithNoCase(name, ".zip")) return false;
  for (size_t i = 0; i < len; ++i) {
    const char c = name[i];
    if (!isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '_' && c != '-') return false;
  }
  return strstr(name, "..") == nullptr;
}

std::string packagePath(const char* name) { return std::string(sdpaths::kAppImportDir) + "/" + name; }

}  // namespace apps::import

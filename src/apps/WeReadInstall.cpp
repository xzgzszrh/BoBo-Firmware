#include "WeReadInstall.h"

#if defined(BOBO_LITE) && BOBO_LITE
namespace weread {
bool installed() { return false; }
bool validPackageAt(const std::string&) { return false; }
void refreshInstalled() {}
void migrateInstall() {}
bool uninstall() { return false; }
bool removalPending() { return false; }
const char* bundledAppJson() { return nullptr; }
uint32_t bundledSize() { return 0; }
bool stageBundled(const std::string&) { return false; }
}  // namespace weread
#else
#include <SdPaths.h>
#include <bobo/storage.h>
#include <WeReadPackage.generated.h>

#include <algorithm>
#include <cstring>
#include <atomic>
#include <string_view>

#include "AppFolderSwap.h"
#include "WeReadInstallData.h"
#include "reading/WeReadLegacyExport.h"

namespace weread {
namespace {
namespace fs = bobo::storage;
using reading::wereadExport::bookId;
using reading::wereadExport::generatedLegacyId;
using reading::wereadExport::legacyPath;
constexpr char kDecided[] = BOBO_SD_DATA_DIR "/.weread-migration-v1";
constexpr char kRemoving[] = BOBO_SD_DATA_DIR "/.weread-uninstall";
constexpr char kStage[] = BOBO_SD_DATA_DIR "/apps/.wr-migrate";
constexpr char kMaps[] = BOBO_SD_WEREAD_DIR "/paths";
std::atomic<bool> enabled{false};

std::string packageDir() { return std::string(sdpaths::kAppsDir) + '/' + kPackageId; }

bool unlink(const std::string& path, bool tree = false) {
  return !fs::exists(path.c_str()) || (tree ? fs::removeDir(path.c_str()) : fs::remove(path.c_str()));
}
bool write(const std::string& path, const char* bytes, size_t size) {
  fs::File f;
  return fs::openFileForWrite("WRINST", path, f) && f.write(bytes, size) == size && f.close();
}
// Only the rename commits a decision. An interrupted write never creates a final marker.
bool mark(const std::string& path) {
  if (fs::exists(path.c_str())) return true;
  const auto tmp = path + ".tmp";
  return fs::ensureDirectoryExists(sdpaths::kDataDir) && write(tmp, "1\n", 2) && fs::rename(tmp.c_str(), path.c_str());
}

template <typename Visitor>
bool entries(const char* path, Visitor visit) {
  if (!fs::exists(path)) return true;
  auto dir = fs::open(path);
  if (!dir || !dir.isDirectory()) return false;
  for (auto f = dir.openNextFile(); f; f = dir.openNextFile()) {
    char name[256]{};
    const size_t n = f.getName(name, sizeof(name));
    if (!n || n >= sizeof(name) || std::string_view(name, n).find_first_of("/\\") != std::string_view::npos) return false;
    const bool folder = f.isDirectory();
    f.close();
    if (!visit(std::string(name, n), folder)) return false;
  }
  return true;
}

bool removeDerived(const std::string& path) {
  const auto thumb = sdpaths::kThumbPrefix + std::to_string(std::hash<std::string>{}(path)) + ".bmp";
  return unlink(sdpaths::epubCacheDir(path), true) && unlink(thumb) && data::forgetBook(path);
}

bool cleanPrivateReference(const std::string& path) {
  // A missing private descriptor still has a known path in recent/resume state.
  constexpr std::string_view prefix = BOBO_SD_WEREAD_DIR "/", suffix = "/reader.bobo";
  const std::string_view view(path);
  if (!view.starts_with(prefix) || !view.ends_with(suffix) || view.size() <= prefix.size() + suffix.size()) return true;
  return !bookId(view.substr(prefix.size(), view.size() - prefix.size() - suffix.size())) || removeDerived(path);
}

enum class Mode { Evidence, CleanDerived, DeleteLegacy };
struct Scan {
  Mode mode;
  bool found = false;

  bool book(const std::string& path, const std::string& id, bool legacy) {
    // The public directory belongs to the user. Even a valid old mapping or a matching shelf
    // title does not authorize deleting a file which has since been replaced by a local EPUB.
    if (legacy && !legacyPath(path, id)) return true;
    if (mode == Mode::DeleteLegacy) return !legacy || unlink(path);
    if (mode == Mode::Evidence) {
      if (!found && fs::exists(path.c_str())) found = data::downloaded(path, legacy ? nullptr : id.c_str());
      return true;
    }
    // Erase derived state BEFORE erasing its source of identity. Retry can rediscover exactly
    // the same hashes even after a failure in the middle. Never walk the shared epub_/thumb_ pool.
    return removeDerived(path);
  }

  bool run() {
    if (mode == Mode::CleanDerived && !data::visitReferences(cleanPrivateReference)) return false;
    // Private descriptors also identify their caches after a download was deleted.
    if (!entries(sdpaths::kWeReadDir, [&](const std::string& id, bool folder) {
          return !folder || !bookId(id) || id == "reading" || id == "paths" ||
                 book(std::string(sdpaths::kWeReadDir) + '/' + id + "/reader.bobo", id, false);
        })) return false;
    if (found) return true;
    // Missing public downloads have no header left. Only the writer's hash-named mapping
    // (never a title guessed from the shelf) can identify their leftover caches and recents.
    if (mode == Mode::CleanDerived && !entries(kMaps, [&](const std::string& name, bool folder) {
          if (folder || !name.ends_with(".map")) return true;
          const auto map = std::string(kMaps) + '/' + name;
          std::string record;
          auto f = fs::open(map.c_str());
          if (!f) return false;
          if (f.size() == 0 || f.size() > 768) return true;  // corrupt private metadata
          record.resize(f.size());
          if (f.read(record.data(), record.size()) != static_cast<int>(record.size())) return false;
          const auto lf = record.find('\n');
          if (lf == record.npos) return true;
          const auto id = record.substr(0, lf), path = record.substr(lf + 1);
          return !legacyPath(path, id) || name != std::to_string(std::hash<std::string>{}(path)) + ".map" ||
                 fs::exists(path.c_str()) || book(path, id, true);
        })) return false;
    return entries("/WeRead", [&](const std::string& name, bool folder) {
      if (found || folder || !name.ends_with(".epub") || name.find('-') == name.npos) return true;
      const auto path = "/WeRead/" + name;
      std::string id;
      if (!generatedLegacyId(path, id)) return false;
      return id.empty() || !legacyPath(path, id) || book(path, id, true);
    });
  }
};

// No .source: just like a store install. Neither a partial write nor a crash can publish half
// a package. Never replace an existing package, its state.json or user/ in the migration.
bool publish() {
  if (!fs::ensureDirectoryExists(sdpaths::kAppsDir) || !unlink(kStage, true) || !fs::mkdir(kStage)) return false;
  return write(std::string(kStage) + "/app.json", kAppJson, sizeof(kAppJson) - 1) &&
         write(std::string(kStage) + "/mcp.json", kMcpJson, sizeof(kMcpJson) - 1) && validPackageAt(kStage) &&
         fs::rename(kStage, packageDir().c_str());
}
}  // namespace

bool installed() { return enabled.load(); }
bool validPackageAt(const std::string& dir) {
  return fs::ready() && !fs::exists(kRemoving) && data::packageValid(dir);
}
void refreshInstalled() { enabled.store(validPackageAt(packageDir())); }

void migrateInstall() {
  enabled.store(false);
  if (!fs::ready()) return;
  if (fs::exists(kRemoving)) {
    uninstall();  // boot retry, with the shared stores already loaded
    return;
  }
  if (fs::exists(packageDir().c_str())) {
    refreshInstalled();
    if (installed()) mark(kDecided);
    return;
  }
  if (fs::exists(kDecided)) return;
  Scan scan{Mode::Evidence};
  const bool login = data::signedIn();
  if (!login && !scan.run()) return;
  if (login || scan.found) {
    if (!publish()) return;  // no decision marker: next boot retries
    enabled.store(true);
  }
  mark(kDecided);
}

bool uninstall() {
  if (!fs::ready() || !mark(kRemoving)) return false;
  enabled.store(false);  // disable background work and manual installs before touching the account
  if (!data::quiesce() || !mark(kDecided)) return false;
  Scan derived{Mode::CleanDerived}, books{Mode::DeleteLegacy};
  if (!derived.run() || !data::clearAccount() || !books.run()) return false;
  if (!unlink("/weread_session.json") || !unlink(BOBO_SD_DATA_DIR "/weread_session.json") ||
      !unlink(sdpaths::kWeReadDir, true) || !unlink(kStage, true) || !unlink(packageDir(), true)) return false;
  // After a confirmed uninstall, an interrupted update must not restore this account on reinstall.
  const std::string root = sdpaths::kAppsDir;
  if (!unlink(apps::swapReadyPath(root, kPackageId), true)) return false;
  for (int mask = 0; mask < apps::kSwapBackupCount; ++mask) {
    if (!unlink(apps::swapBackupPath(root, kPackageId, mask), true)) return false;
  }
  // Last commit. Until this succeeds neither reboot migration nor an explicit install may revive it.
  return fs::ready() && fs::remove(kRemoving);
}

bool removalPending() { return fs::ready() && fs::exists(kRemoving); }

const char* bundledAppJson() { return kAppJson; }

uint32_t bundledSize() { return static_cast<uint32_t>(sizeof(kAppJson) - 1 + sizeof(kMcpJson) - 1); }

bool stageBundled(const std::string& dir) {
  return fs::ensureDirectoryExists(dir.c_str()) && write(dir + "/app.json", kAppJson, sizeof(kAppJson) - 1) &&
         write(dir + "/mcp.json", kMcpJson, sizeof(kMcpJson) - 1);
}
}  // namespace weread
#endif

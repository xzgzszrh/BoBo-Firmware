// datadir::runOnCard() and the reinstall notice file: DataDirMigration.cpp's
// Ops over HalStorage.
#include <ArduinoJson.h>
#include <bobo/storage.h>
#include <bobo/log.h>
#include <cstddef>
#include <utility>
#include <Memory.h>
#include <SdPaths.h>

#include <string>
#include <vector>

#include "DataDirMigration.h"

namespace datadir {
namespace {

constexpr size_t kTextCap = 64 * 1024;     // recent.json, state.json, the 画报 state
constexpr size_t kManifestCap = 8 * 1024;  // an app.json (apps::readManifest's cap)
constexpr size_t kNoticeCap = 16 * 1024;   // 32 apps at most, one short line each
// An entry name: the names the move looks for (book ids, app ids, bookmark files of
// downloaded books) are ASCII and short; a longer one is skipped.
constexpr size_t kNameCap = 256;

bool noticeWaiting = false;

bool cardExists(void*, const char* path) { return bobo::storage::exists(path); }

bool cardRename(void*, const char* from, const char* to) { return bobo::storage::rename(from, to); }

bool cardRemove(void*, const char* path) { return !bobo::storage::exists(path) || bobo::storage::remove(path); }

bool cardRemoveTree(void*, const char* path) { return bobo::storage::removeDir(path); }

bool cardList(void*, const char* dir, const bool dirsOnly, std::vector<std::string>& names) {
  bobo::storage::File folder = bobo::storage::open(dir);
  if (!folder || !folder.isDirectory()) return false;
  // On the heap for the few listings of the one start that moves the folder, not in .bss for good.
  auto name = makeUniqueNoThrow<char[]>(kNameCap);
  if (!name) {
    LOG_ERR("MIGR", "OOM: %u bytes", static_cast<unsigned>(kNameCap));
    return false;
  }
  for (bobo::storage::File entry = folder.openNextFile(); entry; entry = folder.openNextFile()) {
    if (dirsOnly && !entry.isDirectory()) continue;
    if (entry.getName(name.get(), kNameCap) == 0) continue;
    names.emplace_back(name.get());
  }
  return true;
}

bool cardRead(void*, const char* path, std::string& out) {
  return bobo::storage::exists(path) && bobo::storage::readFileToString("MIGR", path, kTextCap, out);
}

// Written beside the file and swapped in, so a power cut leaves the old or the new copy.
bool cardWrite(void*, const char* path, const std::string& text) {
  const std::string tmp = std::string(path) + ".tmp";
  bobo::storage::File file;
  if (!bobo::storage::openFileForWrite("MIGR", tmp, file)) return false;
  const bool written = file.write(text.data(), text.size()) == text.size();
  file.close();
  if (!written) {
    bobo::storage::remove(tmp.c_str());
    return false;
  }
  return bobo::storage::replaceFile(tmp.c_str(), path);
}

// One field of a notice line: no tabs or line breaks.
std::string field(const char* text) {
  std::string out = text ? text : "";
  for (char& c : out)
    if (c == '\t' || c == '\r' || c == '\n') c = ' ';
  return out;
}

bool cardNotice(void* ctx, const std::vector<std::string>& ids) {
  std::string text;
  text.reserve(ids.size() * 48);
  for (const auto& id : ids) {
    std::string manifest;
    JsonDocument doc;
    const std::string path = std::string(sdpaths::kAppsDir) + "/" + id + "/app.json";
    const bool named = bobo::storage::exists(path.c_str()) && bobo::storage::readFileToString("MIGR", path, kManifestCap, manifest) &&
                       !deserializeJson(doc, manifest);
    text += field(id.c_str());
    text += '\t';
    text += named ? field(doc["name"] | "") : std::string();
    text += '\t';
    text += named ? field(doc["name_en"] | "") : std::string();
    text += '\n';
  }
  if (cardWrite(ctx, sdpaths::kAppsReinstallFile, text)) return true;
  LOG_ERR("MIGR", "reinstall notice not written");
  return false;
}

}  // namespace

Report runOnCard() {
  Ops ops;
  ops.exists = cardExists;
  ops.rename = cardRename;
  ops.remove = cardRemove;
  ops.removeTree = cardRemoveTree;
  ops.list = cardList;
  ops.readText = cardRead;
  ops.writeText = cardWrite;
  ops.writeNotice = cardNotice;
  const Report report = run(ops);
  if (report.outcome == Outcome::RenameFailed) {
    LOG_ERR("MIGR", "%s could not be renamed to %s; left as it was", sdpaths::kLegacyDataDir, sdpaths::kDataDir);
  } else if (report.outcome == Outcome::KeptBoth) {
    LOG_INF("MIGR", "%s exists beside %s: using %s, the old folder is left alone", sdpaths::kLegacyDataDir,
            sdpaths::kDataDir, sdpaths::kDataDir);
  } else if (report.outcome == Outcome::Migrated || report.outcome == Outcome::Resumed) {
    LOG_INF("MIGR", "%s -> %s %s: %d caches, %d files, %d bookmarks moved; %d apps removed%s", sdpaths::kLegacyDataDir,
            sdpaths::kDataDir, outcomeName(report.outcome), report.cachesMoved, report.filesRewritten,
            report.bookmarksMoved, report.appsRemoved,
            report.appsLeft ? " (some files left, retried at the next start)" : "");
  }
  noticeWaiting = bobo::storage::exists(sdpaths::kAppsReinstallFile);
  return report;
}

bool noticePending() { return noticeWaiting; }

std::vector<RemovedApp> noticeApps() {
  std::vector<RemovedApp> apps;
  std::string text;
  if (!bobo::storage::readFileToString("MIGR", sdpaths::kAppsReinstallFile, kNoticeCap, text)) return apps;
  size_t start = 0;
  while (start < text.size()) {
    size_t end = text.find('\n', start);
    if (end == std::string::npos) end = text.size();
    const std::string line = text.substr(start, end - start);
    start = end + 1;
    const size_t tab1 = line.find('\t');
    const size_t tab2 = tab1 == std::string::npos ? std::string::npos : line.find('\t', tab1 + 1);
    RemovedApp app;
    app.id = line.substr(0, tab1);
    if (tab1 != std::string::npos) app.name = line.substr(tab1 + 1, tab2 == std::string::npos ? tab2 : tab2 - tab1 - 1);
    if (tab2 != std::string::npos) app.nameEn = line.substr(tab2 + 1);
    if (!app.id.empty()) apps.push_back(std::move(app));
  }
  return apps;
}

void dismissNotice() {
  noticeWaiting = false;
  if (bobo::storage::exists(sdpaths::kAppsReinstallFile) && !bobo::storage::remove(sdpaths::kAppsReinstallFile))
    LOG_ERR("MIGR", "reinstall notice not removed");
}

}  // namespace datadir

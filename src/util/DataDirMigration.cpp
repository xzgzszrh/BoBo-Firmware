#include "DataDirMigration.h"

#include <SdPaths.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

// Plain C++ over Ops (no Arduino, no HalStorage): test/data_dir_migration builds it on the host.
namespace datadir {
namespace {

// The JSON stores that keep book paths: the recent list, the open book, the 画报 lock and pick.
constexpr const char* kPathFiles[] = {sdpaths::kRecentBooksFile, sdpaths::kStateFile, BOBO_SD_POSTER_DIR "/state.json"};

bool exists(const Ops& ops, const std::string& path) { return ops.exists(ops.ctx, path.c_str()); }

// Replaces each `from` in `text` that ends a path part (`from` is followed by '/' or '"').
void replacePart(std::string& text, const std::string& from, const std::string& to) {
  for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at)) {
    const size_t after = at + from.size();
    if (after < text.size() && text[after] != '/' && text[after] != '"') {
      at = after;
      continue;
    }
    text.replace(at, from.size(), to);
    at += to.size();
  }
}

struct CacheMove {
  std::string from;  // sdpaths::epubCacheDir() of the book's old path: where the rename put the cache
  std::string to;    // ... of its new path
};

// The books kept inside the data folder: 微信读书 downloads, <weread>/<id>/reader.bobo
// (WeReadStore::privateBookPath). Every folder there is a candidate; ones that hold
// no book have no cache to move.
std::vector<CacheMove> bookCaches(const Ops& ops) {
  std::vector<CacheMove> moves;
  std::vector<std::string> dirs;
  if (!ops.list(ops.ctx, sdpaths::kWeReadDir, true, dirs)) return moves;
  moves.reserve(dirs.size());
  for (const auto& dir : dirs) {
    const std::string oldBook = std::string(BOBO_SD_LEGACY_DATA_DIR "/weread/") + dir + "/reader.bobo";
    const std::string newBook = std::string(BOBO_SD_WEREAD_DIR "/") + dir + "/reader.bobo";
    moves.push_back({sdpaths::epubCacheDir(oldBook), sdpaths::epubCacheDir(newBook)});
  }
  return moves;
}

void movePaths(const Ops& ops, Report& report) {
  const auto caches = bookCaches(ops);
  for (const auto& cache : caches) {
    if (cache.from == cache.to || !exists(ops, cache.from) || exists(ops, cache.to)) continue;
    if (ops.rename(ops.ctx, cache.from.c_str(), cache.to.c_str())) report.cachesMoved++;
  }

  // Paths are JSON strings: a value that starts with the old folder starts with the new one,
  // and a moved cache's path (a cover thumbnail in it) with the new cache.
  const std::string oldFolder = std::string("\"") + sdpaths::kLegacyDataDir;
  const std::string newFolder = std::string("\"") + sdpaths::kDataDir;
  for (const char* file : kPathFiles) {
    std::string text;
    if (!ops.readText(ops.ctx, file, text)) continue;
    std::string moved = text;
    replacePart(moved, oldFolder, newFolder);
    for (const auto& cache : caches) replacePart(moved, "\"" + cache.from, "\"" + cache.to);
    if (moved != text && ops.writeText(ops.ctx, file, moved)) report.filesRewritten++;
  }

  // BookmarkUtil::getBookmarkPath(): the book's path without its first '/', each '/' a '_'.
  std::string dir = sdpaths::kBookmarksDir;
  if (!dir.empty() && dir.back() == '/') dir.pop_back();
  std::vector<std::string> names;
  if (!ops.list(ops.ctx, dir.c_str(), false, names)) return;
  const std::string oldStem = std::string(sdpaths::kLegacyDataDir + 1) + "_";
  const std::string newStem = std::string(sdpaths::kDataDir + 1) + "_";
  for (const auto& name : names) {
    if (name.compare(0, oldStem.size(), oldStem) != 0) continue;
    const std::string from = dir + "/" + name;
    const std::string to = dir + "/" + newStem + name.substr(oldStem.size());
    if (!exists(ops, to) && ops.rename(ops.ctx, from.c_str(), to.c_str())) report.bookmarksMoved++;
  }
}

// Apps built for the old firmware are not carried over: the notice lists them,
// then the folder goes in one rename and is deleted from its new name.
void removeApps(const Ops& ops, Report& report) {
  std::vector<std::string> names;
  if (ops.list(ops.ctx, sdpaths::kAppsDir, true, names)) {
    std::vector<std::string> ids;
    ids.reserve(names.size());
    // ".imp-<id>" and the like: an install being staged, not an app.
    for (auto& name : names)
      if (!name.empty() && name[0] != '.') ids.push_back(std::move(name));
    std::sort(ids.begin(), ids.end());
    if (!ids.empty()) {
      ops.writeNotice(ops.ctx, ids);
      report.appsRemoved = static_cast<int>(ids.size());
    }
    if (!ops.rename(ops.ctx, sdpaths::kAppsDir, sdpaths::kAppsRemovedDir)) ops.removeTree(ops.ctx, sdpaths::kAppsDir);
  }
  if (exists(ops, sdpaths::kAppsRemovedDir)) ops.removeTree(ops.ctx, sdpaths::kAppsRemovedDir);
}

}  // namespace

Report run(const Ops& ops) {
  Report report;
  // An earlier start moved the old apps away but could not delete them all.
  if (exists(ops, sdpaths::kAppsRemovedDir)) ops.removeTree(ops.ctx, sdpaths::kAppsRemovedDir);

  const bool legacy = exists(ops, sdpaths::kLegacyDataDir);
  const bool current = exists(ops, sdpaths::kDataDir);
  if (current) {
    if (!exists(ops, sdpaths::kMigrationMarker)) {
      report.outcome = legacy ? Outcome::KeptBoth : Outcome::Current;
      report.appsLeft = exists(ops, sdpaths::kAppsRemovedDir);
      return report;
    }
    report.outcome = Outcome::Resumed;
  } else if (legacy) {
    // The marker travels with the rename; a failed write only costs the resume.
    ops.writeText(ops.ctx, sdpaths::kLegacyMigrationMarker, "1\n");
    if (!ops.rename(ops.ctx, sdpaths::kLegacyDataDir, sdpaths::kDataDir)) {
      ops.remove(ops.ctx, sdpaths::kLegacyMigrationMarker);
      report.outcome = Outcome::RenameFailed;
      return report;
    }
    report.outcome = Outcome::Migrated;
  } else {
    return report;  // Fresh
  }

  movePaths(ops, report);
  removeApps(ops, report);
  report.appsLeft = exists(ops, sdpaths::kAppsDir) || exists(ops, sdpaths::kAppsRemovedDir);
  ops.remove(ops.ctx, sdpaths::kMigrationMarker);
  return report;
}

const char* outcomeName(const Outcome outcome) {
  switch (outcome) {
    case Outcome::Fresh:
      return "fresh";
    case Outcome::Current:
      return "current";
    case Outcome::KeptBoth:
      return "kept-both";
    case Outcome::Migrated:
      return "migrated";
    case Outcome::Resumed:
      return "resumed";
    case Outcome::RenameFailed:
      return "rename-failed";
  }
  return "?";
}

}  // namespace datadir

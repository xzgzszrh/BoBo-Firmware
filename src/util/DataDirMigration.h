#pragma once

#include <cstdint>
#include <string>
#include <vector>

// The firmware's SD data folder took BoBo OS's own name (sdpaths::kDataDir,
// /.bobo); before, it was sdpaths::kLegacyDataDir (/.crosspoint). The first
// start of this firmware moves it, once, before anything reads the folder:
//  - Only the legacy folder exists: it is renamed, so settings, Wi-Fi,
//    reading progress, the 微信读书 session, statistics and caches stay. Paths
//    that named the old folder move with it: the reader caches of the books
//    kept inside it (微信读书 downloads, <weread>/<id>/reader.bobo; a cache is
//    keyed by the hash of its book's path), the paths in recent.json,
//    state.json and the 画报 state, and those books' bookmark files. Then the
//    installed apps are removed (they have to be installed again): their ids
//    go to sdpaths::kAppsReinstallFile for the notice, the folder moves to
//    sdpaths::kAppsRemovedDir and is deleted.
//  - Both exist: the current folder is used; the legacy one is left as it is
//    (another firmware may have written it since; 恢复出厂状态 deletes it).
//  - Neither, or only the current one: nothing to do.
// sdpaths::kMigrationMarker, written before the rename and removed after the
// last step, has a move cut short (power loss) finish at the next start; every
// step can run twice. Books and anything else outside the folder are never
// touched.
namespace datadir {

// The card operations the move needs: HalStorage on the device, a temp folder
// in test/data_dir_migration.
struct Ops {
  void* ctx = nullptr;
  bool (*exists)(void* ctx, const char* path) = nullptr;
  bool (*rename)(void* ctx, const char* from, const char* to) = nullptr;
  bool (*remove)(void* ctx, const char* path) = nullptr;      // a file
  bool (*removeTree)(void* ctx, const char* path) = nullptr;  // a folder with everything in it
  // The names in folder `dir` (folders only when dirsOnly); false when `dir` is not a folder.
  bool (*list)(void* ctx, const char* dir, bool dirsOnly, std::vector<std::string>& names) = nullptr;
  bool (*readText)(void* ctx, const char* path, std::string& out) = nullptr;
  bool (*writeText)(void* ctx, const char* path, const std::string& text) = nullptr;
  // Writes sdpaths::kAppsReinstallFile for these app ids (their folders still exist).
  bool (*writeNotice)(void* ctx, const std::vector<std::string>& ids) = nullptr;
};

enum class Outcome : uint8_t {
  Fresh,         // neither folder (a new card)
  Current,       // only the current folder
  KeptBoth,      // both: the current one is used, the legacy one left alone
  Migrated,      // renamed at this start
  Resumed,       // a move cut short at an earlier start was finished
  RenameFailed,  // the legacy folder could not be renamed and was left as it was
};

struct Report {
  Outcome outcome = Outcome::Fresh;
  int cachesMoved = 0;     // reader caches re-keyed to their book's new path
  int filesRewritten = 0;  // JSON files whose paths named the old folder
  int bookmarksMoved = 0;
  int appsRemoved = 0;    // app ids written to the notice
  bool appsLeft = false;  // removed apps not deleted yet (retried at the next start)
};

// The decision and its steps, over `ops`.
Report run(const Ops& ops);
const char* outcomeName(Outcome outcome);

// The move on the SD card, logged. Once at boot: after the card is mounted
// (and a pending factory reset ran), before any store is loaded.
Report runOnCard();

// sdpaths::kAppsReinstallFile: one removed app a line, "id\tname\tname_en"
// (names from its app.json; empty when unknown).
struct RemovedApp {
  std::string id;
  std::string name;
  std::string nameEn;
};
// The notice waits (checked once by runOnCard(); no SD access).
bool noticePending();
std::vector<RemovedApp> noticeApps();
// The user saw it: the file goes, and the notice with it.
void dismissNotice();

}  // namespace datadir

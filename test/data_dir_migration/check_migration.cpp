// Host test of the data folder move (src/util/DataDirMigration.cpp): the real
// decision code over a temp folder tree standing in for the SD card.
#include <SdPaths.h>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#include "util/DataDirMigration.h"

namespace fs = std::filesystem;

namespace {

int failures = 0;
#define CHECK(cond)                                               \
  do {                                                            \
    if (!(cond)) {                                                \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      ++failures;                                                 \
    }                                                             \
  } while (0)

// The card: card paths ("/.bobo/x") under `root`.
struct Card {
  fs::path root;
  std::string failRenameFrom;  // a rename from this path fails (simulated card error)
  int renames = 0;

  fs::path at(const char* path) const { return root / (path[0] == '/' ? path + 1 : path); }
  fs::path at(const std::string& path) const { return at(path.c_str()); }
  void write(const std::string& path, const std::string& text) const {
    fs::create_directories(at(path).parent_path());
    std::ofstream(at(path), std::ios::binary) << text;
  }
  std::string read(const std::string& path) const {
    std::ifstream in(at(path), std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
  }
  bool has(const std::string& path) const { return fs::exists(at(path)); }
};

datadir::Ops opsFor(Card& card) {
  datadir::Ops ops;
  ops.ctx = &card;
  ops.exists = [](void* c, const char* p) { return fs::exists(static_cast<Card*>(c)->at(p)); };
  ops.rename = [](void* c, const char* from, const char* to) {
    auto* card = static_cast<Card*>(c);
    if (card->failRenameFrom == from) return false;
    std::error_code ec;
    if (fs::exists(card->at(to))) return false;  // SdFat refuses an existing target
    fs::rename(card->at(from), card->at(to), ec);
    card->renames++;
    return !ec;
  };
  ops.remove = [](void* c, const char* p) {
    std::error_code ec;
    fs::remove(static_cast<Card*>(c)->at(p), ec);
    return !ec;
  };
  ops.removeTree = [](void* c, const char* p) {
    std::error_code ec;
    fs::remove_all(static_cast<Card*>(c)->at(p), ec);
    return !ec;
  };
  ops.list = [](void* c, const char* dir, bool dirsOnly, std::vector<std::string>& names) {
    const fs::path path = static_cast<Card*>(c)->at(dir);
    if (!fs::is_directory(path)) return false;
    for (const auto& entry : fs::directory_iterator(path))
      if (!dirsOnly || entry.is_directory()) names.push_back(entry.path().filename().string());
    return true;
  };
  ops.readText = [](void* c, const char* p, std::string& out) {
    auto* card = static_cast<Card*>(c);
    if (!fs::is_regular_file(card->at(p))) return false;
    out = card->read(p);
    return true;
  };
  ops.writeText = [](void* c, const char* p, const std::string& text) {
    static_cast<Card*>(c)->write(p, text);
    return true;
  };
  ops.writeNotice = [](void* c, const std::vector<std::string>& ids) {
    auto* card = static_cast<Card*>(c);
    std::string text;
    for (const auto& id : ids) {
      // The real notice reads each app.json; here: it must still be there.
      CHECK(fs::exists(card->at(std::string(sdpaths::kAppsDir) + "/" + id + "/app.json")));
      text += id + "\n";
    }
    card->write(sdpaths::kAppsReinstallFile, text);
    return true;
  };
  return ops;
}

std::string hashName(const std::string& bookPath) {
  return "epub_" + std::to_string(std::hash<std::string>{}(bookPath));
}

const std::string kOldWeReadBook = BOBO_SD_LEGACY_DATA_DIR "/weread/858485/reader.bobo";
const std::string kNewWeReadBook = BOBO_SD_WEREAD_DIR "/858485/reader.bobo";
const std::string kLocalBook = "/Books/Local Book.epub";

// A card as the old firmware left it: settings, a WeRead login and a downloaded
// book with progress, a local book with progress, recents, bookmarks and apps.
void oldCard(const Card& card) {
  const std::string legacy = BOBO_SD_LEGACY_DATA_DIR;
  card.write(legacy + "/settings.json", "{\"language\":1}");
  card.write(legacy + "/wifi.json", "{\"networks\":[]}");
  card.write(legacy + "/weread/session.bin", "WRA1\nsecret");
  card.write(legacy + "/weread/shelf.bin", "WRS7");
  card.write(legacy + "/weread/858485/reader.bobo", "book");
  card.write(legacy + "/weread/858485/complete.bin", "BPC2");
  card.write(legacy + "/weread/paths/1.map", "858485\n/WeRead/x.epub");
  card.write(legacy + "/" + hashName(kOldWeReadBook) + "/progress.bin", "weread-progress");
  card.write(legacy + "/" + hashName(kOldWeReadBook) + "/thumb_200.bmp", "bmp");
  card.write(legacy + "/" + hashName(kLocalBook) + "/progress.bin", "local-progress");
  card.write(legacy + "/stats/0123456789abcdef.bin", "stats");
  card.write(legacy + "/recent.json", "{\"books\":[{\"path\":\"" + kOldWeReadBook +
                                          "\",\"title\":\"WR\",\"coverBmpPath\":\"" + legacy + "/" +
                                          hashName(kOldWeReadBook) + "/thumb_[HEIGHT].bmp\"},{\"path\":\"" +
                                          kLocalBook + "\",\"title\":\"Local\",\"coverBmpPath\":\"" + legacy + "/" +
                                          hashName(kLocalBook) + "/thumb_[HEIGHT].bmp\"}]}");
  card.write(legacy + "/state.json", "{\"openEpubPath\":\"" + kOldWeReadBook + "\",\"lastSleepFromReader\":true}");
  card.write(legacy + "/bookmarks/.crosspoint_weread_858485_reader.json", "[1]");
  card.write(legacy + "/bookmarks/Books_Local Book.json", "[2]");
  card.write(legacy + "/apps/mijia/app.json", "{\"id\":\"mijia\",\"name\":\"米家\"}");
  card.write(legacy + "/apps/mijia/state.json", "{\"token\":\"x\"}");
  card.write(legacy + "/apps/music/app.json", "{\"id\":\"music\"}");
  card.write(legacy + "/apps/music/user/library.bin", "lib");
  card.write(legacy + "/apps/.imp-weather2/app.json", "{}");
  card.write(kLocalBook, "epub bytes");
  card.write("/WeRead/x.epub", "legacy weread export");
  card.write("/apps/sideloaded/app.json", "{\"id\":\"sideloaded\"}");
}

using Test = std::function<void(Card&)>;

void migratesAnOldCard(Card& card) {
  oldCard(card);
  const auto report = datadir::run(opsFor(card));
  CHECK(report.outcome == datadir::Outcome::Migrated);
  CHECK(!card.has(BOBO_SD_LEGACY_DATA_DIR));
  CHECK(card.read(sdpaths::kSettingsFile) == "{\"language\":1}");
  CHECK(card.read(sdpaths::kWifiFile) == "{\"networks\":[]}");
  CHECK(card.read(BOBO_SD_WEREAD_DIR "/session.bin") == "WRA1\nsecret");
  CHECK(card.has(BOBO_SD_DATA_DIR "/stats/0123456789abcdef.bin"));
  // The downloaded WeRead book's cache follows its book's new path; the local book's is where it was.
  CHECK(report.cachesMoved == 1);
  CHECK(!card.has(std::string(BOBO_SD_DATA_DIR "/") + hashName(kOldWeReadBook)));
  CHECK(card.read(sdpaths::epubCacheDir(kNewWeReadBook) + "/progress.bin") == "weread-progress");
  CHECK(card.has(sdpaths::epubCacheDir(kNewWeReadBook) + "/thumb_200.bmp"));
  CHECK(card.read(sdpaths::epubCacheDir(kLocalBook) + "/progress.bin") == "local-progress");
  // Paths in the stores name the new folder and the moved cache.
  const std::string recent = card.read(sdpaths::kRecentBooksFile);
  CHECK(recent.find(BOBO_SD_LEGACY_DATA_DIR) == std::string::npos);
  CHECK(recent.find("\"" + kNewWeReadBook + "\"") != std::string::npos);
  CHECK(recent.find("\"" + sdpaths::epubCacheDir(kNewWeReadBook) + "/thumb_[HEIGHT].bmp\"") != std::string::npos);
  CHECK(recent.find("\"" + sdpaths::epubCacheDir(kLocalBook) + "/thumb_[HEIGHT].bmp\"") != std::string::npos);
  CHECK(recent.find("\"" + kLocalBook + "\"") != std::string::npos);
  CHECK(card.read(sdpaths::kStateFile) == "{\"openEpubPath\":\"" + kNewWeReadBook + "\",\"lastSleepFromReader\":true}");
  CHECK(report.filesRewritten == 2);
  // Bookmarks: the WeRead book's file follows its path; a local book's stays.
  CHECK(report.bookmarksMoved == 1);
  CHECK(card.read(BOBO_SD_DATA_DIR "/bookmarks/.bobo_weread_858485_reader.json") == "[1]");
  CHECK(card.has(BOBO_SD_DATA_DIR "/bookmarks/Books_Local Book.json"));
  // Apps: listed for the notice (sorted, no staging folders), then gone with their data.
  CHECK(report.appsRemoved == 2);
  CHECK(card.read(sdpaths::kAppsReinstallFile) == "mijia\nmusic\n");
  CHECK(!card.has(sdpaths::kAppsDir));
  CHECK(!card.has(sdpaths::kAppsRemovedDir));
  CHECK(!report.appsLeft);
  CHECK(!card.has(sdpaths::kMigrationMarker));
  // Outside the data folder nothing changes.
  CHECK(card.read(kLocalBook) == "epub bytes");
  CHECK(card.read("/WeRead/x.epub") == "legacy weread export");
  CHECK(card.has("/apps/sideloaded/app.json"));

  // A second start has nothing to do and leaves the notice for the user.
  const auto again = datadir::run(opsFor(card));
  CHECK(again.outcome == datadir::Outcome::Current);
  CHECK(card.read(sdpaths::kAppsReinstallFile) == "mijia\nmusic\n");
}

void keepsBothWhenBothExist(Card& card) {
  oldCard(card);
  card.write(sdpaths::kSettingsFile, "{\"language\":2}");
  card.write(std::string(sdpaths::kAppsDir) + "/newapp/app.json", "{\"id\":\"newapp\"}");
  const auto report = datadir::run(opsFor(card));
  CHECK(report.outcome == datadir::Outcome::KeptBoth);
  CHECK(card.renames == 0);
  CHECK(card.read(sdpaths::kSettingsFile) == "{\"language\":2}");
  CHECK(card.read(BOBO_SD_LEGACY_DATA_DIR "/settings.json") == "{\"language\":1}");
  CHECK(card.has(BOBO_SD_LEGACY_DATA_DIR "/apps/mijia/app.json"));
  CHECK(card.has(std::string(sdpaths::kAppsDir) + "/newapp/app.json"));
  CHECK(!card.has(sdpaths::kAppsReinstallFile));
}

void leavesACurrentCardAlone(Card& card) {
  card.write(sdpaths::kSettingsFile, "{}");
  card.write(std::string(sdpaths::kAppsDir) + "/mijia/app.json", "{}");
  const auto report = datadir::run(opsFor(card));
  CHECK(report.outcome == datadir::Outcome::Current);
  CHECK(card.renames == 0);
  CHECK(card.has(std::string(sdpaths::kAppsDir) + "/mijia/app.json"));
  CHECK(!card.has(sdpaths::kAppsReinstallFile));
}

void freshCardStaysEmpty(Card& card) {
  card.write("/Books/a.epub", "x");
  const auto report = datadir::run(opsFor(card));
  CHECK(report.outcome == datadir::Outcome::Fresh);
  CHECK(!card.has(sdpaths::kDataDir));
  CHECK(!card.has(sdpaths::kLegacyDataDir));
}

void oldCardWithoutApps(Card& card) {
  card.write(BOBO_SD_LEGACY_DATA_DIR "/settings.json", "{}");
  const auto report = datadir::run(opsFor(card));
  CHECK(report.outcome == datadir::Outcome::Migrated);
  CHECK(report.appsRemoved == 0);
  CHECK(!card.has(sdpaths::kAppsReinstallFile));
  CHECK(card.has(sdpaths::kSettingsFile));
}

void failedRenameLeavesTheOldFolder(Card& card) {
  oldCard(card);
  card.failRenameFrom = sdpaths::kLegacyDataDir;
  const auto report = datadir::run(opsFor(card));
  CHECK(report.outcome == datadir::Outcome::RenameFailed);
  CHECK(!card.has(sdpaths::kDataDir));
  CHECK(card.has(BOBO_SD_LEGACY_DATA_DIR "/apps/mijia/app.json"));
  CHECK(!card.has(sdpaths::kLegacyMigrationMarker));
  CHECK(!card.has(sdpaths::kAppsReinstallFile));
  // The next start tries again.
  card.failRenameFrom.clear();
  CHECK(datadir::run(opsFor(card)).outcome == datadir::Outcome::Migrated);
  CHECK(card.has(sdpaths::kAppsReinstallFile));
}

// Power lost right after the rename: the marker came along, the next start finishes.
void resumesAMoveCutShort(Card& card) {
  oldCard(card);
  card.write(sdpaths::kLegacyMigrationMarker, "1\n");
  fs::rename(card.at(sdpaths::kLegacyDataDir), card.at(sdpaths::kDataDir));
  const auto report = datadir::run(opsFor(card));
  CHECK(report.outcome == datadir::Outcome::Resumed);
  CHECK(report.cachesMoved == 1);
  CHECK(card.read(sdpaths::epubCacheDir(kNewWeReadBook) + "/progress.bin") == "weread-progress");
  CHECK(card.read(sdpaths::kAppsReinstallFile) == "mijia\nmusic\n");
  CHECK(!card.has(sdpaths::kAppsDir));
  CHECK(!card.has(sdpaths::kMigrationMarker));
  CHECK(card.read(sdpaths::kStateFile).find(kNewWeReadBook) != std::string::npos);
}

// Power lost while the removed apps were being deleted: the next start finishes it.
void finishesAnInterruptedAppRemoval(Card& card) {
  card.write(sdpaths::kSettingsFile, "{}");
  card.write(std::string(sdpaths::kAppsRemovedDir) + "/music/user/library.bin", "lib");
  card.write(sdpaths::kAppsReinstallFile, "music\n");
  const auto report = datadir::run(opsFor(card));
  CHECK(report.outcome == datadir::Outcome::Current);
  CHECK(!card.has(sdpaths::kAppsRemovedDir));
  CHECK(card.read(sdpaths::kAppsReinstallFile) == "music\n");
}

}  // namespace

int main(int argc, char** argv) {
  const fs::path base = argc > 1 ? fs::path(argv[1]) : fs::temp_directory_path() / "bobo-datadir-test";
  const std::pair<const char*, Test> tests[] = {
      {"migrates-an-old-card", migratesAnOldCard},
      {"keeps-both-when-both-exist", keepsBothWhenBothExist},
      {"leaves-a-current-card-alone", leavesACurrentCardAlone},
      {"fresh-card-stays-empty", freshCardStaysEmpty},
      {"old-card-without-apps", oldCardWithoutApps},
      {"failed-rename-leaves-the-old-folder", failedRenameLeavesTheOldFolder},
      {"resumes-a-move-cut-short", resumesAMoveCutShort},
      {"finishes-an-interrupted-app-removal", finishesAnInterruptedAppRemoval},
  };
  for (const auto& [name, test] : tests) {
    Card card;
    card.root = base / name;
    fs::remove_all(card.root);
    fs::create_directories(card.root);
    const int before = failures;
    test(card);
    std::printf("%s %s\n", failures == before ? "PASS" : "FAIL", name);
    fs::remove_all(card.root);
  }
  std::printf("%s (%d failed checks)\n", failures ? "FAILED" : "All data folder migration checks passed", failures);
  return failures ? 1 : 0;
}

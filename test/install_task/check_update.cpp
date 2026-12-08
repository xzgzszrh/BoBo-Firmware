// Host filesystem, real production swap/version/foreground policies. The runner supplies a fresh temp cwd.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "apps/AppFolderSwap.h"
#include "apps/AppInUse.h"
#include "apps/AppVersion.h"
#include "apps/InstallTask.h"

namespace fs = std::filesystem;
using namespace apps;
using namespace apps::installtask;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #c); return 1; } } while (0)

struct Files {
  std::vector<std::string> refuse;
  bool exists(const std::string& p) const { return fs::exists(p); }
  bool move(const std::string& a, const std::string& b) {
    if (std::find(refuse.begin(), refuse.end(), a + ">" + b) != refuse.end() || exists(b)) return false;
    std::error_code ec;
    fs::rename(a, b, ec);
    return !ec;
  }
  bool drop(const std::string& p) {
    std::error_code ec;
    fs::remove_all(p, ec);
    return !ec;
  }
};

void put(const std::string& path, const char* bytes) {
  fs::create_directories(fs::path(path).parent_path());
  std::ofstream(path, std::ios::binary) << bytes;
}
std::string get(const std::string& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// The device's update notice (InstallTaskRunner showNotice): the chinese.yaml forms
// STR_STORE_AUTO_UPDATED_TO_FMT / STR_STORE_AUTO_UPDATED_NOTE_FMT, one column per character.
int checkNotice() {
  const std::string version = "1.10.2";  // what went in, newer than the task's 1.10.0
  const auto compose = [&](const std::string& label, const std::string& note) {
    std::string line = "「" + label + "」已更新到 " + version;
    if (!note.empty()) line += "：" + note;
    return line;
  };
  const auto columns = [](const std::string& text) {
    int n = 0;
    for (const char c : text) n += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
    return n;
  };
  const auto fitted = [&](const std::string& label, const std::string& note, const int width) {
    const std::string line = fitNotice(compose, label, note, columns, width);
    return columns(line) <= width || note.empty() ? line : std::string("TOO WIDE ") + line;
  };
  // With a note: the installed version, then the note.
  CHECK(fitted("抛硬币", "新增连抛十次", 40) == "「抛硬币」已更新到 1.10.2：新增连抛十次");
  // Without one: no separator left behind.
  CHECK(fitted("抛硬币", "", 40) == "「抛硬币」已更新到 1.10.2");
  // A long note is cut (with "…"), the version stays whole.
  const std::string longNote = "新增连抛十次和历史记录，正反面统计图表，以及更大的硬币动画和音效开关";
  std::string line = fitted("抛硬币", longNote, 24);
  CHECK(line == "「抛硬币」已更新到 1.10.2：新增连抛十次…");
  CHECK(columns(line) == 24);
  // Spaces before the cut go with it (untrimmed, "十次 …" would fit too).
  CHECK(fitted("抛硬币", "新增 连抛 十次 和历史", 27) == "「抛硬币」已更新到 1.10.2：新增 连抛 十次…");
  // Not even one character of the note fits: the line has no note and no "：".
  CHECK(fitted("抛硬币", longNote, 19) == "「抛硬币」已更新到 1.10.2：新…");
  line = fitted("抛硬币", longNote, 18);
  CHECK(line == "「抛硬币」已更新到 1.10.2");
  CHECK(line.find("：") == std::string::npos && line.find("…") == std::string::npos);
  // Narrower still: the name gives way, the version never does.
  line = fitted("一个名字很长很长的应用", longNote, 20);
  CHECK(line == "「一个名字很长…」已更新到 1.10.2");
  CHECK(line.find(version) != std::string::npos && columns(line) <= 20);
  line = fitted("抛硬币", "", 1);
  CHECK(line == "「…」已更新到 1.10.2");  // nothing left to cut; the popup's own truncation is the last resort
  // UTF-8 safe at every width.
  for (int w = 1; w <= 50; ++w) {
    line = fitNotice(compose, std::string("抛硬币"), longNote, columns, w);
    CHECK(line.find(version) != std::string::npos);
    for (size_t i = 0; i < line.size();) {
      const unsigned char c = static_cast<unsigned char>(line[i]);
      const size_t n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
      CHECK(c < 0x80 || (c & 0xC0) == 0xC0);
      CHECK(i + n <= line.size());
      i += n;
    }
  }
  std::string cut = "ab 计数";
  dropLastChar(cut);
  CHECK(cut == "ab 计");
  dropLastChar(cut);
  CHECK(cut == "ab");
  cut.clear();
  dropLastChar(cut);
  CHECK(cut.empty());
  return 0;
}

int checkUpdate() {
  CHECK(!installedAtLeast("", "2"));
  CHECK(!installedAtLeast("2", ""));  // no version in task: look in catalog first
  CHECK(!installedAtLeast("1.9.2", "1.10.0"));
  CHECK(installedAtLeast("1.10.0", "1.10.0"));
  CHECK(installedAtLeast("1.10.0", "1.9.2"));  // stale task never downgrades
  InstallTask task;
  task.slug = "dice";
  task.appId = "cloud-id";
  task.taskId = "task";
  task.version = "2.0";
  task.changelog = "  新增\n计数\t";
  CHECK(releaseNote(task, "2.0", "old") == "新增 计数");
  CHECK(releaseNote(task, "2.1", "next") == "next");
  CHECK(releaseNote(task, "2.1", "") == "");
  CHECK(doneText(Done::Updated, "骰子", "2.0", "2.0", "新增计数") == "已更新 骰子 2.0 · 新增计数");
  CHECK(doneText(Done::Already, "骰子", "2.0", "2.0", "不应显示") == "已经装好了 骰子 2.0");
  task.changelog.clear();
  CHECK(releaseNote(task, "2.0", "  catalog  ") == "catalog");
  CHECK(releaseNote(task, "2.0", nullptr).empty());

  Queue q;
  CHECK(q.offer(task) == Queue::Offer::Queued);
  CHECK(!AppInUse::active(task.storeId()));  // permitted at download start
  bool swapped = false;
  {
    AppInUse open(task.storeId());  // user launches the app before the download finishes
    { AppInUse saving(task.storeId()); }
    CHECK(AppInUse::active("dice"));
    CHECK(AppInUse::whileIdle("another", [] {}));
    CHECK(!AppInUse::whileIdle(task.storeId(), [&] { swapped = true; }));
    q.postpone(task.taskId, 1000, 20000);
    CHECK(!q.next(20000) && !q.find(task.taskId)->decided && q.find(task.taskId)->attempts == 0 && !swapped);
  }
  CHECK(q.next(21000) && AppInUse::whileIdle(task.storeId(), [&] { swapped = true; }) && swapped);

  const std::string root = "card/apps", live = root + "/dice", stage = root + "/.new-dice";
  const std::string old = root + "/.old3-dice", ready = root + "/.ready-dice";
  const auto saved = [&](const std::string& base) {
    return get(base + "/state.json") == "settings" && get(base + "/user/lua/guest/score") == "17" &&
           get(base + "/user/lua/account/list") == "mine";
  };
  std::string why;
  Files files;
  put(stage + "/main.lua", "v1");
  CHECK(swapAppFolder(files, root, "dice", stage, why));
  put(live + "/state.json", "settings");
  put(live + "/user/lua/guest/score", "17");
  put(live + "/user/lua/account/list", "mine");
  put(live + "/stale.asset", "obsolete");
  put(stage + "/main.lua", "v2");
  put(stage + "/state.json", "clobber");
  put(stage + "/user/lua/guest/score", "0");
  for (const auto& fail : {stage + ">" + ready, live + ">" + old, old + "/state.json>" + ready + "/state.json",
                           old + "/user>" + ready + "/user", ready + ">" + live}) {
    files.refuse = {fail};
    CHECK(!swapAppFolder(files, root, "dice", stage, why));
    CHECK(get(live + "/main.lua") == "v1" && saved(live));
    CHECK(files.exists(live + "/stale.asset") && !files.exists(old));
  }
  // Both commit and rollback failed. Even a fresh download cannot erase private recovery data.
  files.refuse = {ready + ">" + live, ready + "/state.json>" + old + "/state.json"};
  CHECK(!swapAppFolder(files, root, "dice", stage, why));
  CHECK(files.exists(old) && files.exists(ready) && !files.exists(live));
  files.drop(stage);
  put(stage + "/main.lua", "v3");
  files.refuse.clear();
  CHECK(swapAppFolder(files, root, "dice", stage, why));
  CHECK(get(live + "/main.lua") == "v3" && saved(live));
  CHECK(!files.exists(live + "/stale.asset") && !files.exists(old) && !files.exists(ready));
  // A sideloaded default with no local predecessor is package data. A failed
  // commit must not move it into the old app; a successful commit keeps it.
  files.drop(live + "/state.json");
  put(stage + "/state.json", "default");
  put(stage + "/main.lua", "v4");
  files.refuse = {ready + ">" + live};
  CHECK(!swapAppFolder(files, root, "dice", stage, why));
  CHECK(!files.exists(live + "/state.json") && get(stage + "/state.json") == "default");
  files.refuse.clear();
  CHECK(swapAppFolder(files, root, "dice", stage, why));
  CHECK(get(live + "/state.json") == "default" && get(live + "/user/lua/account/list") == "mine");
  return 0;
}

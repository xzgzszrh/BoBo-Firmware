#include "FactoryReset.h"
#include <bobo/time.h>
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <bobo/kv_store.h>
#include <SdPaths.h>
#include <bobo/kv.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <bobo/net.h>
#include "activities/RenderLock.h"
#include "fontIds.h"
#include <bobo/sys.h>
namespace factory {
namespace {

constexpr const char* kNvs = "factory";
constexpr const char* kJob = "job";
constexpr const char* kSectors = "sectors";  // the card a format was asked for

// What the reset deletes from the card: the firmware's own data, and the data
// folder of the firmware before it if that was left beside it. FAT is
// case-blind, so /WeRead is also the old /weread chapter cache.
constexpr const char* kResetPaths[] = {sdpaths::kDataDir, sdpaths::kLegacyDataDir, "/WeRead",
                                       "/.fonts",         "/crash_report.txt",     "/fonts_manifest.tmp"};
// ... and forgets in NVS: the BoBo account (token, binding), the guide's flag and
// any network the Wi-Fi driver kept itself. The device's identity (devid), the
// clock floor (cptime), panel calibration and hardware caches stay.
constexpr const char* kResetNvs[] = {"bobo", "onboarding", "nvs.net80211"};

char nameBuf[768];  // a long UTF-8 name (255 UTF-16 units of CJK) fits

// Deletes `path`: a file, or a directory with everything in it. A directory is
// emptied in batches (entries are not removed while it is being walked); an
// entry that will not go is stepped over, so the walk ends.
bool removeTree(const std::string& path) {
  bobo::storage::File dir = bobo::storage::open(path.c_str());
  if (!dir) return !bobo::storage::exists(path.c_str());
  if (!dir.isDirectory()) {
    dir.close();
    return bobo::storage::remove(path.c_str());
  }
  bool ok = true;
  size_t stuck = 0;  // entries at the start that would not go
  std::vector<std::string> batch;
  for (;;) {
    batch.clear();
    dir.rewindDirectory();
    size_t index = 0;
    for (bobo::storage::File entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
      if (index++ < stuck) continue;
      entry.getName(nameBuf, sizeof(nameBuf));
      batch.push_back(path + "/" + nameBuf);
      if (batch.size() == 32) break;
    }
    if (batch.empty()) break;
    for (const auto& child : batch) {
      if (removeTree(child)) continue;
      ++stuck;
      ok = false;
      LOG_ERR("RESET", "could not delete %s", child.c_str());
    }
    bobo::time::delay(1);  // a full card takes a while: let the idle task run
  }
  dir.close();
  return bobo::storage::rmdir(path.c_str()) && ok;
}

void eraseNamespace(const char* ns) {
  bobo::storage::kv::Handle handle;
  if (bobo::storage::kv::open(ns, bobo::storage::kv::ReadWrite, &handle) != bobo::storage::kv::kOk) return;
  const bobo::storage::kv::Err err = bobo::storage::kv::erase_all(handle);
  bobo::storage::kv::commit(handle);
  bobo::storage::kv::close(handle);
  LOG_INF("RESET", "NVS %s erased: %s", ns, bobo::storage::kv::errName(err));
}

void clearJob() {
  bobo::storage::kv::Store prefs;
  if (!prefs.begin(kNvs, false)) return;
  prefs.clear();
  prefs.end();
}

}  // namespace

void showAndRestart(GfxRenderer& renderer, const Job job) {
  const bool format = job == Job::Format;
  {
    // As the power-off screen: drawn here, the render task kept out.
    RenderLock lock;
    display.waitRefreshComplete();
    renderer.clearScreen();
    const int mid = renderer.getScreenHeight() / 2;
    renderer.drawCenteredText(UI_12_FONT_ID, mid - renderer.getLineHeight(UI_12_FONT_ID),
                              format ? tr(STR_FORMATTING_SD) : tr(STR_FACTORY_RESETTING), true, EpdFontFamily::BOLD);
    renderer.drawCenteredText(UI_10_FONT_ID, mid + 12, tr(STR_FACTORY_WORKING_HINT));
    renderer.displayBuffer(HalDisplay::FULL_REFRESH);
  }
  bobo::storage::kv::Store prefs;
  if (prefs.begin(kNvs, false)) {
    prefs.putUChar(kJob, static_cast<uint8_t>(job));
    prefs.putULong(kSectors, format ? bobo::storage::cardSectors() : 0);
    prefs.end();
  }
  LOG_INF("RESET", "%s at the next start", format ? "format" : "factory reset");
  bobo::net::halt();  // no radio work from here on
  bobo::time::delay(200);
  bobo::sys::restart();
  for (;;) bobo::time::delay(1000);
}

void runPending() {
  Job job = Job::None;
  uint32_t sectors = 0;
  {
    bobo::storage::kv::Store prefs;
    if (!prefs.begin(kNvs, true)) return;  // never asked for: no namespace
    job = static_cast<Job>(prefs.getUChar(kJob, 0));
    sectors = prefs.getULong(kSectors, 0);
    prefs.end();
  }
  const uint32_t start = bobo::time::millis();
  if (job == Job::Reset) {
    LOG_INF("RESET", "factory reset: deleting the firmware's data (card %s)", bobo::storage::ready() ? "mounted" : "missing");
    if (bobo::storage::ready()) {
      for (const char* path : kResetPaths) removeTree(path);
    }
    for (const char* ns : kResetNvs) eraseNamespace(ns);
    LOG_INF("RESET", "factory reset done in %lu ms", static_cast<unsigned long>(bobo::time::millis() - start));
  } else if (job == Job::Format) {
    uint32_t found = 0;
    const bool ok = bobo::storage::format(sectors, nullptr, &found);
    LOG_INF("RESET", "format %s: card of %lu sectors (asked for %lu) in %lu ms", ok ? "done" : "FAILED",
            static_cast<unsigned long>(found), static_cast<unsigned long>(sectors),
            static_cast<unsigned long>(bobo::time::millis() - start));
    // Kept for the next start: no card answered, or this one failed (a card cut
    // short mid-format would not mount without it). Another card is left alone.
    if (!ok && (found == 0 || found == sectors)) return;
  } else if (job != Job::None) {
    LOG_ERR("RESET", "unknown job %u", static_cast<unsigned>(job));
  }
  clearJob();
}

void serialCommand(const char* arg) {
  if (!strcmp(arg, "STATE")) {
    unsigned job = 0;
    unsigned long sectors = 0;
    bobo::storage::kv::Store prefs;
    if (prefs.begin(kNvs, true)) {
      job = prefs.getUChar(kJob, 0);
      sectors = prefs.getULong(kSectors, 0);
      prefs.end();
    }
    logSerial.printf("FACTORY:STATE job=%u sectors=%lu card=%lu\n", job, sectors,
                     static_cast<unsigned long>(bobo::storage::cardSectors()));
  } else if (!strcmp(arg, "TREE")) {
    constexpr const char* kRoot = "/factory-test";
    removeTree(kRoot);
    const char* const dirs[] = {kRoot, "/factory-test/一层",
                                "/factory-test/一层/二层很长的目录名字用来测试长文件名的删除是否正常"};
    unsigned made = 0;
    for (const char* dir : dirs) {
      bobo::storage::mkdir(dir);
      for (int i = 0; i < 40; ++i) {  // more than one batch of 32
        char path[320];
        snprintf(path, sizeof(path), "%s/测试文件第%02d号_这是一个相当长的中文文件名用于检查删除逻辑.txt", dir, i);
        bobo::storage::File file;
        if (!bobo::storage::openFileForWrite("RESET", path, file)) continue;
        file.write("x", 1);
        file.close();
        ++made;
      }
    }
    const uint32_t start = bobo::time::millis();
    const bool ok = removeTree(kRoot);
    logSerial.printf("FACTORY:TREE made %u files, delete %s in %lu ms, left=%d\n", made, ok ? "ok" : "FAILED",
                     static_cast<unsigned long>(bobo::time::millis() - start), bobo::storage::exists(kRoot) ? 1 : 0);
  } else {
    logSerial.println("FACTORY: STATE | TREE");
  }
}

}  // namespace factory

#pragma once

#include <ArduinoJson.h>
#include <SdPaths.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "poster/LockScreen.h"
#include "util/PsramString.h"

class GfxRenderer;

// 画报 on the device. The library lives on SD:
//   /.bobo/poster/<id>/meta.json   the cloud's record (title, source, from, until,
//                                        orientation, confirm, files[]) plus a "device"
//                                        object (status, favorite, applied...)
//   /.bobo/poster/<id>/<file>.bmp  the images, already at the panel's portrait size
//                                        (landscape ones turned 90° clockwise); dynamic
//                                        posters have one file per date
//   /.bobo/poster/state.json       settings, the lock, a 我的图片 pick, recent, acks
// A folder dropped there by hand (meta.json + a BMP) is a poster too. Who decides
// the lock screen at sleep: the app in front when it provides one (LockScreen.h),
// else a locked poster > the newest applied poster whose window holds now > the
// sleep-screen setting. Times come from trustedtime (seeded from the RTC at boot).
// Every call is thread-safe (one recursive mutex; no network I/O under it).
namespace poster {

constexpr const char* kRoot = sdpaths::kPosterDir;
constexpr int kMaxPosters = 50;
constexpr uint64_t kMaxBytes = 30ull * 1024 * 1024;
constexpr int kMaxFiles = 14;
constexpr size_t kMaxFileBytes = 2 * 1024 * 1024;
// A user's "show until" / lock end meaning no end.
constexpr uint32_t kForever = UINT32_MAX;

enum class Push : uint8_t { Auto, Confirm, Off };
enum class Cleanup : uint8_t { Week, Month, Never };
// Dismissed posters are deleted, so they have no status.
enum class Status : uint8_t { Pending, Applied, Ended };

struct Settings {
  Push push = Push::Auto;
  bool lockBeatsApps = false;  // 锁定画报时，应用也不能改锁屏
  bool rotateLeft = false;     // landscape: 向左 (the cloud turns them clockwise, 向右)
  bool badge = false;          // 唤醒提示角标
  Cleanup cleanup = Cleanup::Week;
};

struct PosterFile {
  char date[11] = {};  // YYYY-MM-DD; empty = undated
  char name[24] = {};  // in the poster's folder
  bool present = false;
};

struct Entry {
  char id[41] = {};
  char title[96] = {};
  char source[48] = {};
  uint32_t from = 0, until = 0;  // epoch seconds, 0 = open
  uint32_t receivedAt = 0;
  uint32_t appliedAt = 0;  // when it became a lock screen (user or auto)
  uint32_t showUntil = 0;  // the user's end: 0 = the poster's until, kForever = none
  uint32_t bytes = 0;      // on SD, whole folder
  Status status = Status::Pending;
  bool landscape = false;
  bool confirm = false;
  bool favorite = false;
  bool userApplied = false;
  bool remote = false;  // from the cloud: state changes are reported back
  bool isNew = false;   // not opened in the app yet
  bool ackedDownloaded = false;
  bool ackedApplied = false;
  uint8_t fileCount = 0;
  PosterFile files[kMaxFiles];

  // When an applied poster starts and stops showing (0 = no end).
  uint32_t start() const;
  uint32_t end() const;
};

struct Ref {
  enum class Kind : uint8_t { None, Poster, Image };
  Kind kind = Kind::None;
  char value[128] = {};  // poster id, or the image's path

  static Ref poster(const char* id);
  static Ref image(const char* path);
  bool empty() const { return kind == Kind::None; }
  bool operator==(const Ref& other) const;
};

// What 画报 itself shows now (lock > active); kind None = the default.
struct Choice {
  Ref ref;
  char path[160] = {};  // the BMP for today
  char title[96] = {};
  char source[48] = {};
  bool landscape = false;
  bool locked = false;
  uint32_t until = 0;  // when it stops: 0 or kForever = no end
};

// A library cell.
struct Item {
  Ref ref;
  char path[160] = {};
  char title[96] = {};
  char source[48] = {};
  uint32_t from = 0, until = 0, receivedAt = 0;
  bool landscape = false;
  bool favorite = false;
  bool isNew = false;
  bool pending = false;
  bool expired = false;
  bool locked = false;
  bool current = false;
};
using ItemList = std::vector<Item, psram::Allocator<Item>>;
enum class Filter : uint8_t { Push, Favorites, Recent, Images };

struct Upcoming {
  uint32_t at = 0;
  char title[96] = {};
};

struct Stats {
  int count = 0;
  uint64_t bytes = 0;
  int expired = 0;
};

// What the sleep screen draws (SleepActivity reads sleepPlan()).
struct SleepPlan {
  enum class Source : uint8_t { Default, App, AppCustom, Poster };
  Source source = Source::Default;
  void (*draw)(const GfxRenderer&) = nullptr;  // AppCustom
  char path[160] = {};                         // Poster
  bool landscape = false;
  bool flip = false;  // draw upside down (landscape 向左)
  bool badge = false;
  // Default / App: the sleep-screen setting resolves to Quick Resume.
  bool quickResume = false;
};

// Epoch seconds when the clock is trustworthy, else 0.
uint32_t now();

// Library.
void reload();  // rescan the SD folder (after files were dropped there)
uint32_t generation();
bool choose(Choice& out);
void list(Filter filter, ItemList& out);
int newCount();
int pendingCount();
int upcoming(Upcoming* out, int max);
bool find(const char* id, Entry& out);
// The BMP a ref shows today; false when it has none on SD.
bool imagePath(const Ref& ref, char* out, size_t cap, bool* landscape = nullptr);
Stats stats();

// User actions. `until`: 0 = the poster's own end (an image: none), kForever = none.
// Setting a lock screen while one is locked moves the lock to it.
bool apply(const Ref& ref, uint32_t until);
bool lock(const Ref& ref, uint32_t until);
void unlock();
bool lockedRef(Ref& out);
// Ends what shows now (unlocking it too): the next one, or the default, takes over.
bool endCurrent();
// 忽略 / 删除: the poster's folder goes; a pushed one is reported dismissed.
bool remove(const Ref& ref);
bool setFavorite(const char* id, bool on);
void markSeen(const char* id);
// Ends every applied poster and drops the lock and the image pick (serial POSTER:CLEAR).
void clearAll();
// Expired (non-favorite) posters past the retention, past days of dynamic posters,
// then the oldest until the library fits kMaxPosters / kMaxBytes. expiredNow drops
// every expired one regardless of the retention (存储 › 清空已过期). Returns posters removed.
int cleanup(bool expiredNow);

Settings settings();
void setSettings(const Settings& s);

// The sleep decision. `front` is the lock screen of the app in front.
const SleepPlan& planSleep(const LockScreen& front, bool fromTimeout);
const SleepPlan& sleepPlan();

// Serial POSTER:LIST.
void dump();

// --- sync (PosterSync.cpp) ---------------------------------------------------
enum class Ack : uint8_t { Downloaded, Applied, Dismissed };
const char* ackName(Ack ack);
struct PendingAck {
  char id[41] = {};
  Ack state = Ack::Downloaded;
};
struct Download {
  char id[41] = {};
  uint8_t file = 0;
  char name[24] = {};
  char sha256[65] = {};
  uint32_t size = 0;
  psram::String url;
};
using DownloadList = std::vector<Download, psram::Allocator<Download>>;
// Merges the cloud's list: new posters get a folder and meta.json (applied or
// pending by the push setting), changed ones are updated, ones it no longer
// lists stop showing. Appends the files still to fetch: today's, the latest
// past day and the days ahead. Returns how many posters are new.
int mergeRemote(JsonArrayConst posters, DownloadList& out);
std::string folder(const char* id);
// A file landed (moved into place): marks it present, queues the acks.
void fileReady(const char* id, uint8_t file, uint32_t bytes);
int pendingAcks(PendingAck* out, int max);
void ackSent(const char* id, Ack state);
void noteSync(bool ok);
uint32_t lastSync();

}  // namespace poster

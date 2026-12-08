#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <bobo/net.h>
#include "apps/AppStore.h"
#include "components/AppIconUi.h"

class GfxRenderer;

// The store's catalog, its icons and its one network worker, shared by the
// store home (AppStoreActivity, which owns it) and the detail pages it opens.
// One request runs at a time: the catalog, then an install, then the missing
// icons of the rows on screen. Everything but worker() runs on the UI task,
// under the RenderLock the activities hold in loop().
class AppStoreSession {
 public:
  // What an app's action pill offers.
  enum class Action : uint8_t { Get, Open, Update, Downloading, Waiting };

  AppStoreSession() = default;
  ~AppStoreSession();
  AppStoreSession(const AppStoreSession&) = delete;
  AppStoreSession& operator=(const AppStoreSession&) = delete;

  // Loads the catalog; only the cloud catalog needs a Wi-Fi connection.
  void begin();
  // LAN transfer works independently of the remote catalog.
  void connectForImport() { wifi_.connect(); }
  // Returns at once: a running request is cancelled and left to its worker, which lets go of
  // its connection and Wi-Fi lease itself; then the store's own lease goes.
  void end(GfxRenderer& renderer);

  // Applies a finished job and starts the next queued one. True when the
  // screen should redraw: a job ended or an install's progress moved on.
  bool poll();
  bool busy() const { return busy_; }
  // Held by the store's worker for each request, also across sessions. The check-in's install_app
  // (apps/InstallTaskRunner.h) takes it as well: two installs of one app would share its staging folder.
  static std::mutex& workerLock();

  // The published apps (indices below publishedCount()), then the bound
  // account's own uploads of the catalog's "mine" list (StoreApp::mine). Every
  // index-taking call below works for both.
  const apps::StoreCatalog& catalog() const { return catalog_; }
  int publishedCount() const { return mineStart_; }
  int mineCount() const { return static_cast<int>(catalog_.size()) - mineStart_; }
  // "mine" entries this device cannot install (other board, newer firmware).
  int mineSkipped() const { return mineSkipped_; }
  // The catalog had a "mine" list (the account has uploads, maybe none for this board).
  bool mineListed() const { return mineListed_; }
  bool loaded() const { return loaded_; }
  // Loading text or the last catalog error; empty once the catalog is in.
  const std::string& status() const { return status_; }
  // Loads the catalog again (after an error, or a sign-in): right away, or
  // after the request that is running.
  void reload();
  // Catalog index of a published app id, -1 when it is not listed.
  int find(const char* id) const;
  // Catalog index of the account's own upload of `id` ("mine"), -1 when none.
  int findMine(const char* id) const;

  Action action(int index) const;
  // The pill text of action(index): 获取 (安装 for "mine") / 打开 / 更新 / 下载中 42% / 等待中.
  std::string actionLabel(int index) const;
  // Installs or updates catalog app `index`; waits for a running icon download.
  // A "mine" entry of the very version the store publishes installs as the
  // store app (no 我的应用 marker).
  void install(int index);
  // Error of the last failed install of `index`, else nullptr.
  const char* failure(int index) const;
  // Installed, and the catalog has a newer version.
  bool hasUpdate(int index) const;
  // Published apps with an update (the 更新 tab).
  int updateCount() const;

  // Icon of catalog app `index` when it is in memory (the installed icon.bin
  // or the store's cache), else nullptr: draw the letter tile.
  const appicon::Bitmap* icon(int index) const;
  // The apps on screen now: loads their icons from the SD card, frees the
  // others and queues downloads of the missing ones.
  void showIcons(const int* indices, int count);

 private:
  enum class Job : uint8_t { None, Catalog, Install, Icon };
  struct IconSlot {
    enum class State : uint8_t { Unknown, OnCard, Missing, Wanted, Failed } state = State::Unknown;
    appicon::Bitmap bitmap;
  };

  struct Work;  // one request, shared with its worker task (AppStoreSession.cpp)

  void start(Job job, int index);
  void startNext();
  bool loadIcon(int index);
  static void worker(void* arg);

  apps::StoreCatalog catalog_;
  std::vector<IconSlot> icons_;  // parallel to catalog_
  std::string status_;
  std::string failure_;
  int failedIndex_ = -1;
  int pendingInstall_ = -1;
  int mineStart_ = 0;  // first "mine" entry of catalog_
  int mineSkipped_ = 0;
  bool mineListed_ = false;
  bool loaded_ = false;
  bool reloadPending_ = false;  // reload() during a request
  bobo::net::Lease wifi_{false};  // held while the store is open

  Job job_ = Job::None;
  int jobIndex_ = -1;
  std::shared_ptr<Work> work_;  // the request running, or finished and not applied yet
  bool busy_ = false;           // a worker runs for work_ (UI task only)
  uint32_t lastProgressDraw_ = 0;
  uint32_t drawnDone_ = 0;
};

#pragma once

#include <bobo/os.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "apps/AppImport.h"

class CrossPointWebServer;

// State of 应用商店 › 导入 (AppStoreActivity's fourth tab): the packages in
// the import folder with their checks, one install at a time on a worker
// task, and the web upload page (CrossPointWebServer in AppImport mode) while
// the user has it switched on. Everything but worker() runs on the UI task,
// under the RenderLock the store holds in loop().
class AppImportSession {
 public:
  enum class Web : uint8_t { Off, NoWifi, On, Failed };

  AppImportSession();
  ~AppImportSession();
  AppImportSession(const AppImportSession&) = delete;
  AppImportSession& operator=(const AppImportSession&) = delete;

  // Waits for the worker and stops the web page.
  void end();

  // Applies a finished job, serves the web page, rescans after an upload.
  // True when the screen should redraw.
  bool poll();
  bool busy() const { return busy_; }

  // Reads the import folder again (on the worker).
  void rescan();
  bool scanned() const { return scanned_; }
  const std::vector<apps::import::Package>& packages() const { return packages_; }

  // Installs packages()[index] (it must be ok()).
  void install(int index);
  int installing() const { return job_ == Job::Install ? jobIndex_ : -1; }
  uint32_t percent() const;
  // Error of the last failed install of `index`, else nullptr.
  const char* failure(int index) const;
  // Id of the app the last install put in place ("" when none since the last call).
  std::string takeInstalled();
  // Deletes packages()[index] from the card.
  bool remove(int index);

  void startWeb();
  void stopWeb();
  Web web() const { return web_; }
  // http://<ip>/apps while the page is on.
  const std::string& url() const { return url_; }

 private:
  enum class Job : uint8_t { None, Scan, Install };
  void start(Job job, int index);
  static void worker(void* arg);

  std::vector<apps::import::Package> packages_;
  std::vector<apps::import::Package> scannedPackages_;  // written by the worker
  bool scanned_ = false;
  bool rescanWanted_ = false;
  std::string error_;  // written by the worker
  std::string failure_;
  int failedIndex_ = -1;
  std::string installedId_;

  std::unique_ptr<CrossPointWebServer> server_;
  Web web_ = Web::Off;
  std::string url_;
  uint32_t seenChanges_ = 0;

  Job job_ = Job::None;
  int jobIndex_ = -1;
  bobo::os::TaskHandle task_ = nullptr;
  std::atomic<bool> busy_{false};
  std::atomic<bool> finished_{false};
  std::atomic<bool> jobOk_{false};
  std::atomic<uint32_t> done_{0};
  std::atomic<uint32_t> total_{0};
  uint32_t lastProgressDraw_ = 0;
  uint32_t drawnDone_ = 0;
};

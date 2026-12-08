#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <bobo/net.h>
#include "activities/UiListActivity.h"
#include "fonts/FontCatalog.h"
#include "fonts/FontDownloadJob.h"
#include "fonts/SystemFont.h"

// 系统字库: downloads the system reading font (BoBo 宋体) to the SD card, sha256-checked,
// or checks one installed offline. Shown by onboarding (its mandatory font step, with the
// editions the user picked there) and, at boot or on Home, as a gate while the font is
// missing or damaged (sysfont::gateNeeded()).
//   标准版 Regular   the requirement: downloads in the foreground (fonts/FontDownloadTask,
//                   off the main loop: progress, Back cancels, the device stays live)
//   完整版 Regular   when picked in setup: foreground too, but optional (a failure or a
//                   cancel moves on)
//   Bold            afterwards, in the background (fontdl::tick(), sysfont::pendingStyles())
// Ways through, so nobody is stuck:
//   no SD card    -> insert one, 重新检测
//   no network    -> 离线安装: copy the font from a PC, or upload it on the
//                    device's web page (文件传输), then 重新检测
//   a PC at hand  -> the website's flash page imports it over the USB cable
//                    (debug/FontUsb); the screen checks again by itself afterwards
//   developers    -> hold Back 8 s: skips the check until the font is installed.
// The UI keeps working on the firmware's base font meanwhile.
class SystemFontActivity final : public UiListActivity {
 public:
  enum class Mode : uint8_t { Gate, Onboarding };
  // wantFull: setup's 完整版 box is ticked (onboarding only).
  SystemFontActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, Mode mode, bool wantFull = false);

  // Boot / Home: replaces the current screen with the gate (when sysfont::gateNeeded()).
  static void openGate(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return busy_ != Busy::None || ticket_ != 0; }
  // Full speed only while a check, a download or an install is under way (a page left open spun before).
  bool skipLoopDelay() override {
    return busy_ != Busy::None || ticket_ != 0 || startJobPending_ || downloadPending_;
  }
  // The gate is not left by gestures: only its own actions (or the developer skip) end it.
  bool suppressesGlobalInput() const override { return mode_ == Mode::Gate; }
  bool handleHomeGesture() override { return mode_ == Mode::Gate; }

 private:
  enum class Screen : uint8_t { Need, NoCard, Offline, Failed, NotPublished, Ready };
  enum class Busy : uint8_t { None, Checking, Loading, Downloading, Installing };
  enum class Action : uint8_t { Download, Offline, Recheck, OpenWeb, Continue };

  // One edition's Regular to fetch (the manifest entry with its required file only).
  struct Job {
    FontCatalogEntry entry;
    bool full = false;
  };

  const Mode mode_;
  const bool wantFull_;
  Screen screen_ = Screen::Need;
  Busy busy_ = Busy::None;
  bool corrupt_ = false;
  bool optionalFailed_ = false;  // Failed screen: the 完整版 failed, 标准版 is in place
  std::string error_;
  std::string infoText_;
  Action actions_[3] = {};
  int actionCount_ = 0;
  std::vector<freeink::ui::ListItem> rowItems_;
  // Deferred to the next loop pass (they block it): evaluate / fetch the manifest.
  bool checkPending_ = false;
  bool deepPending_ = false;
  bool downloadPending_ = false;
  // The editions to download, in order, and the running one (fontdl ticket).
  std::vector<Job> jobs_;
  size_t jobIndex_ = 0;
  uint32_t ticket_ = 0;
  bool startJobPending_ = false;
  uint32_t startDeadlineMs_ = 0;
  uint32_t done_ = 0;
  uint32_t total_ = 0;
  uint32_t lastPaintMs_ = 0;
  uint32_t installs_ = 0;  // sysfont::installCount() at the last look
  bobo::net::Lease wifi_{false, true};

  int listCount() const override { return actionCount_; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override;
  bool handleCustomInput() override;
  void onBackButton() override;
  void drawFooter() override;

  void show(Screen screen);
  void rebuild();
  void evaluate(bool deep);
  void startDownload();
  void fetchAndInstall();
  void startNextJob();
  void pollJob();
  void onJobDone(FontDownloadJob::Failure failure);
  void finishInstall();
  void openWeb();
  void leave();
  void pump(uint32_t done, uint32_t total);
  void renderBusy();
};

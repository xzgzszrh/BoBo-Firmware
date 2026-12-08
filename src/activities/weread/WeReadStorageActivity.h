#pragma once

#include <bobo/storage.h>
#include <I18n.h>
#include <WeReadStore.h>

#include <cstdint>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "activities/weread/WeReadJobRunner.h"
#include "activities/weread/WeReadShelfIndex.h"
#include "util/ButtonNavigator.h"

class WeReadStorageActivity final : public Activity {
 public:
  WeReadStorageActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  ~WeReadStorageActivity() override = default;

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum class Action : uint8_t {
    ClearLayoutCache = 0,    // 清理排版分节缓存
    ClearCoverCache = 1,     // 清理封面缓存
    DeleteWeReadBooks = 2,   // 清空已下载图书
    SyncProgress = 3,        // 同步云端进度
    ResetLocalProgress = 4,  // 重置本地阅读进度
    Count = 5
  };

  static int actionCount();
  static Action actionAt(int row);
  void scanStorage();
  void executeAction(Action action);
  void clearLayoutCache();
  void clearCoverCache();
  void deleteWeReadBooks();
  void resetLocalProgress();
  void startProgressSync();

  uint32_t downloadedCount_ = 0;
  uint64_t downloadedBytes_ = 0;
  uint64_t layoutCacheBytes_ = 0;
  uint64_t coverCacheBytes_ = 0;

  int selectedIndex_ = 0;
  ButtonNavigator buttonNavigator_;
  std::string statusMessage_;
  bool isBusy_ = false;

  WeReadJobRunner runner_;
  WeReadShelfIndex shelfIndex_;

  // Wi-Fi connection for progress sync
  bool waitingForWifi_ = false;
  unsigned long wifiConnectStartTime_ = 0;
  std::string connectingSsid_;
};

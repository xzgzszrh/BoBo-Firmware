#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "components/themes/BaseTheme.h"
#include "poster/PosterImage.h"
#include "poster/PosterStore.h"
#include "util/PsramString.h"

class OptionPopup;

// 画报, a built-in app (store: poster/PosterStore.h).
//   当前    a thumbnail of what sleep would show now (a landscape poster as
//           landscape), why (来源 · 到期 / 锁定中 / 默认), 锁定|解锁, 换一张,
//           结束这张, 全屏预览, 立即同步, what is scheduled next, and the rule:
//           an app in front with a lock screen of its own keeps it.
//   画报库  推送 / 收藏 / 最近 / 我的图片 as a thumbnail grid (a landscape
//           poster takes two cells); a cell opens a full-screen preview with
//           设为锁屏 (and for how long), 收藏, 删除, 来源, or 应用 / 忽略 for a
//           push that waits for confirmation.
//   设置    the default lock screen (the sleep-screen setting), cloud pushes,
//           lock beats apps, landscape rotation, the wake hint, clean-up, storage.
// FAST refresh; HALF when the full-screen preview opens and closes. Thumbnails
// are dithered 1-bit copies kept in PSRAM while the app is open.
class HuabaoActivity final : public Activity {
 public:
  HuabaoActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  ~HuabaoActivity() override;
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  // Input landing during a render replays afterwards; loop() then runs under
  // the render lock, so it shares the members with render() safely.
  bool buffersInputDuringRender() const override { return true; }

 private:
  enum class Tab : uint8_t { Current, Library, Settings };
  enum class Action : uint8_t {
    None,
    Tab,
    Lock,
    Unlock,
    Change,
    End,
    Preview,
    Sync,
    Filter,
    Item,
    SetLock,
    Favorite,
    Delete,
    Source,
    Apply,
    Ignore,
    Close,
    ToggleInfo,
    Setting,
    ClearExpired
  };
  // A popup that follows another one opens on the next loop pass.
  enum class Pending : uint8_t { None, Hours, NHours, DeleteAsk };
  enum class Duration : uint8_t { Forever, Today, Until, Hours, Follow };
  struct Target {
    Rect rect;
    Action action = Action::None;
    int index = -1;
  };
  struct CachedThumb {
    psram::String key;
    poster::Thumb thumb;
    bool failed = false;
  };
  struct Cell {
    int item = 0;
    int page = 0, row = 0, col = 0;
    bool wide = false;
  };

  // Data.
  void refresh();
  void layoutGrid();
  const poster::Thumb* thumbFor(const char* path, int maxW, int maxH, bool upright);
  void setBanner(const char* text);
  void onSyncDone();

  // Input.
  void act(const Target& target);
  void back();
  void step(int dir);
  void openPreview(const poster::Item& item, bool fromCurrent);
  void closePreview();
  // 显示多久 / 锁定多久 for `ref`; ownEnd: the poster's own end (跟随画报).
  void askDuration(const poster::Ref& ref, bool forLock, uint32_t ownEnd);
  void runDuration(int index);
  void applyUntil(uint32_t until);
  void openSetting(int row);
  void showSource();
  void runPending();

  // Drawing.
  void addTarget(const Rect& rect, Action action, int index = -1);
  int contentTop() const;
  int contentBottom() const;
  int gridRows() const;
  void drawTabs(int y);
  void drawCurrent(int y);
  void drawLibrary(int y);
  void drawSettings(int y);
  void drawPreview();
  int pillRow(int y, const char* const* labels, const bool* solid, const Action* actions, int count);
  int drawWrapped(int fontId, int x, int y, int maxW, const char* text, int maxLines, bool center);
  void drawMark(int x, int y, const char* text);
  void drawBanner();
  void formatWhen(uint32_t t, char* out, size_t cap) const;

  std::unique_ptr<OptionPopup> popup_;
  Tab tab_ = Tab::Current;
  poster::Filter filter_ = poster::Filter::Push;
  poster::ItemList items_;
  std::vector<Cell> cells_;
  int page_ = 0;
  int pages_ = 1;
  int newCount_ = 0;
  int pendingCount_ = 0;
  poster::Choice choice_;
  bool hasChoice_ = false;
  poster::Upcoming next_[3];
  int nextCount_ = 0;
  poster::Settings settings_;
  poster::Stats stats_;

  bool previewing_ = false;
  bool previewInfo_ = true;
  bool previewFromCurrent_ = false;
  bool needHalf_ = false;
  poster::Item preview_;
  bool previewFavorite_ = false;

  bool durationForLock_ = false;
  poster::Ref durationRef_;
  uint32_t durationOwnEnd_ = 0;
  poster::Entry entry_;  // scratch for one poster's record (too large for the loop stack)
  Duration durations_[5] = {};
  int durationCount_ = 0;
  uint32_t hourChoices_[12] = {};
  int hourCount_ = 0;
  Pending pending_ = Pending::None;

  uint32_t seenStoreGen_ = 0;
  uint32_t seenSyncGen_ = 0;
  bool syncByUser_ = false;

  std::vector<CachedThumb, psram::Allocator<CachedThumb>> thumbs_;
  std::vector<Target> targets_;
  int selected_ = 0;
  std::string banner_;
  uint32_t bannerUntil_ = 0;
};

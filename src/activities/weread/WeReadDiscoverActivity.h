#pragma once

#include <array>
#include <cstddef>
#include <string>

#include "WeReadBackground.h"
#include "activities/Activity.h"
#include "components/HomeCoverCache.h"
#include "util/ButtonNavigator.h"
#include "util/PsramString.h"

// 发现: search, the books last opened here (最近阅读) and Skill
// recommendations (猜你喜欢), after the official e-ink client.
class WeReadDiscoverActivity final : public Activity {
 public:
  // Most recommendation slots one page shows; the row count itself follows the
  // screen height. Bounds the prewarm buffers, cover cache slots and requests.
  static constexpr size_t kMaxVisible = 6;
  static constexpr size_t kTextFields = 2;  // title, author
  static constexpr size_t kRecentCount = ui::pick(4, 5);

  // A non-empty keyword opens straight into its search results.
  WeReadDiscoverActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string keyword = {});
  void onEnter() override;
  void onExit() override;
  void loop() override;
  bool buffersInputDuringRender() const override { return true; }
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return jobActive_ || requestPending_; }
  WeReadTab wereadTab() const override { return WeReadTab::Discover; }
  // Drops the recommendations and covers kept for the next visit (app closing).
  static void releaseRetained();

 private:
  struct RecentItem {
    std::string path;
    psram::String title;
    std::string cover;
  };
  void nextPage();
  void previousPage();
  void showPage();
  void openKeyboard();
  void closeSearch();
  void openBook(size_t index);
  void openRecent(size_t index);
  void openRecord(const WeReadStore::ShelfRecord& record, int rating);
  void loadRecent();
  void queue(WeReadBackground::Job job);
  void poll();
  void queueCovers();
  void renderOffline();
  bool showRecent() const;
  size_t count() const;
  size_t offset() const { return searching_ ? searchOffset_ : recommendationOffset_; }
  size_t pageSize() const;

  std::vector<WeReadSkill::RecommendBook> recommendations_;
  std::vector<WeReadSkill::SearchResultItem> searchResults_;
  std::vector<RecentItem> recent_;
  std::string keyword_;
  size_t recommendationOffset_ = 0;
  size_t searchOffset_ = 0;
  int nextCursor_ = 0;
  int selected_ = -1;
  bool searching_ = false;
  bool jobActive_ = false;
  uint32_t workerGeneration_ = 0;
  bool requestPending_ = false;
  bool coversPending_ = false;
  WeReadBackground::Job job_ = WeReadBackground::Job::Recommendations;
  WeReadBackground::Job pendingJob_ = WeReadBackground::Job::Recommendations;
  const char* status_ = nullptr;
  Rect pill_{};  // 换一批 / 返回推荐
  // Bounded visible strings allow one font prewarm pass instead of per-row SD loads.
  std::array<std::array<char, 160>, kMaxVisible * kTextFields> visibleText_{};
  std::unique_ptr<HomeCoverCache> coverCache_;
  ButtonNavigator navigator_;
};

#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "BoBoDetailUi.h"
#include "VisibleBookCovers.h"
#include "activities/Activity.h"
#include "components/HomeCoverCache.h"
#include "reading/LocalShelfSource.h"
#include "util/BookProgress.h"

// BoBo阅读's book page (detail-r3): the cover, title, author, format and size,
// chapters, when it arrived, the progress, 继续阅读 (开始阅读 for an unread
// book) and 目录 / 笔记 / 加入书架 / 删除; 更多 holds 从头开始, 标记为读完 /
// 未读 and 同步进度 (KOReader, when the firmware has it). Opening the book
// replaces the stack like any open; leaving the reader comes back to BoBo阅读.
// The result is MenuResult{action = kUnchanged | kChanged | kDeleted}.
// Drawing: BoBoDetailUi; this class reads the book and handles the input.
class BoBoBookDetailActivity final : public Activity {
 public:
  static constexpr int kUnchanged = 0;
  static constexpr int kChanged = 1;
  static constexpr int kDeleted = 2;

  BoBoBookDetailActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string path);
  ~BoBoBookDetailActivity() override;

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool buffersInputDuringRender() const override { return true; }

 private:
  enum class Action : uint8_t { Back, More, Read, Contents, Notes, Shelf, Delete };

  void reload();
  void loadDescription();
  void activate(Action action);
  void showMore();
  void addToShelf();
  void showMessage(const char* title, const char* message);
  void close();
  Action actionAtFocus(int focus) const;

  std::string path_;
  reading::LocalShelfSource::BookInfo info_;
  BookPosition position_;
  std::string description_;
  bool found_ = false;
  bool comic_ = false;
  std::unique_ptr<HomeCoverCache> cover_;
  boboread::VisibleBookCovers visibleCovers_;
  boboread::BoBoDetailUi::Hits hits_{};
  int focus_ = boboread::BoBoDetailUi::FocusRead;  // button cursor
  int result_ = kUnchanged;
};

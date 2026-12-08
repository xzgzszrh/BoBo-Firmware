#pragma once
#include <HalMemory.h>

#include <array>

#include "WeReadBackground.h"
#include "WeReadCommunityStore.h"
#include "activities/Activity.h"

class WeReadCommunityActivity final : public Activity {
 public:
  WeReadCommunityActivity(GfxRenderer& renderer, MappedInputManager& input, std::string bookId, uint32_t chapter = 0,
                          const WeReadCommunity::Highlight* selected = nullptr);
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool buffersInputDuringRender() const override { return true; }
  bool preventAutoSleep() override { return active_ || pending_; }

 private:
  void request(WeReadBackground::Job job, bool approved = false);
  void poll();
  void select(size_t index);
  void loadThoughts();
  void next(int direction);
  void wrapThought();
  void adoptThoughts(WeReadCommunity::ThoughtPage&& page);
  std::string bookId_;
  uint32_t chapter_ = 0;
  WeReadCommunity::HighlightPage highlights_;
  WeReadCommunity::Highlight selected_;
  WeReadCommunity::ThoughtPage thoughts_;
  std::vector<std::string> thoughtLines_;
  HalMemory::PsramBuffer backdrop_;
  size_t backdropBytes_ = 0;
  bool detail_ = false, direct_ = false, active_ = false, pending_ = false, approved_ = false;
  uint32_t generation_ = 0, requestCursor_ = 0;
  uint64_t requestSyncKey_ = 0;
  uint32_t displayedCursor_ = 0;
  std::array<uint32_t, 16> previousCursors_{};
  size_t previousCount_ = 0;
  size_t listPage_ = 0, thoughtIndex_ = 0, textPage_ = 0;
  int rows_ = 1, footerY_ = 0, sheetBottom_ = 0, listTop_ = 0;
  bool linesDirty_ = true;
  const char* status_ = nullptr;
  WeReadBackground::Job job_ = WeReadBackground::Job::Highlights;
};

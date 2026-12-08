#pragma once

#include "WeReadReadingSync.h"
#include "reading/ProgressSync.h"

// 微信读书's reading::ProgressSync: the open book against its cloud position.
//
// At open, a cloud position read recently (shelf sync, an earlier fetch) or
// held by an earlier sync decides the first page before it is drawn; a fresh
// comparison runs in the background (WeReadReadingSync::requestCloudCheck) and
// arrives through poll(). The rules are reading::decideSync / syncAction.
class WeReadProgressSync final : public reading::ProgressSync {
 public:
  explicit WeReadProgressSync(const char* bookId);
  ~WeReadProgressSync() override;

  void opened(const Epub& epub, int spine, std::optional<uint32_t> visibleOffset, bool hasLocalProgress,
              reading::ReaderTarget& start) override;
  void pageShown(const Epub& epub, int spine, uint32_t visibleOffset, float fraction) override;
  reading::ProgressOffer poll(const Epub& epub) override;
  void resolve(bool jumped) override;
  void closed() override;

  // Reader position for a cloud mark: contents entry by chapter uid, native
  // offset to visible text offset. False when the book has no such chapter.
  static bool targetFor(const char* bookId, const Epub& epub, const WeReadReadingSync::CloudMark& mark,
                        reading::ReaderTarget& out, int& chapterNumber);

 private:
  char bookId_[64] = {};
  WeReadReadingSync::CloudMark offered_{};
  // An Ask decided at open, shown once the first page is up.
  reading::ProgressOffer openAsk_{};
  int lastLocalPercent_ = -1;
  bool open_ = false;
};

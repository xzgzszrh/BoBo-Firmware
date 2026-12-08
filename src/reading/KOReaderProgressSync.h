#pragma once

#include "ProgressSync.h"

// KOReader sync's reading::ProgressSync for a local book (KOReaderSync.h does
// the work). At open a background fetch compares the book with its kosync
// record; the result arrives through poll() under the same rules as 微信读书
// (reading::decideSync / syncAction) plus 冲突时. Moves go up debounced in the
// background while Wi-Fi is connected, and once more when the book closes.
class KOReaderProgressSync final : public reading::ProgressSync {
 public:
  KOReaderProgressSync() = default;
  ~KOReaderProgressSync() override;

  void opened(const Epub& epub, int spine, std::optional<uint32_t> visibleOffset, bool hasLocalProgress,
              reading::ReaderTarget& start) override;
  void pageShown(const Epub& epub, int spine, uint32_t visibleOffset, float fraction) override;
  reading::ProgressOffer poll(const Epub& epub) override;
  void resolve(bool jumped) override;
  void closed() override;

 private:
  bool open_ = false;
};

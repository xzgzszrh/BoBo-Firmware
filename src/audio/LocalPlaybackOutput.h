#pragma once
#include "LocalMediaCatalog.h"
#include "StationInput.h"

namespace bobo::audio::playback {
class LocalPlaybackOutput final : public PlaybackOutput {
 public:
  explicit LocalPlaybackOutput(LocalMediaCatalog& catalog) : catalog_(catalog) {}
  Result start(const PlaybackMedia& media, uint32_t ms, uint32_t run, PlaybackRoute& route) override;
  uint32_t release() override;
  uint32_t positionMs();
  Result pump(bool& ended);  // Ok + ended: final audible sample has drained
  uint32_t ticket() const;
  const char* stationTitle() const;
  // Borrowed only across service.play() on this executor. An acquired output retains its own input.
  StationInput* openingStation = nullptr;
  const std::atomic<bool>* openingCancelled = nullptr;

 private:
  struct Run;
  void close();
  LocalMediaCatalog& catalog_;
  Run* active_ = nullptr;
};
}  // namespace bobo::audio::playback

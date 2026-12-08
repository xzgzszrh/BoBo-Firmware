#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace WeReadReadingSync {
struct Position {
  uint32_t spine = 0, visibleOffset = 0, percent = 0;
};
// A position in the cloud: chapter uid and native chapter offset, the book percent and the server's
// updateTime for it (server clock, 0 when the response carried none).
struct CloudMark {
  uint32_t chapterUid = 0, chapterIndex = 0, chapterOffset = 0, percent = 0, updatedAt = 0;
};
inline constexpr uint32_t kLedgerMagicV1 = 0x31534452;  // RDS1
inline constexpr uint32_t kLedgerMagic = 0x32534452;    // RDS2
struct Ledger {
  uint32_t magic = kLedgerMagic, generation = 0;
  char owner[64] = {}, book[64] = {};
  uint32_t seconds = 0, acknowledgedSeconds = 0;
  // lastReadAt follows reading activity (time ticks too); progress decisions use localChangedAt.
  uint32_t lastReadAt = 0, positionSequence = 0, acknowledgedPosition = 0;
  Position position;
  uint32_t inFlight = 0, flightSeconds = 0, flightBaseline = 0, flightAt = 0, flightPositionSequence = 0;
  uint32_t flightChapter = 0, flightChapterIndex = 0, flightOffset = 0, flightPercent = 0;
  // Server-clock time of the last real move of `position` (a page turn or a jump; never an open or
  // a reading-time tick). 0 when the clock could not be trusted at that moment.
  uint32_t localChangedAt = 0;
  // The cloud position this record was last reconciled with: uploaded and read back, applied, or
  // declined. The cloud has moved since when its updateTime (or position) differs from this.
  CloudMark seen;
  // A cloud position that beat this device's but is not applied yet: the open reader picks it up,
  // else the next open does. updatedAt == 0 and chapterUid == 0: none.
  CloudMark held;
  uint32_t reserved[4] = {};
  uint32_t checksum = 0;
};
// The record before seen/held existed; read once and upgraded in place.
struct LedgerV1 {
  uint32_t magic, generation;
  char owner[64], book[64];
  uint32_t seconds, acknowledgedSeconds;
  uint32_t lastReadAt, positionSequence, acknowledgedPosition;
  Position position;
  uint32_t inFlight, flightSeconds, flightBaseline, flightAt, flightPositionSequence;
  uint32_t flightChapter, flightChapterIndex, flightOffset, flightPercent;
  uint32_t checksum;
};
static_assert(offsetof(Ledger, localChangedAt) == offsetof(LedgerV1, checksum), "v2 extends the v1 layout");

template <typename T>
inline uint32_t recordCrc(const T& value) {
  uint32_t crc = 0xffffffff;
  const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
  for (size_t i = 0; i < offsetof(T, checksum); ++i) {
    crc ^= bytes[i];
    for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
  }
  return ~crc;
}
inline uint32_t checksum(const Ledger& value) { return recordCrc(value); }
inline bool hasMark(const CloudMark& mark) { return mark.chapterUid != 0 || mark.updatedAt != 0; }
inline bool valid(const Ledger& value) {
  return value.magic == kLedgerMagic && value.acknowledgedSeconds <= value.seconds &&
         value.acknowledgedPosition <= value.positionSequence && value.position.percent <= 100 &&
         value.flightSeconds <= 300 && value.inFlight <= 1 && value.seen.percent <= 100 && value.held.percent <= 100 &&
         value.checksum == checksum(value) && memchr(value.owner, 0, sizeof(value.owner)) &&
         memchr(value.book, 0, sizeof(value.book));
}
// A v1 record keeps every field; it has never been reconciled with the cloud.
inline bool upgrade(const LedgerV1& old, Ledger& out) {
  if (old.magic != kLedgerMagicV1 || old.checksum != recordCrc(old)) return false;
  out = Ledger{};
  memcpy(static_cast<void*>(&out), &old, offsetof(LedgerV1, checksum));
  out.magic = kLedgerMagic;
  out.checksum = checksum(out);
  return valid(out);
}
inline bool pending(const Ledger& value) {
  return value.seconds > value.acknowledgedSeconds || value.positionSequence > value.acknowledgedPosition ||
         value.inFlight;
}
inline bool pendingPosition(const Ledger& value) { return value.positionSequence > value.acknowledgedPosition; }
// A held cloud position blocks the upload: the cloud is newer until the reader resolves it.
inline bool uploadable(const Ledger& value, bool durationEnabled) {
  return (pendingPosition(value) && !hasMark(value.held)) || (durationEnabled && pending(value));
}
inline void acknowledgePosition(Ledger& value, uint32_t sequence) {
  value.acknowledgedPosition = std::max(value.acknowledgedPosition, std::min(sequence, value.positionSequence));
  if (value.inFlight && value.flightSeconds == 0 && value.acknowledgedPosition >= value.flightPositionSequence)
    value.inFlight = 0;
}
inline void acknowledge(Ledger& value, uint32_t seconds, uint32_t positionSequence) {
  value.acknowledgedSeconds = std::min(value.seconds, value.acknowledgedSeconds + seconds);
  value.acknowledgedPosition = std::max(value.acknowledgedPosition, std::min(positionSequence, value.positionSequence));
  value.inFlight = value.flightSeconds = 0;
}
// Time accrues only while book text is visible. An unattended page is capped
// at five minutes; a real input or a new page re-arms the inactivity window.
class ReadingClock {
 public:
  void reset(uint32_t now) {
    previous_ = activeAt_ = now;
    remainder_ = 0;
    active_ = false;
  }
  uint32_t tick(uint32_t now, bool visible, bool interaction) {
    if (visible && !active_) activeAt_ = now;
    uint32_t seconds = 0;
    if (visible && active_) {
      const uint32_t before = previous_ - activeAt_;
      const uint32_t elapsed = now - previous_;
      const uint32_t allowed = before < IDLE_MS ? std::min(elapsed, IDLE_MS - before) : 0;
      remainder_ += allowed;
      seconds = remainder_ / 1000;
      remainder_ %= 1000;
    }
    if (interaction) activeAt_ = now;
    previous_ = now;
    active_ = visible;
    return seconds;
  }

 private:
  static constexpr uint32_t IDLE_MS = 5 * 60 * 1000;
  uint32_t previous_ = 0, activeAt_ = 0, remainder_ = 0;
  bool active_ = false;
};
}  // namespace WeReadReadingSync

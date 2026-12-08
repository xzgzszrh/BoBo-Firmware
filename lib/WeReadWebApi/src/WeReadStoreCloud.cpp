#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "WeReadStore.h"
#include <bobo/time.h>
namespace WeReadStore {
namespace {

// A position read this long ago (server clock) is still acted on at open
// without asking the cloud first.
constexpr uint32_t kFreshSeconds = 15 * 60;

struct CloudHeader {
  uint32_t magic;
  uint16_t version;
  uint16_t recordSize;
  uint32_t count;
};
static_assert(sizeof(CloudHeader) == 12);

std::mutex clockMutex;
uint32_t calibratedEpoch = 0;
uint32_t calibratedMillis = 0;

// Serializes the in-place update against the shelf sync replacing the file.
std::mutex cloudFileMutex;

int monthNumber(const char* name) {
  static constexpr const char* kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                            "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  for (int i = 0; i < 12; ++i)
    if (!strncmp(name, kMonths[i], 3)) return i + 1;
  return 0;
}

// Days since 1970-01-01 of a proleptic Gregorian date.
int64_t daysFromCivil(int year, const unsigned month, const unsigned day) {
  year -= month <= 2;
  const int era = (year >= 0 ? year : year - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(year - era * 400);
  const unsigned doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

bool validHeader(bobo::storage::File& file, uint32_t& count) {
  CloudHeader header{};
  count = 0;
  if (!file.seek(0) || file.read(&header, sizeof(header)) != static_cast<int>(sizeof(header)) ||
      header.magic != kCloudPositionMagic || header.version != kIndexVersion ||
      header.recordSize != sizeof(CloudPosition) ||
      file.fileSize64() != sizeof(CloudHeader) + static_cast<uint64_t>(header.count) * sizeof(CloudPosition))
    return false;
  count = header.count;
  return true;
}

std::string localProgressPath(const char* bookId) { return bookDirectory(bookId) + "/local-progress.bin"; }

}  // namespace

void noteServerDate(const char* value) {
  // RFC 7231 IMF-fixdate: "Sun, 06 Nov 1994 08:49:37 GMT".
  if (!value) return;
  const char* comma = strchr(value, ',');
  int day = 0, year = 0, hour = 0, minute = 0, second = 0;
  char month[4] = {};
  if (sscanf(comma ? comma + 1 : value, " %d %3s %d %d:%d:%d", &day, month, &year, &hour, &minute, &second) != 6)
    return;
  const int monthIndex = monthNumber(month);
  if (!monthIndex || year < 2025 || year > 2100 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60)
    return;
  const int64_t epoch = daysFromCivil(year, monthIndex, day) * 86400 + hour * 3600 + minute * 60 + second;
  std::lock_guard<std::mutex> lock(clockMutex);
  calibratedEpoch = static_cast<uint32_t>(epoch);
  calibratedMillis = bobo::time::millis();
}

uint32_t serverNow() {
  std::lock_guard<std::mutex> lock(clockMutex);
  if (!calibratedEpoch) return 0;
  return calibratedEpoch + (bobo::time::millis() - calibratedMillis) / 1000;
}

bool CloudPositionWriter::begin() {
  return ensureRoot() && writer_.begin(kCloudPositionsPath, kCloudPositionMagic, sizeof(CloudPosition));
}

bool CloudPositionWriter::append(const CloudPosition& position) { return writer_.append(&position); }

bool CloudPositionWriter::finish() {
  std::lock_guard<std::mutex> lock(cloudFileMutex);
  return writer_.finish();
}

void CloudPositionWriter::abort() { writer_.abort(); }

bool findCloudPosition(const char* bookId, CloudPosition& out) {
  if (!bookId || !*bookId) return false;
  std::lock_guard<std::mutex> lock(cloudFileMutex);
  bobo::storage::File file;
  uint32_t count = 0;
  if (!bobo::storage::exists(kCloudPositionsPath) || !bobo::storage::openFileForRead("WR", kCloudPositionsPath, file) ||
      !validHeader(file, count))
    return false;
  // 16 records per read: a 1000-book shelf is ~63 reads instead of 1000.
  constexpr uint32_t kChunk = 16;
  auto chunk = makeUniqueNoThrow<CloudPosition[]>(kChunk);
  if (!chunk) return false;
  for (uint32_t i = 0; i < count; i += kChunk) {
    const uint32_t n = std::min(kChunk, count - i);
    if (file.read(chunk.get(), n * sizeof(CloudPosition)) != static_cast<int>(n * sizeof(CloudPosition))) return false;
    for (uint32_t j = 0; j < n; ++j) {
      if (!memchr(chunk[j].bookId, 0, sizeof(chunk[j].bookId)) || strcmp(chunk[j].bookId, bookId) != 0) continue;
      out = chunk[j];
      return out.percent <= 100;
    }
  }
  return false;
}

bool storeCloudPosition(const CloudPosition& position) {
  if (!position.bookId[0] || !memchr(position.bookId, 0, sizeof(position.bookId)) || !ensureRoot()) return false;
  std::lock_guard<std::mutex> lock(cloudFileMutex);
  uint32_t count = 0;
  {
    bobo::storage::File file = bobo::storage::exists(kCloudPositionsPath) ? bobo::storage::open(kCloudPositionsPath, O_RDWR) : bobo::storage::File();
    if (file && validHeader(file, count)) {
      CloudPosition record;
      for (uint32_t i = 0; i < count; ++i) {
        if (file.read(&record, sizeof(record)) != static_cast<int>(sizeof(record))) return false;
        if (strncmp(record.bookId, position.bookId, sizeof(record.bookId)) != 0) continue;
        return file.seek(sizeof(CloudHeader) + static_cast<size_t>(i) * sizeof(CloudPosition)) &&
               file.write(&position, sizeof(position)) == sizeof(position);
      }
      ++count;
      const bool appended = file.seek(sizeof(CloudHeader) + static_cast<size_t>(count - 1) * sizeof(CloudPosition)) &&
                            file.write(&position, sizeof(position)) == sizeof(position) &&
                            file.seek(offsetof(CloudHeader, count)) && file.write(&count, sizeof(count)) == sizeof(count);
      file.flush();
      return appended;
    }
  }
  bobo::storage::File file;
  const CloudHeader header{kCloudPositionMagic, kIndexVersion, sizeof(CloudPosition), 1};
  if (!bobo::storage::openFileForWrite("WR", kCloudPositionsPath, file)) return false;
  const bool written = file.write(&header, sizeof(header)) == sizeof(header) &&
                       file.write(&position, sizeof(position)) == sizeof(position);
  file.flush();
  return written;
}

bool cloudPositionFresh(const CloudPosition& position) {
  const uint32_t now = serverNow();
  return now && position.fetchedAt && now >= position.fetchedAt && now - position.fetchedAt < kFreshSeconds;
}

bool loadLocalProgress(const char* bookId, float& fraction) {
  fraction = 0.0f;
  if (!bookId || !bookId[0]) return false;
  InitialProgress progress;
  // One path walk: open() fails quietly for a book never read here.
  bobo::storage::File file = bobo::storage::open(localProgressPath(bookId).c_str());
  if (!file || file.fileSize64() != sizeof(progress) ||
      file.read(&progress, sizeof(progress)) != static_cast<int>(sizeof(progress)) ||
      progress.magic != kLocalProgressMagic || progress.millionths > 1000000)
    return false;
  fraction = static_cast<float>(progress.millionths) / 1000000.0f;
  return true;
}

bool saveLocalProgress(const char* bookId, const float fraction) {
  if (!bookId || !bookId[0] || !std::isfinite(fraction) || fraction < 0.0f || fraction > 1.0f) return false;
  const std::string bookDir = bookDirectory(bookId);
  if (!ensureRoot() || !bobo::storage::ensureDirectoryExists(bookDir.c_str())) return false;
  const InitialProgress progress{kLocalProgressMagic, static_cast<uint32_t>(fraction * 1000000.0f + 0.5f)};
  bobo::storage::File file;
  if (!bobo::storage::openFileForWrite("WR", localProgressPath(bookId), file)) return false;
  return file.write(&progress, sizeof(progress)) == sizeof(progress);
}

}  // namespace WeReadStore

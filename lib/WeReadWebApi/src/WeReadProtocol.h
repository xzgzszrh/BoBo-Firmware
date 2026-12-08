#pragma once

#include <StreamingJsonParser.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace WeReadProtocol {

using Md5Function = bool (*)(const uint8_t* data, size_t len, char out[33]);

enum class ImageType : uint8_t { None, Detect, Jpeg, Png };

bool mergeRuntimeCookie(char* header, size_t headerSize, const char* name, size_t nameLen, const char* value,
                        size_t valueLen);
ImageType normalizeCoverImageUrl(const char* source, char* output, size_t outputSize);
uint32_t parseUint32OrZero(const char* value, size_t len);
uint32_t hashAppId(const char* value, size_t len);
bool hasUsablePclts(const char* value);

struct RemoteProgress {
  char chapterUid[64] = {};
  float percent = 0.0f;
  uint32_t chapterOffset = 0;
  uint32_t updateTime = 0;
  uint32_t readingTime = 0, chapterIndex = 0;
  bool hasChapterOffset = false;
  bool hasUpdateTime = false;
  bool hasAppId = false;
};

class RemoteProgressParser {
 public:
  explicit RemoteProgressParser(const char* requestedBookId);

  bool reset();
  bool feed(const uint8_t* data, size_t len);
  bool complete() const;
  bool completeDocument() const { return rootClosed_ && !parser_.hasError(); }
  bool bookSeen() const { return bookSeen_; }
  bool onShelf() const { return shelfSeen_; }
  int errorCode() const { return errorCode_; }
  const RemoteProgress& progress() const { return progress_; }

 private:
  static constexpr size_t kMaxObjectDepth = 8;

  enum class Field : uint8_t {
    None,
    Books,
    BookId,
    Progress,
    ChapterUid,
    ChapterOffset,
    UpdateTime,
    ReadingTime,
    ChapterIndex,
    AppId,
    ErrorCode,
  };

  struct Candidate {
    char bookId[64] = {};
    char chapterUid[64] = {};
    float progress = 0.0f;
    uint32_t chapterOffset = 0;
    uint32_t updateTime = 0;
    uint32_t readingTime = 0, chapterIndex = 0;
    bool hasBookId = false;
    bool shelfEntry = false;
    bool hasProgress = false;
    bool hasChapterOffset = false;
    bool hasUpdateTime = false;
    bool hasAppId = false;
  };

  static JsonCallbacks callbacks(RemoteProgressParser* parser);
  static void onKey(void* raw, const char* key, size_t len);
  static void onValue(void* raw, const char* value, size_t len);
  static void onObjectStart(void* raw);
  static void onObjectEnd(void* raw);
  static void onArrayStart(void* raw);
  static void onArrayEnd(void* raw);

  Candidate* currentCandidate();
  void acceptCandidate(const Candidate& candidate);

  const char* requestedBookId_;
  StreamingJsonParser parser_;
  Candidate candidates_[kMaxObjectDepth] = {};
  RemoteProgress progress_;
  Field field_ = Field::None;
  uint8_t objectDepth_ = 0;
  uint8_t containerDepth_ = 0;
  uint8_t booksDepth_ = 0;
  uint8_t bestDepth_ = UINT8_MAX;
  int bestScore_ = -1;
  int errorCode_ = 0;
  bool rootClosed_ = false, bookSeen_ = false, shelfSeen_ = false;
};

bool encodeId(const char* value, Md5Function md5, char* out, size_t outSize);
bool signQuery(const char* query, char* out, size_t outSize);
bool urlEncode(const char* value, char* out, size_t outSize);

// StreamingJsonParser intentionally passes \uXXXX through literally. Decode
// those escapes into UTF-8 while copying into a bounded record field.
size_t decodeJsonString(const char* value, size_t len, char* out, size_t outSize);

uint32_t crc32Update(uint32_t crc, const uint8_t* data, size_t len);

}  // namespace WeReadProtocol

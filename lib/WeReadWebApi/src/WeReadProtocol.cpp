#include "WeReadProtocol.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>

namespace WeReadProtocol {
namespace {

bool append(char* out, size_t outSize, size_t& pos, const char* value, size_t len) {
  if (pos + len >= outSize) return false;
  memcpy(out + pos, value, len);
  pos += len;
  out[pos] = '\0';
  return true;
}

bool appendChar(char* out, size_t outSize, size_t& pos, char value) { return append(out, outSize, pos, &value, 1); }

int hexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool appendUtf8(uint32_t cp, char* out, size_t outSize, size_t& pos) {
  char bytes[4];
  size_t count = 0;
  if (cp <= 0x7F) {
    bytes[count++] = static_cast<char>(cp);
  } else if (cp <= 0x7FF) {
    bytes[count++] = static_cast<char>(0xC0 | (cp >> 6));
    bytes[count++] = static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp <= 0xFFFF) {
    bytes[count++] = static_cast<char>(0xE0 | (cp >> 12));
    bytes[count++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    bytes[count++] = static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp <= 0x10FFFF) {
    bytes[count++] = static_cast<char>(0xF0 | (cp >> 18));
    bytes[count++] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    bytes[count++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    bytes[count++] = static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    return false;
  }
  return append(out, outSize, pos, bytes, count);
}

bool parseHex4(const char* value, uint32_t& cp) {
  cp = 0;
  for (int i = 0; i < 4; ++i) {
    const int digit = hexValue(value[i]);
    if (digit < 0) return false;
    cp = (cp << 4) | static_cast<uint32_t>(digit);
  }
  return true;
}

bool validCookieName(const char* name, const size_t len) {
  if (!name || len < 4 || memcmp(name, "wr_", 3) != 0) return false;
  for (size_t i = 0; i < len; ++i) {
    const auto value = static_cast<uint8_t>(name[i]);
    if (!std::isalnum(value) && value != '_' && value != '-') return false;
  }
  return true;
}

bool validCookieValue(const char* value, const size_t len) {
  if (!value && len != 0) return false;
  for (size_t i = 0; i < len; ++i) {
    const auto byte = static_cast<uint8_t>(value[i]);
    if (byte < 0x21 || byte > 0x7E || byte == ';') return false;
  }
  return true;
}

}  // namespace

uint32_t parseUint32OrZero(const char* value, const size_t len) {
  if (!value || len == 0) return 0;
  uint32_t result = 0;
  for (size_t i = 0; i < len; ++i) {
    if (value[i] < '0' || value[i] > '9') return 0;
    const uint32_t digit = static_cast<uint32_t>(value[i] - '0');
    if (result > (UINT32_MAX - digit) / 10) return 0;
    result = result * 10 + digit;
  }
  return result;
}

uint32_t hashAppId(const char* value, const size_t len) {
  if (!value && len != 0) return 0;
  uint32_t hash = 2166136261U;
  for (size_t i = 0; i < len; ++i) {
    hash ^= static_cast<uint8_t>(value[i]);
    hash *= 16777619U;
  }
  return hash;
}

bool hasUsablePclts(const char* value) { return value && value[0] && strcmp(value, "0") != 0; }

RemoteProgressParser::RemoteProgressParser(const char* requestedBookId)
    : requestedBookId_(requestedBookId), parser_(callbacks(this)) {
  reset();
}

JsonCallbacks RemoteProgressParser::callbacks(RemoteProgressParser* parser) {
  return {parser,        onKey,       onValue,      onValue,    nullptr, nullptr,
          onObjectStart, onObjectEnd, onArrayStart, onArrayEnd, nullptr};
}

bool RemoteProgressParser::reset() {
  std::fill(std::begin(candidates_), std::end(candidates_), Candidate{});
  progress_ = {};
  field_ = Field::None;
  objectDepth_ = 0;
  containerDepth_ = 0;
  bestDepth_ = UINT8_MAX;
  bestScore_ = -1;
  errorCode_ = 0;
  rootClosed_ = false;
  bookSeen_ = false;
  shelfSeen_ = false;
  booksDepth_ = 0;
  parser_.reset();
  return true;
}

bool RemoteProgressParser::feed(const uint8_t* data, const size_t len) {
  if (!data && len != 0) return false;
  parser_.feed(reinterpret_cast<const char*>(data), len);
  return !parser_.hasError();
}

bool RemoteProgressParser::complete() const { return rootClosed_ && !parser_.hasError() && bestScore_ >= 0; }

RemoteProgressParser::Candidate* RemoteProgressParser::currentCandidate() {
  return objectDepth_ > 0 && objectDepth_ <= kMaxObjectDepth ? &candidates_[objectDepth_ - 1] : nullptr;
}

void RemoteProgressParser::acceptCandidate(const Candidate& candidate) {
  const bool bookMatches = candidate.hasBookId && requestedBookId_ && strcmp(candidate.bookId, requestedBookId_) == 0;
  if (bookMatches) bookSeen_ = true;
  if (bookMatches && candidate.shelfEntry) shelfSeen_ = true;
  if (!candidate.hasProgress || !bookMatches) return;

  const int score = static_cast<int>(candidate.hasBookId) + static_cast<int>(candidate.chapterUid[0] != '\0') +
                    static_cast<int>(candidate.hasChapterOffset) + static_cast<int>(candidate.hasUpdateTime) +
                    static_cast<int>(candidate.hasAppId);
  if (score < bestScore_ || (score == bestScore_ && objectDepth_ >= bestDepth_)) return;

  memcpy(progress_.chapterUid, candidate.chapterUid, sizeof(progress_.chapterUid));
  progress_.percent = candidate.progress;
  progress_.chapterOffset = candidate.chapterOffset;
  progress_.updateTime = candidate.updateTime;
  progress_.readingTime = candidate.readingTime;
  progress_.chapterIndex = candidate.chapterIndex;
  progress_.hasChapterOffset = candidate.hasChapterOffset && candidate.chapterUid[0] != '\0';
  progress_.hasUpdateTime = candidate.hasUpdateTime;
  progress_.hasAppId = candidate.hasAppId;
  bestDepth_ = objectDepth_;
  bestScore_ = score;
}

void RemoteProgressParser::onKey(void* raw, const char* key, size_t) {
  auto& parser = *static_cast<RemoteProgressParser*>(raw);
  if (strcmp(key, "books") == 0 && parser.containerDepth_ == 1) {
    parser.field_ = Field::Books;
  } else if (strcmp(key, "bookId") == 0 || strcmp(key, "book_id") == 0) {
    parser.field_ = Field::BookId;
  } else if (strcmp(key, "progress") == 0 || strcmp(key, "readingProgress") == 0 || strcmp(key, "bookProgress") == 0) {
    parser.field_ = Field::Progress;
  } else if (strcmp(key, "chapterUid") == 0 || strcmp(key, "chapterId") == 0 || strcmp(key, "chapter_uid") == 0) {
    parser.field_ = Field::ChapterUid;
  } else if (strcmp(key, "chapterOffset") == 0 || strcmp(key, "chapterPos") == 0 || strcmp(key, "offset") == 0 ||
             strcmp(key, "chapter_offset") == 0) {
    parser.field_ = Field::ChapterOffset;
  } else if (strcmp(key, "readingTime") == 0) {
    parser.field_ = Field::ReadingTime;
  } else if (strcmp(key, "chapterIdx") == 0) {
    parser.field_ = Field::ChapterIndex;
  } else if (strcmp(key, "updateTime") == 0 || strcmp(key, "update_time") == 0) {
    parser.field_ = Field::UpdateTime;
  } else if (strcmp(key, "appId") == 0 || strcmp(key, "app_id") == 0) {
    parser.field_ = Field::AppId;
  } else if (strcmp(key, "errcode") == 0 || strcmp(key, "errCode") == 0) {
    parser.field_ = Field::ErrorCode;
  } else {
    parser.field_ = Field::None;
  }
}

void RemoteProgressParser::onValue(void* raw, const char* value, const size_t len) {
  auto& parser = *static_cast<RemoteProgressParser*>(raw);
  Candidate* candidate = parser.currentCandidate();
  if (parser.field_ == Field::ErrorCode) {
    parser.errorCode_ = atoi(value);
  } else if (candidate) {
    switch (parser.field_) {
      case Field::BookId:
        decodeJsonString(value, len, candidate->bookId, sizeof(candidate->bookId));
        candidate->hasBookId = candidate->bookId[0] != '\0';
        break;
      case Field::Progress: {
        char number[32] = {};
        if (len < sizeof(number)) {
          memcpy(number, value, len);
          char* end = nullptr;
          const float parsed = strtof(number, &end);
          if (end && *end == '\0' && std::isfinite(parsed) && parsed >= 0.0f && parsed <= 100.0f) {
            candidate->progress = parsed;
            candidate->hasProgress = true;
          }
        }
        break;
      }
      case Field::ChapterUid:
        decodeJsonString(value, len, candidate->chapterUid, sizeof(candidate->chapterUid));
        break;
      case Field::ChapterOffset:
        candidate->chapterOffset = parseUint32OrZero(value, len);
        candidate->hasChapterOffset = candidate->chapterOffset != 0 || (len == 1 && value && value[0] == '0');
        break;
      case Field::ReadingTime:
        candidate->readingTime = parseUint32OrZero(value, len);
        break;
      case Field::ChapterIndex:
        candidate->chapterIndex = parseUint32OrZero(value, len);
        break;
      case Field::UpdateTime:
        candidate->updateTime = parseUint32OrZero(value, len);
        candidate->hasUpdateTime = candidate->updateTime != 0 || (len == 1 && value && value[0] == '0');
        break;
      case Field::AppId:
        if (len > 0 && len < 64) {
          char appId[64];
          const size_t decoded = decodeJsonString(value, len, appId, sizeof(appId));
          if (decoded > 0) {
            candidate->hasAppId = true;
          }
        }
        break;
      case Field::None:
      case Field::Books:
      case Field::ErrorCode:
        break;
    }
  }
  parser.field_ = Field::None;
}

void RemoteProgressParser::onObjectStart(void* raw) {
  auto& parser = *static_cast<RemoteProgressParser*>(raw);
  ++parser.containerDepth_;
  ++parser.objectDepth_;
  if (Candidate* candidate = parser.currentCandidate()) {
    *candidate = {};
    candidate->shelfEntry = parser.booksDepth_ && parser.containerDepth_ == parser.booksDepth_ + 1;
  }
  parser.field_ = Field::None;
}

void RemoteProgressParser::onObjectEnd(void* raw) {
  auto& parser = *static_cast<RemoteProgressParser*>(raw);
  if (const Candidate* candidate = parser.currentCandidate()) parser.acceptCandidate(*candidate);
  if (parser.containerDepth_ == 1) parser.rootClosed_ = true;
  if (parser.objectDepth_ > 0) --parser.objectDepth_;
  if (parser.containerDepth_ > 0) --parser.containerDepth_;
  parser.field_ = Field::None;
}

void RemoteProgressParser::onArrayStart(void* raw) {
  auto& parser = *static_cast<RemoteProgressParser*>(raw);
  ++parser.containerDepth_;
  if (parser.field_ == Field::Books) parser.booksDepth_ = parser.containerDepth_;
  parser.field_ = Field::None;
}

void RemoteProgressParser::onArrayEnd(void* raw) {
  auto& parser = *static_cast<RemoteProgressParser*>(raw);
  if (parser.booksDepth_ == parser.containerDepth_) parser.booksDepth_ = 0;
  if (parser.containerDepth_ == 1) parser.rootClosed_ = true;
  if (parser.containerDepth_ > 0) --parser.containerDepth_;
  parser.field_ = Field::None;
}

static_assert(sizeof(RemoteProgressParser) <= 4096, "WeRead progress parser exceeds its fixed stack budget");

bool mergeRuntimeCookie(char* header, const size_t headerSize, const char* name, const size_t nameLen,
                        const char* value, const size_t valueLen) {
  if (!header || headerSize == 0 || nameLen >= headerSize || valueLen >= headerSize ||
      !validCookieName(name, nameLen) || !validCookieValue(value, valueLen)) {
    return false;
  }
  const size_t headerLen = strnlen(header, headerSize);
  if (headerLen == headerSize) return false;

  size_t entryStart = 0;
  while (entryStart < headerLen) {
    const char* equals = static_cast<const char*>(memchr(header + entryStart, '=', headerLen - entryStart));
    if (!equals) return false;
    const size_t entryNameLen = static_cast<size_t>(equals - header - entryStart);
    const char* separator = strstr(equals + 1, "; ");
    const size_t entryEnd = separator ? static_cast<size_t>(separator - header) : headerLen;
    if (entryNameLen == nameLen && memcmp(header + entryStart, name, nameLen) == 0) {
      const size_t oldValueStart = static_cast<size_t>(equals - header) + 1;
      const size_t oldValueLen = entryEnd - oldValueStart;
      if (valueLen == 0) {
        const size_t removeStart = entryStart == 0 ? 0 : entryStart - 2;
        const size_t removeEnd = entryStart == 0 && separator ? entryEnd + 2 : entryEnd;
        memmove(header + removeStart, header + removeEnd, headerLen - removeEnd + 1);
        return true;
      }
      const size_t baseLength = headerLen - oldValueLen;
      if (valueLen >= headerSize - baseLength) return false;
      memmove(header + oldValueStart + valueLen, header + entryEnd, headerLen - entryEnd + 1);
      memcpy(header + oldValueStart, value, valueLen);
      return true;
    }
    entryStart = entryEnd + (separator ? 2 : 0);
  }

  if (valueLen == 0) return true;
  const size_t separatorLen = headerLen == 0 ? 0 : 2;
  const size_t available = headerSize - headerLen - 1;
  const size_t prefixLength = separatorLen + nameLen + 1;
  if (prefixLength > available || valueLen > available - prefixLength) return false;
  size_t pos = headerLen;
  if (separatorLen != 0) {
    header[pos++] = ';';
    header[pos++] = ' ';
  }
  memcpy(header + pos, name, nameLen);
  pos += nameLen;
  header[pos++] = '=';
  memcpy(header + pos, value, valueLen);
  header[pos + valueLen] = '\0';
  return true;
}

namespace {

bool normalizeHttpsUrl(const char* source, char* output, const size_t outputSize, const char*& path,
                       const char*& pathEnd) {
  if (!source || !output || outputSize < 10) return false;
  const auto hasScheme = [source](const char* scheme) {
    for (size_t i = 0; scheme[i]; ++i) {
      if (!source[i] || std::tolower(static_cast<unsigned char>(source[i])) != scheme[i]) return false;
    }
    return true;
  };
  static constexpr char kHttps[] = "https://";
  size_t written = 0;
  if (source[0] == '/' && source[1] == '/') {
    source += 2;
  } else if (hasScheme(kHttps)) {
    source += sizeof(kHttps) - 1;
  } else if (hasScheme("http://")) {
    // Shelf and detail payloads still carry plain-http cover URLs. The CDNs
    // serve the same path over TLS, and the client only speaks https.
    source += sizeof("http://") - 1;
  } else {
    return false;
  }
  memcpy(output, kHttps, sizeof(kHttps) - 1);
  written = sizeof(kHttps) - 1;

  while (*source && *source != '#') {
    if (written + 1 >= outputSize) return false;
    const unsigned char value = static_cast<unsigned char>(*source);
    if (value <= 0x20 || value == 0x7F || value == '"' || value == '\'' || value == '<' || value == '>' ||
        value == '\\') {
      return false;
    }
    if (strncmp(source, "&amp;", 5) == 0) {
      output[written++] = '&';
      source += 5;
      continue;
    }
    output[written++] = *source++;
  }
  output[written] = '\0';

  const char* host = output + 8;
  path = strchr(host, '/');
  if (!path || path == host || host[0] == '.' || path[-1] == '.') return false;
  bool previousDot = false;
  for (const char* cursor = host; cursor < path; ++cursor) {
    const unsigned char value = static_cast<unsigned char>(*cursor);
    if (!std::isalnum(value) && value != '.' && value != '-') return false;
    if (value == '.' && previousDot) return false;
    previousDot = value == '.';
  }
  pathEnd = strchr(path, '?');
  if (!pathEnd) pathEnd = output + written;
  return pathEnd > path && pathEnd[-1] != '/';
}

ImageType imageTypeFromPath(const char* path, const char* pathEnd) {
  const char* extension = pathEnd;
  while (extension > path && extension[-1] != '.') --extension;
  if (extension == path || extension[-1] != '.') return ImageType::None;
  const size_t extensionLen = static_cast<size_t>(pathEnd - extension);
  const auto extensionIs = [extension, extensionLen](const char* expected) {
    if (strlen(expected) != extensionLen) return false;
    for (size_t i = 0; i < extensionLen; ++i) {
      if (std::tolower(static_cast<unsigned char>(extension[i])) != expected[i]) return false;
    }
    return true;
  };
  if (extensionIs("jpg") || extensionIs("jpeg")) return ImageType::Jpeg;
  return extensionIs("png") ? ImageType::Png : ImageType::None;
}

}  // namespace

ImageType normalizeCoverImageUrl(const char* source, char* output, const size_t outputSize) {
  const char* path = nullptr;
  const char* pathEnd = nullptr;
  if (!normalizeHttpsUrl(source, output, outputSize, path, pathEnd)) return ImageType::None;
  const ImageType type = imageTypeFromPath(path, pathEnd);
  // An extensionless, .webp or otherwise unrecognised name is still worth a
  // request: the client asks for JPEG/PNG and sniffs the bytes it receives,
  // so the name alone never decides whether a cover is fetchable.
  return type != ImageType::None ? type : ImageType::Detect;
}

bool encodeId(const char* value, Md5Function md5, char* out, size_t outSize) {
  if (!value || !value[0] || !md5 || !out || outSize < 24) return false;

  const size_t valueLen = strlen(value);
  char firstHash[33] = {};
  if (!md5(reinterpret_cast<const uint8_t*>(value), valueLen, firstHash)) return false;

  size_t pos = 0;
  out[0] = '\0';
  if (!append(out, outSize, pos, firstHash, 3)) return false;

  bool numeric = true;
  for (size_t i = 0; i < valueLen; ++i) {
    if (value[i] < '0' || value[i] > '9') {
      numeric = false;
      break;
    }
  }
  if (!appendChar(out, outSize, pos, numeric ? '3' : '4') || !appendChar(out, outSize, pos, '2') ||
      !append(out, outSize, pos, firstHash + 30, 2)) {
    return false;
  }

  if (numeric) {
    for (size_t offset = 0; offset < valueLen; offset += 9) {
      if (offset != 0 && !appendChar(out, outSize, pos, 'g')) return false;
      const size_t count = std::min<size_t>(9, valueLen - offset);
      uint32_t number = 0;
      for (size_t i = 0; i < count; ++i) number = number * 10 + static_cast<uint32_t>(value[offset + i] - '0');
      char chunk[16];
      const int chunkLen = snprintf(chunk, sizeof(chunk), "%x", static_cast<unsigned>(number));
      char lengthHex[3];
      snprintf(lengthHex, sizeof(lengthHex), "%02x", chunkLen);
      if (!append(out, outSize, pos, lengthHex, 2) ||
          !append(out, outSize, pos, chunk, static_cast<size_t>(chunkLen))) {
        return false;
      }
    }
  } else {
    char encoded[260];
    size_t encodedLen = 0;
    encoded[0] = '\0';
    for (size_t i = 0; i < valueLen; ++i) {
      char byteHex[3];
      const int count = snprintf(byteHex, sizeof(byteHex), "%x", static_cast<unsigned char>(value[i]));
      if (!append(encoded, sizeof(encoded), encodedLen, byteHex, static_cast<size_t>(count))) return false;
    }
    char lengthHex[3];
    snprintf(lengthHex, sizeof(lengthHex), "%02x", static_cast<unsigned>(encodedLen));
    if (!append(out, outSize, pos, lengthHex, 2) || !append(out, outSize, pos, encoded, encodedLen)) return false;
  }

  while (pos < 20) {
    const size_t count = std::min<size_t>(20 - pos, 32);
    if (!append(out, outSize, pos, firstHash, count)) return false;
  }

  char finalHash[33] = {};
  if (!md5(reinterpret_cast<const uint8_t*>(out), pos, finalHash)) return false;
  return append(out, outSize, pos, finalHash, 3);
}

bool signQuery(const char* query, char* out, size_t outSize) {
  if (!query || !out || outSize < 9) return false;
  const size_t length = strlen(query);
  int64_t a = 0x15051505;
  int64_t b = a;
  size_t i = length;
  while (i > 1) {
    const auto current = static_cast<uint8_t>(query[i - 1]);
    const auto previous = static_cast<uint8_t>(query[i - 2]);
    a = (a ^ (static_cast<int64_t>(current) << ((length - i + 1) % 30))) & 0x7fffffff;
    b = (b ^ (static_cast<int64_t>(previous) << ((i - 1) % 30))) & 0x7fffffff;
    i -= 2;
  }
  return snprintf(out, outSize, "%llx", static_cast<unsigned long long>(a + b)) > 0;
}

bool urlEncode(const char* value, char* out, size_t outSize) {
  if (!value || !out || outSize == 0) return false;
  static constexpr char kHex[] = "0123456789ABCDEF";
  size_t pos = 0;
  out[0] = '\0';
  for (const auto* p = reinterpret_cast<const uint8_t*>(value); *p; ++p) {
    const uint8_t c = *p;
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
        c == '.' || c == '~') {
      if (!appendChar(out, outSize, pos, static_cast<char>(c))) return false;
    } else {
      const char encoded[] = {'%', kHex[c >> 4], kHex[c & 0x0F]};
      if (!append(out, outSize, pos, encoded, sizeof(encoded))) return false;
    }
  }
  return true;
}

size_t decodeJsonString(const char* value, size_t len, char* out, size_t outSize) {
  if (!out || outSize == 0) return 0;
  out[0] = '\0';
  if (!value) return 0;

  size_t pos = 0;
  for (size_t i = 0; i < len;) {
    if (i + 5 < len && value[i] == '\\' && value[i + 1] == 'u') {
      uint32_t cp = 0;
      if (parseHex4(value + i + 2, cp)) {
        i += 6;
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 5 < len && value[i] == '\\' && value[i + 1] == 'u') {
          uint32_t low = 0;
          if (parseHex4(value + i + 2, low) && low >= 0xDC00 && low <= 0xDFFF) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
            i += 6;
          } else {
            cp = 0xFFFD;
          }
        } else if (cp >= 0xD800 && cp <= 0xDFFF) {
          cp = 0xFFFD;
        }
        if (!appendUtf8(cp, out, outSize, pos)) break;
        continue;
      }
    }
    // A raw multi-byte character goes in whole or not at all: a full buffer must not end in half
    // of one (a broken last glyph of a long Chinese title or author).
    size_t n = 1;
    const auto lead = static_cast<unsigned char>(value[i]);
    if (lead >= 0xC0) {
      const size_t want = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
      while (n < want && i + n < len && (static_cast<unsigned char>(value[i + n]) & 0xC0) == 0x80) ++n;
    }
    if (!append(out, outSize, pos, value + i, n)) break;
    i += n;
  }
  return pos;
}

uint32_t crc32Update(uint32_t crc, const uint8_t* data, const size_t len) {
  static constexpr uint32_t kNibbleTable[16] = {
      0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
      0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C,
  };
  for (size_t i = 0; i < len; ++i) {
    crc = kNibbleTable[(crc ^ data[i]) & 0x0F] ^ (crc >> 4);
    crc = kNibbleTable[(crc ^ (data[i] >> 4)) & 0x0F] ^ (crc >> 4);
  }
  return crc;
}

}  // namespace WeReadProtocol

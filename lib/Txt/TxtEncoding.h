#pragma once

#include <cstddef>
#include <cstdint>

#include <bobo/storage_fwd.h>

namespace txt {

enum class Encoding : uint8_t { Utf8 = 0, Utf16Le = 1, Utf16Be = 2, Gb18030 = 3 };

const char* encodingName(Encoding encoding);

// Detects the encoding from a BOM, else by validating the start of the file as UTF-8
// (anything that is not UTF-8 is read as GBK/GB18030). `bomBytes` receives the BOM
// length to skip. `scratch` is caller-owned read space; the file position is left
// unspecified.
Encoding detectEncoding(bobo::storage::File& file, uint8_t* scratch, size_t scratchSize, uint32_t& bomBytes);

// Decodes one code point from p[0..avail). Returns the bytes consumed, or 0 when the
// sequence is cut off at the end of the buffer and more input follows (`final` false).
// Malformed input yields U+FFFD and always consumes at least one byte.
size_t decodeOne(Encoding encoding, const uint8_t* p, size_t avail, bool final, uint32_t& cp);

// Sequential code point reader over the byte range [start, end) of a file, through a
// caller-owned buffer (no allocation). Ranges must start on a character boundary.
class CodepointReader {
 public:
  CodepointReader(bobo::storage::File& file, Encoding encoding, uint8_t* buffer, size_t capacity)
      : file(file), encoding(encoding), buffer(buffer), capacity(capacity) {}

  bool begin(uint32_t start, uint32_t end);
  // Next code point and the source offset it starts at; false at the end of the range.
  bool next(uint32_t& cp, uint32_t& offset);
  // Source offset of the next code point.
  uint32_t position() const { return bufferStart + static_cast<uint32_t>(pos); }
  bool failed() const { return readError; }

 private:
  bool refill();

  bobo::storage::File& file;
  const Encoding encoding;
  uint8_t* const buffer;
  const size_t capacity;
  size_t pos = 0;
  size_t fill = 0;
  uint32_t bufferStart = 0;
  uint32_t readPos = 0;
  uint32_t end = 0;
  uint32_t refills = 0;
  bool readError = false;
};

}  // namespace txt

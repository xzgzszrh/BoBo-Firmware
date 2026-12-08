// Byte -> code point decoding for TXT books: UTF-8, UTF-16 (BOM) and GBK/GB18030,
// plus BOM / UTF-8-validity based detection.
#include "TxtEncoding.h"

#include <bobo/storage.h>
#include <bobo/os.h>

#include <algorithm>
#include <cstring>
#include <iterator>

#include "GbkTable.h"

namespace txt {
namespace {
constexpr uint32_t REPLACEMENT = 0xFFFD;
// A verdict needs a little non-ASCII text. A file whose first 64 KB are pure ASCII is
// scanned further (up to 512 KB) before it is taken as UTF-8.
constexpr uint32_t DETECT_BYTES = 64 * 1024;
constexpr uint32_t DETECT_ASCII_BYTES = 512 * 1024;

size_t decodeUtf8(const uint8_t* p, const size_t avail, const bool final, uint32_t& cp) {
  const uint8_t b0 = p[0];
  if (b0 < 0x80) {
    cp = b0;
    return 1;
  }
  size_t need;
  uint32_t value;
  uint8_t lo = 0x80;
  uint8_t hi = 0xBF;
  if (b0 >= 0xC2 && b0 <= 0xDF) {
    need = 2;
    value = b0 & 0x1F;
  } else if (b0 >= 0xE0 && b0 <= 0xEF) {
    need = 3;
    value = b0 & 0x0F;
    if (b0 == 0xE0) lo = 0xA0;  // overlong
    if (b0 == 0xED) hi = 0x9F;  // surrogates
  } else if (b0 >= 0xF0 && b0 <= 0xF4) {
    need = 4;
    value = b0 & 0x07;
    if (b0 == 0xF0) lo = 0x90;  // overlong
    if (b0 == 0xF4) hi = 0x8F;  // above U+10FFFF
  } else {
    cp = REPLACEMENT;
    return 1;
  }
  for (size_t i = 1; i < need; ++i) {
    if (i >= avail) {
      if (!final) return 0;
      cp = REPLACEMENT;
      return avail;
    }
    const uint8_t b = p[i];
    if (b < lo || b > hi) {
      // The lead and its valid continuation prefix become one replacement character.
      cp = REPLACEMENT;
      return i;
    }
    value = (value << 6) | (b & 0x3F);
    lo = 0x80;
    hi = 0xBF;
  }
  cp = value;
  return need;
}

size_t decodeUtf16(const bool littleEndian, const uint8_t* p, const size_t avail, const bool final, uint32_t& cp) {
  if (avail < 2) {
    if (!final) return 0;
    cp = REPLACEMENT;
    return avail;
  }
  const auto unit = [littleEndian, p](const size_t i) -> uint32_t {
    return littleEndian ? (p[i] | (p[i + 1] << 8)) : ((p[i] << 8) | p[i + 1]);
  };
  const uint32_t u = unit(0);
  if (u >= 0xD800 && u <= 0xDBFF) {
    if (avail < 4) {
      if (!final) return 0;
      cp = REPLACEMENT;
      return 2;
    }
    const uint32_t low = unit(2);
    if (low >= 0xDC00 && low <= 0xDFFF) {
      cp = 0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00);
      return 4;
    }
    cp = REPLACEMENT;
    return 2;
  }
  cp = (u >= 0xDC00 && u <= 0xDFFF) ? REPLACEMENT : u;
  return 2;
}

uint32_t gbTwoByte(const uint8_t lead, const uint8_t trail) {
  const gbk::LeadRow& row = gbk::kLeadRows[lead - 0x81];
  const int column = trail - 0x40 - (trail >= 0x80 ? 1 : 0);
  if (column < row.first || column >= row.first + row.count) return 0;
  return gbk::kTwoByte[row.offset + column - row.first];
}

uint32_t gbFourByteBmp(const uint32_t linear) {
  size_t lo = 0;
  size_t hi = std::size(gbk::kFourByteRuns);
  while (hi - lo > 1) {
    const size_t mid = (lo + hi) / 2;
    if (gbk::kFourByteRuns[mid].linear <= linear) {
      lo = mid;
    } else {
      hi = mid;
    }
  }
  return gbk::kFourByteRuns[lo].codepoint + (linear - gbk::kFourByteRuns[lo].linear);
}

size_t decodeGb18030(const uint8_t* p, const size_t avail, const bool final, uint32_t& cp) {
  const uint8_t b0 = p[0];
  if (b0 < 0x80) {
    cp = b0;
    return 1;
  }
  if (b0 == 0x80) {
    cp = 0x20AC;  // Windows code page 936 single-byte euro sign
    return 1;
  }
  if (b0 == 0xFF) {
    cp = REPLACEMENT;
    return 1;
  }
  if (avail < 2) {
    if (!final) return 0;
    cp = REPLACEMENT;
    return 1;
  }
  const uint8_t b1 = p[1];
  if (b1 >= 0x30 && b1 <= 0x39) {
    if (avail < 4) {
      if (avail == 3 && (p[2] < 0x81 || p[2] > 0xFE)) {
        cp = REPLACEMENT;
        return 1;
      }
      if (!final) return 0;
      cp = REPLACEMENT;
      return 1;
    }
    const uint8_t b2 = p[2];
    const uint8_t b3 = p[3];
    if (b2 < 0x81 || b2 > 0xFE || b3 < 0x30 || b3 > 0x39) {
      cp = REPLACEMENT;
      return 1;
    }
    const uint32_t tail = static_cast<uint32_t>(b2 - 0x81) * 10 + (b3 - 0x30);
    if (b0 <= 0x84) {
      const uint32_t linear = (static_cast<uint32_t>(b0 - 0x81) * 10 + (b1 - 0x30)) * 1260 + tail;
      cp = linear < gbk::kFourByteBmpCount ? gbFourByteBmp(linear) : REPLACEMENT;
    } else if (b0 >= 0x90 && b0 <= 0xE3) {
      const uint32_t linear = (static_cast<uint32_t>(b0 - 0x90) * 10 + (b1 - 0x30)) * 1260 + tail;
      cp = linear <= 0xFFFFF ? 0x10000 + linear : REPLACEMENT;
    } else {
      cp = REPLACEMENT;
    }
    return 4;
  }
  if ((b1 >= 0x40 && b1 <= 0x7E) || (b1 >= 0x80 && b1 <= 0xFE)) {
    const uint32_t value = gbTwoByte(b0, b1);
    cp = value ? value : REPLACEMENT;
    return 2;
  }
  // Invalid trail: drop only the lead so an ASCII byte after it survives.
  cp = REPLACEMENT;
  return 1;
}
}  // namespace

const char* encodingName(const Encoding encoding) {
  switch (encoding) {
    case Encoding::Utf8:
      return "UTF-8";
    case Encoding::Utf16Le:
      return "UTF-16LE";
    case Encoding::Utf16Be:
      return "UTF-16BE";
    case Encoding::Gb18030:
      return "GB18030";
  }
  return "?";
}

size_t decodeOne(const Encoding encoding, const uint8_t* p, const size_t avail, const bool final, uint32_t& cp) {
  if (avail == 0) return 0;
  switch (encoding) {
    case Encoding::Utf8:
      return decodeUtf8(p, avail, final, cp);
    case Encoding::Utf16Le:
      return decodeUtf16(true, p, avail, final, cp);
    case Encoding::Utf16Be:
      return decodeUtf16(false, p, avail, final, cp);
    case Encoding::Gb18030:
      return decodeGb18030(p, avail, final, cp);
  }
  cp = REPLACEMENT;
  return 1;
}

Encoding detectEncoding(bobo::storage::File& file, uint8_t* scratch, const size_t scratchSize, uint32_t& bomBytes) {
  bomBytes = 0;
  if (scratchSize < 8 || !file.seek(0)) return Encoding::Utf8;
  const int head = file.read(scratch, 3);
  if (head >= 3 && scratch[0] == 0xEF && scratch[1] == 0xBB && scratch[2] == 0xBF) {
    bomBytes = 3;
    return Encoding::Utf8;
  }
  if (head >= 2 && scratch[0] == 0xFF && scratch[1] == 0xFE) {
    bomBytes = 2;
    return Encoding::Utf16Le;
  }
  if (head >= 2 && scratch[0] == 0xFE && scratch[1] == 0xFF) {
    bomBytes = 2;
    return Encoding::Utf16Be;
  }
  if (!file.seek(0)) return Encoding::Utf8;

  uint32_t validMulti = 0;
  uint32_t invalid = 0;
  uint32_t scanned = 0;
  size_t carry = 0;
  for (;;) {
    const int got = file.read(scratch + carry, scratchSize - carry);
    const bool final = got <= 0;
    const size_t len = carry + (got > 0 ? static_cast<size_t>(got) : 0);
    size_t i = 0;
    while (i < len) {
      if (scratch[i] < 0x80) {
        ++i;
        continue;
      }
      uint32_t cp = 0;
      const size_t used = decodeUtf8(scratch + i, len - i, final, cp);
      if (used == 0) break;  // cut off by the buffer end: carried into the next read
      const bool encodedReplacement =
          used == 3 && scratch[i] == 0xEF && scratch[i + 1] == 0xBF && scratch[i + 2] == 0xBD;
      if (cp == REPLACEMENT && !encodedReplacement) {
        invalid++;
      } else {
        validMulti++;
      }
      i += used;
    }
    carry = len - i;
    if (carry > 0) memmove(scratch, scratch + i, carry);
    if (final) break;
    scanned += static_cast<uint32_t>(got);
    if (invalid >= 8 && invalid * 4 > validMulti) break;
    if (invalid == 0 && validMulti >= 256) break;
    if (scanned >= (validMulti + invalid == 0 ? DETECT_ASCII_BYTES : DETECT_BYTES)) break;
  }
  return (invalid == 0 || validMulti >= invalid * 16) ? Encoding::Utf8 : Encoding::Gb18030;
}

bool CodepointReader::begin(const uint32_t start, const uint32_t endOffset) {
  pos = 0;
  fill = 0;
  bufferStart = start;
  readPos = start;
  end = endOffset;
  readError = false;
  if (start > endOffset) return false;
  return file.seek(start);
}

bool CodepointReader::refill() {
  if (pos > 0) {
    memmove(buffer, buffer + pos, fill - pos);
    fill -= pos;
    bufferStart += static_cast<uint32_t>(pos);
    pos = 0;
  }
  if (readPos >= end || fill >= capacity) return fill > 0;
  const size_t want = std::min<size_t>(capacity - fill, end - readPos);
  const int got = file.read(buffer + fill, want);
  if (got <= 0) {
    // A read error or a file shorter than its index: end the range here.
    readError = got < 0 || readPos < end;
    end = readPos;
    return fill > 0;
  }
  fill += static_cast<size_t>(got);
  readPos += static_cast<uint32_t>(got);
  // Multi-megabyte scans run on the caller's task; let the idle task in now and then.
  if ((++refills & 31) == 0) bobo::os::sleep_ticks(1);
  return true;
}

bool CodepointReader::next(uint32_t& cp, uint32_t& offset) {
  for (;;) {
    const size_t avail = fill - pos;
    const bool final = readPos >= end;
    if (avail > 0 && (avail >= 4 || final)) {
      const size_t used = decodeOne(encoding, buffer + pos, avail, final, cp);
      if (used > 0) {
        offset = bufferStart + static_cast<uint32_t>(pos);
        pos += used;
        return true;
      }
    }
    if (final && avail == 0) return false;
    if (!refill()) return false;
  }
}

}  // namespace txt

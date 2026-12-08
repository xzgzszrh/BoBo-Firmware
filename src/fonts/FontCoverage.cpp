#include "FontCoverage.h"

#include <bobo/storage.h>
#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <Memory.h>
#include <TxtEncoding.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fontcoverage {
namespace {

constexpr uint32_t kUroFirst = 0x4E00;
constexpr uint32_t kUroLast = 0x9FFF;
constexpr size_t kUroBytes = (kUroLast - kUroFirst + 1 + 7) / 8;
constexpr uint32_t kTag_ttcf = 0x74746366;
constexpr uint32_t kTag_true = 0x74727565;
constexpr uint32_t kTag_OTTO = 0x4F54544F;
constexpr uint32_t kTag_glyf = 0x676C7966;
constexpr uint32_t kTag_CFF = 0x43464620;
constexpr uint32_t kTag_CFF2 = 0x43464632;
constexpr uint32_t kTag_cmap = 0x636D6170;
constexpr int kMaxTables = 64;

uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }
uint32_t be32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3];
}

bool readAt(bobo::storage::File& f, const uint32_t offset, void* buf, const size_t len) {
  if (!f.seek(offset)) return false;
  return f.read(static_cast<uint8_t*>(buf), len) == static_cast<int>(len);
}

struct Tables {
  bool glyf = false;
  bool cff = false;
  uint32_t cmapOffset = 0;
  uint32_t cmapLength = 0;
};

// Header + table directory: the outline kind and where the cmap is.
bool readDirectory(bobo::storage::File& f, FontCoverageInfo& out, Tables& tables) {
  uint8_t head[16];
  if (!readAt(f, 0, head, 12)) return false;
  if (memcmp(head, "CPFONT\0\0", 8) == 0) {
    out.outline = FontCoverageInfo::Outline::CpFont;
    return true;
  }
  uint32_t base = 0;
  uint32_t tag = be32(head);
  if (tag == kTag_ttcf) {
    // A collection: inspect its first face (FreeType opens face 0 too).
    out.collection = true;
    uint8_t first[4];
    if (!readAt(f, 12, first, 4)) return false;
    base = be32(first);
    if (!readAt(f, base, head, 12)) return false;
    tag = be32(head);
  }
  if (tag != 0x00010000 && tag != kTag_true && tag != kTag_OTTO) {
    out.outline = FontCoverageInfo::Outline::NotFont;
    return true;
  }
  const int count = be16(head + 4);
  if (count <= 0 || count > kMaxTables) {
    out.outline = FontCoverageInfo::Outline::NotFont;
    return true;
  }
  uint8_t dir[kMaxTables * 16];
  if (!readAt(f, base + 12, dir, static_cast<size_t>(count) * 16)) return false;
  for (int i = 0; i < count; ++i) {
    const uint8_t* rec = dir + i * 16;
    const uint32_t t = be32(rec);
    if (t == kTag_glyf) tables.glyf = true;
    if (t == kTag_CFF || t == kTag_CFF2) tables.cff = true;
    if (t == kTag_cmap) {
      tables.cmapOffset = be32(rec + 8);  // from the start of the file, collections too
      tables.cmapLength = be32(rec + 12);
    }
  }
  if (tables.glyf) {
    out.outline = FontCoverageInfo::Outline::TrueType;
  } else if (tables.cff || tag == kTag_OTTO) {
    out.outline = FontCoverageInfo::Outline::Cff;
  } else {
    out.outline = FontCoverageInfo::Outline::Unknown;
  }
  return true;
}

void markRange(uint8_t* bits, uint32_t first, uint32_t last) {
  if (last < kUroFirst || first > kUroLast) return;
  if (first < kUroFirst) first = kUroFirst;
  if (last > kUroLast) last = kUroLast;
  for (uint32_t cp = first; cp <= last; ++cp) {
    const uint32_t i = cp - kUroFirst;
    bits[i >> 3] |= static_cast<uint8_t>(1u << (i & 7));
  }
}

bool format12(bobo::storage::File& f, const uint32_t sub, const uint32_t end, uint8_t* bits) {
  uint8_t header[16];
  if (sub + 16 > end || !readAt(f, sub, header, sizeof(header))) return false;
  const uint32_t groups = be32(header + 12);
  if (groups > (end - sub - 16) / 12) return false;
  uint8_t chunk[64 * 12];
  uint32_t done = 0;
  while (done < groups) {
    const uint32_t n = groups - done < 64 ? groups - done : 64;
    if (!readAt(f, sub + 16 + done * 12, chunk, n * 12)) return false;
    for (uint32_t g = 0; g < n; ++g) {
      const uint8_t* rec = chunk + g * 12;
      uint32_t first = be32(rec);
      const uint32_t last = be32(rec + 4);
      if (be32(rec + 8) == 0) ++first;  // the first code maps to .notdef
      if (first <= last) markRange(bits, first, last);
    }
    done += n;
  }
  return true;
}

bool format4(bobo::storage::File& f, const uint32_t sub, const uint32_t end, uint8_t* bits) {
  uint8_t header[4];
  if (sub + 14 > end || !readAt(f, sub, header, sizeof(header))) return false;
  const uint32_t length = be16(header + 2);
  if (length < 16 || sub + length > end) return false;
  auto table = makeUniqueNoThrow<uint8_t[]>(length);
  if (!table || !readAt(f, sub, table.get(), length)) return false;
  const uint8_t* t = table.get();
  const uint32_t segX2 = be16(t + 6);
  const uint32_t ends = 14;
  const uint32_t starts = ends + segX2 + 2;
  const uint32_t deltas = starts + segX2;
  const uint32_t ranges = deltas + segX2;
  if (ranges + segX2 > length) return false;
  for (uint32_t s = 0; s < segX2; s += 2) {
    const uint32_t last = be16(t + ends + s);
    const uint32_t first = be16(t + starts + s);
    const uint16_t delta = be16(t + deltas + s);
    const uint32_t rangeOffset = be16(t + ranges + s);
    if (last < kUroFirst || first > kUroLast || first > last) continue;
    const uint32_t lo = first < kUroFirst ? kUroFirst : first;
    const uint32_t hi = last > kUroLast ? kUroLast : last;
    for (uint32_t cp = lo; cp <= hi; ++cp) {
      uint16_t glyph;
      if (rangeOffset == 0) {
        glyph = static_cast<uint16_t>(cp + delta);
      } else {
        const uint32_t at = ranges + s + rangeOffset + (cp - first) * 2;
        if (at + 2 > length) break;
        glyph = be16(t + at);
        if (glyph != 0) glyph = static_cast<uint16_t>(glyph + delta);
      }
      if (glyph != 0) markRange(bits, cp, cp);
    }
  }
  return true;
}

// The best Unicode subtable: format 12 of (3,10)/(0,x), else format 4 of (3,1)/(0,x).
bool readCmap(bobo::storage::File& f, const Tables& tables, uint8_t* bits) {
  if (tables.cmapLength < 4) return false;
  const uint32_t cmap = tables.cmapOffset;
  const uint32_t end = cmap + tables.cmapLength;
  uint8_t header[4];
  if (!readAt(f, cmap, header, sizeof(header))) return false;
  const int count = be16(header + 2) > 64 ? 64 : be16(header + 2);
  uint8_t records[64 * 8];
  if (count == 0 || !readAt(f, cmap + 4, records, static_cast<size_t>(count) * 8)) return false;
  uint32_t best = 0;
  int bestRank = 0;
  for (int i = 0; i < count; ++i) {
    const uint16_t platform = be16(records + i * 8);
    const uint16_t encoding = be16(records + i * 8 + 2);
    const uint32_t sub = cmap + be32(records + i * 8 + 4);
    const bool unicode = platform == 0 || (platform == 3 && (encoding == 1 || encoding == 10));
    uint8_t format[2];
    if (!unicode || sub + 2 > end || !readAt(f, sub, format, sizeof(format))) continue;
    const int rank = be16(format) == 12 ? 2 : be16(format) == 4 ? 1 : 0;
    if (rank > bestRank) {
      best = sub;
      bestRank = rank;
    }
  }
  if (bestRank == 2) return format12(f, best, end, bits);
  if (bestRank == 1) return format4(f, best, end, bits);
  return false;
}

bool hasBit(const uint8_t* bits, const uint32_t cp) {
  if (cp < kUroFirst || cp > kUroLast) return false;
  const uint32_t i = cp - kUroFirst;
  return (bits[i >> 3] >> (i & 7)) & 1;
}

// GB2312 level 1 + 2 hanzi: rows 0xB0..0xF7, cells 0xA1..0xFE, less the five
// unassigned cells at the end of row 0xD7. The TXT reader's GBK table maps them.
uint16_t countGb2312(const uint8_t* bits) {
  uint16_t count = 0;
  for (int lead = 0xB0; lead <= 0xF7; ++lead) {
    for (int trail = 0xA1; trail <= 0xFE; ++trail) {
      if (lead == 0xD7 && trail > 0xF9) break;
      const uint8_t bytes[2] = {static_cast<uint8_t>(lead), static_cast<uint8_t>(trail)};
      uint32_t cp = 0;
      txt::decodeOne(txt::Encoding::Gb18030, bytes, sizeof(bytes), true, cp);
      if (hasBit(bits, cp)) ++count;
    }
  }
  return count;
}

}  // namespace

FontCoverageInfo::Outline sniffOutline(const char* path, bool* collection) {
  bobo::storage::File f;
  FontCoverageInfo info;
  Tables tables;
  if (!bobo::storage::openFileForRead("FONTCOV", path, f)) return FontCoverageInfo::Outline::Unknown;
  if (!readDirectory(f, info, tables)) info.outline = FontCoverageInfo::Outline::Unknown;
  f.close();
  if (collection) *collection = info.collection;
  return info.outline;
}

bool analyze(const char* path, FontCoverageInfo& out) {
  out = FontCoverageInfo{};
  bobo::storage::File f;
  if (!bobo::storage::openFileForRead("FONTCOV", path, f)) return false;
  Tables tables;
  if (!readDirectory(f, out, tables)) {
    f.close();
    return false;
  }
  if (out.outline == FontCoverageInfo::Outline::TrueType || out.outline == FontCoverageInfo::Outline::Cff) {
    auto bits = makeUniqueNoThrow<uint8_t[]>(kUroBytes);
    if (bits) {
      memset(bits.get(), 0, kUroBytes);
      if (readCmap(f, tables, bits.get())) {
        out.cmapRead = true;
        for (size_t i = 0; i < kUroBytes; ++i) out.hanzi += static_cast<uint32_t>(__builtin_popcount(bits[i]));
        out.gb2312 = countGb2312(bits.get());
      }
    }
  }
  f.close();
  LOG_DBG("FONTCOV", "%s: %s, %u hanzi, GB2312 %u/%u", path, outlineName(out.outline), static_cast<unsigned>(out.hanzi),
          static_cast<unsigned>(out.gb2312), static_cast<unsigned>(FontCoverageInfo::kGb2312Hanzi));
  return true;
}

const char* outlineName(const FontCoverageInfo::Outline outline) {
  switch (outline) {
    case FontCoverageInfo::Outline::TrueType:
      return "glyf";
    case FontCoverageInfo::Outline::Cff:
      return "cff";
    case FontCoverageInfo::Outline::CpFont:
      return "cpfont";
    case FontCoverageInfo::Outline::NotFont:
      return "none";
    case FontCoverageInfo::Outline::Unknown:
      break;
  }
  return "unknown";
}

bool loadCached(const char* familyDir, FontCoverageInfo& out) {
  char path[200];
  snprintf(path, sizeof(path), "%s/coverage.txt", familyDir);
  if (!bobo::storage::exists(path)) return false;
  bobo::storage::File f;
  if (!bobo::storage::openFileForRead("FONTCOV", path, f)) return false;
  char buf[128];
  const int n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
  f.close();
  if (n <= 0) return false;
  buf[n] = '\0';
  out = FontCoverageInfo{};
  bool any = false;
  for (char* line = strtok(buf, "\r\n"); line; line = strtok(nullptr, "\r\n")) {
    char* eq = strchr(line, '=');
    if (!eq) continue;
    *eq = '\0';
    const char* value = eq + 1;
    if (!strcmp(line, "outline")) {
      out.outline = !strcmp(value, "glyf")  ? FontCoverageInfo::Outline::TrueType
                    : !strcmp(value, "cff") ? FontCoverageInfo::Outline::Cff
                                            : FontCoverageInfo::Outline::Unknown;
    } else if (!strcmp(line, "hanzi")) {
      out.hanzi = static_cast<uint32_t>(strtoul(value, nullptr, 10));
      out.cmapRead = any = true;
    } else if (!strcmp(line, "gb2312")) {
      out.gb2312 = static_cast<uint16_t>(strtoul(value, nullptr, 10));
    }
  }
  return any;
}

void saveCached(const char* familyDir, const FontCoverageInfo& info) {
  if (!info.cmapRead) return;
  char path[200];
  snprintf(path, sizeof(path), "%s/coverage.txt", familyDir);
  bobo::storage::File f;
  if (!bobo::storage::openFileForWrite("FONTCOV", path, f)) return;
  char buf[96];
  const int n = snprintf(buf, sizeof(buf), "outline=%s\nhanzi=%u\ngb2312=%u\n", outlineName(info.outline),
                         static_cast<unsigned>(info.hanzi), static_cast<unsigned>(info.gb2312));
  f.write(reinterpret_cast<const uint8_t*>(buf), static_cast<size_t>(n));
  f.close();
}

}  // namespace fontcoverage

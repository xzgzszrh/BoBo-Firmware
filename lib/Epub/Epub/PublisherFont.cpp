// 使用出版方字体: CSS @font-face collection, the body family, OCF font de-obfuscation and the extraction of the
// body font into the book cache (Epub::publisherFont). See PublisherFont.h.
#include "PublisherFont.h"

#include <FsHelpers.h>
#include <Logging.h>
#include <ZipFile.h>
#include <bobo/storage.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../Epub.h"

namespace pubfont {

namespace {

constexpr size_t kMaxPrelude = 1024;
constexpr size_t kMaxBlock = 4096;
constexpr size_t kMaxTag = 1024;
constexpr size_t kMaxStyle = 64 * 1024;

char lower(const char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }
bool space(const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'; }

std::string_view trim(std::string_view s) {
  while (!s.empty() && space(s.front())) s.remove_prefix(1);
  while (!s.empty() && space(s.back())) s.remove_suffix(1);
  return s;
}

std::string lowerCopy(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = lower(c);
  return out;
}

bool equalsIgnoreCase(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (lower(a[i]) != lower(b[i])) return false;
  return true;
}

bool startsWithIgnoreCase(std::string_view s, std::string_view prefix) {
  return s.size() >= prefix.size() && equalsIgnoreCase(s.substr(0, prefix.size()), prefix);
}

// Split at `sep` outside quotes and parentheses.
template <typename F>
void splitTop(std::string_view s, const char sep, F&& each) {
  char quote = 0;
  int parens = 0;
  size_t start = 0;
  for (size_t i = 0; i <= s.size(); ++i) {
    if (i < s.size()) {
      const char c = s[i];
      if (quote) {
        if (c == quote) quote = 0;
        continue;
      }
      if (c == '"' || c == '\'') {
        quote = c;
        continue;
      }
      if (c == '(') ++parens;
      if (c == ')' && parens > 0) --parens;
      if (c != sep || parens > 0) continue;
    }
    each(s.substr(start, i - start));
    start = i + 1;
  }
}

std::string unquote(std::string_view s) {
  s = trim(s);
  if (s.size() >= 2 && (s.front() == '"' || s.front() == '\'') && s.back() == s.front()) s = s.substr(1, s.size() - 2);
  // Collapse inner whitespace runs ("Noto  Serif" == "Noto Serif").
  std::string out;
  bool gap = false;
  for (const char c : trim(s)) {
    if (space(c)) {
      gap = true;
      continue;
    }
    if (gap && !out.empty()) out.push_back(' ');
    gap = false;
    out.push_back(c);
  }
  return out;
}

// "a/b/../c/./d" -> "a/c/d"; a leading '/' is dropped (archive paths have none).
std::string resolvePath(const std::string& dir, std::string_view ref) {
  std::string joined = ref.empty() || ref.front() != '/' ? dir + std::string(ref) : std::string(ref.substr(1));
  joined = FsHelpers::decodeUriEscapes(joined);
  std::vector<std::string> parts;
  size_t start = 0;
  for (size_t i = 0; i <= joined.size(); ++i) {
    if (i < joined.size() && joined[i] != '/' && joined[i] != '\\') continue;
    const std::string part = joined.substr(start, i - start);
    start = i + 1;
    if (part.empty() || part == ".") continue;
    if (part == "..") {
      if (!parts.empty()) parts.pop_back();
      continue;
    }
    parts.push_back(part);
  }
  std::string out;
  for (const auto& part : parts) {
    if (!out.empty()) out.push_back('/');
    out += part;
  }
  return out;
}

std::string dirOf(std::string_view path) {
  const size_t slash = path.find_last_of('/');
  return slash == std::string_view::npos ? std::string() : std::string(path.substr(0, slash + 1));
}

int hexValue(const char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool isGenericFamily(std::string_view name) {
  static constexpr const char* kGeneric[] = {"serif",     "sans-serif", "monospace",     "cursive",
                                             "fantasy",   "system-ui",  "ui-serif",      "ui-sans-serif",
                                             "ui-monospace", "ui-rounded", "emoji",      "math",
                                             "fangsong",  "-apple-system", "initial",    "unset"};
  for (const char* g : kGeneric)
    if (equalsIgnoreCase(name, g)) return true;
  return false;
}

std::vector<std::string> familyList(std::string_view value) {
  std::vector<std::string> out;
  splitTop(value, ',', [&](std::string_view item) {
    std::string name = unquote(item);
    if (!name.empty() && out.size() < 16) out.push_back(std::move(name));
  });
  return out;
}

// font: [style] [weight] size[/line-height] family-list  ->  the family list ("" without a size).
std::string_view familiesOfFontShorthand(std::string_view value) {
  char quote = 0;
  bool sawSize = false;
  bool afterSlash = false;
  size_t i = 0;
  while (i < value.size()) {
    while (i < value.size() && space(value[i])) ++i;
    if (i >= value.size()) break;
    const size_t start = i;
    for (; i < value.size(); ++i) {
      const char c = value[i];
      if (quote) {
        if (c == quote) quote = 0;
        continue;
      }
      if (c == '"' || c == '\'') {
        quote = c;
        continue;
      }
      if (space(c)) break;
    }
    const std::string_view token = value.substr(start, i - start);
    if (sawSize) {
      if (afterSlash || token.front() == '/') {
        afterSlash = token == "/";
        continue;
      }
      return value.substr(start);
    }
    const char first = token.front();
    if ((first >= '0' && first <= '9') || first == '.') {
      sawSize = true;
      afterSlash = token.back() == '/';
    }
  }
  return {};
}

// --- SHA-1 ------------------------------------------------------------------------------------------------------
uint32_t rol(const uint32_t v, const int n) { return (v << n) | (v >> (32 - n)); }

void sha1Block(uint32_t h[5], const uint8_t* p) {
  uint32_t w[80];
  for (int i = 0; i < 16; ++i)
    w[i] = static_cast<uint32_t>(p[4 * i]) << 24 | static_cast<uint32_t>(p[4 * i + 1]) << 16 |
           static_cast<uint32_t>(p[4 * i + 2]) << 8 | p[4 * i + 3];
  for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
  for (int i = 0; i < 80; ++i) {
    uint32_t f, k;
    if (i < 20) {
      f = (b & c) | (~b & d);
      k = 0x5A827999;
    } else if (i < 40) {
      f = b ^ c ^ d;
      k = 0x6ED9EBA1;
    } else if (i < 60) {
      f = (b & c) | (b & d) | (c & d);
      k = 0x8F1BBCDC;
    } else {
      f = b ^ c ^ d;
      k = 0xCA62C1D6;
    }
    const uint32_t t = rol(a, 5) + f + e + k + w[i];
    e = d;
    d = c;
    c = rol(b, 30);
    b = a;
    a = t;
  }
  h[0] += a;
  h[1] += b;
  h[2] += c;
  h[3] += d;
  h[4] += e;
}

}  // namespace

void sha1(const uint8_t* data, const size_t length, uint8_t out[20]) {
  uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  size_t i = 0;
  for (; i + 64 <= length; i += 64) sha1Block(h, data + i);
  uint8_t tail[128] = {};
  const size_t rest = length - i;
  if (rest) memcpy(tail, data + i, rest);
  tail[rest] = 0x80;
  const size_t tailLen = rest + 9 <= 64 ? 64 : 128;
  const uint64_t bits = static_cast<uint64_t>(length) * 8;
  for (int b = 0; b < 8; ++b) tail[tailLen - 1 - b] = static_cast<uint8_t>(bits >> (8 * b));
  sha1Block(h, tail);
  if (tailLen == 128) sha1Block(h, tail + 64);
  for (int k = 0; k < 5; ++k) {
    out[4 * k] = static_cast<uint8_t>(h[k] >> 24);
    out[4 * k + 1] = static_cast<uint8_t>(h[k] >> 16);
    out[4 * k + 2] = static_cast<uint8_t>(h[k] >> 8);
    out[4 * k + 3] = static_cast<uint8_t>(h[k]);
  }
}

ObfuscationKey idpfKey(const std::string_view uniqueIdentifier) {
  std::string id;
  id.reserve(uniqueIdentifier.size());
  for (const char c : uniqueIdentifier)
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n') id.push_back(c);
  ObfuscationKey key;
  key.method = Obfuscation::Idpf;
  key.length = 20;
  sha1(reinterpret_cast<const uint8_t*>(id.data()), id.size(), key.bytes);
  return key;
}

ObfuscationKey adobeKey(std::string_view identifier) {
  ObfuscationKey key;
  identifier = trim(identifier);
  for (size_t at = 0; at + 5 <= identifier.size(); ++at) {
    if (startsWithIgnoreCase(identifier.substr(at), "uuid:")) {
      identifier = identifier.substr(at + 5);
      break;
    }
  }
  uint8_t bytes[16];
  int digits = 0;
  for (const char c : identifier) {
    if (c == '-' || space(c)) continue;
    const int v = hexValue(c);
    if (v < 0) break;
    if (digits >= 32) return key;  // longer than a UUID: not one
    bytes[digits / 2] = static_cast<uint8_t>(digits % 2 ? (bytes[digits / 2] | v) : v << 4);
    ++digits;
  }
  if (digits != 32) return key;
  key.method = Obfuscation::Adobe;
  key.length = 16;
  memcpy(key.bytes, bytes, 16);
  return key;
}

size_t obfuscatedBytes(const Obfuscation method) {
  return method == Obfuscation::Idpf ? kIdpfHeadBytes : method == Obfuscation::Adobe ? kAdobeHeadBytes : 0;
}

void deobfuscate(const ObfuscationKey& key, uint8_t* data, const size_t length, const size_t offset) {
  const size_t head = key.length ? obfuscatedBytes(key.method) : 0;
  for (size_t i = 0; i < length && offset + i < head; ++i) data[i] ^= key.bytes[(offset + i) % key.length];
}

std::vector<EncryptedItem> parseEncryption(const std::string_view xml) {
  // Pairs each EncryptionMethod's Algorithm with the CipherReference URI that follows it (one EncryptedData
  // holds one of each). A string scan: the manifest is small and its markup regular.
  std::vector<EncryptedItem> items;
  const auto attr = [&](const size_t tagStart, const std::string_view name) -> std::string {
    const size_t tagEnd = xml.find('>', tagStart);
    const std::string_view tag = xml.substr(tagStart, tagEnd == std::string_view::npos ? std::string_view::npos
                                                                                         : tagEnd - tagStart);
    for (size_t at = tag.find(name); at != std::string_view::npos; at = tag.find(name, at + 1)) {
      size_t i = at + name.size();
      if (at > 0 && !space(tag[at - 1])) continue;
      while (i < tag.size() && space(tag[i])) ++i;
      if (i >= tag.size() || tag[i] != '=') continue;
      ++i;
      while (i < tag.size() && space(tag[i])) ++i;
      if (i >= tag.size() || (tag[i] != '"' && tag[i] != '\'')) continue;
      const char q = tag[i];
      const size_t end = tag.find(q, i + 1);
      if (end == std::string_view::npos) return {};
      return std::string(tag.substr(i + 1, end - i - 1));
    }
    return {};
  };
  Obfuscation pending = Obfuscation::Other;
  bool havePending = false;
  for (size_t lt = xml.find('<'); lt != std::string_view::npos; lt = xml.find('<', lt + 1)) {
    if (xml.compare(lt, 4, "<!--") == 0) {
      const size_t end = xml.find("-->", lt);
      if (end == std::string_view::npos) break;
      lt = end;
      continue;
    }
    size_t nameEnd = lt + 1;
    while (nameEnd < xml.size() && !space(xml[nameEnd]) && xml[nameEnd] != '>' && xml[nameEnd] != '/') ++nameEnd;
    std::string_view name = xml.substr(lt + 1, nameEnd - lt - 1);
    if (const size_t colon = name.find(':'); colon != std::string_view::npos) name = name.substr(colon + 1);
    if (name == "EncryptionMethod") {
      const std::string algorithm = attr(lt, "Algorithm");
      pending = algorithm == "http://www.idpf.org/2008/embedding" ? Obfuscation::Idpf
                : algorithm == "http://ns.adobe.com/pdf/enc#RC"   ? Obfuscation::Adobe
                                                                   : Obfuscation::Other;
      havePending = true;
    } else if (name == "CipherReference") {
      const std::string uri = attr(lt, "URI");
      if (!uri.empty() && items.size() < 256) {
        items.push_back({resolvePath("", uri), havePending ? pending : Obfuscation::Other});
      }
      havePending = false;
    }
  }
  return items;
}

bool parseIdentifiers(const std::string_view opf, std::string& uniqueId, std::string& uuidId) {
  uniqueId.clear();
  uuidId.clear();
  std::string uniqueName;
  if (const size_t at = opf.find("unique-identifier"); at != std::string_view::npos) {
    size_t i = opf.find_first_of("\"'", at);
    if (i != std::string_view::npos) {
      const size_t end = opf.find(opf[i], i + 1);
      if (end != std::string_view::npos) uniqueName = std::string(trim(opf.substr(i + 1, end - i - 1)));
    }
  }
  for (size_t lt = opf.find('<'); lt != std::string_view::npos; lt = opf.find('<', lt + 1)) {
    size_t nameEnd = lt + 1;
    while (nameEnd < opf.size() && !space(opf[nameEnd]) && opf[nameEnd] != '>' && opf[nameEnd] != '/') ++nameEnd;
    std::string_view name = opf.substr(lt + 1, nameEnd - lt - 1);
    if (const size_t colon = name.find(':'); colon != std::string_view::npos) name = name.substr(colon + 1);
    if (name == "manifest") break;  // the identifiers are in <metadata>
    if (name != "identifier") continue;
    const size_t gt = opf.find('>', nameEnd);
    if (gt == std::string_view::npos) break;
    const std::string_view tag = opf.substr(nameEnd, gt - nameEnd);
    std::string id;
    for (size_t at = tag.find("id"); at != std::string_view::npos; at = tag.find("id", at + 1)) {
      if (at > 0 && !space(tag[at - 1])) continue;
      size_t i = at + 2;
      while (i < tag.size() && space(tag[i])) ++i;
      if (i >= tag.size() || tag[i] != '=') continue;
      i = tag.find_first_of("\"'", i);
      if (i == std::string_view::npos) break;
      const size_t end = tag.find(tag[i], i + 1);
      if (end == std::string_view::npos) break;
      id = std::string(tag.substr(i + 1, end - i - 1));
      break;
    }
    const size_t close = opf.find('<', gt + 1);
    if (close == std::string_view::npos) break;
    std::string value(opf.substr(gt + 1, close - gt - 1));
    // The few entities an identifier can carry.
    for (const auto& [entity, text] : {std::pair<const char*, const char*>{"&amp;", "&"}, {"&lt;", "<"},
                                       {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}}) {
      for (size_t at = value.find(entity); at != std::string::npos; at = value.find(entity, at + 1))
        value.replace(at, strlen(entity), text);
    }
    const bool isUnique = !uniqueName.empty() && id == uniqueName;
    if (isUnique) uniqueId = value;
    if (adobeKey(value).length && (uuidId.empty() || isUnique)) uuidId = value;
  }
  return !uniqueId.empty();
}

Kind sniff(const uint8_t* head, const size_t length) {
  if (!head || length < 4) return Kind::Unknown;
  if ((head[0] == 0 && head[1] == 1 && head[2] == 0 && head[3] == 0) || memcmp(head, "true", 4) == 0)
    return Kind::TrueType;
  if (memcmp(head, "OTTO", 4) == 0) return Kind::Cff;
  if (memcmp(head, "ttcf", 4) == 0) return Kind::Collection;
  if (memcmp(head, "wOFF", 4) == 0 || memcmp(head, "wOF2", 4) == 0) return Kind::Woff;
  return Kind::Unknown;
}

const char* kindName(const Kind kind) {
  switch (kind) {
    case Kind::TrueType:
      return "TrueType";
    case Kind::Cff:
      return "CFF (OTF)";
    case Kind::Collection:
      return "collection (TTC)";
    case Kind::Woff:
      return "WOFF";
    default:
      return "unknown";
  }
}

// --- CssFonts -----------------------------------------------------------------------------------------------------

void CssFonts::beginSheet(const std::string_view sheetPath) {
  sheetDir_ = dirOf(sheetPath);
  prelude_.clear();
  block_.clear();
  depth_ = 0;
  skipping_ = comment_ = slash_ = star_ = overflow_ = false;
  quote_ = 0;
}

void CssFonts::endSheet() {
  if (slash_) {
    slash_ = false;
    put('/');
  }
  prelude_.clear();
  block_.clear();
  depth_ = 0;
}

void CssFonts::addSheet(const std::string_view sheetPath, const std::string_view css) {
  beginSheet(sheetPath);
  write(reinterpret_cast<const uint8_t*>(css.data()), css.size());
  endSheet();
}

size_t CssFonts::write(const uint8_t c) {
  const char ch = static_cast<char>(c);
  if (comment_) {
    if (star_ && ch == '/') comment_ = false;
    star_ = ch == '*';
    return 1;
  }
  if (slash_) {
    slash_ = false;
    if (ch == '*' && quote_ == 0) {
      comment_ = true;
      star_ = false;
      return 1;
    }
    put('/');
  }
  if (ch == '/' && quote_ == 0) {
    slash_ = true;
    return 1;
  }
  put(ch);
  return 1;
}

size_t CssFonts::write(const uint8_t* data, const size_t size) {
  for (size_t i = 0; i < size; ++i) write(data[i]);
  return size;
}

void CssFonts::put(const char c) {
  const bool inBlock = depth_ > 0;
  std::string& text = inBlock ? block_ : prelude_;
  const size_t cap = inBlock ? kMaxBlock : kMaxPrelude;
  const auto append = [&] {
    if (inBlock && (skipping_ || depth_ > 1)) return;
    if (text.size() < cap) {
      text.push_back(c);
    } else {
      overflow_ = true;
    }
  };
  if (quote_) {
    if (c == quote_ || c == '\n') quote_ = 0;
    append();
    return;
  }
  if (c == '"' || c == '\'') {
    quote_ = c;
    append();
    return;
  }
  if (depth_ == 0) {
    if (c == '{') {
      depth_ = 1;
      const std::string_view head = trim(prelude_);
      // At-rules with a block other than @font-face (@media, @supports, @page, @keyframes): skipped whole, as
      // CssParser skips them.
      skipping_ = overflow_ || (!head.empty() && head.front() == '@' && !startsWithIgnoreCase(head, "@font-face"));
      block_.clear();
      return;
    }
    if (c == ';' || c == '}') {  // an at-rule statement (@import, @charset) or a stray brace
      prelude_.clear();
      overflow_ = false;
      return;
    }
    append();
    return;
  }
  if (c == '{') {
    ++depth_;
    return;
  }
  if (c == '}') {
    if (--depth_ == 0) finishBlock();
    return;
  }
  append();
}

void CssFonts::finishBlock() {
  const std::string_view head = trim(prelude_);
  if (!skipping_) {
    if (startsWithIgnoreCase(head, "@font-face")) {
      parseFace(block_);
    } else if (!head.empty() && head.front() != '@') {
      parseRule(head, block_);
    }
  }
  prelude_.clear();
  block_.clear();
  skipping_ = false;
  overflow_ = false;
}

void CssFonts::parseFace(const std::string_view declarations) {
  if (faces.size() >= kMaxFaces) return;
  Face face;
  std::string_view src;
  splitTop(declarations, ';', [&](std::string_view decl) {
    const size_t colon = decl.find(':');
    if (colon == std::string_view::npos) return;
    const std::string name = lowerCopy(trim(decl.substr(0, colon)));
    std::string_view value = trim(decl.substr(colon + 1));
    if (const size_t bang = value.find("!important"); bang != std::string_view::npos) value = trim(value.substr(0, bang));
    if (name == "font-family") {
      face.family = unquote(value);
    } else if (name == "src") {
      src = value;
    } else if (name == "font-weight") {
      const std::string v = lowerCopy(value);
      if (v == "bold" || v == "bolder") {
        face.weight = 700;
      } else if (v == "lighter") {
        face.weight = 300;
      } else if (v != "normal") {
        const int w = atoi(v.c_str());  // "100 900" (a variable range): its lower end
        if (w >= 1 && w <= 1000) face.weight = static_cast<uint16_t>(w);
      }
    } else if (name == "font-style") {
      face.italic = startsWithIgnoreCase(value, "italic") || startsWithIgnoreCase(value, "oblique");
    }
  });
  if (face.family.empty()) return;
  // src: the first url() in a TrueType/OpenType format (or with none given); failing that, the first url() at all,
  // so the book's WOFF / CFF faces are still named and the sniff says why they cannot be used.
  std::string firstAny;
  splitTop(src, ',', [&](std::string_view item) {
    if (!face.path.empty()) return;
    item = trim(item);
    const auto inside = [&](const std::string_view fn) -> std::string {
      size_t at = 0;
      for (; at + fn.size() <= item.size(); ++at)
        if (startsWithIgnoreCase(item.substr(at), fn)) break;
      if (at + fn.size() > item.size()) return {};
      const size_t open = at + fn.size();
      const size_t close = item.find(')', open);
      return unquote(item.substr(open, close == std::string_view::npos ? std::string_view::npos : close - open));
    };
    std::string url = inside("url(");
    // Inlined data: fonts are not taken out; a url with a scheme (res:/// of Sony and Kobo readers, http:, file:)
    // names a font outside the book.
    const size_t colon = url.find(':');
    if (url.empty() || (colon != std::string::npos && colon < url.find('/'))) return;
    url.resize(std::min(url.find_first_of("?#"), url.size()));
    if (url.empty()) return;
    const std::string path = resolvePath(sheetDir_, url);
    if (firstAny.empty()) firstAny = path;
    const std::string format = lowerCopy(inside("format("));
    const std::string ext = lowerCopy(std::string_view(path).substr(std::min(path.find_last_of('.'), path.size())));
    const bool trueTypeFormat = format.empty() ? (ext != ".woff" && ext != ".woff2" && ext != ".eot" && ext != ".svg")
                                               : (format.find("truetype") != std::string::npos ||
                                                  format.find("opentype") != std::string::npos);
    if (trueTypeFormat) face.path = path;
  });
  if (face.path.empty()) face.path = firstAny;
  faces.push_back(std::move(face));
}

void CssFonts::parseRule(const std::string_view selectors, const std::string_view declarations) {
  std::vector<std::string> families;
  bool found = false;
  splitTop(declarations, ';', [&](std::string_view decl) {
    const size_t colon = decl.find(':');
    if (colon == std::string_view::npos) return;
    const std::string name = lowerCopy(trim(decl.substr(0, colon)));
    std::string_view value = trim(decl.substr(colon + 1));
    if (const size_t bang = value.find("!important"); bang != std::string_view::npos) value = trim(value.substr(0, bang));
    if (name == "font-family") {
      families = familyList(value);
      found = true;
    } else if (name == "font") {
      const std::string_view list = familiesOfFontShorthand(value);
      if (!list.empty()) {
        families = familyList(list);
        found = true;
      }
    }
  });
  if (!found || families.empty()) return;
  if (families.size() == 1 && equalsIgnoreCase(families.front(), "inherit")) return;
  splitTop(selectors, ',', [&](std::string_view sel) {
    sel = trim(sel);
    if (sel.empty() || rules.size() >= kMaxRules) return;
    // tag, .class or tag.class only (CssParser's set).
    const size_t dot = sel.find('.');
    if (sel.find('.', dot == std::string_view::npos ? sel.size() : dot + 1) != std::string_view::npos) return;
    for (const char c : sel) {
      const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                      c == '_' || c == '.';
      if (!ok) return;
    }
    if (dot != std::string_view::npos && dot + 1 == sel.size()) return;
    rules.push_back({lowerCopy(sel), families});
  });
}

bool CssFonts::embeds(const std::string_view family) const {
  for (const Face& face : faces)
    if (!face.path.empty() && equalsIgnoreCase(face.family, family)) return true;
  return false;
}

std::array<int, 4> CssFonts::pickFaces(const std::string_view family) const {
  std::array<int, 4> roles = {-1, -1, -1, -1};
  const auto pick = [&](const bool italic, const bool bold) {
    int best = -1;
    int bestDistance = 0;
    for (size_t i = 0; i < faces.size(); ++i) {
      const Face& f = faces[i];
      if (f.path.empty() || !equalsIgnoreCase(f.family, family) || f.italic != italic) continue;
      if ((f.weight >= 600) != bold) continue;
      const int distance = std::abs(static_cast<int>(f.weight) - (bold ? 700 : 400));
      if (best < 0 || distance < bestDistance) {
        best = static_cast<int>(i);
        bestDistance = distance;
      }
    }
    return best;
  };
  roles[0] = pick(false, false);
  roles[1] = pick(false, true);
  roles[2] = pick(true, false);
  roles[3] = pick(true, true);
  if (roles[0] < 0) {
    // No upright normal face: the nearest one stands in (a family declared bold-only still sets the text).
    for (const int alt : {roles[1], roles[2], roles[3]}) {
      if (alt >= 0) {
        roles[0] = alt;
        break;
      }
    }
  }
  // A style that is the regular file again adds nothing over synthesis.
  for (int r = 1; r < 4; ++r) {
    if (roles[r] >= 0 && (roles[r] == roles[0] || faces[roles[r]].path == faces[roles[0]].path)) roles[r] = -1;
  }
  return roles;
}

// --- ParagraphSampler ----------------------------------------------------------------------------------------------

size_t ParagraphSampler::write(const uint8_t c) {
  const char ch = static_cast<char>(c);
  if (inComment_) {
    tag_.push_back(ch);
    if (tag_.size() > 3) tag_.erase(0, tag_.size() - 3);
    if (tag_ == "-->") {
      inComment_ = false;
      tag_.clear();
    }
    return 1;
  }
  if (!inTag_) {
    if (ch == '<') {
      inTag_ = true;
      tag_.clear();
      quote_ = 0;
      overflow_ = false;
    } else if (inStyle_ && styleText_.size() < kMaxStyle) {
      styleText_.push_back(ch);
    }
    return 1;
  }
  if (quote_) {
    if (ch == quote_) quote_ = 0;
  } else if (ch == '"' || ch == '\'') {
    quote_ = ch;
  } else if (ch == '>') {
    inTag_ = false;
    if (!overflow_) tag(tag_);
    return 1;
  }
  if (tag_.size() < kMaxTag) {
    tag_.push_back(ch);
  } else {
    overflow_ = true;
  }
  if (tag_ == "!--") {
    inTag_ = false;
    inComment_ = true;
    tag_.clear();
  }
  return 1;
}

size_t ParagraphSampler::write(const uint8_t* data, const size_t size) {
  for (size_t i = 0; i < size; ++i) write(data[i]);
  return size;
}

void ParagraphSampler::note(std::vector<Count>& list, const std::string_view classes) {
  // Lower case, sorted tokens: "b a" and "a  B" count together.
  std::vector<std::string> tokens;
  std::string token;
  for (size_t i = 0; i <= classes.size(); ++i) {
    if (i < classes.size() && !space(classes[i])) {
      token.push_back(lower(classes[i]));
      continue;
    }
    if (!token.empty() && tokens.size() < 8) tokens.push_back(token);
    token.clear();
  }
  std::sort(tokens.begin(), tokens.end());
  std::string key;
  for (const auto& t : tokens) {
    if (!key.empty()) key.push_back(' ');
    key += t;
  }
  for (Count& entry : list) {
    if (entry.classes == key) {
      ++entry.count;
      return;
    }
  }
  if (list.size() < kMaxKeys) list.push_back({std::move(key), 1});
}

void ParagraphSampler::tag(const std::string_view text) {
  size_t i = 0;
  const bool closing = !text.empty() && text[0] == '/';
  if (closing) ++i;
  const size_t nameStart = i;
  while (i < text.size() && !space(text[i]) && text[i] != '/') ++i;
  std::string name = lowerCopy(text.substr(nameStart, i - nameStart));
  if (const size_t colon = name.find(':'); colon != std::string::npos) name.erase(0, colon + 1);
  if (closing) {
    if (name == "style" && inStyle_) {
      inStyle_ = false;
      if (css_ && !styleText_.empty()) css_->addSheet(chapterPath_, styleText_);
      styleText_.clear();
    }
    return;
  }
  if (name == "style") {
    inStyle_ = text.empty() || text.back() != '/';
    styleText_.clear();
    return;
  }
  const bool paragraph = name == "p";
  if (!paragraph && name != "div" && name != "body") return;
  // The class attribute.
  std::string classes;
  while (i < text.size()) {
    while (i < text.size() && (space(text[i]) || text[i] == '/')) ++i;
    const size_t attrStart = i;
    while (i < text.size() && !space(text[i]) && text[i] != '=' && text[i] != '/') ++i;
    const std::string_view attr = text.substr(attrStart, i - attrStart);
    while (i < text.size() && space(text[i])) ++i;
    std::string_view value;
    if (i < text.size() && text[i] == '=') {
      ++i;
      while (i < text.size() && space(text[i])) ++i;
      if (i < text.size() && (text[i] == '"' || text[i] == '\'')) {
        const char q = text[i];
        const size_t end = text.find(q, i + 1);
        value = text.substr(i + 1, (end == std::string_view::npos ? text.size() : end) - i - 1);
        i = end == std::string_view::npos ? text.size() : end + 1;
      } else {
        const size_t start = i;
        while (i < text.size() && !space(text[i])) ++i;
        value = text.substr(start, i - start);
      }
    }
    if (attr.empty()) {
      ++i;
      continue;
    }
    if (equalsIgnoreCase(attr, "class")) {
      classes = std::string(value);
      break;
    }
  }
  if (name == "body") {
    bodyClasses = lowerCopy(classes);
  } else if (paragraph) {
    if (paragraphTotal >= kMaxParagraphs) return;
    ++paragraphTotal;
    note(paragraphs, classes);
  } else {
    note(divs, classes);
  }
}

// --- the body family --------------------------------------------------------------------------------------------

std::string bodyFamily(const CssFonts& css, const ParagraphSampler* sample) {
  // The rule that sets font-family on an element: the most specific match, a later one winning a tie
  // (tag.class 11 > .class 10 > tag 1), as the cascade does for these selectors.
  const auto ruleFor = [&](const std::string_view tag, const std::string_view classes) -> const FamilyRule* {
    std::vector<std::string_view> tokens;
    size_t start = 0;
    for (size_t i = 0; i <= classes.size(); ++i) {
      if (i < classes.size() && !space(classes[i])) continue;
      if (i > start) tokens.push_back(classes.substr(start, i - start));
      start = i + 1;
    }
    const FamilyRule* best = nullptr;
    int bestSpec = -1;
    for (const FamilyRule& rule : css.rules) {
      const std::string_view sel = rule.selector;
      const size_t dot = sel.find('.');
      const std::string_view t = sel.substr(0, dot);
      const std::string_view c = dot == std::string_view::npos ? std::string_view() : sel.substr(dot + 1);
      if (!t.empty() && t != tag) continue;
      if (!c.empty() && std::find(tokens.begin(), tokens.end(), c) == tokens.end()) continue;
      const int spec = (t.empty() ? 0 : 1) + (c.empty() ? 0 : 10);
      if (spec >= bestSpec) {
        best = &rule;
        bestSpec = spec;
      }
    }
    return best;
  };
  // The first family of a list the book embeds; a generic family (the device's font) ends the search.
  const auto firstEmbedded = [&](const std::vector<std::string>* list) -> std::string {
    if (!list) return {};
    for (const std::string& name : *list) {
      if (isGenericFamily(name) || equalsIgnoreCase(name, "inherit")) return {};
      if (css.embeds(name)) return name;
    }
    return {};
  };
  const FamilyRule* html = ruleFor("html", {});
  const FamilyRule* body = ruleFor("body", sample ? std::string_view(sample->bodyClasses) : std::string_view());
  const std::vector<std::string>* inherited = body ? &body->families : html ? &html->families : nullptr;

  struct Tally {
    std::string family;
    uint32_t count = 0;
  };
  std::vector<Tally> tally;
  const auto add = [&](const std::string& family, const uint32_t count) {
    for (Tally& t : tally) {
      if (equalsIgnoreCase(t.family, family)) {
        t.count += count;
        return;
      }
    }
    tally.push_back({family, count});
  };
  const std::vector<ParagraphSampler::Count>* counts = nullptr;
  const char* tag = "p";
  if (sample && !sample->paragraphs.empty()) {
    counts = &sample->paragraphs;
  } else if (sample && !sample->divs.empty()) {
    counts = &sample->divs;
    tag = "div";
  }
  if (counts) {
    for (const auto& entry : *counts) {
      const FamilyRule* rule = ruleFor(tag, entry.classes);
      add(firstEmbedded(rule ? &rule->families : inherited), entry.count);
    }
  } else {
    const FamilyRule* rule = ruleFor("p", {});
    add(firstEmbedded(rule ? &rule->families : inherited), 1);
  }
  const Tally* best = nullptr;
  for (const Tally& t : tally)
    if (!best || t.count > best->count) best = &t;
  return best ? best->family : std::string();
}

// --- manifest -------------------------------------------------------------------------------------------------------

bool readManifest(const std::string& path, const uint64_t bookSize, Result& out) {
  out = Result{};
  bobo::storage::File f;
  if (!bobo::storage::exists(path.c_str()) || !bobo::storage::openFileForRead("PUBF", path, f)) return false;
  char buf[2048];
  const int got = f.read(buf, sizeof(buf) - 1);
  f.close();
  if (got <= 0) return false;
  // Lines of "<word> <rest>"; numbers parsed by hand (newlib-nano scanf has no 64-bit conversions).
  const auto number = [](std::string_view s, uint64_t& value) {
    s = trim(s);
    value = 0;
    if (s.empty()) return false;
    for (const char c : s) {
      if (c < '0' || c > '9') return false;
      value = value * 10 + static_cast<uint64_t>(c - '0');
    }
    return true;
  };
  bool header = false;
  const std::string_view text(buf, static_cast<size_t>(got));
  size_t start = 0;
  while (start < text.size()) {
    size_t end = text.find('\n', start);
    if (end == std::string_view::npos) end = text.size();
    std::string_view line = text.substr(start, end - start);
    start = end + 1;
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    const size_t gap = line.find(' ');
    if (gap == std::string_view::npos) continue;
    const std::string_view word = line.substr(0, gap);
    const std::string_view rest = line.substr(gap + 1);
    const size_t gap2 = rest.find(' ');
    const std::string_view first = rest.substr(0, gap2);
    const std::string_view second = gap2 == std::string_view::npos ? std::string_view() : rest.substr(gap2 + 1);
    uint64_t a = 0, b = 0;
    if (word == "pubfont") {
      if (!number(first, a) || !number(second, b) || a != kManifestVersion || b != bookSize) return false;
      header = true;
    } else if (word == "status") {
      if (!number(first, a) || !number(second, b)) return false;
      out.status = static_cast<Status>(a);
      out.kind = static_cast<Kind>(b);
    } else if (word == "family") {
      out.family = std::string(rest);
    } else if (word == "file") {
      if (number(first, a) && a < 4 && !second.empty()) out.files[a] = std::string(second);
    }
  }
  if (!header || out.status == Status::Unknown || out.status == Status::Failed) {
    out = Result{};
    return false;
  }
  if (out.status == Status::Ready && out.files[0].empty()) {
    out = Result{};
    return false;
  }
  return true;
}

bool writeManifest(const std::string& path, const uint64_t bookSize, const Result& result) {
  std::string text = "pubfont " + std::to_string(kManifestVersion) + " " + std::to_string(bookSize) + "\n";
  text += "status " + std::to_string(static_cast<unsigned>(result.status)) + " " +
          std::to_string(static_cast<unsigned>(result.kind)) + "\n";
  std::string family = result.family;
  std::replace(family.begin(), family.end(), '\n', ' ');
  text += "family " + family + "\n";
  for (int role = 0; role < 4; ++role) {
    if (!result.files[role].empty()) text += "file " + std::to_string(role) + " " + result.files[role] + "\n";
  }
  if (text.size() >= 2048) return false;
  const std::string tmp = path + ".tmp";
  bobo::storage::File f;
  if (!bobo::storage::openFileForWrite("PUBF", tmp, f)) return false;
  const bool wrote = f.write(reinterpret_cast<const uint8_t*>(text.data()), text.size()) == text.size();
  const bool closed = f.close();
  if (!wrote || !closed) {
    bobo::storage::remove(tmp.c_str());
    return false;
  }
  if (bobo::storage::exists(path.c_str())) bobo::storage::remove(path.c_str());
  return bobo::storage::rename(tmp.c_str(), path.c_str());
}

}  // namespace pubfont

// --- Epub::publisherFont ------------------------------------------------------------------------------------------

namespace {

using pubfont::Kind;
using pubfont::ObfuscationKey;
using pubfont::Result;
using pubfont::Status;

constexpr size_t kMaxCssBytes = 1024 * 1024;           // as Epub::parseCssFiles on PSRAM boards
constexpr size_t kMaxSampleBytes = 256 * 1024;         // of the sample chapter's markup
constexpr size_t kMaxFontBytes = 48u * 1024 * 1024;    // a full CJK TrueType is 10-20 MB
constexpr size_t kMaxEncryptionBytes = 256 * 1024;
constexpr size_t kOpfHeadBytes = 64 * 1024;

// Keeps the first `limit` bytes of a stream, then stops it (readItemContentsToStream's allowEarlyStop).
class HeadCapture final : public Print {
 public:
  explicit HeadCapture(const size_t limit) : limit_(limit) {}
  size_t write(const uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* data, const size_t size) override {
    const size_t take = std::min(size, limit_ - std::min(limit_, text.size()));
    text.append(reinterpret_cast<const char*>(data), take);
    return take;
  }
  std::string text;

 private:
  size_t limit_;
};

// A sampler that stops the stream after kMaxSampleBytes.
class BoundedSampler final : public Print {
 public:
  explicit BoundedSampler(pubfont::ParagraphSampler& sampler) : sampler_(sampler) {}
  size_t write(const uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* data, const size_t size) override {
    const size_t take = std::min(size, kMaxSampleBytes - std::min(kMaxSampleBytes, seen_));
    sampler_.write(data, take);
    seen_ += take;
    return take;
  }

 private:
  pubfont::ParagraphSampler& sampler_;
  size_t seen_ = 0;
};

// De-obfuscates the font's head on its way to the card and keeps its first bytes for the sniff.
class FontWriter final : public Print {
 public:
  FontWriter(bobo::storage::File& file, const ObfuscationKey& key) : file_(file), key_(key) {}
  size_t write(const uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* data, const size_t size) override {
    if (failed_) return 0;
    size_t done = 0;
    const size_t obfuscated = key_.length ? pubfont::obfuscatedBytes(key_.method) : 0;
    while (done < size) {
      uint8_t chunk[256];
      const uint8_t* out = data + done;
      size_t n = size - done;
      if (written_ < obfuscated) {
        n = std::min({n, obfuscated - written_, sizeof(chunk)});
        memcpy(chunk, out, n);
        pubfont::deobfuscate(key_, chunk, n, written_);
        out = chunk;
      }
      for (size_t i = 0; i < n && written_ + i < sizeof(head); ++i) head[written_ + i] = out[i];
      if (file_.write(out, n) != n) {
        failed_ = true;
        return done;
      }
      written_ += n;
      done += n;
    }
    return size;
  }
  uint8_t head[8] = {};
  size_t written() const { return written_; }
  bool failed() const { return failed_; }

 private:
  bobo::storage::File& file_;
  const ObfuscationKey& key_;
  size_t written_ = 0;
  bool failed_ = false;
};

bool hasExtension(const std::string_view path, const std::string_view ext) {
  if (path.size() < ext.size()) return false;
  for (size_t i = 0; i < ext.size(); ++i) {
    char c = path[path.size() - ext.size() + i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (c != ext[i]) return false;
  }
  return true;
}

}  // namespace

Result Epub::publisherFont(const bool allowWork, const std::function<void()>& beforeExtract) const {
  Result result;
  if (plainText || nativeChapters) {
    result.status = Status::NoEmbeddedFont;
    return result;
  }
  const std::string dir = cachePath + "/pubfont";
  const std::string manifest = dir + "/fonts.txt";
  uint64_t bookSize = 0;
  {
    bobo::storage::File book;
    if (!bobo::storage::openFileForRead("PUBF", filepath, book)) {
      result.status = Status::Failed;
      return result;
    }
    bookSize = book.size();
  }
  if (pubfont::readManifest(manifest, bookSize, result)) {
    bool present = true;
    for (const std::string& file : result.files)
      if (!file.empty() && !bobo::storage::exists(file.c_str())) present = false;
    if (present) return result;
    LOG_INF("PUBF", "Publisher font files went missing; extracting again");
    result = Result{};
  }
  if (!allowWork) return result;

  const auto finish = [&](Result r) {
    if (r.status != Status::Failed) {
      bobo::storage::mkdir(dir.c_str());
      if (!pubfont::writeManifest(manifest, bookSize, r)) LOG_ERR("PUBF", "Could not write %s", manifest.c_str());
    }
    return r;
  };
  result.status = Status::NoEmbeddedFont;

  // 1. The stylesheets (identical copies once) and whether the archive holds any font file at all.
  std::vector<std::string> sheets;
  std::vector<uint64_t> sheetKeys;
  bool anyFontFile = false;
  bool hasEncryption = false;
  if (!ZipFile(filepath).enumerateFileEntries([&](std::string_view path, uint32_t crc32, uint32_t compressedSize) {
        if (path == "META-INF/encryption.xml") hasEncryption = true;
        if (hasExtension(path, ".ttf") || hasExtension(path, ".otf") || hasExtension(path, ".ttc") ||
            hasExtension(path, ".woff") || hasExtension(path, ".woff2")) {
          anyFontFile = true;
        }
        if (!FsHelpers::hasCssExtension(path) || sheets.size() >= 256) return;
        const uint64_t key = (static_cast<uint64_t>(crc32) << 32) | compressedSize;
        if (std::find(sheetKeys.begin(), sheetKeys.end(), key) != sheetKeys.end()) return;
        sheetKeys.push_back(key);
        sheets.emplace_back(path);
      })) {
    LOG_ERR("PUBF", "Could not list the archive");
    result.status = Status::Failed;
    return result;
  }
  if (!anyFontFile) {
    LOG_INF("PUBF", "No font files in the archive");
    return finish(result);
  }

  // 2. @font-face rules and font-family rules.
  pubfont::CssFonts css;
  for (const std::string& sheet : sheets) {
    size_t size = 0;
    if (!getItemSize(sheet, &size) || size > kMaxCssBytes) continue;
    css.beginSheet(sheet);
    if (!readItemContentsToStream(sheet, css, 1024)) LOG_ERR("PUBF", "Could not read %s", sheet.c_str());
    css.endSheet();
  }

  // 3. A sample chapter: the largest of the first spine items (the cover and title pages are small), its
  //    inline <style> included.
  std::string sampleHref;
  {
    const int count = std::min(getSpineItemsCount(), 16);
    int best = -1;
    size_t bestSize = 0;
    size_t previous = 0;
    for (int i = 0; i < count; ++i) {
      const size_t cumulative = getCumulativeSpineItemSize(i);
      const size_t size = cumulative - std::min(cumulative, previous);
      previous = cumulative;
      if (best < 0 || size > bestSize) {
        best = i;
        bestSize = size;
      }
    }
    if (best >= 0) sampleHref = getSpineItem(best).href;
  }
  pubfont::ParagraphSampler sampler(&css, sampleHref);
  bool sampled = false;
  if (!sampleHref.empty()) {
    BoundedSampler bounded(sampler);
    sampled = readItemContentsToStream(sampleHref, bounded, 1024, /*allowEarlyStop=*/true);
  }
  if (css.faces.empty()) {
    LOG_INF("PUBF", "No @font-face rules");
    return finish(result);
  }
  const std::string family = pubfont::bodyFamily(css, sampled ? &sampler : nullptr);
  if (family.empty()) {
    LOG_INF("PUBF", "%zu @font-face rules, but the body text is not set in an embedded font", css.faces.size());
    return finish(result);
  }
  result.family = family;
  const auto roles = css.pickFaces(family);
  if (roles[0] < 0) return finish(result);

  // 4. Obfuscation: META-INF/encryption.xml and, for the keys, the package's identifiers.
  std::vector<pubfont::EncryptedItem> encrypted;
  if (hasEncryption) {
    size_t size = 0;
    if (getItemSize("META-INF/encryption.xml", &size) && size <= kMaxEncryptionBytes) {
      HeadCapture xml(kMaxEncryptionBytes);
      if (readItemContentsToStream("META-INF/encryption.xml", xml, 1024, true)) encrypted = pubfont::parseEncryption(xml.text);
    }
  }
  const auto methodOf = [&](const std::string& path) {
    for (const auto& item : encrypted)
      if (item.path == path) return item.method;
    return pubfont::Obfuscation::None;
  };
  std::string uniqueId;
  std::string uuidId;
  bool identifiersRead = false;
  const auto keyFor = [&](const pubfont::Obfuscation method) {
    if (method == pubfont::Obfuscation::None || method == pubfont::Obfuscation::Other) return ObfuscationKey{};
    if (!identifiersRead) {
      identifiersRead = true;
      std::string opfPath;
      if (findContentOpfFile(&opfPath)) {
        HeadCapture opf(kOpfHeadBytes);
        if (readItemContentsToStream(opfPath, opf, 1024, true)) pubfont::parseIdentifiers(opf.text, uniqueId, uuidId);
      }
    }
    return method == pubfont::Obfuscation::Idpf ? pubfont::idpfKey(uniqueId)
                                                 : pubfont::adobeKey(uuidId.empty() ? uniqueId : uuidId);
  };

  // 5. Each face's format, from its de-obfuscated head (no extraction for faces that cannot load).
  ObfuscationKey keys[4];
  bool usable[4] = {false, false, false, false};
  for (int role = 0; role < 4; ++role) {
    if (roles[role] < 0) continue;
    const pubfont::Face& face = css.faces[roles[role]];
    const auto method = methodOf(face.path);
    size_t size = 0;
    Kind kind = Kind::Unknown;
    if (method == pubfont::Obfuscation::Other) {
      LOG_ERR("PUBF", "%s is encrypted (not font obfuscation): not used", face.path.c_str());
    } else if (!getItemSize(face.path, &size)) {
      LOG_ERR("PUBF", "%s (family %s) is not in the archive", face.path.c_str(), family.c_str());
      if (role == 0) return finish(result);  // named but not embedded: the device's font sets the text
    } else if (size > kMaxFontBytes) {
      LOG_ERR("PUBF", "%s is too large (%zu bytes)", face.path.c_str(), size);
    } else {
      keys[role] = keyFor(method);
      if (method != pubfont::Obfuscation::None && keys[role].length == 0) {
        LOG_ERR("PUBF", "%s is obfuscated but the package has no usable identifier", face.path.c_str());
      } else {
        HeadCapture head(8);
        if (readItemContentsToStream(face.path, head, 1024, true) && head.text.size() >= 4) {
          auto* bytes = reinterpret_cast<uint8_t*>(head.text.data());
          pubfont::deobfuscate(keys[role], bytes, head.text.size(), 0);
          kind = pubfont::sniff(bytes, head.text.size());
        }
      }
    }
    if (kind != Kind::TrueType) {
      LOG_INF("PUBF", "Face %d of %s (%s): %s, skipped", role, family.c_str(), face.path.c_str(),
              pubfont::kindName(kind));
    }
    if (role == 0 && kind != Kind::TrueType) {
      result.status = Status::Unsupported;
      result.kind = kind;
      return finish(result);
    }
    usable[role] = kind == Kind::TrueType;
  }

  // 6. Extraction (once per book): de-obfuscated TrueType files in <cache>/pubfont.
  if (beforeExtract) beforeExtract();
  bobo::storage::mkdir(dir.c_str());
  for (int role = 0; role < 4; ++role) {
    if (!usable[role]) continue;
    const pubfont::Face& face = css.faces[roles[role]];
    const std::string out = dir + "/" + std::to_string(role) + ".ttf";
    const std::string tmp = out + ".tmp";
    bool ok = false;
    {
      bobo::storage::File file;
      if (bobo::storage::openFileForWrite("PUBF", tmp, file)) {
        FontWriter writer(file, keys[role]);
        const bool read = readItemContentsToStream(face.path, writer, 8192);
        file.flush();
        const bool closed = file.close();
        ok = read && closed && !writer.failed() && writer.written() > 12 &&
             pubfont::sniff(writer.head, sizeof(writer.head)) == Kind::TrueType;
      }
    }
    if (ok) {
      if (bobo::storage::exists(out.c_str())) bobo::storage::remove(out.c_str());
      ok = bobo::storage::rename(tmp.c_str(), out.c_str());
    }
    if (!ok) {
      bobo::storage::remove(tmp.c_str());
      LOG_ERR("PUBF", "Could not extract %s", face.path.c_str());
      if (role == 0) {
        for (const std::string& file : result.files)
          if (!file.empty()) bobo::storage::remove(file.c_str());
        result = Result{};
        result.status = Status::Failed;
        return result;
      }
      continue;
    }
    result.files[role] = out;
  }
  result.status = Status::Ready;
  result.kind = Kind::TrueType;
  LOG_INF("PUBF", "Body font %s: regular%s%s%s", family.c_str(), result.files[1].empty() ? "" : " bold",
          result.files[2].empty() ? "" : " italic", result.files[3].empty() ? "" : " bold-italic");
  return finish(result);
}

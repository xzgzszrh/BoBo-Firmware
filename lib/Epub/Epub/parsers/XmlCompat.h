#pragma once

// What hand-made ("精排") and HTML-derived EPUB files need from expat beyond strict XML, shared by
// the chapter, nav, NCX and OPF parsers. Header-only (the SiFli build lists its sources).
//
// - HTML named entities (&nbsp; &mdash; &ldquo; ...) that no DTD declares. Expat hands an undeclared
//   entity to the default handler only when the document names an external DTD (a DOCTYPE with a
//   PUBLIC or SYSTEM identifier); otherwise it is a fatal "undefined entity" and the chapter did not
//   load. EPUB 3 writes <!DOCTYPE html>, and many files have no DOCTYPE at all. PrologFeeder rewrites
//   the prolog of the first bytes so the document names the XHTML 1.1 DTD (nothing is fetched: no
//   external entity handler is set), and expandHtmlEntities<> turns what reaches the default handler
//   into text. A lowercase <!doctype ...> (an HTML habit, a syntax error in XML) is fixed on the way,
//   and standalone="yes" (which makes undeclared entities fatal again) becomes "no".
// - GBK / GB2312 / CP936 documents (early Chinese EPUB tools): expat knows only UTF-8, UTF-16,
//   ISO-8859-1 and US-ASCII. unknownEncoding() maps the GBK two-byte area through lib/Txt's GBK table.
//   GB18030's four-byte sequences are not supported (expat needs one length per lead byte).

#include <expat.h>

#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

#include <TxtEncoding.h>

#include "Epub/htmlEntities.h"

namespace xmlcompat {

inline constexpr char kXhtmlExternalId[] =
    "PUBLIC \"-//W3C//DTD XHTML 1.1//EN\" \"http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd\"";
// The prolog (declaration, comments, DOCTYPE) must fit in this many bytes before the root element;
// past it the document is parsed as it is.
inline constexpr size_t kMaxPrologBytes = 4096;

namespace detail {
inline bool startsWith(std::string_view s, const size_t at, std::string_view prefix, const bool ignoreCase = false) {
  if (at > s.size() || s.size() - at < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); i++) {
    const char a = s[at + i];
    const char b = prefix[i];
    if (ignoreCase ? std::tolower(static_cast<unsigned char>(a)) != std::tolower(static_cast<unsigned char>(b))
                   : a != b)
      return false;
  }
  return true;
}
inline bool equalsIgnoreCase(const char* a, const char* b) {
  const std::string_view sa(a);
  return sa.size() == strlen(b) && startsWith(sa, 0, b, true);
}
inline bool isSpace(const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
inline bool isNameChar(const char c) {
  return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == ':' || c == '-' || c == '.' ||
         static_cast<unsigned char>(c) >= 0x80;
}
inline bool isNameStart(const char c) {
  return std::isalpha(static_cast<unsigned char>(c)) || c == '_' || c == ':' || static_cast<unsigned char>(c) >= 0x80;
}
}  // namespace detail

// The document prolog as far as `head` holds it.
struct Prolog {
  enum class State : uint8_t { NeedMore, Root, Unusable } state = State::NeedMore;
  size_t declStart = std::string_view::npos, declEnd = 0;        // <?xml ... ?>
  size_t doctypeStart = std::string_view::npos, doctypeEnd = 0;  // <!DOCTYPE ... > (end: after '>')
  size_t root = 0;                                                // '<' of the root element
  std::string_view rootName;
};

inline Prolog scanProlog(std::string_view head) {
  using detail::isSpace;
  using detail::startsWith;
  Prolog p;
  size_t i = 0;
  if (startsWith(head, 0, "\xEF\xBB\xBF")) i = 3;
  if (head.size() >= 2 && (static_cast<uint8_t>(head[0]) == 0xFF || static_cast<uint8_t>(head[0]) == 0xFE ||
                           head[0] == '\0' || head[1] == '\0')) {
    p.state = Prolog::State::Unusable;  // UTF-16: left to expat as it is
    return p;
  }
  while (true) {
    while (i < head.size() && isSpace(head[i])) i++;
    if (i >= head.size()) return p;
    if (head[i] != '<') {
      p.state = Prolog::State::Unusable;
      return p;
    }
    if (i + 1 >= head.size()) return p;
    if (startsWith(head, i, "<?")) {
      const size_t end = head.find("?>", i + 2);
      if (end == std::string_view::npos) return p;
      if (startsWith(head, i, "<?xml") && p.declStart == std::string_view::npos) {
        p.declStart = i;
        p.declEnd = end + 2;
      }
      i = end + 2;
      continue;
    }
    if (startsWith(head, i, "<!--")) {
      const size_t end = head.find("-->", i + 4);
      if (end == std::string_view::npos) return p;
      i = end + 3;
      continue;
    }
    if (startsWith(head, i, "<!DOCTYPE", true)) {
      // Up to the '>' outside quotes and outside an internal subset [ ... ].
      size_t j = i + 9;
      int bracket = 0;
      char quote = 0;
      for (; j < head.size(); j++) {
        const char c = head[j];
        if (quote) {
          if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
          quote = c;
        } else if (c == '[') {
          bracket++;
        } else if (c == ']') {
          bracket--;
        } else if (c == '>' && bracket <= 0) {
          break;
        }
      }
      if (j >= head.size()) return p;
      p.doctypeStart = i;
      p.doctypeEnd = j + 1;
      i = j + 1;
      continue;
    }
    if (startsWith(head, i, "<!")) {
      p.state = Prolog::State::Unusable;
      return p;
    }
    if (!detail::isNameStart(head[i + 1])) {
      p.state = Prolog::State::Unusable;
      return p;
    }
    size_t j = i + 1;
    while (j < head.size() && detail::isNameChar(head[j])) j++;
    if (j >= head.size()) return p;  // the name may go on in the next bytes
    p.state = Prolog::State::Root;
    p.root = i;
    p.rootName = head.substr(i + 1, j - i - 1);
    return p;
  }
}

// `head` with its prolog made to name the XHTML DTD (see the top of this file). `prolog` must be a
// Root scan of `head`.
inline std::string rewriteProlog(std::string_view head, const Prolog& prolog) {
  using detail::isSpace;
  std::string out;
  out.reserve(head.size() + sizeof(kXhtmlExternalId) + 32);
  size_t copied = 0;
  // standalone="yes" makes undeclared entities fatal even with an external DTD.
  if (prolog.declStart != std::string_view::npos) {
    const std::string_view decl = head.substr(prolog.declStart, prolog.declEnd - prolog.declStart);
    const size_t at = decl.find("standalone");
    if (at != std::string_view::npos) {
      size_t v = decl.find_first_of("\"'", at);
      if (v != std::string_view::npos && detail::startsWith(decl, v + 1, "yes")) {
        out.append(head.substr(0, prolog.declStart + v + 1));
        out.append("no");
        copied = prolog.declStart + v + 4;
      }
    }
  }
  if (prolog.doctypeStart != std::string_view::npos) {
    out.append(head.substr(copied, prolog.doctypeStart - copied));
    out.append("<!DOCTYPE");
    size_t i = prolog.doctypeStart + 9;
    const size_t nameStart = i;
    while (i < prolog.doctypeEnd && isSpace(head[i])) i++;
    while (i < prolog.doctypeEnd && detail::isNameChar(head[i])) i++;
    out.append(head.substr(nameStart, i - nameStart));
    size_t k = i;
    while (k < prolog.doctypeEnd && isSpace(head[k])) k++;
    const bool hasExternalId = detail::startsWith(head, k, "PUBLIC", true) || detail::startsWith(head, k, "SYSTEM", true);
    if (!hasExternalId) {
      out.push_back(' ');
      out.append(kXhtmlExternalId);
    }
    copied = i;
  } else {
    out.append(head.substr(copied, prolog.root - copied));
    out.append("<!DOCTYPE ");
    out.append(prolog.rootName);
    out.push_back(' ');
    out.append(kXhtmlExternalId);
    out.append(">");
    copied = prolog.root;
  }
  out.append(head.substr(copied));
  return out;
}

// Feeds expat, holding the first bytes until the root element shows so the prolog can be rewritten,
// then passing everything through. One per document.
class PrologFeeder {
 public:
  // Like XML_Parse: XML_STATUS_OK while the prolog is still being collected.
  enum XML_Status feed(XML_Parser parser, const char* data, const size_t len, const bool isFinal) {
    if (done_) return XML_Parse(parser, data, static_cast<int>(len), isFinal);
    head_.append(data, len);
    const Prolog prolog = scanProlog(head_);
    if (prolog.state == Prolog::State::NeedMore && !isFinal && head_.size() < kMaxPrologBytes) return XML_STATUS_OK;
    done_ = true;
    std::string bytes = prolog.state == Prolog::State::Root ? rewriteProlog(head_, prolog) : std::move(head_);
    head_ = std::string();
    return XML_Parse(parser, bytes.data(), static_cast<int>(bytes.size()), isFinal);
  }
  // The prolog has been handled: the caller may feed expat's own buffer directly again.
  bool passthrough() const { return done_; }

 private:
  std::string head_;
  bool done_ = false;
};

// XML_SetDefaultHandlerExpand target: an HTML named entity the document never declared becomes its
// text for `CharacterData`; the rest of what the default handler sees is markup and is dropped.
template <XML_CharacterDataHandler CharacterData>
void XMLCALL expandHtmlEntities(void* user, const XML_Char* s, const int len) {
  if (len < 3 || s[0] != '&' || s[len - 1] != ';') return;
  if (const char* utf8 = lookupHtmlEntity(s, static_cast<size_t>(len))) {
    CharacterData(user, utf8, static_cast<int>(strlen(utf8)));
  }
}

inline int XMLCALL gbkConvert(void*, const char* s) {
  uint32_t cp = 0;
  const auto* bytes = reinterpret_cast<const uint8_t*>(s);
  if (txt::decodeOne(txt::Encoding::Gb18030, bytes, 2, true, cp) != 2 || cp > 0xFFFF) return 0xFFFD;
  return static_cast<int>(cp);
}

// XML_SetUnknownEncodingHandler target for GBK and its subsets.
inline int XMLCALL unknownEncoding(void*, const XML_Char* name, XML_Encoding* info) {
  static constexpr const char* kGbk[] = {"gbk", "gb2312", "gb_2312-80", "gb18030", "cp936", "x-gbk", "windows-936",
                                         "ms936", "euc-cn", "x-euc-cn", "csgb2312"};
  bool gbk = false;
  for (const char* candidate : kGbk) {
    if (name && detail::equalsIgnoreCase(name, candidate)) gbk = true;
  }
  if (!gbk) return XML_STATUS_ERROR;
  for (int b = 0; b < 0x80; b++) info->map[b] = b;
  info->map[0x80] = 0x20AC;  // CP936's euro sign
  for (int b = 0x81; b <= 0xFE; b++) info->map[b] = -2;
  info->map[0xFF] = -1;
  info->data = nullptr;
  info->convert = gbkConvert;
  info->release = nullptr;
  return XML_STATUS_OK;
}

// Everything above on a fresh parser: the encoding handler here; the entity default handler with the
// parser's own character-data callback (expandHtmlEntities<...>).
inline void setUnknownEncodings(XML_Parser parser) { XML_SetUnknownEncodingHandler(parser, unknownEncoding, nullptr); }

}  // namespace xmlcompat

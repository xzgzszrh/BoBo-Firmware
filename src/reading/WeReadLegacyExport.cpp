#include "WeReadLegacyExport.h"

#include <bobo/storage.h>

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace reading::wereadExport {
bool bookId(std::string_view s) {
  return !s.empty() && s.size() < 64 && s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") == s.npos;
}
// Every externally derived path MUST be a direct child with the generated name. In particular a
// .map is data, not authority to recursively remove an arbitrary path printed in the file.
bool legacyPath(const std::string& path, const std::string& id) {
  constexpr std::string_view root = "/WeRead/";
  const auto leaf = std::string_view(path).substr(std::min(root.size(), path.size()));
  const auto suffix = '-' + id.substr(0, 40) + ".epub";
  return path.starts_with(root) && bookId(id) && leaf.size() > suffix.size() && leaf.ends_with(suffix) &&
         leaf.size() <= 80 + suffix.size() && leaf.find_first_of("/\\:*?\"<>|") == leaf.npos &&
         std::none_of(leaf.begin(), leaf.end(), [](unsigned char c) { return c < 32 || c == 127; });
}

// Index-less public books: earlier firmware's store-only EPUB writer emitted these three
// specific local entries in order, with the WeRead id at the start of its OPF. Do not infer
// ownership of an ordinary EPUB in the user's /WeRead folder from its extension alone.
bool generatedLegacyId(const std::string& path, std::string& id) {
  id.clear();
  auto f = bobo::storage::open(path.c_str());
  if (!f) return false;
  const auto le16 = [](const uint8_t* p) -> uint32_t { return p[0] | uint32_t(p[1]) << 8; };
  for (std::string_view expected : {"mimetype", "META-INF/container.xml", "OEBPS/content.opf"}) {
    uint8_t h[30]; char name[32];
    if (f.position() + sizeof(h) > f.fileSize64()) return true;
    if (f.read(h, sizeof(h)) != sizeof(h)) return false;
    if (memcmp(h, "PK\x03\x04", 4) || le16(h + 8) ||
        ((le16(h + 6) & 8) && expected != "OEBPS/content.opf") ||
        le16(h + 26) != expected.size() || f.position() + expected.size() > f.fileSize64()) return true;
    if (f.read(name, expected.size()) != static_cast<int>(expected.size())) return false;
    if (std::string_view(name, expected.size()) != expected) return true;
    const uint64_t bytes = le16(h + 18) | (le16(h + 20) << 16);
    const uint64_t data = static_cast<uint64_t>(f.position()) + le16(h + 28);
    if (data + bytes > f.fileSize64() || data > 8192) return true;
    if (expected != "OEBPS/content.opf") {
      if (!f.seek64(data + bytes)) return false;
      continue;
    }
    constexpr std::string_view tag = "<dc:identifier id=\"book-id\">", endTag = "</dc:identifier><dc:title>";
    char head[384];
    const size_t n = std::min<uint64_t>(sizeof(head), (le16(h + 6) & 8) ? f.size() - data : bytes);
    if (!f.seek64(data) || f.read(head, n) != static_cast<int>(n)) return false;
    std::string_view opf(head, n);
    constexpr std::string_view pre = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><package xmlns=\"http://www.idpf.org/2007/opf\" "
                                     "version=\"3.0\" unique-identifier=\"book-id\"><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">";
    if (!opf.starts_with(pre)) return true;
    opf.remove_prefix(pre.size());
    if (!opf.starts_with(tag)) return true;
    const auto end = opf.find(endTag, tag.size());
    if (end == opf.npos) return true;
    const auto value = opf.substr(tag.size(), end - tag.size());
    if (bookId(value)) id = value;
  }
  return true;
}
}  // namespace reading::wereadExport

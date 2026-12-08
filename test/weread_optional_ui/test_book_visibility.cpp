// Real reader/Home availability policy with a bounded, offline map reader.
#include "reading/WeReadBookPath.h"
#include <bobo/storage.h>
#include <cassert>

namespace {
bool installed = false;
int probes = 0;
const std::string exported = "/WeRead/A book-abc123.epub";
const std::string key = std::string(BOBO_SD_WEREAD_DIR "/paths/") + std::to_string(std::hash<std::string>{}(exported)) + ".map";
std::string record, book;
std::string entry(const std::string& name, const std::string& data) {
  std::string header(30, '\0');
  header.replace(0, 4, "PK\x03\x04");
  header[18] = static_cast<char>(data.size()); header[19] = static_cast<char>(data.size() >> 8);
  header[26] = static_cast<char>(name.size());
  return header + name + data;
}
}
namespace weread {
bool installed() { return ::installed; }
}
namespace bobo::storage {
bool exists(const char* path) { return path == exported && !book.empty(); }
File open(const char* path) { return {exists(path) ? &book : nullptr}; }
bool readFileToString(const char*, const std::string& path, size_t cap, std::string& out) {
  ++probes;
  if (path != key || record.empty() || record.size() > cap) return false;
  out = record;
  return true;
}
}

int main() {
  using reading::bookPathAvailable;
  for (const auto* local : {"/WeRead", "/WeRead/personal.epub", "/WeRead/other/book.epub", "/moved/book/reader.bobo",
                            "/Books/WeRead.epub", "/WeReadMore/a.epub", "/.bobo/weread-old/a.epub", "/comic/folder"})
    assert(bookPathAvailable(local));
  for (const auto* privatePath : {BOBO_SD_WEREAD_DIR "/123/reader.bobo", "/.CROSSPOINT/WEREAD/123/chapter"})
    assert(!bookPathAvailable(privatePath));
  assert(probes == 0);  // neither personal files nor private roots need a card or network
  assert(bookPathAvailable(exported));  // a plausible name, no map (or no card)
  assert(probes == 1);
  record = "abc123\n/WeRead/other-abc123.epub";
  assert(bookPathAvailable(exported));  // hash collision/stale map
  record = "other\n" + exported;
  assert(bookPathAvailable(exported));  // wrong id for this exported filename
  record = "abc123\n" + exported;
  assert(!bookPathAvailable(exported));  // proven even when the book file itself is missing
  const auto start = entry("mimetype", "application/epub+zip") + entry("META-INF/container.xml", "<container/>");
  book = start + entry("OEBPS/content.opf", "<package/>");
  assert(bookPathAvailable(exported));  // personal EPUB replaced a proven export; the exact old map remains
  record.clear();
  book = start + entry("OEBPS/content.opf", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
      "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"book-id\">"
      "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:identifier id=\"book-id\">"
      "abc123</dc:identifier><dc:title>Example</dc:title></metadata></package>");
  assert(!bookPathAvailable(exported));  // a genuine unindexed legacy export
  const int previous = probes;
  installed = true;
  assert(bookPathAvailable(exported));
  assert(bookPathAvailable(BOBO_SD_WEREAD_DIR "/123/reader.bobo"));
  assert(probes == previous);
}

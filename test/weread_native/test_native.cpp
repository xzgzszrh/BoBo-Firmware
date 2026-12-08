#include <array>
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#include "lib/WeReadWebApi/src/WeReadArchiveManifest.h"
#include "lib/WeReadWebApi/src/WeReadArchiveTar.h"
#include "lib/WeReadWebApi/src/WeReadProtocol.h"
#include "lib/WeReadWebApi/src/WeReadReaderState.h"

static void feed(WeReadArchive::Manifest& parser, const std::string& text) {
  for (size_t i = 0; i < text.size(); i += 7)
    parser.feed(reinterpret_cast<const uint8_t*>(text.data() + i), std::min(size_t(7), text.size() - i));
}
int main(int argc, char** argv) {
  std::array<uint8_t, 512> tar{};
  memcpy(tar.data(), "info.txt", 8);
  memcpy(tar.data() + 124, "337", 3);
  memset(tar.data() + 148, ' ', 8);
  unsigned sum = 0;
  for (uint8_t c : tar) sum += c;
  snprintf(reinterpret_cast<char*>(tar.data() + 148), 8, "%06o", sum);
  WeReadArchive::TarEntry tarEntry;
  assert(WeReadArchive::parseTarHeader(tar.data(), tar.size(), tarEntry));
  assert(tarEntry.regular && tarEntry.size == 223 && !strcmp(tarEntry.name, "info.txt"));
  assert(!WeReadArchive::parseTarHeader(tar.data(), 511, tarEntry));
  tar[30] ^= 1;
  assert(!WeReadArchive::parseTarHeader(tar.data(), tar.size(), tarEntry));
  tar.fill(0);
  assert(WeReadArchive::parseTarHeader(tar.data(), tar.size(), tarEntry) && tarEntry.end);
  WeReadArchive::Manifest nativeText("24345948", true);
  nativeText.count = 1;
  nativeText.chapters[0].uid = 1;
  feed(nativeText, R"({"bookId":"24345948","chapters":[{"chapterUid":1,"chapterIdx":1,"wordCount":4726}]})");
  assert(nativeText.complete() && nativeText.match("24345948_1_o") == 0);
  assert(nativeText.match("24345948_11_o") == -1);
  WeReadArchive::Manifest epubNoFiles("24345948");
  epubNoFiles.count = 1;
  epubNoFiles.chapters[0].uid = 1;
  feed(epubNoFiles, R"({"bookId":"24345948","chapters":[{"chapterUid":1}]})");
  assert(!epubNoFiles.complete());
  WeReadProtocol::ReaderStateParser state("7");
  const std::string html =
      R"(<script>window.__INITIAL_STATE__ = {"user":{"token":"wrong"},"reader":{"bookInfo":{"bookId":"7"},"psvts":"ps","pclts":0,"token":"correct"}};(function(){})</script>)";
  for (char c : html) assert(state.feed(reinterpret_cast<const uint8_t*>(&c), 1));
  assert(state.complete() && !strcmp(state.token, "correct") && !strcmp(state.pc, "0"));
  WeReadProtocol::ReaderStateParser partialState("7");
  const std::string partial =
      R"(window.__INITIAL_STATE__ = {"reader":{"bookInfo":{"bookId":"7"},"psvts":"ps","pclts":0,"unrelated":[)";
  for (char c : partial) assert(partialState.feed(reinterpret_cast<const uint8_t*>(&c), 1));
  assert(partialState.ready() && !partialState.complete());
  WeReadProtocol::ReaderStateParser wrongPartial("8");
  for (char c : partial) wrongPartial.feed(reinterpret_cast<const uint8_t*>(&c), 1);
  assert(!wrongPartial.ready());

  const std::string json =
      R"({"bookId":"7","chapters":[{"chapterUid":2,"files":["Text/copyright.xhtml"],"anchors":[{"chapterUid":999,"files":["wrong.xhtml"]}]},{"files":["Text/chapter01.xhtml"],"chapterUid":3}]})";
  WeReadArchive::Manifest m("7");
  m.count = 2;
  m.chapters[0].uid = 2;
  m.chapters[1].uid = 3;
  feed(m, json);
  assert(m.complete());
  assert(m.match("Text/copyright.xhtml") == 0);
  assert(m.match("Text/chapter01.xhtml") == 1);
  assert(m.match("Text/chapter02.xhtml") == -1);
  WeReadArchive::Manifest missing("7");
  missing.count = 1;
  missing.chapters[0].uid = 4;
  feed(missing, json);
  assert(!missing.complete());
  WeReadArchive::Manifest foreign("8");
  foreign.count = 1;
  foreign.chapters[0].uid = 2;
  feed(foreign, json);
  assert(!foreign.complete());
  WeReadArchive::Manifest duplicate("7");
  duplicate.count = 1;
  duplicate.chapters[0].uid = 2;
  feed(duplicate,
       R"({"bookId":"7","chapters":[{"chapterUid":2,"files":["a.xhtml"]},{"chapterUid":2,"files":["b.xhtml"]}]})");
  assert(!duplicate.complete());
  WeReadArchive::Manifest multipart("7");
  multipart.count = 1;
  multipart.chapters[0].uid = 3;
  feed(multipart,
       R"({"bookId":"7","chapters":[{"chapterUid":3,"files":["Text/part0002.xhtml","Text/part0003.xhtml"]}]})");
  assert(multipart.complete() && multipart.chapters[0].count == 2 && multipart.fileCount == 2);
  assert(multipart.match("Text/part0002.xhtml") == 0 && multipart.match("Text/part0003.xhtml") == 0);
  assert(!strcmp(multipart.fileName(0, 1), "Text/part0003.xhtml"));
  WeReadProtocol::RemoteProgressParser p("7");
  const std::string shelf =
      R"({"books":[{"bookId":"7"}],"bookProgress":[{"bookId":"8","readingTime":300,"progress":90,"chapterUid":4},{"bookId":"7","readingTime":15,"progress":2,"chapterUid":2,"chapterIdx":3,"chapterOffset":42,"updateTime":1700000000}],"unrelated":{"progress":80,"chapterUid":8}})";
  for (char c : shelf) assert(p.feed(reinterpret_cast<const uint8_t*>(&c), 1));
  assert(p.onShelf());
  WeReadProtocol::RemoteProgressParser historyOnly("7");
  const std::string history =
      R"({"books":[{"bookId":"8","related":{"bookId":"7"}}],"bookProgress":[{"bookId":"7","progress":10,"chapterUid":2,"chapterOffset":3}]})";
  for (char c : history) assert(historyOnly.feed(reinterpret_cast<const uint8_t*>(&c), 1));
  assert(historyOnly.complete() && historyOnly.bookSeen() && !historyOnly.onShelf());
  assert(p.completeDocument() && p.bookSeen() && p.complete());
  assert(p.progress().readingTime == 15 && p.progress().chapterOffset == 42 && p.progress().chapterIndex == 3);
  p.reset();
  const std::string absent =
      R"({"books":[{"bookId":"7"}],"bookProgress":[{"bookId":"8","progress":90}],"unrelated":{"progress":80,"chapterUid":8}})";
  assert(p.feed(reinterpret_cast<const uint8_t*>(absent.data()), absent.size()));
  assert(p.bookSeen() && !p.complete());
  if (argc > 1) {
    std::ifstream f(argv[1]);
    std::string text((std::istreambuf_iterator<char>(f)), {});
    WeReadArchive::Manifest real("3300037073");
    real.count = 50;
    for (size_t i = 0; i < 50; ++i) real.chapters[i].uid = i + 2;
    feed(real, text);
    assert(real.complete());
    assert(real.match("Text/copyright.xhtml") == 0);
    assert(real.match("Text/chapter49.xhtml") == 49);
  }
  std::cout << "Native manifest mapping and account/book-scoped progress passed\n";
}

#include <cassert>
#include <iostream>

#include "lib/WeReadWebApi/src/WeReadArchiveNaming.h"
#include "lib/WeReadWebApi/src/WeReadNativeProtocol.h"
#include "src/activities/weread/WeReadCommunityData.h"
#include "src/activities/weread/WeReadCommunityText.h"
using namespace WeReadCommunity;
int main() {
  assert(WeReadArchiveNaming::entryRank("40.xhtml", "40", 4) == 2);
  assert(WeReadArchiveNaming::entryRank("0004.xhtml", "40", 4) == 1);
  assert(WeReadArchiveNaming::entryRank("0005.xhtml", "40", 4) == 0);
  assert(WeReadArchiveNaming::entryRank("info.txt", "40", 4) == 0);
  assert(WeReadArchiveNaming::entryRank("ch0040.html", "40", 4) >
         WeReadArchiveNaming::entryRank("ch0040.html", "90", 40));
  assert(WeReadNativeProtocol::allowedPath("/book/read"));
  assert(WeReadNativeProtocol::allowedPath("/web/getlogininfo?platform=desktop"));
  assert(!WeReadNativeProtocol::allowedPath("/web/book/read"));
  assert(!WeReadNativeProtocol::allowedPath("/api/auth/getLoginUid"));
  assert(!WeReadNativeProtocol::allowedPath("/book/readOther"));
  uint32_t a, b;
  assert(parseRange("0-10", a, b) && a == 0 && b == 10);
  for (auto bad : {"", "-1-4", "1", "2-1", "1-1", "1-4294967296", "../foo"}) assert(!parseRange(bad, a, b));
  assert(validBookId("3300158418") && !validBookId("../x") && !validBookId("a/b"));
  assert(boundedText("中英", 4) == "中");
  const auto quote = normalized("学习\n是  一件快乐的事情");
  assert(quote == "学习是一件快乐的事情");
  assert(matchQuote("前文" + quote + "后文", quote));
  assert(!matchQuote(quote + quote, quote));
  assert(!matchQuote("abc", "xyz"));
  const std::string longQuote = "这是一段需要跨过两个页面才能显示完整的热门划线内容";
  assert(matchQuote(longQuote.substr(12), longQuote));
  assert(!matchQuote("的", longQuote));
  JsonDocument doc;
  deserializeJson(
      doc,
      R"({"items":[{"chapterUid":3,"range":"12-40","markText":"原文","totalCount":21}],"totalCount":70,"chapters":[{"chapterUid":3,"title":"第三章"}]})");
  HighlightPage marks;
  assert(parseHighlights(doc.as<JsonVariantConst>(), marks));
  assert(marks.items.size() == 1 && marks.total == 70 && marks.items[0].chapter == "第三章" &&
         marks.items[0].readers == 21);
  deserializeJson(doc, R"({"items":[],"totalCount":0})");
  assert(parseHighlights(doc.as<JsonVariantConst>(), marks) && marks.items.empty());
  deserializeJson(doc, R"({"errcode":401})");
  assert(!parseHighlights(doc.as<JsonVariantConst>(), marks));
  deserializeJson(
      doc,
      R"({"reviews":[{"range":"12-40","totalCount":8,"maxIdx":6,"hasMore":1,"synckey":123,"pageReviews":[{"review":{"content":"我的想法","author":{"name":"读者甲"},"createTime":1770000000}}]}]})");
  ThoughtPage thoughts;
  assert(parseThoughts(doc.as<JsonVariantConst>(), "12-40", 0, thoughts));
  assert(thoughts.items.size() == 1 && thoughts.items[0].author == "读者甲" && thoughts.hasMore && thoughts.next == 6 &&
         thoughts.total == 8);
  assert(parseThoughts(doc.as<JsonVariantConst>(), "12-40", 6, thoughts) && !thoughts.hasMore);
  assert(!parseThoughts(doc.as<JsonVariantConst>(), "10-11", 0, thoughts));
  // Chapter underlines come trimmed from BoBo Cloud (bobo-cloud src/lib/weread/compact.ts, tested there).
  marks = {};
  marks.chapterRanges = true;
  marks.items.emplace_back();
  marks.items[0].chapterUid = 40;
  marks.items[0].start = 9;
  marks.items[0].end = 12;
  const std::string source = "<body><p>中😀文&amp;外</p></body>";
  NativeRangeText raw(marks);
  for (unsigned char c : source) raw.feed(&c, 1);
  assert(marks.items[0].text == "中😀");
  marks.items[0].text.clear();
  marks.items[0].start = 100;
  marks.items[0].end = 105;
  const std::string sanitized =
      "<html><body><!--wr-co:100--><p>中😀文<!--wr-co:104-->&amp;<!--wr-co:109-->外</p></body></html>";
  NativeRangeText mapped(marks);
  for (unsigned char c : sanitized) mapped.feed(&c, 1);
  assert(marks.items[0].text == "中😀文&");
  HighlightPage empty;
  NativeRangeText offsetParser(empty, 3);
  const std::string offsetSource = "<body>中\r\n文X</body>";
  offsetParser.feed(reinterpret_cast<const uint8_t*>(offsetSource.data()), offsetSource.size());
  uint32_t nativeOffset = 0;
  assert(offsetParser.offset(nativeOffset) && nativeOffset == 10);
  std::cout << "Community parsing and text anchors passed\n";
}

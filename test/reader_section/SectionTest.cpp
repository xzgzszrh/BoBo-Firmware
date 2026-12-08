// The reader's chapter layout (Section) on a host card, with the parser fixture's metrics (8 px
// glyphs, 16 px lines): how far a jump has to lay a chapter out before it can land.
#include <Epub.h>
#include <Epub/ChapterToc.h>
#include <Epub/Page.h>
#include <Epub/Section.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

void putLe16(std::string& out, uint16_t v) {
  out.push_back(static_cast<char>(v));
  out.push_back(static_cast<char>(v >> 8));
}
void putLe32(std::string& out, uint32_t v) {
  putLe16(out, static_cast<uint16_t>(v));
  putLe16(out, static_cast<uint16_t>(v >> 16));
}

// Stored (uncompressed) zip; the reader does not check CRCs.
std::string buildZip(const std::vector<std::pair<std::string, std::string>>& entries) {
  std::string out;
  std::vector<uint32_t> offsets;
  for (const auto& [name, data] : entries) {
    offsets.push_back(static_cast<uint32_t>(out.size()));
    putLe32(out, 0x04034b50);
    putLe16(out, 20);
    putLe16(out, 0);
    putLe16(out, 0);
    putLe32(out, 0);
    putLe32(out, 0);
    putLe32(out, static_cast<uint32_t>(data.size()));
    putLe32(out, static_cast<uint32_t>(data.size()));
    putLe16(out, static_cast<uint16_t>(name.size()));
    putLe16(out, 0);
    out += name;
    out += data;
  }
  const uint32_t dirOffset = static_cast<uint32_t>(out.size());
  for (size_t i = 0; i < entries.size(); i++) {
    const auto& [name, data] = entries[i];
    putLe32(out, 0x02014b50);
    putLe16(out, 20);
    putLe16(out, 20);
    putLe16(out, 0);
    putLe16(out, 0);
    putLe32(out, 0);
    putLe32(out, 0);
    putLe32(out, static_cast<uint32_t>(data.size()));
    putLe32(out, static_cast<uint32_t>(data.size()));
    putLe16(out, static_cast<uint16_t>(name.size()));
    putLe16(out, 0);
    putLe16(out, 0);
    putLe16(out, 0);
    putLe16(out, 0);
    putLe32(out, 0);
    putLe32(out, offsets[i]);
    out += name;
  }
  const uint32_t dirSize = static_cast<uint32_t>(out.size()) - dirOffset;
  putLe32(out, 0x06054b50);
  putLe16(out, 0);
  putLe16(out, 0);
  putLe16(out, static_cast<uint16_t>(entries.size()));
  putLe16(out, static_cast<uint16_t>(entries.size()));
  putLe32(out, dirSize);
  putLe32(out, dirOffset);
  putLe16(out, 0);
  return out;
}

const std::string kContainer = R"(<?xml version="1.0"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
<rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles>
</container>)";

std::string xhtml(const std::string& body) {
  return R"(<?xml version="1.0" encoding="utf-8"?><html xmlns="http://www.w3.org/1999/xhtml"><head><title>c</title>)"
         R"(</head><body>)" +
         body + "</body></html>";
}

// "p<N> ..." paragraphs of one line each (the fixture's 480 px viewport holds 60 glyphs).
std::string numberedParagraphs(const int from, const int count) {
  std::string body;
  for (int i = from; i < from + count; ++i) body += "<p>p" + std::to_string(i) + " text of the paragraph</p>\n";
  return body;
}

class SectionTest : public ::testing::Test {
 protected:
  const std::string book = "/books/s.epub";
  const std::string cacheDir = "/.cache";
  GfxRenderer renderer;
  std::shared_ptr<Epub> epub;

  void SetUp() override {
    std::filesystem::remove_all(Storage.root);
    std::filesystem::create_directories(Storage.root + "/books");
    std::filesystem::create_directories(Storage.root + cacheDir);
  }
  void TearDown() override {
    epub.reset();
    std::filesystem::remove_all(Storage.root);
  }

  // A book of `chapters` (file name, body), and an NCX table of contents of (title, file#anchor, level).
  void open(const std::vector<std::pair<std::string, std::string>>& chapters,
            const std::vector<std::tuple<std::string, std::string, int>>& toc = {}, const std::string& navBody = "") {
    std::string manifest, spine;
    for (size_t i = 0; i < chapters.size(); ++i) {
      manifest += "<item id=\"c" + std::to_string(i) + "\" href=\"" + chapters[i].first +
                  "\" media-type=\"application/xhtml+xml\"/>\n";
      spine += "<itemref idref=\"c" + std::to_string(i) + "\"/>";
    }
    std::string navPoints;
    int order = 0;
    int openLevel = 0;
    for (const auto& [title, src, level] : toc) {
      while (openLevel >= level) {
        navPoints += "</navPoint>";
        --openLevel;
      }
      navPoints += "<navPoint id=\"n" + std::to_string(order) + "\" playOrder=\"" + std::to_string(order + 1) +
                   "\"><navLabel><text>" + title + "</text></navLabel><content src=\"" + src + "\"/>";
      ++order;
      openLevel = level;
    }
    while (openLevel-- > 0) navPoints += "</navPoint>";
    const std::string opf = R"(<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="2.0" unique-identifier="id">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>S</dc:title><dc:language>en</dc:language></metadata>
<manifest><item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>
)" + (navBody.empty() ? std::string() : std::string(R"(<item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>)")) +
                            manifest + R"(</manifest>
<spine toc="ncx">)" + spine + R"(</spine>
</package>)";
    const std::string ncx = R"(<?xml version="1.0" encoding="utf-8"?>
<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1"><head/><docTitle><text>S</text></docTitle>
<navMap>)" + navPoints + R"(</navMap></ncx>)";
    std::vector<std::pair<std::string, std::string>> entries{
        {"mimetype", "application/epub+zip"}, {"META-INF/container.xml", kContainer}, {"OEBPS/content.opf", opf},
        {"OEBPS/toc.ncx", ncx}};
    for (const auto& [name, body] : chapters) entries.push_back({"OEBPS/" + name, xhtml(body)});
    if (!navBody.empty()) entries.push_back({"OEBPS/nav.xhtml", xhtml(navBody)});
    std::ofstream(Storage.host(book), std::ios::binary) << buildZip(entries);
    epub = std::make_shared<Epub>(book, cacheDir);
    ASSERT_TRUE(epub->load(true, true));
  }

  static ReaderRenderSpec spec() {
    ReaderRenderSpec s;
    s.viewportWidth = 480;
    s.viewportHeight = 160;  // 10 lines
    s.paragraphIndentSpaces = 0;
    s.embeddedStyle = false;
    return s;
  }

  // The number in the first "p<N>" word on a page, -1 when there is none.
  static int firstParagraphOn(Section& section, const int page) {
    const auto p = section.loadPage(page);
    if (!p) return -1;
    for (const auto& element : p->elements) {
      if (element->getTag() != TAG_PageLine) continue;
      const TextBlock& block = *static_cast<const PageLine&>(*element).getBlock();
      if (block.wordCount() == 0) continue;
      const std::string word = block.wordText(0);
      if (word.size() > 1 && word[0] == 'p') return std::atoi(word.c_str() + 1);
    }
    return -1;
  }
};

// ---- #5 percent jumps ----

// A jump to 50% of a 300-paragraph chapter lays it out to about half and lands near paragraph 150,
// instead of laying out all of it first; the finished layout lands in the same place.
TEST_F(SectionTest, PercentJumpLaysOutOnlyUpToItsShare) {
  open({{"one.xhtml", numberedParagraphs(0, 300)}});
  Section section(epub, 0, renderer);
  ASSERT_FALSE(section.loadSectionFile(spec()));
  ASSERT_TRUE(section.startBuild(spec()));
  EXPECT_FALSE(section.layoutReachedFraction(0.5f));
  while (!section.isBuildComplete() && !section.layoutReachedFraction(0.5f)) ASSERT_TRUE(section.buildSomeMore(1));
  ASSERT_FALSE(section.isBuildComplete());
  EXPECT_LT(section.pageCount, 20);  // of 30
  const int landed = firstParagraphOn(section, section.pageAtFraction(0.5f));
  EXPECT_NEAR(landed, 150, 12);

  ASSERT_TRUE(section.buildSomeMore(0));
  ASSERT_TRUE(section.isBuildComplete());
  EXPECT_EQ(section.pageCount, 30);
  EXPECT_NEAR(firstParagraphOn(section, section.pageAtFraction(0.5f)), 150, 12);
  EXPECT_EQ(section.pageAtFraction(1.0f), 29);
  EXPECT_EQ(section.pageAtFraction(0.0f), 0);
}

// A partial layout (the build was suspended at 60%) answers jumps inside its watermark without a
// build; past it, a build is needed.
TEST_F(SectionTest, PartialLayoutAnswersJumpsBelowItsWatermark) {
  open({{"one.xhtml", numberedParagraphs(0, 300)}});
  {
    Section section(epub, 0, renderer);
    ASSERT_TRUE(section.startBuild(spec()));
    while (!section.layoutReachedFraction(0.6f)) ASSERT_TRUE(section.buildSomeMore(1));
    section.suspendBuild();
    ASSERT_TRUE(section.isPartial());
  }
  Section partial(epub, 0, renderer);
  ASSERT_TRUE(partial.loadSectionFile(spec()));
  ASSERT_TRUE(partial.isPartial());
  EXPECT_TRUE(partial.layoutReachedFraction(0.3f));
  EXPECT_FALSE(partial.layoutReachedFraction(0.8f));
  EXPECT_NEAR(firstParagraphOn(partial, partial.pageAtFraction(0.3f)), 90, 12);
}

}  // namespace

// ---- #7 contents entries per page ----

namespace {
std::string withHeadings(const int count, const std::vector<std::pair<int, std::string>>& headings) {
  std::string body;
  for (int i = 0; i < count; ++i) {
    for (const auto& [at, id] : headings) {
      if (at == i) body += "<h2 id=\"" + id + "\">" + id + "</h2>\n";
    }
    body += "<p>p" + std::to_string(i) + " text of the paragraph</p>\n";
  }
  return body;
}
}  // namespace

// One file with three entries, one without any (a Calibre split: it continues the third), one with
// its own: the title, highlight and 上一章 / 下一章 follow the entry the page is in.
TEST_F(SectionTest, ContentsEntriesByPage) {
  open({{"a.xhtml", withHeadings(100, {{40, "s2"}, {80, "s3"}})},
        {"b.xhtml", numberedParagraphs(100, 30)},
        {"c.xhtml", numberedParagraphs(130, 30)}},
       {{"One", "a.xhtml", 1}, {"Two", "a.xhtml#s2", 1}, {"Three", "a.xhtml#s3", 1}, {"Four", "c.xhtml", 1}});
  ASSERT_EQ(epub->getTocItemsCount(), 4);

  Section a(epub, 0, renderer);
  ASSERT_TRUE(a.startBuild(spec()));
  ChapterToc toc;
  // While the layout is going, entries past it are not placed yet and count as "after".
  ASSERT_TRUE(a.buildSomeMore(1));
  toc.update(*epub, a, 0);
  EXPECT_EQ(toc.entryForPage(0), 0);
  EXPECT_EQ(toc.entryAfter(0), 1);
  ASSERT_TRUE(a.buildSomeMore(0));
  ASSERT_TRUE(a.isBuildComplete());
  toc.update(*epub, a, 0);
  ASSERT_EQ(toc.entries().size(), 3u);
  const int two = toc.pageOf(1), three = toc.pageOf(2);
  ASSERT_GT(two, 0);
  ASSERT_GT(three, two);
  EXPECT_EQ(firstParagraphOn(a, two), 40);
  EXPECT_EQ(toc.entryForPage(two - 1), 0);
  EXPECT_EQ(toc.entryForPage(two), 1);
  EXPECT_EQ(toc.entryForPage(three - 1), 1);
  EXPECT_EQ(toc.entryForPage(a.pageCount - 1), 2);
  EXPECT_EQ(toc.entryAfter(0), 1);
  EXPECT_EQ(toc.entryAfter(two), 2);
  EXPECT_EQ(toc.entryAfter(three), -1);  // done laying out: nothing more in this file
  EXPECT_EQ(toc.entryBefore(), -1);

  // The split continuation belongs to the third entry; the next file starts the fourth.
  Section b(epub, 1, renderer);
  ASSERT_TRUE(b.createSectionFile(spec()));
  toc.update(*epub, b, 1);
  EXPECT_TRUE(toc.entries().empty());
  EXPECT_EQ(toc.entryBefore(), 2);
  EXPECT_EQ(toc.entryForPage(0), 2);
  Section c(epub, 2, renderer);
  ASSERT_TRUE(c.createSectionFile(spec()));
  toc.update(*epub, c, 2);
  EXPECT_EQ(toc.entryForPage(0), 3);
  EXPECT_EQ(toc.entryBefore(), 2);

  // A finished layout read back from the card places the same pages.
  Section again(epub, 0, renderer);
  ASSERT_TRUE(again.loadSectionFile(spec()));
  ChapterToc fresh;
  fresh.update(*epub, again, 0);
  EXPECT_EQ(fresh.pageOf(1), two);
  EXPECT_EQ(fresh.pageOf(2), three);
}
// ---- #16 link targets, #18 contents from a nav document ----

// A tapped link finds its file through an index built once per book: an exact path first, else the
// first file of that name, as before.
TEST_F(SectionTest, LinkTargetsResolveByPathThenName) {
  open({{"text/a.xhtml", "<p>a</p>"}, {"text/b.xhtml", "<p>b</p>"}, {"other/b.xhtml", "<p>c</p>"}});
  const std::string other = epub->getSpineItem(2).href;
  ASSERT_NE(other.find("other/b.xhtml"), std::string::npos);
  EXPECT_EQ(epub->resolveHrefToSpineIndex(other + "#x"), 2);
  EXPECT_EQ(epub->resolveHrefToSpineIndex(epub->getSpineItem(1).href), 1);
  EXPECT_EQ(epub->resolveHrefToSpineIndex("b.xhtml#n1"), 1);
  EXPECT_EQ(epub->resolveHrefToSpineIndex("a.xhtml"), 0);
  EXPECT_EQ(epub->resolveHrefToSpineIndex("missing.xhtml"), -1);
  EXPECT_EQ(epub->resolveHrefToSpineIndex("#only"), -1);
}

// A nav document whose toc is a <ul>, or whose epub:type lists more words than "toc", gives the
// contents; one without a toc nav no longer leaves the book without contents when the NCX has them.
TEST_F(SectionTest, ContentsFromNavListsAndNcxFallback) {
  const std::vector<std::pair<std::string, std::string>> files{{"a.xhtml", "<p>a</p>"}, {"b.xhtml", "<p>b</p>"}};
  const std::vector<std::tuple<std::string, std::string, int>> ncx{{"NcxA", "a.xhtml", 1}, {"NcxB", "b.xhtml", 1}};
  open(files, ncx,
       R"(<nav xmlns:epub="http://www.idpf.org/2007/ops" epub:type="toc frontmatter"><ul>)"
       R"(<li><a href="a.xhtml">NavA</a></li><li><a href="b.xhtml">NavB</a></li></ul></nav>)");
  ASSERT_EQ(epub->getTocItemsCount(), 2);
  EXPECT_EQ(epub->getTocItem(0).title, "NavA");
  EXPECT_EQ(epub->getTocItem(1).spineIndex, 1);

  TearDown();
  SetUp();
  open(files, ncx,
       R"(<nav xmlns:epub="http://www.idpf.org/2007/ops" epub:type="landmarks"><ol>)"
       R"(<li><a href="a.xhtml">Start</a></li></ol></nav>)");
  ASSERT_EQ(epub->getTocItemsCount(), 2);
  EXPECT_EQ(epub->getTocItem(0).title, "NcxA");
}
// ---- #2 contents page breaks ----

// Only the file's top-level contents entries start a page: the section heading stays on the page it
// falls on, the next chapter starts a new one. Both are recorded for the contents list.
TEST_F(SectionTest, OnlyTopLevelEntriesStartAPage) {
  open({{"a.xhtml", R"(<p>p0 text</p><h2 id="s1">Sec</h2><p>p1 text</p><h1 id="c2">Two</h1><p>p2 text</p>)"}},
       {{"One", "a.xhtml", 1}, {"Sec", "a.xhtml#s1", 2}, {"Two", "a.xhtml#c2", 1}});
  Section section(epub, 0, renderer);
  ASSERT_TRUE(section.createSectionFile(spec()));
  EXPECT_EQ(section.pageCount, 2);
  EXPECT_EQ(section.getPageForAnchor("s1"), std::optional<uint16_t>(0));
  EXPECT_EQ(section.getPageForAnchor("c2"), std::optional<uint16_t>(1));
  EXPECT_EQ(firstParagraphOn(section, 1), 2);
}
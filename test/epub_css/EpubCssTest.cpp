// A whole EPUB through Epub::load() on a host card: the stylesheet cache is written even when the
// OPF names a stylesheet the archive does not have, so a second open neither re-parses the book's
// CSS (no archive access at all) nor finds the chapter caches invalid.
#include <Epub.h>
#include <HalStorage.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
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
    putLe16(out, 0);  // stored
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

std::string opf(const std::string& cssItems) {
  return R"(<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="2.0" unique-identifier="id">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>CSS</dc:title><dc:language>zh</dc:language></metadata>
<manifest>
<item id="ch1" href="ch1.xhtml" media-type="application/xhtml+xml"/>
)" + cssItems + R"(</manifest>
<spine><itemref idref="ch1"/></spine>
</package>)";
}

const std::string kContainer = R"(<?xml version="1.0"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
<rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles>
</container>)";
const std::string kChapter =
    R"(<?xml version="1.0" encoding="utf-8"?><html xmlns="http://www.w3.org/1999/xhtml"><head><title>c</title>)"
    R"(<link rel="stylesheet" href="styles/a.css"/></head><body><p>正文</p></body></html>)";

class EpubCssTest : public ::testing::Test {
 protected:
  const std::string book = "/books/css.epub";
  const std::string cacheDir = "/.cache";

  void SetUp() override {
    std::filesystem::remove_all(Storage.root);
    std::filesystem::create_directories(Storage.root + "/books");
    std::filesystem::create_directories(Storage.root + cacheDir);
  }
  void TearDown() override { std::filesystem::remove_all(Storage.root); }

  void install(const std::vector<std::pair<std::string, std::string>>& entries) {
    std::ofstream(Storage.host(book), std::ios::binary) << buildZip(entries);
  }

  // Loads the book twice: the first open builds the caches, the second must not touch the archive.
  void expectSecondOpenSkipsTheArchive(const size_t expectedRules) {
    {
      Epub epub(book, cacheDir);
      ASSERT_TRUE(epub.load(true, false));
      CssParser css(epub.getCachePath());
      EXPECT_EQ(css.inspectCache(), CssParser::CacheStatus::Complete);
      EXPECT_EQ(css.loadFromCache(), CssParser::CacheLoadResult::Complete);
      EXPECT_EQ(css.ruleCount(), expectedRules);
    }
    Storage.opens.clear();
    Epub again(book, cacheDir);
    ASSERT_TRUE(again.load(true, false));
    EXPECT_EQ(Storage.opens[book], 0) << "the second open parsed the archive again";
  }
};

TEST_F(EpubCssTest, MissingStylesheetStillCachesTheOthers) {
  install({{"mimetype", "application/epub+zip"},
           {"META-INF/container.xml", kContainer},
           {"OEBPS/content.opf", opf(R"(<item id="a" href="styles/a.css" media-type="text/css"/>
<item id="gone" href="styles/missing.css" media-type="text/css"/>
)")},
           {"OEBPS/ch1.xhtml", kChapter},
           {"OEBPS/styles/a.css", "p { text-indent: 2em; margin: 0 }"}});
  expectSecondOpenSkipsTheArchive(1);
}

// 精排 packages: an OPF with HTML entities and no DTD, or in GBK, used to fail the whole book.
TEST_F(EpubCssTest, OpfWithHtmlEntitiesOrGbkLoads) {
  const std::string entityOpf = R"(<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="2.0" unique-identifier="id">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>精排&mdash;书&nbsp;名</dc:title></metadata>
<manifest><item id="ch1" href="ch1.xhtml" media-type="application/xhtml+xml"/></manifest>
<spine><itemref idref="ch1"/></spine></package>)";
  install({{"mimetype", "application/epub+zip"},
           {"META-INF/container.xml", kContainer},
           {"OEBPS/content.opf", entityOpf},
           {"OEBPS/ch1.xhtml", kChapter}});
  {
    Epub epub(book, cacheDir);
    ASSERT_TRUE(epub.load(true, false));
    EXPECT_EQ(epub.getTitle(), "精排—书\xC2\xA0名");
    EXPECT_EQ(epub.getSpineItemsCount(), 1);
  }
  std::filesystem::remove_all(Storage.root + cacheDir);
  std::filesystem::create_directories(Storage.root + cacheDir);
  // 中文书名 in GBK: D6D0 CEC4 CAE9 C3FB
  const std::string gbkOpf = R"(<?xml version="1.0" encoding="GBK"?>
<package xmlns="http://www.idpf.org/2007/opf" version="2.0" unique-identifier="id">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>)" +
                             std::string("\xD6\xD0\xCE\xC4\xCA\xE9\xC3\xFB") + R"(</dc:title></metadata>
<manifest><item id="ch1" href="ch1.xhtml" media-type="application/xhtml+xml"/></manifest>
<spine><itemref idref="ch1"/></spine></package>)";
  install({{"mimetype", "application/epub+zip"},
           {"META-INF/container.xml", kContainer},
           {"OEBPS/content.opf", gbkOpf},
           {"OEBPS/ch1.xhtml", kChapter}});
  Epub gbk(book, cacheDir);
  ASSERT_TRUE(gbk.load(true, false));
  EXPECT_EQ(gbk.getTitle(), "中文书名");
}

TEST_F(EpubCssTest, OnlyMissingStylesheetsCacheAnEmptyRuleSet) {
  install({{"mimetype", "application/epub+zip"},
           {"META-INF/container.xml", kContainer},
           {"OEBPS/content.opf", opf(R"(<item id="gone" href="styles/missing.css" media-type="text/css"/>
)")},
           {"OEBPS/ch1.xhtml", kChapter}});
  expectSecondOpenSkipsTheArchive(0);
}

}  // namespace

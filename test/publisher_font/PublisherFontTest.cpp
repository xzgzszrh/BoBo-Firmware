// 使用出版方字体 (lib/Epub/Epub/PublisherFont.cpp): @font-face collection, the body family, OCF font
// de-obfuscation, and Epub::publisherFont() on whole books on a host card. fixtures/obfuscated.epub and
// fixtures/PubSans.ttf come from make_fixture.py, which obfuscates with Python's own SHA-1, so the firmware's
// SHA-1 and XOR are checked against an independent implementation.
#include <Epub.h>
#include <Epub/PublisherFont.h>
#include <HalStorage.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace {

std::string hex(const uint8_t* data, const size_t n) {
  static const char* digits = "0123456789abcdef";
  std::string out;
  for (size_t i = 0; i < n; ++i) {
    out.push_back(digits[data[i] >> 4]);
    out.push_back(digits[data[i] & 15]);
  }
  return out;
}

std::string sha1Hex(const std::string& s) {
  uint8_t out[20];
  pubfont::sha1(reinterpret_cast<const uint8_t*>(s.data()), s.size(), out);
  return hex(out, 20);
}

std::string readHostFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// --- SHA-1 and the keys ----------------------------------------------------------------------------------------

TEST(PublisherFontKeys, Sha1KnownAnswers) {
  EXPECT_EQ(sha1Hex(""), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
  EXPECT_EQ(sha1Hex("abc"), "a9993e364706816aba3e25717850c26c9cd0d89d");
  EXPECT_EQ(sha1Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
            "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
  // Padding edges: 55 / 56 / 63 / 64 bytes.
  EXPECT_EQ(sha1Hex(std::string(55, 'a')), "c1c8bbdc22796e28c0e15163d20899b65621d65a");
  EXPECT_EQ(sha1Hex(std::string(56, 'a')), "c2db330f6083854c99d4b5bfb6e8f29f201be699");
  EXPECT_EQ(sha1Hex(std::string(63, 'a')), "03f09f5b158a7a8cdad920bddc29b81c18a551f5");
  EXPECT_EQ(sha1Hex(std::string(64, 'a')), "0098ba824b5c16427bd7a1122a5a442a25ec644d");
  EXPECT_EQ(sha1Hex(std::string(1000000, 'a')), "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
}

TEST(PublisherFontKeys, IdpfKeyDropsXmlWhitespace) {
  const auto key = pubfont::idpfKey("\n   urn:uuid:0e6a3d3a-1a3b-4b4c- 8d5e-6f7a8b9c0d1e\t\r\n");
  ASSERT_EQ(key.method, pubfont::Obfuscation::Idpf);
  ASSERT_EQ(key.length, 20);
  // hashlib.sha1(b'urn:uuid:0e6a3d3a-1a3b-4b4c-8d5e-6f7a8b9c0d1e')
  EXPECT_EQ(hex(key.bytes, 20), "53e98166f10ec9523aee8c8c70f5b6e1478f66cd");
}

TEST(PublisherFontKeys, AdobeKeyIsTheUuid) {
  for (const char* id : {"urn:uuid:0e6a3d3a-1a3b-4b4c-8d5e-6f7a8b9c0d1e", "URN:UUID:0E6A3D3A1A3B4B4C8D5E6F7A8B9C0D1E",
                         "0e6a3d3a-1a3b-4b4c-8d5e-6f7a8b9c0d1e"}) {
    const auto key = pubfont::adobeKey(id);
    ASSERT_EQ(key.method, pubfont::Obfuscation::Adobe) << id;
    EXPECT_EQ(hex(key.bytes, 16), "0e6a3d3a1a3b4b4c8d5e6f7a8b9c0d1e") << id;
  }
  EXPECT_EQ(pubfont::adobeKey("9780000000000").length, 0);
  EXPECT_EQ(pubfont::adobeKey("urn:uuid:0e6a3d3a-1a3b-4b4c-8d5e-6f7a8b9c0d1e00").length, 0);
}

TEST(PublisherFontKeys, DeobfuscateOnlyTheHeadAtAnyOffset) {
  const auto key = pubfont::idpfKey("id");
  std::vector<uint8_t> data(3000);
  for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<uint8_t>(i * 7);
  const auto plain = data;
  pubfont::deobfuscate(key, data.data(), data.size(), 0);
  for (size_t i = 0; i < data.size(); ++i) {
    if (i < 1040) EXPECT_EQ(data[i], plain[i] ^ key.bytes[i % 20]) << i;
    else EXPECT_EQ(data[i], plain[i]) << i;
  }
  // Chunked, odd offsets: the same bytes.
  std::vector<uint8_t> chunked = plain;
  for (size_t at = 0; at < chunked.size(); at += 333)
    pubfont::deobfuscate(key, chunked.data() + at, std::min<size_t>(333, chunked.size() - at), at);
  EXPECT_EQ(chunked, data);
  const auto adobe = pubfont::adobeKey("urn:uuid:00112233-4455-6677-8899-aabbccddeeff");
  std::vector<uint8_t> a(1100, 0);
  pubfont::deobfuscate(adobe, a.data(), a.size(), 0);
  EXPECT_EQ(a[0], 0x00);
  EXPECT_EQ(a[15], 0xff);
  EXPECT_EQ(a[1023], 0xff);
  EXPECT_EQ(a[1024], 0x00);
}

TEST(PublisherFontKeys, EncryptionManifest) {
  const std::string xml = R"(<encryption xmlns:enc="http://www.w3.org/2001/04/xmlenc#">
  <!-- <enc:EncryptionMethod Algorithm="http://www.idpf.org/2008/embedding"/> -->
  <enc:EncryptedData><enc:EncryptionMethod Algorithm="http://www.idpf.org/2008/embedding"/>
    <enc:CipherData><enc:CipherReference URI="OEBPS/Fonts/a%20b.ttf"/></enc:CipherData></enc:EncryptedData>
  <EncryptedData><EncryptionMethod Algorithm='http://ns.adobe.com/pdf/enc#RC'/>
    <CipherData><CipherReference URI="OEBPS/./Fonts/c.otf"/></CipherData></EncryptedData>
  <EncryptedData><EncryptionMethod Algorithm="http://www.w3.org/2001/04/xmlenc#aes128-cbc"/>
    <CipherData><CipherReference URI="OEBPS/Text/ch1.xhtml"/></CipherData></EncryptedData>
</encryption>)";
  const auto items = pubfont::parseEncryption(xml);
  ASSERT_EQ(items.size(), 3u);
  EXPECT_EQ(items[0].path, "OEBPS/Fonts/a b.ttf");
  EXPECT_EQ(items[0].method, pubfont::Obfuscation::Idpf);
  EXPECT_EQ(items[1].path, "OEBPS/Fonts/c.otf");
  EXPECT_EQ(items[1].method, pubfont::Obfuscation::Adobe);
  EXPECT_EQ(items[2].method, pubfont::Obfuscation::Other);
}

TEST(PublisherFontKeys, PackageIdentifiers) {
  std::string unique, uuid;
  ASSERT_TRUE(pubfont::parseIdentifiers(R"(<?xml version="1.0"?>
<opf:package xmlns:opf="http://www.idpf.org/2007/opf" unique-identifier='BookId' version="2.0">
<opf:metadata><dc:identifier opf:scheme="UUID">urn:uuid:11111111-2222-3333-4444-555555555555</dc:identifier>
<dc:identifier id="BookId" opf:scheme="ISBN"> 978&amp;1 </dc:identifier></opf:metadata>
<opf:manifest><item id="x" href="dc:identifier"/></opf:manifest></opf:package>)",
                                        unique, uuid));
  EXPECT_EQ(unique, " 978&1 ");
  EXPECT_EQ(uuid, "urn:uuid:11111111-2222-3333-4444-555555555555");
  EXPECT_FALSE(pubfont::parseIdentifiers("<package><metadata/></package>", unique, uuid));
}

TEST(PublisherFontKeys, Sniff) {
  const uint8_t tt[] = {0, 1, 0, 0}, cff[] = {'O', 'T', 'T', 'O'}, ttc[] = {'t', 't', 'c', 'f'},
                woff[] = {'w', 'O', 'F', '2'}, mac[] = {'t', 'r', 'u', 'e'}, junk[] = {1, 2, 3, 4};
  EXPECT_EQ(pubfont::sniff(tt, 4), pubfont::Kind::TrueType);
  EXPECT_EQ(pubfont::sniff(mac, 4), pubfont::Kind::TrueType);
  EXPECT_EQ(pubfont::sniff(cff, 4), pubfont::Kind::Cff);
  EXPECT_EQ(pubfont::sniff(ttc, 4), pubfont::Kind::Collection);
  EXPECT_EQ(pubfont::sniff(woff, 4), pubfont::Kind::Woff);
  EXPECT_EQ(pubfont::sniff(junk, 4), pubfont::Kind::Unknown);
  EXPECT_EQ(pubfont::sniff(tt, 3), pubfont::Kind::Unknown);
}

// --- CSS ------------------------------------------------------------------------------------------------------

TEST(PublisherFontCss, FontFaceRules) {
  pubfont::CssFonts css;
  css.addSheet("OEBPS/Styles/main.css", R"(
@charset "utf-8";
@import url("other.css");
/* @font-face { font-family: commented; src: url(no.ttf) } */
@font-face {
  font-family: "zw";
  src: local("宋体; Regular"), url(../Fonts/zw.woff) format('woff'), url('../Fonts/zw.ttf?v=1#iefix') format("truetype");
}
@font-face{font-family:'kt';font-weight:bold;font-style:italic;src:url(./../Fonts/kt%20b.ttf)}
@font-face { font-family: FZ  LanTing  Hei; font-weight: 300; src: url("/OEBPS/Fonts/lt.otf") format("opentype") }
@font-face { font-family: woffonly; src: url(../Fonts/w.woff2) format("woff2") }
@font-face { font-family: localonly; src: local("Songti SC") }
@font-face { font-family: inline; src: url(data:font/truetype;charset=utf-8;base64,AAEAAAALAIAAAwAwT1MvMg8SBfAAAAC8AAAAYGNtYXAXVtKNAAABHAAAAFRnYXNw) }
@media screen { @font-face { font-family: hidden; src: url(h.ttf) } }
@font-face { font-family: "sony"; src: url(res:///opt/sony/ebook/FONT/tt0011m_.ttf), url(res:///tt0011m_.ttf),
  url(http://example.com/a.ttf), url("../Fonts/real.ttf"); }
)");
  ASSERT_EQ(css.faces.size(), 7u);
  EXPECT_EQ(css.faces[6].path, "OEBPS/Fonts/real.ttf") << "a url with a scheme is a font outside the book";
  EXPECT_EQ(css.faces[0].family, "zw");
  EXPECT_EQ(css.faces[0].path, "OEBPS/Fonts/zw.ttf");
  EXPECT_EQ(css.faces[0].weight, 400);
  EXPECT_FALSE(css.faces[0].italic);
  EXPECT_EQ(css.faces[1].family, "kt");
  EXPECT_EQ(css.faces[1].path, "OEBPS/Fonts/kt b.ttf");
  EXPECT_EQ(css.faces[1].weight, 700);
  EXPECT_TRUE(css.faces[1].italic);
  EXPECT_EQ(css.faces[2].family, "FZ LanTing Hei");
  EXPECT_EQ(css.faces[2].path, "OEBPS/Fonts/lt.otf");
  EXPECT_EQ(css.faces[2].weight, 300);
  EXPECT_EQ(css.faces[3].path, "OEBPS/Fonts/w.woff2");  // named, so the sniff can say why it is not used
  EXPECT_EQ(css.faces[4].path, "");
  EXPECT_EQ(css.faces[5].path, "");  // inlined data: fonts are not taken out
  EXPECT_TRUE(css.embeds("ZW"));
  EXPECT_FALSE(css.embeds("localonly"));
  EXPECT_FALSE(css.embeds("hidden"));
}

TEST(PublisherFontCss, FamilyRulesOnSimpleSelectors) {
  pubfont::CssFonts css;
  css.addSheet("a.css", R"(
body, html { font-family: "DK-SONGTI", zw, serif; }
P.Note, div > p, p:first-child, .kt { font-family: 'kt' !important; color: red }
h1 { font: bold 1.2em/1.5 "hei", sans-serif }
h2 { font: caption }
.inherit { font-family: inherit }
p { content: "a;b}"; font-family: zw }
)");
  ASSERT_EQ(css.rules.size(), 6u);
  EXPECT_EQ(css.rules[0].selector, "body");
  EXPECT_EQ(css.rules[0].families, (std::vector<std::string>{"DK-SONGTI", "zw", "serif"}));
  EXPECT_EQ(css.rules[1].selector, "html");
  EXPECT_EQ(css.rules[2].selector, "p.note");
  EXPECT_EQ(css.rules[2].families, (std::vector<std::string>{"kt"}));
  EXPECT_EQ(css.rules[3].selector, ".kt");
  EXPECT_EQ(css.rules[4].selector, "h1");
  EXPECT_EQ(css.rules[4].families, (std::vector<std::string>{"hei", "sans-serif"}));
  EXPECT_EQ(css.rules[5].selector, "p");
}

TEST(PublisherFontCss, PickFacesByWeightAndStyle) {
  pubfont::CssFonts css;
  css.addSheet("s/a.css", R"(
@font-face { font-family: A; src: url(r.ttf) }
@font-face { font-family: A; font-weight: 700; src: url(b.ttf) }
@font-face { font-family: A; font-style: italic; src: url(i.ttf) }
@font-face { font-family: A; font-weight: 800; font-style: oblique; src: url(bi.ttf) }
@font-face { font-family: A; font-weight: 500; src: url(m.ttf) }
@font-face { font-family: B; font-weight: bold; src: url(bold-only.ttf) }
@font-face { font-family: C; src: url(c.ttf) }
@font-face { font-family: C; font-weight: bold; src: url(c.ttf) }
)");
  const auto a = css.pickFaces("a");
  EXPECT_EQ(css.faces[a[0]].path, "s/r.ttf");
  EXPECT_EQ(css.faces[a[1]].path, "s/b.ttf");
  EXPECT_EQ(css.faces[a[2]].path, "s/i.ttf");
  EXPECT_EQ(css.faces[a[3]].path, "s/bi.ttf");
  const auto b = css.pickFaces("B");
  EXPECT_EQ(css.faces[b[0]].path, "s/bold-only.ttf");
  EXPECT_EQ(b[1], -1);
  const auto c = css.pickFaces("c");
  EXPECT_EQ(css.faces[c[0]].path, "s/c.ttf");
  EXPECT_EQ(c[1], -1);  // the same file again: synthesized bold instead
  EXPECT_EQ(css.pickFaces("missing")[0], -1);
}

pubfont::ParagraphSampler sample(pubfont::CssFonts& css, const std::string& html) {
  pubfont::ParagraphSampler s(&css, "OEBPS/Text/c.xhtml");
  s.write(reinterpret_cast<const uint8_t*>(html.data()), html.size());
  return s;
}

std::string repeat(const std::string& s, int n) {
  std::string out;
  while (n-- > 0) out += s;
  return out;
}

TEST(PublisherFontBody, BodyRuleThroughTheFirstEmbeddedFamily) {
  pubfont::CssFonts css;
  css.addSheet("a.css", R"(@font-face { font-family: "zw"; src: url(zw.ttf) }
@font-face { font-family: "kt"; src: url(kt.ttf) }
body { font-family: "DK-SONGTI", "zw", serif }
h1 { font-family: kt })");
  const auto s = sample(css, "<html><body><h1>T</h1>" + repeat("<p>text</p>", 5) + "</body></html>");
  EXPECT_EQ(s.paragraphTotal, 5u);
  EXPECT_EQ(pubfont::bodyFamily(css, &s), "zw");
  EXPECT_EQ(pubfont::bodyFamily(css, nullptr), "zw");
}

TEST(PublisherFontBody, ParagraphRulesAndTheMajorityClass) {
  pubfont::CssFonts css;
  css.addSheet("a.css", R"(@font-face { font-family: zw; src: url(zw.ttf) }
@font-face { font-family: kt; src: url(kt.ttf) }
@font-face { font-family: fs; src: url(fs.ttf) }
body { font-family: zw }
p { font-family: fs }
.quote { font-family: kt }
p.plain { font-family: serif })");
  // p beats body: fs for plain paragraphs.
  auto s = sample(css, "<body>" + repeat("<p>x</p>", 4) + "</body>");
  EXPECT_EQ(pubfont::bodyFamily(css, &s), "fs");
  // Most paragraphs carry .quote.
  s = sample(css, "<body>" + repeat("<p class=\"quote big\">x</p>", 6) + repeat("<p>x</p>", 2) + "</body>");
  EXPECT_EQ(pubfont::bodyFamily(css, &s), "kt");
  // Most paragraphs are set in the device's serif: no publisher font.
  s = sample(css, "<body>" + repeat("<P CLASS='Plain'>x</P>", 6) + repeat("<p>x</p>", 2) + "</body>");
  EXPECT_EQ(pubfont::bodyFamily(css, &s), "");
}

TEST(PublisherFontBody, DivsBodyClassesCommentsAndInlineStyle) {
  pubfont::CssFonts css;
  css.addSheet("a.css", R"(@font-face { font-family: zw; src: url(zw.ttf) }
.main { font-family: zw })");
  // No <p>: the divs count; <body class> passes zw down; a comment's <p> is not counted.
  auto s = sample(css, "<body class='main'><!-- <p class=\"x\">no</p> -->" + repeat("<div>x</div>", 3) + "</body>");
  EXPECT_EQ(s.paragraphTotal, 0u);
  EXPECT_EQ(pubfont::bodyFamily(css, &s), "zw");
  // An inline <style> adds its faces and rules.
  pubfont::CssFonts css2;
  s = sample(css2, "<html><head><style type=\"text/css\">@font-face{font-family:inl;src:url(../Fonts/i.ttf)}"
                   "p{font-family:inl}</style></head><body><p>x</p></body></html>");
  ASSERT_EQ(css2.faces.size(), 1u);
  EXPECT_EQ(css2.faces[0].path, "OEBPS/Fonts/i.ttf");
  EXPECT_EQ(pubfont::bodyFamily(css2, &s), "inl");
}

TEST(PublisherFontBody, NoRulesMeansTheDeviceFont) {
  pubfont::CssFonts css;
  css.addSheet("a.css", "@font-face { font-family: zw; src: url(zw.ttf) }\nh1 { font-family: zw }");
  const auto s = sample(css, "<body><h1>T</h1><p>x</p></body>");
  EXPECT_EQ(pubfont::bodyFamily(css, &s), "");
}

// --- whole books -------------------------------------------------------------------------------------------------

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
  uint32_t fakeCrc = 1;
  for (const auto& [name, data] : entries) {
    offsets.push_back(static_cast<uint32_t>(out.size()));
    putLe32(out, 0x04034b50);
    putLe16(out, 20);
    putLe16(out, 0);
    putLe16(out, 0);
    putLe32(out, 0);
    putLe32(out, fakeCrc++);
    putLe32(out, static_cast<uint32_t>(data.size()));
    putLe32(out, static_cast<uint32_t>(data.size()));
    putLe16(out, static_cast<uint16_t>(name.size()));
    putLe16(out, 0);
    out += name;
    out += data;
  }
  const uint32_t dirOffset = static_cast<uint32_t>(out.size());
  fakeCrc = 1;
  for (size_t i = 0; i < entries.size(); i++) {
    const auto& [name, data] = entries[i];
    putLe32(out, 0x02014b50);
    putLe16(out, 20);
    putLe16(out, 20);
    putLe16(out, 0);
    putLe16(out, 0);
    putLe32(out, 0);
    putLe32(out, fakeCrc++);  // distinct, so identical-sheet de-duplication keeps every sheet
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
const std::string kOpf = R"(<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="2.0" unique-identifier="id">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>T</dc:title>
<dc:identifier id="id">urn:uuid:0e6a3d3a-1a3b-4b4c-8d5e-6f7a8b9c0d1e</dc:identifier></metadata>
<manifest><item id="ch1" href="ch1.xhtml" media-type="application/xhtml+xml"/></manifest>
<spine><itemref idref="ch1"/></spine>
</package>)";
const std::string kChapter =
    R"(<?xml version="1.0" encoding="utf-8"?><html xmlns="http://www.w3.org/1999/xhtml"><head><title>c</title>)"
    R"(<link rel="stylesheet" href="s.css"/></head><body><p>正文</p><p>正文</p></body></html>)";

class PublisherFontBook : public ::testing::Test {
 protected:
  const std::string book = "/books/pub.epub";
  const std::string cacheDir = "/.cache";

  void SetUp() override {
    std::filesystem::remove_all(Storage.root);
    std::filesystem::create_directories(Storage.root + "/books");
    std::filesystem::create_directories(Storage.root + cacheDir);
  }
  void TearDown() override { std::filesystem::remove_all(Storage.root); }

  void install(const std::string& bytes) { std::ofstream(Storage.host(book), std::ios::binary) << bytes; }
  void install(const std::vector<std::pair<std::string, std::string>>& entries) { install(buildZip(entries)); }
};

TEST_F(PublisherFontBook, ObfuscatedFixtureExtractsTheOriginalFont) {
  const std::string epubBytes = readHostFile("test/publisher_font/fixtures/obfuscated.epub");
  const std::string font = readHostFile("test/publisher_font/fixtures/PubSans.ttf");
  ASSERT_GT(epubBytes.size(), 1000u) << "run from the worktree root";
  ASSERT_GT(font.size(), 1040u);
  install(epubBytes);

  Epub epub(book, cacheDir);
  ASSERT_TRUE(epub.load(true, true));
  // Without leave to work and nothing cached: not known yet, nothing written.
  EXPECT_EQ(epub.publisherFont(false).status, pubfont::Status::Unknown);
  EXPECT_FALSE(std::filesystem::exists(Storage.host(epub.getCachePath() + "/pubfont")));

  int extracting = 0;
  const auto result = epub.publisherFont(true, [&] { ++extracting; });
  ASSERT_EQ(result.status, pubfont::Status::Ready);
  EXPECT_EQ(extracting, 1);
  EXPECT_EQ(result.family, "Pub Sans");
  ASSERT_FALSE(result.files[0].empty());
  ASSERT_FALSE(result.files[1].empty());  // the Adobe-obfuscated bold face
  EXPECT_TRUE(result.files[2].empty());
  EXPECT_TRUE(result.files[3].empty());
  EXPECT_EQ(readHostFile(Storage.host(result.files[0])), font) << "IDPF de-obfuscation";
  EXPECT_EQ(readHostFile(Storage.host(result.files[1])), font) << "Adobe de-obfuscation";

  // The next open answers from the cache, without extracting again.
  Epub again(book, cacheDir);
  ASSERT_TRUE(again.load(true, true));
  const auto cached = again.publisherFont(false, [&] { ++extracting; });
  EXPECT_EQ(cached.status, pubfont::Status::Ready);
  EXPECT_EQ(cached.family, "Pub Sans");
  EXPECT_EQ(cached.files[0], result.files[0]);
  EXPECT_EQ(extracting, 1);

  // A font file deleted from the card is extracted again.
  std::filesystem::remove(Storage.host(result.files[0]));
  EXPECT_EQ(again.publisherFont(false).status, pubfont::Status::Unknown);
  EXPECT_EQ(again.publisherFont(true).status, pubfont::Status::Ready);
  EXPECT_EQ(readHostFile(Storage.host(result.files[0])), font);
}

TEST_F(PublisherFontBook, CffBodyFontIsUnsupportedAndCached) {
  install({{"mimetype", "application/epub+zip"},
           {"META-INF/container.xml", kContainer},
           {"OEBPS/content.opf", kOpf},
           {"OEBPS/ch1.xhtml", kChapter},
           {"OEBPS/s.css", "@font-face { font-family: zw; src: url(f/zw.otf) }\nbody { font-family: zw }"},
           {"OEBPS/f/zw.otf", "OTTO" + std::string(2000, '\x01')}});
  Epub epub(book, cacheDir);
  ASSERT_TRUE(epub.load(true, true));
  int extracting = 0;
  const auto result = epub.publisherFont(true, [&] { ++extracting; });
  EXPECT_EQ(result.status, pubfont::Status::Unsupported);
  EXPECT_EQ(result.kind, pubfont::Kind::Cff);
  EXPECT_EQ(result.family, "zw");
  EXPECT_EQ(extracting, 0) << "nothing to write for a font that cannot load";
  EXPECT_EQ(epub.publisherFont(false).status, pubfont::Status::Unsupported);
}

TEST_F(PublisherFontBook, PlainTrueTypeWithoutObfuscation) {
  const std::string font = readHostFile("test/publisher_font/fixtures/PubSans.ttf");
  ASSERT_GT(font.size(), 1040u);
  install({{"mimetype", "application/epub+zip"},
           {"META-INF/container.xml", kContainer},
           {"OEBPS/content.opf", kOpf},
           {"OEBPS/ch1.xhtml", kChapter},
           {"OEBPS/s.css", "@font-face { font-family: zw; src: url(f/zw.ttf) }\np { font-family: zw }"},
           {"OEBPS/f/zw.ttf", font}});
  Epub epub(book, cacheDir);
  ASSERT_TRUE(epub.load(true, true));
  const auto result = epub.publisherFont(true);
  ASSERT_EQ(result.status, pubfont::Status::Ready);
  EXPECT_EQ(readHostFile(Storage.host(result.files[0])), font);
}

TEST_F(PublisherFontBook, RealEncryptionAndMissingFontsAreNotUsed) {
  install({{"mimetype", "application/epub+zip"},
           {"META-INF/container.xml", kContainer},
           {"META-INF/encryption.xml",
            R"(<encryption><EncryptedData><EncryptionMethod Algorithm="http://www.w3.org/2001/04/xmlenc#aes128-cbc"/>
<CipherData><CipherReference URI="OEBPS/f/zw.ttf"/></CipherData></EncryptedData></encryption>)"},
           {"OEBPS/content.opf", kOpf},
           {"OEBPS/ch1.xhtml", kChapter},
           {"OEBPS/s.css", "@font-face { font-family: zw; src: url(f/zw.ttf) }\nbody { font-family: zw }"},
           {"OEBPS/f/zw.ttf", std::string(2000, '\x5a')}});
  Epub epub(book, cacheDir);
  ASSERT_TRUE(epub.load(true, true));
  EXPECT_EQ(epub.publisherFont(true).status, pubfont::Status::Unsupported);

  std::filesystem::remove_all(Storage.root + cacheDir);
  std::filesystem::create_directories(Storage.root + cacheDir);
  install({{"mimetype", "application/epub+zip"},
           {"META-INF/container.xml", kContainer},
           {"OEBPS/content.opf", kOpf},
           {"OEBPS/ch1.xhtml", kChapter},
           {"OEBPS/s.css", "p { text-indent: 2em }"}});
  Epub plain(book, cacheDir);
  ASSERT_TRUE(plain.load(true, true));
  EXPECT_EQ(plain.publisherFont(true).status, pubfont::Status::NoEmbeddedFont);

  // The body font named but not in the archive (another font is): the device's font, not "unsupported".
  std::filesystem::remove_all(Storage.root + cacheDir);
  std::filesystem::create_directories(Storage.root + cacheDir);
  install({{"mimetype", "application/epub+zip"},
           {"META-INF/container.xml", kContainer},
           {"OEBPS/content.opf", kOpf},
           {"OEBPS/ch1.xhtml", kChapter},
           {"OEBPS/s.css", "@font-face { font-family: zw; src: url(f/gone.ttf) }\nbody { font-family: zw }"},
           {"OEBPS/f/other.ttf", std::string(2000, '\x01')}});
  Epub missing(book, cacheDir);
  ASSERT_TRUE(missing.load(true, true));
  EXPECT_EQ(missing.publisherFont(true).status, pubfont::Status::NoEmbeddedFont);
}

}  // namespace

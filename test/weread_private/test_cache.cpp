#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include "WeReadMultipart.h"
#include "WeReadPrivateCache.h"
namespace WeReadStore {
bool atomicReplace(const std::string& from, const std::string& to) {
  std::filesystem::rename(from, to);
  return true;
}
}  // namespace WeReadStore
using namespace WeReadPrivateCache;
static std::string read(const std::string& p) {
  std::ifstream f(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(f), {}};
}
static void write(const std::string& p, const std::string& v) {
  std::ofstream(p, std::ios::binary).write(v.data(), v.size());
}
int main(int argc, char** argv) {
  assert(argc == 2);
  const std::string root = argv[1];
  std::filesystem::create_directories(root);
  Reader unopened;
  unopened.close();
  assert(unopened.size() == 0 && unopened.position() == 0);
  assert(!unopened.open(root + "/absent.bwc"));
  unopened.close();
  Writer unopenedWriter;
  assert(!unopenedWriter.finish());
  for (size_t n : {0, 1, 1023, 1024, 1025, 4095, 4096, 4097, 24579}) {
    const auto path = root + "/" + std::to_string(n) + ".bwc";
    std::string plain(n, ' ');
    for (size_t i = 0; i < n; ++i) plain[i] = static_cast<char>(i * 37 + 11);
    Writer w;
    assert(w.begin(path, n));
    for (size_t i = 0; i < n; i += 127) {
      const auto len = std::min(size_t(127), n - i);
      assert(w.write(reinterpret_cast<const uint8_t*>(plain.data() + i), len) == len);
    }
    assert(w.finish());
    assert(w.write(uint8_t('x')) == 0);
    assert(!w.finish());
    Reader r;
    assert(r.open(path) && r.size() == n);
    std::string decoded(n, ' ');
    for (size_t i = 0; i < n; i += 91) {
      const auto len = std::min(size_t(91), n - i);
      assert(r.read(decoded.data() + i, len) == int(len));
    }
    assert(decoded == plain);
    assert(!r.available());
    if (n > 1024) {
      assert(r.seek(1015));
      char span[32];
      const auto len = std::min(size_t(32), n - 1015);
      assert(r.read(span, len) == int(len));
      assert(std::string(span, len) == plain.substr(1015, len));
    }
    if (n > 4096) {
      assert(r.seek(4090));
      char crossing[32];
      const auto len = std::min(size_t(32), n - 4090);
      assert(r.read(crossing, len) == int(len));
      assert(std::string(crossing, len) == plain.substr(4090, len));
      assert(r.seek(n) && r.read() == -1);
      assert(!r.seek(n + 1));
    }
    r.close();
    auto stored = read(path);
    assert(stored.size() == sizeof(Header) + n);
    if (n > 32) assert(stored.substr(sizeof(Header)) == plain);
    auto corrupt = stored;
    corrupt[4] ^= 1;
    write(root + "/bad.bwc", corrupt);
    assert(!r.open(root + "/bad.bwc"));
    stored.pop_back();
    write(root + "/short.bwc", stored);
    assert(!r.open(root + "/short.bwc"));
  }
  write(root + "/legacy.xhtml", "<p>Legacy cache body</p>");
  Reader plain;
  assert(plain.open(root + "/legacy.xhtml"));
  char buf[64];
  assert(plain.read(buf, sizeof(buf)) == 24);
  plain.close();
  write(root + "/old.bwc", std::string("BBC1") + std::string(100, 'x'));
  Reader old;
  assert(!old.open(root + "/old.bwc"));
  Writer shortWriter;
  assert(shortWriter.begin(root + "/unfinished.bwc", 20));
  assert(shortWriter.write(uint8_t('x')) == 1);
  assert(!shortWriter.finish());
  assert(!old.open(root + "/unfinished.bwc"));
  const std::string parts[] = {
      "<?xml version=\"1.0\"?><html><head><title>Hidden</title></head><body><p title=\"a > b\">第一段</p><!-- a \" "
      "comment --></body></html>",
      "<html><head><title>Hidden2</title></head><body>第二段<![CDATA[a > b]]></body></html>"};
  const auto base = root + "/multipart.bwc";
  for (unsigned i = 0; i < 2; ++i) {
    Writer part;
    assert(part.begin(WeReadMultipart::partPath(base, i), parts[i].size()));
    assert(part.write(reinterpret_cast<const uint8_t*>(parts[i].data()), parts[i].size()) == parts[i].size());
    assert(part.finish());
  }
  assert(WeReadMultipart::assemble(base, 2));
  Reader joined;
  assert(joined.open(base + ".native"));
  std::string body(joined.size(), ' ');
  assert(joined.read(body.data(), body.size()) == int(body.size()));
  assert(body.find("Hidden") == std::string::npos);
  assert(body.find("第一段") < body.find("第二段"));
  assert(body.find("<![CDATA[a > b]]>") != std::string::npos);
  Reader raw;
  assert(raw.open(base + ".raw.bwc.native"));
  std::string original(raw.size(), ' ');
  assert(raw.read(original.data(), original.size()) == int(original.size()));
  assert(original == parts[0] + parts[1]);
  const auto textPath = root + "/native-text.bwc";
  const std::string plainText = u8"第一章\n甲<&>\r\n乙😀";
  Writer textWriter;
  assert(textWriter.begin(textPath, plainText.size()));
  assert(textWriter.write(reinterpret_cast<const uint8_t*>(plainText.data()), plainText.size()) == plainText.size());
  assert(textWriter.finish());
  assert(WeReadMultipart::normalizeText(textPath));
  Reader converted;
  assert(converted.open(textPath));
  std::string markup(converted.size(), ' ');
  assert(converted.read(markup.data(), markup.size()) == int(markup.size()));
  assert(markup.find(u8"第一章\n</p><p><!--wr-co:4-->甲") != std::string::npos);
  assert(markup.find("<!--wr-co:5-->&lt;<!--wr-co:6-->") != std::string::npos);
  assert(markup.find("&amp;") != std::string::npos && markup.find("&gt;") != std::string::npos);
  assert(markup.find(u8"乙😀") != std::string::npos);
  const auto storedText = read(textPath);
  assert(storedText.find(u8"第一章") != std::string::npos);
  converted.close();
  assert(WeReadMultipart::normalizeText(textPath));
  assert(read(textPath) == storedText);
  const auto tarSlice = root + "/plain-range";
  write(tarSlice, "ignored header" + plainText + "ignored trailer");
  HalFile input;
  assert(Storage.openFileForRead("TEST", tarSlice, input));
  const auto directPath = root + "/direct.bwc";
  assert(WeReadMultipart::writePlainChapter(input, 14, plainText.size(), directPath));
  Reader direct;
  assert(direct.open(directPath));
  std::string directMarkup(direct.size(), ' ');
  assert(direct.read(directMarkup.data(), directMarkup.size()) == int(directMarkup.size()));
  assert(directMarkup == markup);
  assert(read(directPath).find(plainText) == std::string::npos);
  std::cout
      << "Private cache: block boundaries, seeks, header validation, truncation and obsolete-format rejection passed\n";
}

#include "WeReadCommunityStore.h"

#include <bobo/storage.h>
#include <Logging.h>
#include <Memory.h>
#include <WeReadPrivateCache.h>
#include <WeReadStore.h>

#include <cstdio>

#include "WeReadCommunityText.h"
#include "util/PsramJson.h"

namespace WeReadCommunity {
namespace {
constexpr uint32_t MAGIC = 0x314d4f43;
constexpr size_t MAX_BYTES = 96 * 1024;
struct Header {
  uint32_t magic = MAGIC, generation = 0, bytes = 0;
};
std::string base(const char* id, const char* suffix) {
  return validBookId(id) ? WeReadStore::bookDirectory(id) + "/community/" + suffix : std::string();
}
bool header(const std::string& path, Header& out) {
  bobo::storage::File file;
  if (!bobo::storage::exists(path.c_str()) || !bobo::storage::openFileForRead("COMM", path, file)) return false;
  return file.read(reinterpret_cast<uint8_t*>(&out), sizeof(out)) == sizeof(out) && out.magic == MAGIC &&
         out.bytes <= MAX_BYTES && file.size() == sizeof(out) + out.bytes;
}
bool read(const std::string& path, JsonDocument& doc) {
  if (path.empty()) return false;
  Header a, b;
  bool av = header(path + ".0", a), bv = header(path + ".1", b);
  if (!av && !bv) return false;
  const int newest = bv && (!av || b.generation > a.generation) ? 1 : 0;
  for (int attempt = 0; attempt < 2; ++attempt) {
    const int slot = attempt == 0 ? newest : 1 - newest;
    if ((slot == 0 && !av) || (slot == 1 && !bv)) continue;
    bobo::storage::File file;
    if (!bobo::storage::openFileForRead("COMM", path + (slot ? ".1" : ".0"), file)) continue;
    file.seek(sizeof(Header));
    String body;
    char buffer[192];
    while (file.available()) {
      const int got = file.read(reinterpret_cast<uint8_t*>(buffer), sizeof(buffer));
      if (got <= 0) break;
      if (!body.concat(buffer, got)) return false;
    }
    if (deserializeJson(doc, body) == DeserializationError::Ok) return true;
  }
  return false;
}
bool write(const std::string& path, const JsonDocument& doc) {
  if (path.empty()) return false;
  Header a, b;
  const bool av = header(path + ".0", a), bv = header(path + ".1", b);
  const int slot = !av ? 0 : !bv ? 1 : a.generation <= b.generation ? 0 : 1;
  String body;
  serializeJson(doc, body);
  if (body.length() == 0 || body.length() > MAX_BYTES) return false;
  Header next;
  next.generation = std::max(av ? a.generation : 0U, bv ? b.generation : 0U) + 1;
  next.bytes = body.length();
  bobo::storage::ensureDirectoryExists(path.substr(0, path.find_last_of('/')).c_str());
  bobo::storage::File file;
  if (!bobo::storage::openFileForWrite("COMM", path + (slot ? ".1" : ".0"), file)) return false;
  return file.write(reinterpret_cast<const uint8_t*>(&next), sizeof(next)) == sizeof(next) &&
         file.write(reinterpret_cast<const uint8_t*>(body.c_str()), body.length()) == body.length();
}
std::string highlightsPath(const char* id, uint32_t chapter) {
  char suffix[40];
  snprintf(suffix, sizeof(suffix), "highlights-%u", static_cast<unsigned>(chapter));
  return base(id, suffix);
}
std::string thoughtsPath(const char* id, const Highlight& h, uint32_t page) {
  uint32_t start, end;
  if (!parseRange(h.range, start, end)) return {};
  char suffix[80];
  snprintf(suffix, sizeof(suffix), "thoughts-%u-%u-%u-%u", static_cast<unsigned>(h.chapterUid),
           static_cast<unsigned>(start), static_cast<unsigned>(end), static_cast<unsigned>(page));
  return base(id, suffix);
}
}  // namespace
bool populateChapterText(const char* id, uint32_t chapter, HighlightPage& data) {
  if (data.items.empty()) return true;
  bobo::storage::File toc;
  uint32_t count = 0;
  auto record = makeUniqueNoThrow<WeReadStore::TocRecord>();
  if (!record || !WeReadStore::openToc(WeReadStore::tocPath(id), toc, count)) return false;
  for (uint32_t i = 0; i < count; ++i) {
    if (!WeReadStore::readTocRecord(toc, i, *record) || strtoul(record->chapterUid, nullptr, 10) != chapter) continue;
    WeReadPrivateCache::Reader source;
    if (!source.open(WeReadStore::nativeSourceChapterPath(
            WeReadStore::bookDirectory(id),
            WeReadStore::sourceChapterIndex(WeReadStore::bookDirectory(id), i, *record))))
      return false;
    for (auto& h : data.items) {
      h.text.clear();
      h.chapter = record->title;
    }
    auto parser = makeUniqueNoThrow<NativeRangeText>(data);
    if (!parser) return false;
    std::array<uint8_t, 192> bytes{};
    while (source.available()) {
      const int got = source.read(bytes.data(), bytes.size());
      if (got <= 0) return false;
      parser->feed(bytes.data(), got);
    }
    LOG_DBG("COMM", "chapter=%u anchored=%u/%u", chapter, static_cast<unsigned>(parser->populated()),
            static_cast<unsigned>(data.items.size()));
    return true;
  }
  return false;
}
bool loadHighlights(const char* id, uint32_t chapter, HighlightPage& out) {
  JsonDocument doc(psramJson());
  out.etag.clear();
  if (read(highlightsPath(id, chapter), doc) && parseHighlights(doc.as<JsonVariantConst>(), out)) {
    out.etag = doc["etag"] | "";
    if (chapter && out.chapterRanges &&
        std::none_of(out.items.begin(), out.items.end(), [](const Highlight& h) { return !h.text.empty(); }))
      populateChapterText(id, chapter, out);
    return true;
  }
  if (chapter && chapter != kMyNotes && read(highlightsPath(id, 0), doc) &&
      parseHighlights(doc.as<JsonVariantConst>(), out)) {
    out.items.erase(std::remove_if(out.items.begin(), out.items.end(),
                                   [chapter](const Highlight& h) { return h.chapterUid != chapter; }),
                    out.items.end());
    out.total = out.items.size();
    return !out.items.empty();
  }
  return false;
}
bool saveHighlights(const char* id, uint32_t chapter, const HighlightPage& data) {
  JsonDocument doc(psramJson());
  doc["totalCount"] = data.total;
  doc["chapterRanges"] = data.chapterRanges;
  if (!data.etag.empty()) doc["etag"] = data.etag;
  auto items = doc["items"].to<JsonArray>();
  auto chapters = doc["chapters"].to<JsonArray>();
  for (const auto& h : data.items) {
    auto row = items.add<JsonObject>();
    row["chapterUid"] = h.chapterUid;
    row["range"] = h.range;
    row["markText"] = h.text;
    row["totalCount"] = h.readers;
    auto c = chapters.add<JsonObject>();
    c["chapterUid"] = h.chapterUid;
    c["title"] = h.chapter;
  }
  return write(highlightsPath(id, chapter), doc);
}
bool loadThoughts(const char* id, const Highlight& h, uint32_t page, ThoughtPage& out) {
  JsonDocument doc(psramJson());
  return read(thoughtsPath(id, h, page), doc) && parseThoughts(doc.as<JsonVariantConst>(), h.range, page, out);
}
bool saveThoughts(const char* id, const Highlight& h, uint32_t page, const ThoughtPage& data) {
  JsonDocument doc(psramJson());
  auto row = doc["reviews"].add<JsonObject>();
  row["range"] = h.range;
  row["totalCount"] = data.total;
  row["maxIdx"] = data.next;
  row["synckey"] = data.syncKey;
  row["hasMore"] = data.hasMore ? 1 : 0;
  auto items = row["pageReviews"].to<JsonArray>();
  for (const auto& thought : data.items) {
    auto r = items.add<JsonObject>()["review"].to<JsonObject>();
    r["content"] = thought.text;
    r["author"]["name"] = thought.author;
    r["createTime"] = thought.createdAt;
  }
  return write(thoughtsPath(id, h, page), doc);
}
Download downloadChoice(const char* id) {
  JsonDocument doc(psramJson());
  if (!read(base(id, "preferences"), doc)) return Download::TextOnly;
  return static_cast<Download>(std::clamp(doc["download"] | 0, 0, 2));
}
bool highlightsEnabled(const char* id) {
  JsonDocument doc(psramJson());
  return !read(base(id, "preferences"), doc) || (doc["enabled"] | true);
}
bool saveHighlightsEnabled(const char* id, bool enabled) {
  JsonDocument doc(psramJson());
  read(base(id, "preferences"), doc);
  doc["enabled"] = enabled;
  return write(base(id, "preferences"), doc);
}

}  // namespace WeReadCommunity

#include "WeReadMultipart.h"

#include <Logging.h>
#include <Memory.h>
#include <strings.h>

#include <cstdio>
#include <cstring>

#include "WeReadPrivateCache.h"
#include "WeReadStore.h"

namespace WeReadMultipart {
namespace {
constexpr const char* OPEN =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?><html "
    "xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>BoBo</title></head><body>";
constexpr const char* CLOSE = "</body></html>";
class Bodies final : public Print {
 public:
  Print* output = nullptr;
  uint32_t bytes = 0, bodies = 0;
  bool valid = true;
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t* input, size_t size) override {
    for (size_t i = 0; i < size && valid; ++i) {
      char c = input[i];
      if (tagged) {
        if (used + 1 >= sizeof(tag)) {
          valid = false;
          break;
        }
        tag[used++] = c;
        const bool comment = used >= 4 && !memcmp(tag, "<!--", 4);
        const bool cdata = used >= 9 && !memcmp(tag, "<![CDATA[", 9);
        if (!comment && !cdata) {
          if (quote) {
            if (c == quote) quote = 0;
          } else if (c == '\'' || c == '"')
            quote = c;
        }
        const bool end = c == '>' && !quote &&
                         (!comment || (used >= 3 && tag[used - 2] == '-' && tag[used - 3] == '-')) &&
                         (!cdata || (used >= 3 && tag[used - 2] == ']' && tag[used - 3] == ']'));
        if (end) {
          tag[used] = 0;
          consumeTag();
          tagged = false;
          used = 0;
        }
      } else if (c == '<') {
        tagged = true;
        used = 0;
        tag[used++] = c;
      } else if (inside)
        emit(&input[i], 1);
    }
    return valid ? size : 0;
  }
  bool finish() {
    if (tagged || inside || !bodies) valid = false;
    return valid;
  }

 private:
  char tag[4096] = {}, quote = 0;
  size_t used = 0;
  bool tagged = false, inside = false;
  void emit(const uint8_t* data, size_t size) {
    if (size > 8 * 1024 * 1024 - bytes) {
      valid = false;
      return;
    }
    bytes += size;
    if (output && output->write(data, size) != size) valid = false;
  }
  void consumeTag() {
    const char* p = tag + 1;
    bool close = *p == '/';
    if (close) ++p;
    const bool body =
        !strncasecmp(p, "body", 4) && (p[4] == '>' || p[4] == ' ' || p[4] == '\t' || p[4] == '\n' || p[4] == '\r');
    if (body) {
      if (close)
        inside = false;
      else {
        inside = true;
        ++bodies;
      }
      return;
    }
    if (inside) emit(reinterpret_cast<const uint8_t*>(tag), used);
  }
};
class TextMarkup final : public Print {
 public:
  Print* output = nullptr;
  uint32_t bytes = 0, native = 0;
  bool valid = true;
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* data, size_t size) override {
    for (size_t i = 0; i < size && valid; ++i) {
      const uint8_t c = data[i];
      const uint32_t before = native;
      if ((c & 0xc0) != 0x80) native += c >= 0xf0 ? 2 : 1;
      const char* entity = c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : nullptr;
      if (entity) {
        marker(before);
        emit(entity, strlen(entity));
        marker(native);
      } else {
        emit(reinterpret_cast<const char*>(&data[i]), 1);
        if (c == '\n') {
          emit("</p><p>", 7);
          marker(native);
        }
      }
    }
    return valid ? size : 0;
  }

 private:
  void emit(const char* data, size_t size) {
    if (size > 8 * 1024 * 1024 - bytes) {
      valid = false;
      return;
    }
    bytes += size;
    if (output && output->write(reinterpret_cast<const uint8_t*>(data), size) != size) valid = false;
  }
  void marker(uint32_t position) {
    char value[40];
    const int n = snprintf(value, sizeof(value), "<!--wr-co:%u-->", position);
    if (n <= 0 || n >= sizeof(value))
      valid = false;
    else
      emit(value, n);
  }
};
bool stream(const std::string& path, Print& out) { return WeReadPrivateCache::readToStream(path, out); }
bool copyRange(bobo::storage::File& source, uint32_t offset, uint32_t bytes, Print& output, uint8_t* buffer) {
  if (!source.seek(offset)) return false;
  while (bytes) {
    const size_t take = std::min<uint32_t>(bytes, 4096);
    if (source.read(buffer, take) != take || output.write(buffer, take) != take) return false;
    bytes -= take;
  }
  return true;
}
}  // namespace
bool writePlainChapter(bobo::storage::File& source, uint32_t offset, uint32_t bytes, const std::string& destination) {
  // Read in sector-sized batches; never write an encrypted raw copy merely to
  // decrypt it again for XHTML normalization.
  auto buffer = makeUniqueNoThrow<uint8_t[]>(4096);
  auto writer = makeUniqueNoThrow<WeReadPrivateCache::Writer>();
  if (!buffer || !writer || !source.seek(offset)) return false;
  const size_t probe = std::min<uint32_t>(bytes, 79);
  if (source.read(buffer.get(), probe) != probe) return false;
  buffer[probe] = 0;
  const char* first = reinterpret_cast<const char*>(buffer.get());
  while (*first == ' ' || *first == '\r' || *first == '\n' || *first == '\t') ++first;
  if (!strncmp(first, "<?xml", 5) || !strncasecmp(first, "<html", 5) || !strncasecmp(first, "<!doctype", 9)) {
    return writer->begin(destination, bytes) && copyRange(source, offset, bytes, *writer, buffer.get()) &&
           writer->finish();
  }
  TextMarkup count;
  if (!copyRange(source, offset, bytes, count, buffer.get()) || !count.valid) return false;
  static constexpr const char* START = "<p><!--wr-co:0-->";
  static constexpr const char* END = "</p></body></html>";
  if (!writer->begin(destination, strlen(OPEN) + strlen(START) + count.bytes + strlen(END))) return false;
  if (writer->write(reinterpret_cast<const uint8_t*>(OPEN), strlen(OPEN)) != strlen(OPEN) ||
      writer->write(reinterpret_cast<const uint8_t*>(START), strlen(START)) != strlen(START))
    return false;
  TextMarkup markup;
  markup.output = writer.get();
  return copyRange(source, offset, bytes, markup, buffer.get()) && markup.valid &&
         writer->write(reinterpret_cast<const uint8_t*>(END), strlen(END)) == strlen(END) && writer->finish();
}
bool normalizeText(const std::string& path) {
  auto reader = makeUniqueNoThrow<WeReadPrivateCache::Reader>();
  if (!reader || !reader->open(path)) return false;
  char prefix[80] = {};
  const int got = reader->read(prefix, sizeof(prefix) - 1);
  if (got < 0) return false;
  const char* first = prefix;
  while (*first == ' ' || *first == '\r' || *first == '\n' || *first == '\t') ++first;
  if (!strncmp(first, "<?xml", 5) || !strncasecmp(first, "<html", 5) || !strncasecmp(first, "<!doctype", 9))
    return true;
  reader->close();
  static constexpr const char* START = "<p><!--wr-co:0-->";
  static constexpr const char* END = "</p></body></html>";
  TextMarkup count;
  if (!stream(path, count) || !count.valid) return false;
  auto writer = makeUniqueNoThrow<WeReadPrivateCache::Writer>();
  if (!writer) return false;
  const auto target = path + ".render.bwc";
  if (!writer->begin(target, strlen(OPEN) + strlen(START) + count.bytes + strlen(END))) return false;
  if (writer->write(reinterpret_cast<const uint8_t*>(OPEN), strlen(OPEN)) != strlen(OPEN) ||
      writer->write(reinterpret_cast<const uint8_t*>(START), strlen(START)) != strlen(START))
    return false;
  TextMarkup markup;
  markup.output = writer.get();
  if (!stream(path, markup) || !markup.valid ||
      writer->write(reinterpret_cast<const uint8_t*>(END), strlen(END)) != strlen(END) || !writer->finish())
    return false;
  return WeReadStore::atomicReplace(target, path);
}
std::string partPath(const std::string& base, unsigned part) {
  return base + ".p" + std::to_string(part) + ".bwc.native";
}
bool assemble(const std::string& base, unsigned parts) {
  auto reader = makeUniqueNoThrow<WeReadPrivateCache::Reader>();
  auto writer = makeUniqueNoThrow<WeReadPrivateCache::Writer>();
  auto bodies = makeUniqueNoThrow<Bodies>();
  if (!reader || !writer || !bodies || parts < 2 || parts > 100) return false;
  uint64_t rawBytes = 0;
  for (unsigned p = 0; p < parts; ++p) {
    if (!reader->open(partPath(base, p))) return false;
    rawBytes += reader->size();
    reader->close();
  }
  if (rawBytes > 8 * 1024 * 1024) return false;
  const auto raw = base + ".raw.bwc.native";
  if (!writer->begin(raw, rawBytes)) return false;
  for (unsigned p = 0; p < parts; ++p)
    if (!stream(partPath(base, p), *writer)) return false;
  if (!writer->finish() || !stream(raw, *bodies) || !bodies->finish()) return false;
  const uint32_t renderBytes = strlen(OPEN) + bodies->bytes + strlen(CLOSE);
  bodies = makeUniqueNoThrow<Bodies>();
  if (!bodies) return false;
  if (!writer->begin(base + ".native", renderBytes)) return false;
  if (writer->write(reinterpret_cast<const uint8_t*>(OPEN), strlen(OPEN)) != strlen(OPEN)) return false;
  bodies->output = writer.get();
  if (!stream(raw, *bodies) || !bodies->finish() ||
      writer->write(reinterpret_cast<const uint8_t*>(CLOSE), strlen(CLOSE)) != strlen(CLOSE) || !writer->finish())
    return false;
  for (unsigned p = 0; p < parts; ++p) bobo::storage::remove(partPath(base, p).c_str());
  LOG_INF("WR", "Combined %u native documents into a private chapter", parts);
  return true;
}
}  // namespace WeReadMultipart

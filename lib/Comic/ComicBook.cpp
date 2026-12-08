#include "ComicBook.h"

#include <FsHelpers.h>
#include <bobo/storage.h>
#include <InflateStream.h>
#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <Memory.h>
#include <bobo/time.h>
#include <strings.h>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace comic {
namespace {
constexpr uint32_t kEocdSignature = 0x06054b50;
constexpr uint32_t kCentralSignature = 0x02014b50;
constexpr uint32_t kLocalSignature = 0x04034b50;
constexpr size_t kEocdBytes = 22;
constexpr size_t kCentralBytes = 46;
constexpr size_t kLocalBytes = 30;
constexpr size_t kMaxComment = 65535;
constexpr uint16_t kStored = 0;
constexpr uint16_t kDeflated = 8;
// A folder's directory entries looked at, at most (a page folder, not a dump).
constexpr size_t kMaxFolderEntries = 8192;
constexpr size_t kNameBytes = 256;
constexpr size_t kInflateChunk = 8 * 1024;

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t le32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

std::string_view baseName(std::string_view path) {
  while (!path.empty() && path.back() == '/') path.remove_suffix(1);
  const size_t slash = path.find_last_of('/');
  return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

// Numeric-aware and case-insensitive ("2" < "10"), like FsHelpers::naturalLess.
bool naturalLess(std::string_view a, std::string_view b) {
  size_t i = 0, j = 0;
  while (i < a.size() && j < b.size()) {
    const auto ca = static_cast<unsigned char>(a[i]);
    const auto cb = static_cast<unsigned char>(b[j]);
    if (isdigit(ca) && isdigit(cb)) {
      while (i < a.size() && a[i] == '0') ++i;
      while (j < b.size() && b[j] == '0') ++j;
      size_t ea = i, eb = j;
      while (ea < a.size() && isdigit(static_cast<unsigned char>(a[ea]))) ++ea;
      while (eb < b.size() && isdigit(static_cast<unsigned char>(b[eb]))) ++eb;
      if (ea - i != eb - j) return ea - i < eb - j;
      for (; i < ea; ++i, ++j)
        if (a[i] != b[j]) return a[i] < b[j];
      continue;
    }
    const int la = tolower(ca), lb = tolower(cb);
    if (la != lb) return la < lb;
    ++i;
    ++j;
  }
  return a.size() - i < b.size() - j;
}

bool isBookFileName(std::string_view name) {
  return FsHelpers::hasEpubExtension(name) || FsHelpers::hasTxtExtension(name) ||
         FsHelpers::hasMarkdownExtension(name) || FsHelpers::checkFileExtension(name, ".bobo") ||
         hasArchiveExtension(name);
}

// The lock screen's picture folders (SleepActivity) are wallpapers, not books.
bool isReservedFolder(std::string_view name) {
  static constexpr const char* kReserved[] = {"sleep", "sleep-overlay"};
  for (const char* reserved : kReserved)
    if (name.size() == strlen(reserved) && strncasecmp(name.data(), reserved, name.size()) == 0) return true;
  return false;
}

struct InflateSource {
  bobo::storage::File* file;
  uint32_t remaining;
  uint8_t* buffer;
};

size_t inflateFill(void* ctx, const uint8_t** data) {
  auto* source = static_cast<InflateSource*>(ctx);
  if (source->remaining == 0) return 0;
  const size_t want = std::min<size_t>(kInflateChunk, source->remaining);
  const int got = source->file->read(source->buffer, want);
  if (got <= 0) return 0;
  source->remaining -= static_cast<uint32_t>(got);
  *data = source->buffer;
  return static_cast<size_t>(got);
}
}  // namespace

bool isPageImageName(std::string_view name) {
  if (name.find("__MACOSX/") != std::string_view::npos) return false;
  const auto base = baseName(name);
  if (base.empty() || base[0] == '.') return false;
  return FsHelpers::hasJpgExtension(base) || FsHelpers::hasPngExtension(base);
}

bool hasArchiveExtension(std::string_view name) { return FsHelpers::checkFileExtension(name, ".cbz"); }

bool qualifiesAsImageFolder(const std::string_view folderName, const uint32_t images, const bool hasOther) {
  return !hasOther && images >= static_cast<uint32_t>(kMinFolderPages) && !folderName.empty() &&
         !isReservedFolder(folderName);
}

bool isImageFolder(const std::string& path, uint32_t* identitySize) {
  if (path.empty() || path == "/" || isReservedFolder(baseName(path))) return false;
  bobo::storage::File dir = bobo::storage::open(path.c_str());
  if (!dir || !dir.isDirectory()) return false;
  auto name = makeUniqueNoThrow<char[]>(kNameBytes);
  if (!name) return false;
  uint32_t images = 0;
  uint64_t bytes = 0;
  size_t seen = 0;
  dir.rewindDirectory();
  for (bobo::storage::File entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    if (++seen > kMaxFolderEntries) return false;
    name[0] = '\0';
    entry.getName(name.get(), kNameBytes);
    const bool isDir = entry.isDirectory();
    const uint32_t size = isDir ? 0 : static_cast<uint32_t>(entry.fileSize());
    entry.close();
    if (name[0] == '\0' || name[0] == '.') continue;
    const std::string_view entryName(name.get());
    if (isDir || isBookFileName(entryName)) return false;
    if (size > 0 && isPageImageName(entryName)) {
      ++images;
      bytes += size;
    }
  }
  if (!qualifiesAsImageFolder(baseName(path), images, false)) return false;
  if (identitySize) *identitySize = bytes > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(bytes);
  return true;
}

bool isComicPath(const std::string& path) {
  if (hasArchiveExtension(path)) return true;
  if (isBookFileName(path)) return false;
  return isImageFolder(path);
}

ImageType sniff(const uint8_t* head, const size_t size) {
  if (size >= 3 && head[0] == 0xFF && head[1] == 0xD8 && head[2] == 0xFF) return ImageType::Jpeg;
  if (size >= 8 && head[0] == 0x89 && head[1] == 'P' && head[2] == 'N' && head[3] == 'G') return ImageType::Png;
  return ImageType::Unknown;
}

std::string ComicBook::title() const {
  const auto base = baseName(path_);
  if (archive_) return FsHelpers::getFileNameWithoutExtension(base);
  return std::string(base);
}

std::string_view ComicBook::nameOf(const Page& page) const {
  return {reinterpret_cast<const char*>(names_.get()) + page.nameOffset, page.nameLength};
}

std::string ComicBook::pageName(const size_t index) const {
  return index < count_ ? std::string(nameOf(pages()[index])) : std::string();
}

bool ComicBook::load(bool firstOnly) {
  count_ = 0;
  pages_.reset();
  names_.reset();
  archive_ = hasArchiveExtension(path_);
  if (!(archive_ ? loadArchive(firstOnly) : loadFolder(firstOnly)) || count_ == 0) {
    LOG_ERR("COMIC", "No pages in %s", path_.c_str());
    return false;
  }
  std::sort(pages(), pages() + count_,
            [this](const Page& a, const Page& b) { return naturalLess(nameOf(a), nameOf(b)); });
  LOG_INF("COMIC", "%s: %u pages (%s)", path_.c_str(), static_cast<unsigned>(count_), archive_ ? "cbz" : "folder");
  return true;
}

// The central directory, read whole: every stored or deflated image entry.
bool ComicBook::loadArchive(bool firstOnly) {
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("COMIC", path_, file)) return false;
  const size_t fileSize = file.fileSize();
  if (fileSize < kEocdBytes) return false;
  uint16_t entries = 0;
  uint32_t directorySize = 0, directoryOffset = 0;
  {
    // The end record: the last 22 bytes, or further back behind an archive comment.
    const size_t tail = std::min(fileSize, kEocdBytes + kMaxComment);
    auto buffer = HalMemory::allocatePsram(tail);
    if (!buffer || !file.seek(fileSize - tail) || file.read(buffer.get(), tail) != static_cast<int>(tail)) {
      LOG_ERR("COMIC", "Cannot read the archive end: %s", path_.c_str());
      return false;
    }
    int at = -1;
    for (int i = static_cast<int>(tail - kEocdBytes); i >= 0; --i) {
      if (le32(buffer.get() + i) == kEocdSignature && i + kEocdBytes + le16(buffer.get() + i + 20) == tail) {
        at = i;
        break;
      }
    }
    if (at < 0) {
      LOG_ERR("COMIC", "Not a ZIP archive: %s", path_.c_str());
      return false;
    }
    const uint8_t* end = buffer.get() + at;
    if (le16(end + 4) || le16(end + 6) || le16(end + 8) != le16(end + 10)) return false;
    entries = le16(end + 10);
    directorySize = le32(end + 12);
    directoryOffset = le32(end + 16);
  }
  if (entries == 0xFFFF || directoryOffset == 0xFFFFFFFF || directorySize == 0 ||
      static_cast<uint64_t>(directoryOffset) + directorySize > fileSize) {
    LOG_ERR("COMIC", "Unsupported archive (ZIP64 or damaged): %s", path_.c_str());
    return false;
  }
  if (firstOnly) {
    // A CBZ can have megabytes of comments/extra data. Walk just the fixed
    // headers and names. Keep one record, never allocate directorySize here.
    constexpr uint16_t kMaxName = 1024;
    pages_ = HalMemory::allocatePsram(sizeof(Page));
    names_ = HalMemory::allocatePsram(kMaxName);
    auto name = HalMemory::allocatePsram(kMaxName);
    if (!pages_ || !names_ || !name) return false;
    size_t accepted = 0;
    uint64_t pos = directoryOffset, end = pos + directorySize;
    for (uint32_t i = 0; i < entries && accepted < kMaxPages; ++i) {
      uint8_t hdr[kCentralBytes];
      if (pos + sizeof(hdr) > end || !file.seek(pos) || file.read(hdr, sizeof(hdr)) != static_cast<int>(sizeof(hdr)) ||
          le32(hdr) != kCentralSignature) return false;
      const uint16_t len = le16(hdr + 28), method = le16(hdr + 10);
      pos += sizeof(hdr) + len + le16(hdr + 30) + le16(hdr + 32);
      if (pos > end) return false;
      const uint32_t raw = le32(hdr + 24);
      if (!raw || (le16(hdr + 8) & 1) || (method != kStored && method != kDeflated)) continue;
      if (len > kMaxName || file.read(name.get(), len) != len) return false;
      const std::string_view candidate(reinterpret_cast<char*>(name.get()), len);
      if (!isPageImageName(candidate)) continue;
      ++accepted;
      if (count_ && !naturalLess(candidate, nameOf(pages()[0]))) continue;
      pages()[0] = {0, le32(hdr + 42), le32(hdr + 20), raw, len, method};
      memcpy(names_.get(), name.get(), len);
      count_ = 1;
    }
    return count_ != 0;
  }
  auto directory = HalMemory::allocatePsram(directorySize);
  const size_t capacity = std::min<size_t>(entries, kMaxPages);
  pages_ = HalMemory::allocatePsram(sizeof(Page) * std::max<size_t>(capacity, 1));
  names_ = HalMemory::allocatePsram(directorySize);  // the names fit in the directory they come from
  if (!directory || !pages_ || !names_) {
    LOG_ERR("COMIC", "OOM: archive directory (%u bytes, %u entries)", static_cast<unsigned>(directorySize),
            static_cast<unsigned>(entries));
    return false;
  }
  if (!file.seek(directoryOffset) || file.read(directory.get(), directorySize) != static_cast<int>(directorySize)) {
    LOG_ERR("COMIC", "Cannot read the archive directory: %s", path_.c_str());
    return false;
  }
  size_t pos = 0;
  uint32_t namesSize = 0;
  for (uint16_t i = 0; i < entries && pos + kCentralBytes <= directorySize; ++i) {
    const uint8_t* entry = directory.get() + pos;
    if (le32(entry) != kCentralSignature) break;
    const uint16_t flags = le16(entry + 8);
    const uint16_t method = le16(entry + 10);
    const uint32_t packedSize = le32(entry + 20);
    const uint32_t size = le32(entry + 24);
    const uint16_t nameLength = le16(entry + 28);
    const size_t next = pos + kCentralBytes + nameLength + le16(entry + 30) + le16(entry + 32);
    if (pos + kCentralBytes + nameLength > directorySize) break;
    const std::string_view name(reinterpret_cast<const char*>(entry + kCentralBytes), nameLength);
    pos = next;
    if ((flags & 1) != 0 || (method != kStored && method != kDeflated) || size == 0 || !isPageImageName(name))
      continue;
    if (count_ >= capacity) {
      LOG_INF("COMIC", "Only the first %u pages listed", static_cast<unsigned>(capacity));
      break;
    }
    pages()[count_++] = Page{namesSize, le32(entry + 42), packedSize, size, nameLength, method};
    memcpy(names_.get() + namesSize, name.data(), nameLength);
    namesSize += nameLength;
  }
  return true;
}

// Two walks of the folder: count and size the names, then list them.
bool ComicBook::loadFolder(bool firstOnly) {
  bobo::storage::File dir = bobo::storage::open(path_.c_str());
  if (!dir || !dir.isDirectory()) return false;
  auto name = makeUniqueNoThrow<char[]>(kNameBytes);
  if (!name) return false;
  if (firstOnly) {
    pages_ = HalMemory::allocatePsram(sizeof(Page));
    names_ = HalMemory::allocatePsram(kNameBytes);
    if (!pages_ || !names_) return false;
    size_t seen = 0, accepted = 0;
    dir.rewindDirectory();
    for (bobo::storage::File entry = dir.openNextFile(); entry && accepted < kMaxPages; entry = dir.openNextFile()) {
      if (++seen > kMaxFolderEntries) return false;
      const auto size = entry.fileSize();
      if (!size || entry.isDirectory() || size > UINT32_MAX) continue;
      name[0] = '\0';
      entry.getName(name.get(), kNameBytes);
      const std::string_view candidate(name.get());
      if (!isPageImageName(candidate)) continue;
      ++accepted;
      if (count_ && !naturalLess(candidate, nameOf(pages()[0]))) continue;
      const auto bytes = static_cast<uint32_t>(size);
      pages()[0] = {0, 0, bytes, bytes, static_cast<uint16_t>(candidate.size()), kStored};
      memcpy(names_.get(), name.get(), candidate.size());
      count_ = 1;
    }
    return count_ != 0;
  }
  size_t images = 0, nameBytes = 0;
  dir.rewindDirectory();
  for (bobo::storage::File entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    name[0] = '\0';
    entry.getName(name.get(), kNameBytes);
    const bool usable = !entry.isDirectory() && entry.fileSize() > 0 && isPageImageName(name.get());
    entry.close();
    if (!usable || images >= kMaxPages) continue;
    ++images;
    nameBytes += strlen(name.get());
  }
  if (images == 0) return false;
  pages_ = HalMemory::allocatePsram(sizeof(Page) * images);
  names_ = HalMemory::allocatePsram(nameBytes);
  if (!pages_ || !names_) {
    LOG_ERR("COMIC", "OOM: page list (%u pages)", static_cast<unsigned>(images));
    return false;
  }
  uint32_t namesSize = 0;
  dir.rewindDirectory();
  for (bobo::storage::File entry = dir.openNextFile(); entry && count_ < images; entry = dir.openNextFile()) {
    name[0] = '\0';
    entry.getName(name.get(), kNameBytes);
    const bool isDir = entry.isDirectory();
    const uint32_t size = isDir ? 0 : static_cast<uint32_t>(entry.fileSize());
    entry.close();
    const size_t length = strlen(name.get());
    if (isDir || size == 0 || !isPageImageName(name.get()) || namesSize + length > nameBytes) continue;
    pages()[count_++] = Page{namesSize, 0, size, size, static_cast<uint16_t>(length), kStored};
    memcpy(names_.get() + namesSize, name.get(), length);
    namesSize += static_cast<uint32_t>(length);
  }
  return true;
}

// Where an entry's data starts: after its local header, whose name and extra
// field lengths may differ from the central directory's.
bool ComicBook::dataOffset(bobo::storage::File& file, const Page& page, uint32_t& offset) const {
  uint8_t local[kLocalBytes];
  if (!file.seek(page.localHeader) || file.read(local, kLocalBytes) != static_cast<int>(kLocalBytes) ||
      le32(local) != kLocalSignature) {
    LOG_ERR("COMIC", "Bad local header at %u", static_cast<unsigned>(page.localHeader));
    return false;
  }
  const uint64_t start = static_cast<uint64_t>(page.localHeader) + kLocalBytes + le16(local + 26) + le16(local + 28);
  if (start + page.packedSize > file.fileSize() || start + page.packedSize > UINT32_MAX) return false;
  offset = static_cast<uint32_t>(start);
  return true;
}

std::string ComicBook::folderFile(const Page& page) const {
  std::string file = path_;
  if (file.empty() || file.back() != '/') file += '/';
  file.append(nameOf(page));
  return file;
}

// Points `out` at the image inside its file (a folder's image or a stored entry).
bool ComicBook::streamPage(const size_t index, const Page& page, PageBytes& out) const {
  bobo::storage::File file;
  uint8_t head[8] = {};
  out.filePath = archive_ ? path_ : folderFile(page);
  if (!bobo::storage::openFileForRead("COMIC", out.filePath, file) || (archive_ && !dataOffset(file, page, out.fileOffset)) ||
      !file.seek(out.fileOffset) || file.read(head, sizeof(head)) != static_cast<int>(sizeof(head))) {
    LOG_ERR("COMIC", "Cannot read page %u of %s", static_cast<unsigned>(index), path_.c_str());
    out = PageBytes{};
    return false;
  }
  out.size = page.size;
  out.type = sniff(head, sizeof(head));
  LOG_INF("COMIC", "Page %u (%u bytes) decodes from the file", static_cast<unsigned>(index),
          static_cast<unsigned>(page.size));
  return out.type != ImageType::Unknown;
}

// A deflated page too big for the PSRAM left (2.5.5, SiFli: after some hours the largest free block is ~700 KB, so
// the page limit - largest block less a 512 KB reserve - is ~200 KB, and CBZ makers such as Tachiyomi / Mihon
// deflate every JPEG): inflated once into a scratch file on the card (32 KB window, 8 KB chunks), then decoded from
// that file like a stored page. One scratch file for the reader's decode task, one for the cover producer.
bool ComicBook::inflateToScratch(const size_t index, const Page& page, PageBytes& out, const bool cover) const {
  const char* scratch = cover ? "/.bobo/comic-cover.tmp" : "/.bobo/comic-page.tmp";
  const uint32_t t0 = bobo::time::millis();
  bobo::storage::File in;
  uint32_t offset = 0;
  if (!bobo::storage::openFileForRead("COMIC", path_, in) || !dataOffset(in, page, offset) || !in.seek(offset))
    return false;
  auto chunk = HalMemory::allocatePsram(kInflateChunk);
  auto buf = HalMemory::allocatePsram(kInflateChunk);
  InflateStream inflate;
  if (!chunk || !buf || !inflate.init(true)) {
    LOG_ERR("COMIC", "OOM: inflate to card");
    return false;
  }
  InflateSource source{&in, page.packedSize, chunk.get()};
  inflate.setFill(inflateFill, &source);
  bobo::storage::ensureDirectoryExists("/.bobo");
  bobo::storage::File tmp;
  if (!bobo::storage::openFileForWrite("COMIC", scratch, tmp)) return false;
  uint8_t head[8] = {};
  size_t done = 0;
  bool ok = true;
  while (ok && done < page.size) {
    size_t produced = 0;
    const auto status = inflate.readAtMost(buf.get(), std::min<size_t>(kInflateChunk, page.size - done), &produced);
    if (status == InflateStream::Status::Error || produced == 0) {
      ok = false;
      break;
    }
    if (done == 0) memcpy(head, buf.get(), std::min<size_t>(sizeof(head), produced));
    ok = tmp.write(buf.get(), produced) == produced;
    done += produced;
    if (status == InflateStream::Status::Done) break;
  }
  ok = tmp.close() && ok && done == page.size;
  if (!ok) {
    LOG_ERR("COMIC", "Page %u: inflate to the card failed (%u of %u bytes)", static_cast<unsigned>(index),
            static_cast<unsigned>(done), static_cast<unsigned>(page.size));
    return false;
  }
  out = PageBytes{};
  out.filePath = scratch;
  out.fileOffset = 0;
  out.size = page.size;
  out.type = sniff(head, sizeof(head));
  LOG_INF("COMIC", "Page %u (%u bytes deflated) inflated to the card in %u ms, decodes from the file",
          static_cast<unsigned>(index), static_cast<unsigned>(page.size),
          static_cast<unsigned>(bobo::time::millis() - t0));
  return out.type != ImageType::Unknown;
}

bool ComicBook::readArchivePage(const Page& page, uint8_t* out) const {
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("COMIC", path_, file)) return false;
  uint32_t offset = 0;
  if (!dataOffset(file, page, offset) || !file.seek(offset)) return false;
  if (page.method == kStored) {
    return page.packedSize == page.size && file.read(out, page.size) == static_cast<int>(page.size);
  }
  auto chunk = HalMemory::allocatePsram(kInflateChunk);
  if (!chunk) return false;
  InflateSource source{&file, page.packedSize, chunk.get()};
  // One-shot: `out` holds the whole image, so no 32 KB window is needed.
  InflateStream inflate;
  if (!inflate.init(false)) {
    LOG_ERR("COMIC", "OOM: inflate state");
    return false;
  }
  inflate.setFill(inflateFill, &source);
  return inflate.read(out, page.size);
}

bool ComicBook::readPage(const size_t index, PageBytes& out, const size_t maxBytes, bool preferStream) const {
  out = PageBytes{};
  if (index >= count_) return false;
  const Page& page = pages()[index];
  // Too big for the memory left: an uncompressed image decodes straight from its file.
  const bool streamable = !archive_ || (page.method == kStored && page.packedSize == page.size);
  if (preferStream && page.size > 32u * 1024 * 1024) return false;  // bounded cover input, including streams
  if ((!preferStream || !streamable) && page.size <= maxBytes) out.data = HalMemory::allocatePsram(page.size);
  if (!out.data) {
    if (!streamable) {
      if (archive_ && page.method == kDeflated && inflateToScratch(index, page, out, preferStream)) return true;
      LOG_ERR("COMIC", "Page %u: %u compressed bytes do not fit (limit %u)", static_cast<unsigned>(index),
              static_cast<unsigned>(page.size), static_cast<unsigned>(maxBytes));
      return false;
    }
    return streamPage(index, page, out);
  }
  bool ok;
  if (archive_) {
    ok = readArchivePage(page, out.data.get());
  } else {
    bobo::storage::File in;
    ok = bobo::storage::openFileForRead("COMIC", folderFile(page), in) &&
         in.read(out.data.get(), page.size) == static_cast<int>(page.size);
  }
  if (!ok) {
    LOG_ERR("COMIC", "Cannot read page %u of %s", static_cast<unsigned>(index), path_.c_str());
    out = PageBytes{};
    return false;
  }
  out.size = page.size;
  out.type = sniff(out.data.get(), out.size);
  return out.type != ImageType::Unknown;
}

}  // namespace comic

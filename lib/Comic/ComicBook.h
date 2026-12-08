#pragma once

#include <HalMemory.h>
#include <bobo/storage.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// Comic books: a CBZ archive (a ZIP of JPEG/PNG pages) or a folder of images.
// One image per page, pages in natural name order ("2" before "10"). The page
// table lives in PSRAM; a page is read whole into PSRAM for ComicPageDecoder,
// a stored archive entry straight from the file, a deflated one through miniz.
// CBR/RAR, ZIP64 and encrypted entries are not supported.
namespace comic {

enum class ImageType : uint8_t { Unknown, Jpeg, Png };

// A folder becomes a book with at least this many images (see isImageFolder).
constexpr int kMinFolderPages = 2;
// The most pages a book lists; later ones are left out.
constexpr size_t kMaxPages = 4096;

// .jpg / .jpeg / .png, neither hidden nor a macOS resource fork.
bool isPageImageName(std::string_view name);
// .cbz
bool hasArchiveExtension(std::string_view name);
// A folder read as a book: at least kMinFolderPages images, no subfolder and no
// book file, and not one of the firmware's own picture folders (/sleep). Hidden
// entries are ignored. identitySize gets the bytes of its images: the folder's
// size in the library index.
bool isImageFolder(const std::string& path, uint32_t* identitySize = nullptr);
// The rule behind isImageFolder, for a walk that has already listed the folder:
// `images` page images (hidden entries not counted), `hasOther` for a subfolder
// or book file in it.
bool qualifiesAsImageFolder(std::string_view folderName, uint32_t images, bool hasOther);
// A .cbz file or an image folder. A path with a book extension answers without
// touching the card; anything else is opened once.
bool isComicPath(const std::string& path);
// What the first bytes of an image say it is.
ImageType sniff(const uint8_t* head, size_t size);

// One page's encoded image: in PSRAM, or (too big for the memory left) read
// from its file as it decodes.
struct PageBytes {
  HalMemory::PsramBuffer data;  // null when streamed
  size_t size = 0;
  ImageType type = ImageType::Unknown;
  std::string filePath;  // streamed: the file, and where the image starts in it
  uint32_t fileOffset = 0;
};

class ComicBook {
 public:
  explicit ComicBook(std::string path) : path_(std::move(path)) {}

  // Lists the pages. False when there are none (or the archive is unreadable).
  bool load(bool firstPageOnly = false);  // thumbnail mode: only index the natural minimum

  bool isArchive() const { return archive_; }
  size_t pageCount() const { return count_; }
  const std::string& path() const { return path_; }
  // The file name without .cbz, or the folder name.
  std::string title() const;
  std::string pageName(size_t index) const;

  // Reads page `index` whole into PSRAM, or, when it is larger than maxBytes
  // and stored uncompressed (a folder's image, a stored archive entry), points
  // `out` at it in its file for a streamed decode.
  bool readPage(size_t index, PageBytes& out, size_t maxBytes, bool preferStream = false) const;

 private:
  struct Page {
    uint32_t nameOffset;
    uint32_t localHeader;  // archive: offset of the entry's local header
    uint32_t packedSize;   // archive: compressed size
    uint32_t size;         // bytes of the image
    uint16_t nameLength;
    uint16_t method;  // archive: 0 stored, 8 deflated
  };

  bool loadArchive(bool firstOnly);
  bool loadFolder(bool firstOnly);
  Page* pages() const { return reinterpret_cast<Page*>(pages_.get()); }
  std::string_view nameOf(const Page& page) const;
  bool readArchivePage(const Page& page, uint8_t* out) const;
  bool streamPage(size_t index, const Page& page, PageBytes& out) const;
  bool inflateToScratch(size_t index, const Page& page, PageBytes& out, bool cover) const;
  bool dataOffset(bobo::storage::File& file, const Page& page, uint32_t& offset) const;
  std::string folderFile(const Page& page) const;

  std::string path_;
  bool archive_ = false;
  size_t count_ = 0;
  HalMemory::PsramBuffer pages_;  // Page[count_]
  HalMemory::PsramBuffer names_;  // the page names, back to back
};

}  // namespace comic

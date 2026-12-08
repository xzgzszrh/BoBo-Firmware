#include "WeReadClient.h"

#ifdef ENABLE_CHINESE_VERSION

#include <Arduino.h>
#include <BufferedFile.h>
#include <Logging.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "WeReadClientInternal.h"
#include "WeReadXhtmlCodec.h"

namespace WeReadClient {
namespace {

using WeReadXhtmlCodec::writeLiteral;
using WeReadXhtmlCodec::writeXmlText;

const char* imageMediaType(const WeReadProtocol::ImageType type) {
  return type == WeReadProtocol::ImageType::Png ? "image/png" : "image/jpeg";
}

const char* coverEntryName(const WeReadProtocol::ImageType type) {
  return type == WeReadProtocol::ImageType::Png ? "cover.png" : "cover.jpg";
}

class BufferedChapterWriter final : public Print {
 public:
  explicit BufferedChapterWriter(bobo::storage::File& file) : writer_(file, 4096) {}
  size_t write(uint8_t value) override { return write(&value, 1); }
  size_t write(const uint8_t* data, size_t size) override {
    writer_.write(data, size);
    return size;
  }
  bool finish() { return writer_.flush(); }

 private:
  // Two bounded buffers batch the interleaved NAV/OPF writes on the shared SD cache.
  serialization::BufferedFileWriter writer_;
};

Error writePackageFiles(const std::string& bookDir, const WeReadStore::BookRecord& book, const std::string& tocPath,
                        const uint32_t chapterCount, const WeReadProtocol::ImageType coverType, std::string& navPath,
                        std::string& opfPath, const WeReadStore::WorkCallback callback, void* const callbackContext) {
  navPath = bookDir + "/nav.part";
  opfPath = bookDir + "/content.part";
  removeIfExists(navPath);
  removeIfExists(opfPath);

  bobo::storage::File nav;
  bobo::storage::File opf;
  bobo::storage::File toc;
  uint32_t verifiedCount = 0;
  if (!bobo::storage::openFileForWrite("WR", navPath, nav) || !bobo::storage::openFileForWrite("WR", opfPath, opf) ||
      !WeReadStore::openToc(tocPath, toc, verifiedCount) || verifiedCount != chapterCount) {
    return Error::SdCard;
  }
  BufferedChapterWriter navOut(nav), opfOut(opf);
  if (!writeLiteral(navOut,
                    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                    "<html xmlns=\"http://www.w3.org/1999/xhtml\" "
                    "xmlns:epub=\"http://www.idpf.org/2007/ops\"><head><title>") ||
      !writeXmlText(navOut, book.title) || !writeLiteral(navOut, "</title></head><body><nav epub:type=\"toc\"><ol>") ||
      !writeLiteral(opfOut,
                    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                    "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" "
                    "unique-identifier=\"book-id\"><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
                    "<dc:identifier id=\"book-id\">") ||
      !writeXmlText(opfOut, book.bookId) || !writeLiteral(opfOut, "</dc:identifier><dc:title>") ||
      !writeXmlText(opfOut, book.title) || !writeLiteral(opfOut, "</dc:title><dc:creator>") ||
      !writeXmlText(opfOut, book.author) ||
      !writeLiteral(opfOut,
                    "</dc:creator><dc:language>zh-CN</dc:language></metadata><manifest>"
                    "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" "
                    "properties=\"nav\"/>"
                    "<item id=\"style\" href=\"styles.css\" media-type=\"text/css\"/>")) {
    return Error::SdCard;
  }
  if (coverType != WeReadProtocol::ImageType::None &&
      (!writeLiteral(opfOut, "<item id=\"cover-image\" href=\"") || !writeLiteral(opfOut, coverEntryName(coverType)) ||
       !writeLiteral(opfOut, "\" media-type=\"") || !writeLiteral(opfOut, imageMediaType(coverType)) ||
       !writeLiteral(opfOut, "\" properties=\"cover-image\"/>"))) {
    return Error::SdCard;
  }

  for (uint32_t i = 0; i < chapterCount; ++i) {
    WeReadStore::TocRecord record;
    if (!WeReadStore::readTocRecord(toc, i, record)) return Error::SdCard;
    char filename[32];
    char item[192];
    snprintf(filename, sizeof(filename), "ch%06u.xhtml", static_cast<unsigned>(i));
    const int navLen = snprintf(item, sizeof(item), "<li><a href=\"%s\">", filename);
    if (navLen <= 0 || static_cast<size_t>(navLen) >= sizeof(item) || !writeLiteral(navOut, item) ||
        !writeXmlText(navOut, record.title[0] ? record.title : record.chapterUid) ||
        !writeLiteral(navOut, "</a></li>")) {
      return Error::SdCard;
    }
    const int opfLen =
        snprintf(item, sizeof(item), "<item id=\"ch%06u\" href=\"%s\" media-type=\"application/xhtml+xml\"/>",
                 static_cast<unsigned>(i), filename);
    if (opfLen <= 0 || static_cast<size_t>(opfLen) >= sizeof(item) || !writeLiteral(opfOut, item)) {
      return Error::SdCard;
    }
    if (callback) callback(callbackContext);
  }

  if (!writeLiteral(navOut, "</ol></nav></body></html>") || !writeLiteral(opfOut, "</manifest><spine>")) {
    return Error::SdCard;
  }
  for (uint32_t i = 0; i < chapterCount; ++i) {
    char item[64];
    snprintf(item, sizeof(item), "<itemref idref=\"ch%06u\"/>", static_cast<unsigned>(i));
    if (!writeLiteral(opfOut, item)) return Error::SdCard;
    if (callback) callback(callbackContext);
  }
  if (!writeLiteral(opfOut, "</spine></package>")) return Error::SdCard;
  if (!navOut.finish() || !opfOut.finish()) return Error::SdCard;
  nav.flush();
  opf.flush();
  return Error::Ok;
}

}  // namespace

Error packageBook(const WeReadStore::BookRecord& book, const std::string& bookDir, const std::string& tocPath,
                  const uint32_t chapterCount, uint8_t* buffer, const size_t bufferSize,
                  const std::string& finalPartPath, const WeReadStore::WorkCallback callback,
                  void* const callbackContext) {
  std::string navPath;
  std::string opfPath;
  std::string coverSourcePath;
  const WeReadProtocol::ImageType coverType = findCoverSource(bookDir, coverSourcePath);
  LOG_INF("WR_COVER", "book=%08x source=epub kind=generated cover=%s result=ready",
          static_cast<unsigned>(WeReadProtocol::hashAppId(book.bookId, strlen(book.bookId))), imageTypeName(coverType));
  const Error packageFilesError = writePackageFiles(bookDir, book, tocPath, chapterCount, coverType, navPath, opfPath,
                                                    callback, callbackContext);
  if (packageFilesError != Error::Ok) return packageFilesError;

  const std::string centralPath = bookDir + "/central.part";
  WeReadStore::StoreOnlyZipWriter zip;
  if (!zip.begin(finalPartPath, centralPath, buffer, bufferSize)) return Error::SdCard;
  static constexpr char kMimetype[] = "application/epub+zip";
  static constexpr char kContainer[] =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
      "<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">"
      "<rootfiles><rootfile full-path=\"OEBPS/content.opf\" "
      "media-type=\"application/oebps-package+xml\"/></rootfiles></container>";
  static constexpr char kStylesheet[] =
      "body{line-height:1.6;word-break:break-all}"
      "p{text-indent:2em;margin-top:0;margin-bottom:0.4em;text-align:justify}"
      "h1,h2,h3,h4,h5,h6{text-align:center;font-weight:bold;margin-top:1em;margin-bottom:0.5em;text-indent:0}"
      "blockquote{margin-left:2em;margin-right:2em;font-style:italic;text-indent:0}"
      "img{max-width:100%;height:auto;display:block;margin:0.5em auto}";
  if (!zip.addBuffer("mimetype", reinterpret_cast<const uint8_t*>(kMimetype), strlen(kMimetype)) ||
      !zip.addBuffer("META-INF/container.xml", reinterpret_cast<const uint8_t*>(kContainer), strlen(kContainer)) ||
      !zip.addFile("OEBPS/content.opf", opfPath, callback, callbackContext) ||
      !zip.addFile("OEBPS/nav.xhtml", navPath, callback, callbackContext) ||
      !zip.addBuffer("OEBPS/styles.css", reinterpret_cast<const uint8_t*>(kStylesheet), strlen(kStylesheet))) {
    zip.abort();
    return Error::SdCard;
  }
  if (coverType != WeReadProtocol::ImageType::None &&
      !zip.addFile(coverType == WeReadProtocol::ImageType::Png ? "OEBPS/cover.png" : "OEBPS/cover.jpg", coverSourcePath,
                   callback, callbackContext)) {
    zip.abort();
    return Error::SdCard;
  }
  // A private descriptor carries metadata only. Native chapter paths supply the
  // text and native word counts supply spine weights, including uncached chapters.
  if (!zip.finish(callback, callbackContext) || !WeReadStore::looksLikeZip(finalPartPath)) return Error::Integrity;
  bobo::storage::remove(navPath.c_str());
  bobo::storage::remove(opfPath.c_str());
  return Error::Ok;
}

}  // namespace WeReadClient

#endif

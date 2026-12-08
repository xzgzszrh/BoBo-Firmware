#pragma once

#include <bobo/text.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "TxtEncoding.h"

// Plain-text books (.txt, .md). The Epub class reads them through these helpers: one
// scan builds a chapter index (cacheDir/txt.idx, cacheDir/txt.toc; layout in
// docs/file-formats.md) and each virtual chapter is later converted to XHTML on
// demand by reading only its own byte range of the source file.
namespace txt {

bool isPlainTextBook(std::string_view path);

// Spine href of virtual chapter `index` ("c<index>.html") and its inverse.
std::string chapterHref(uint32_t index);
bool parseChapterHref(std::string_view href, uint32_t& index);

struct IndexInfo {
  Encoding encoding = Encoding::Utf8;
  uint32_t chapterCount = 0;
  bool mostlyCjk = false;
};

// True when cacheDir holds an index written by this firmware for the file as it is now.
bool isIndexCurrent(const std::string& sourcePath, const std::string& cacheDir);
bool readIndexInfo(const std::string& cacheDir, IndexInfo& info);

// Scans the source once (encoding detection, chapter split, TOC) and writes the index.
bool buildIndex(const std::string& sourcePath, const std::string& cacheDir);
void removeIndex(const std::string& cacheDir);

using ChapterFn = void (*)(void* ctx, uint32_t index, uint32_t sourceBytes);
using TocFn = void (*)(void* ctx, uint32_t spineIndex, uint8_t level, const std::string& title);
// Every chapter in order, with its size in source bytes.
bool forEachChapter(const std::string& cacheDir, void* ctx, ChapterFn fn);
// TOC entries in spine order. Chapters without a heading get "Part N" titles, or are
// continuations of the previous heading when the book has real chapter headings.
bool forEachTocEntry(const std::string& cacheDir, const std::string& bookTitle, void* ctx, TocFn fn);

bool chapterSize(const std::string& cacheDir, uint32_t index, size_t& size);
// Converts chapter `index` to XHTML (UTF-8) into `out`.
bool streamChapterHtml(const std::string& sourcePath, const std::string& cacheDir, uint32_t index, Print& out);

// Title, and author when the file name carries one ("《三体》作者：刘慈欣.txt").
void titleFromFileName(const std::string& path, std::string& title, std::string& author);

// "<name>.jpg/.jpeg/.png/.bmp" or "cover.*" next to the book, or "".
std::string findCompanionCover(const std::string& sourcePath);

}  // namespace txt

#pragma once
#include <StreamingJsonParser.h>
#include <strings.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace WeReadArchive {
// Native chapters may reference several XHTML documents. Keep their declared order.
class Manifest {
 public:
  static constexpr size_t CAPACITY = 50, FILE_CAPACITY = 100;
  struct Chapter {
    uint32_t uid = 0;
    uint16_t first = 0, count = 0;
    bool found = false;
  };
  struct File {
    char name[128] = {};
    uint8_t chapter = 0;
  };
  Chapter chapters[CAPACITY];
  File files[FILE_CAPACITY];
  size_t count = 0, fileCount = 0;
  explicit Manifest(const char* book, bool textArchive = false)
      : book_(book),
        textArchive_(textArchive),
        parser_({this, key, value, value, nullptr, nullptr, objectStart, objectEnd, arrayStart, arrayEnd, nullptr}) {}
  bool feed(const uint8_t* bytes, size_t size) {
    parser_.feed(reinterpret_cast<const char*>(bytes), size);
    return !parser_.hasError() && !invalid_;
  }
  bool complete() const {
    if (!closed_ || parser_.hasError() || invalid_ || !ownerMatches_ || !count) return false;
    for (size_t i = 0; i < count; ++i)
      if (!chapters[i].found || !chapters[i].count) return false;
    return true;
  }
  int fileIndex(const char* name) const {
    for (size_t i = 0; i < fileCount; ++i)
      if (!strcmp(files[i].name, name)) return i;
    return -1;
  }
  int match(const char* name) const {
    const int index = fileIndex(name);
    return index < 0 ? -1 : files[index].chapter;
  }
  const char* fileName(size_t chapter, size_t part = 0) const { return files[chapters[chapter].first + part].name; }

 private:
  enum class Field { None, Book, Chapters, Uid, Files };
  const char* book_;
  bool textArchive_ = false;
  StreamingJsonParser parser_;
  Field field_ = Field::None;
  unsigned depth_ = 0, chaptersDepth_ = 0, chapterDepth_ = 0, filesDepth_ = 0;
  uint32_t uid_ = 0;
  size_t firstFile_ = 0;
  bool invalid_ = false, closed_ = false, ownerMatches_ = false;
  static void key(void* raw, const char* text, size_t) {
    auto& p = *static_cast<Manifest*>(raw);
    p.field_ = Field::None;
    if (p.depth_ == 1) {
      if (!strcmp(text, "bookId"))
        p.field_ = Field::Book;
      else if (!strcmp(text, "chapters"))
        p.field_ = Field::Chapters;
    } else if (p.chapterDepth_ && p.depth_ == p.chapterDepth_) {
      if (!strcmp(text, "chapterUid"))
        p.field_ = Field::Uid;
      else if (!strcmp(text, "files"))
        p.field_ = Field::Files;
    }
  }
  static void value(void* raw, const char* text, size_t len) {
    auto& p = *static_cast<Manifest*>(raw);
    if (p.field_ == Field::Book)
      p.ownerMatches_ = strlen(p.book_) == len && !memcmp(p.book_, text, len);
    else if (p.field_ == Field::Uid)
      p.uid_ = strtoul(text, nullptr, 10);
    else if (p.filesDepth_ && p.depth_ == p.filesDepth_) {
      const char* dot = strrchr(text, '.');
      if (dot && (!strcasecmp(dot, ".xhtml") || !strcasecmp(dot, ".html") || !strcasecmp(dot, ".txt"))) {
        if (len >= sizeof(p.files[0].name) || p.fileCount >= FILE_CAPACITY)
          p.invalid_ = true;
        else {
          memcpy(p.files[p.fileCount].name, text, len);
          p.files[p.fileCount].name[len] = 0;
          ++p.fileCount;
        }
      }
    }
    p.field_ = Field::None;
  }
  static void objectStart(void* raw) {
    auto& p = *static_cast<Manifest*>(raw);
    ++p.depth_;
    if (p.chaptersDepth_ && p.depth_ == p.chaptersDepth_ + 1) {
      p.chapterDepth_ = p.depth_;
      p.uid_ = 0;
      p.firstFile_ = p.fileCount;
    }
    p.field_ = Field::None;
  }
  static void objectEnd(void* raw) {
    auto& p = *static_cast<Manifest*>(raw);
    if (p.chapterDepth_ && p.depth_ == p.chapterDepth_) {
      bool wanted = false;
      for (size_t i = 0; i < p.count; ++i)
        if (p.chapters[i].uid == p.uid_) {
          wanted = true;
          if (p.textArchive_ && p.fileCount == p.firstFile_ && p.fileCount < FILE_CAPACITY) {
            const int n = snprintf(p.files[p.fileCount].name, sizeof(p.files[0].name), "%s_%u_o", p.book_, p.uid_);
            if (n <= 0 || static_cast<size_t>(n) >= sizeof(p.files[0].name))
              p.invalid_ = true;
            else
              ++p.fileCount;
          }
          if (p.fileCount == p.firstFile_ || p.chapters[i].found)
            p.invalid_ = true;
          else {
            auto& chapter = p.chapters[i];
            chapter.first = p.firstFile_;
            chapter.count = p.fileCount - p.firstFile_;
            chapter.found = true;
            for (size_t f = p.firstFile_; f < p.fileCount; ++f) p.files[f].chapter = i;
          }
        }
      if (!wanted) p.fileCount = p.firstFile_;
      p.chapterDepth_ = 0;
    }
    if (p.depth_ == 1) p.closed_ = true;
    if (p.depth_) --p.depth_;
    p.field_ = Field::None;
  }
  static void arrayStart(void* raw) {
    auto& p = *static_cast<Manifest*>(raw);
    ++p.depth_;
    if (p.field_ == Field::Chapters) p.chaptersDepth_ = p.depth_;
    if (p.field_ == Field::Files) p.filesDepth_ = p.depth_;
    p.field_ = Field::None;
  }
  static void arrayEnd(void* raw) {
    auto& p = *static_cast<Manifest*>(raw);
    if (p.depth_ == p.filesDepth_) p.filesDepth_ = 0;
    if (p.depth_ == p.chaptersDepth_) p.chaptersDepth_ = 0;
    if (p.depth_) --p.depth_;
    p.field_ = Field::None;
  }
};
}  // namespace WeReadArchive

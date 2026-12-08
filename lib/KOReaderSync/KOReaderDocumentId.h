#pragma once
#include <cstddef>
#include <string>

// KOReader's document id (kosync "document"): 32 lowercase hex characters.
//
// Binary: the MD5 of up to 1 KB read at offsets 0, 1 KB, 4 KB, ... 1 GB
// (1024 << 2i for i = -1..10, stopping at the end of the file), as KOReader's
// util.partialMD5. Filename: the MD5 of the file name alone, for copies of a book
// whose bytes differ between devices.
class KOReaderDocumentId {
 public:
  // Empty on failure.
  static std::string calculate(const std::string& filePath);
  static std::string calculateFromFilename(const std::string& filePath);

 private:
  static constexpr size_t CHUNK_SIZE = 1024;
  static constexpr int OFFSET_COUNT = 12;
  static size_t getOffset(int i);
};

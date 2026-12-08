#include "KOReaderDocumentId.h"

#include <bobo/storage.h>
#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <MD5Builder.h>
#include <Memory.h>

#include <algorithm>

namespace {
std::string fileName(const std::string& path) {
  const size_t pos = path.rfind('/');
  return pos == std::string::npos ? path : path.substr(pos + 1);
}
}  // namespace

std::string KOReaderDocumentId::calculateFromFilename(const std::string& filePath) {
  const std::string name = fileName(filePath);
  if (name.empty()) return "";
  MD5Builder md5;
  md5.begin();
  md5.add(name.c_str());
  md5.calculate();
  return md5.toString().c_str();
}

// KOReader computes bit.lshift(1024, 2 * i); LuaJIT takes the shift count
// modulo 32, so i = -1 wraps to 1024 << 30 = 0 in 32 bits.
size_t KOReaderDocumentId::getOffset(const int i) { return i < 0 ? 0 : CHUNK_SIZE << (2 * i); }

std::string KOReaderDocumentId::calculate(const std::string& filePath) {
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("KODoc", filePath, file)) return "";
  // One SD read buffer; 1 KB is past the local-variable budget.
  auto buffer = makeUniqueNoThrow<uint8_t[]>(CHUNK_SIZE);
  if (!buffer) {
    LOG_ERR("KODoc", "OOM: %u byte read buffer", static_cast<unsigned>(CHUNK_SIZE));
    return "";
  }
  const size_t size = file.fileSize();
  MD5Builder md5;
  md5.begin();
  size_t hashed = 0;
  for (int i = -1; i < OFFSET_COUNT - 1; i++) {
    const size_t offset = getOffset(i);
    if (offset >= size) break;
    if (!file.seekSet(offset)) {
      LOG_ERR("KODoc", "Seek to %u failed", static_cast<unsigned>(offset));
      return "";
    }
    const int got = file.read(buffer.get(), std::min(CHUNK_SIZE, size - offset));
    if (got <= 0) {
      LOG_ERR("KODoc", "Read at %u failed", static_cast<unsigned>(offset));
      return "";
    }
    md5.add(buffer.get(), static_cast<uint16_t>(got));
    hashed += static_cast<size_t>(got);
  }
  md5.calculate();
  std::string result = md5.toString().c_str();
  LOG_DBG("KODoc", "Partial MD5 %s (%u bytes hashed)", result.c_str(), static_cast<unsigned>(hashed));
  return result;
}

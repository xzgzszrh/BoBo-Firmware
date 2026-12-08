#include "WeReadStore.h"

#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <Memory.h>

#include <algorithm>
#include <cstring>
#include <string>

#include "WeReadProtocol.h"

namespace WeReadStore {
namespace {

uint16_t readLe16(const uint8_t* bytes) {
  return static_cast<uint16_t>(bytes[0]) | static_cast<uint16_t>(bytes[1] << 8);
}

uint32_t readLe32(const uint8_t* bytes) {
  return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) |
         (static_cast<uint32_t>(bytes[2]) << 16) | (static_cast<uint32_t>(bytes[3]) << 24);
}

bool hasOpfSuffix(const char* name, const size_t len) {
  if (len < 4) return false;
  return name[len - 4] == '.' && (name[len - 3] == 'o' || name[len - 3] == 'O') &&
         (name[len - 2] == 'p' || name[len - 2] == 'P') && (name[len - 1] == 'f' || name[len - 1] == 'F');
}

bool validateCentralDirectory(bobo::storage::File& file, const uint32_t offset, const uint32_t size, const uint16_t entries) {
  const uint64_t end = static_cast<uint64_t>(offset) + size;
  if (entries < 3 || !file.seek(offset)) return false;
  bool hasMimetype = false;
  bool hasContainer = false;
  bool hasOpf = false;
  for (uint16_t i = 0; i < entries; ++i) {
    uint8_t header[46];
    if (file.read(header, sizeof(header)) != static_cast<int>(sizeof(header)) || readLe32(header) != 0x02014B50 ||
        readLe16(header + 34) != 0 || readLe32(header + 42) >= offset) {
      return false;
    }
    const uint16_t nameLen = readLe16(header + 28);
    const uint32_t trailing = static_cast<uint32_t>(readLe16(header + 30)) + readLe16(header + 32);
    char name[256];
    if (nameLen == 0 || nameLen >= sizeof(name) || file.read(name, nameLen) != static_cast<int>(nameLen)) {
      return false;
    }
    name[nameLen] = '\0';
    hasMimetype |= strcmp(name, "mimetype") == 0;
    hasContainer |= strcmp(name, "META-INF/container.xml") == 0;
    hasOpf |= hasOpfSuffix(name, nameLen);
    const uint64_t next = static_cast<uint64_t>(file.position()) + trailing;
    if (next > end || !file.seek64(next)) return false;
  }
  return file.position() == end && hasMimetype && hasContainer && hasOpf;
}

}  // namespace

bool looksLikeZip(const std::string& path) {
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("WR", path, file) || file.fileSize64() < 80 || file.fileSize64() > UINT32_MAX) {
    return false;
  }

  // EPUB requires the first entry to be an uncompressed "mimetype" file.
  uint8_t local[30];
  if (file.read(local, sizeof(local)) != static_cast<int>(sizeof(local)) || readLe32(local) != 0x04034B50 ||
      readLe16(local + 8) != 0 || readLe32(local + 18) != 20 || readLe32(local + 22) != 20 ||
      readLe16(local + 26) != 8) {
    return false;
  }
  char name[8];
  char mimetype[20];
  if (file.read(name, sizeof(name)) != static_cast<int>(sizeof(name)) ||
      (readLe16(local + 28) > 0 && !file.seek(file.position() + readLe16(local + 28))) ||
      file.read(mimetype, sizeof(mimetype)) != static_cast<int>(sizeof(mimetype)) ||
      memcmp(name, "mimetype", sizeof(name)) != 0 || memcmp(mimetype, "application/epub+zip", sizeof(mimetype)) != 0) {
    return false;
  }

  // ZIP comments can make EOCD sit up to 65,557 bytes from EOF. One reusable
  // 512-byte heap buffer scans backward without a response-sized allocation.
  auto buffer = makeUniqueNoThrow<uint8_t[]>(512);
  if (!buffer) {
    LOG_ERR("WR", "OOM: 512-byte ZIP validation buffer");
    return false;
  }
  uint8_t* const bytes = buffer.get();
  const uint64_t size = file.fileSize64();
  const uint64_t start = size > 65557 ? size - 65557 : 0;
  uint64_t blockEnd = size;
  while (blockEnd > start) {
    const uint64_t blockStart = blockEnd - start > 512 ? blockEnd - 512 : start;
    const size_t wanted = static_cast<size_t>(blockEnd - blockStart);
    if (!file.seek64(blockStart) || file.read(bytes, wanted) != static_cast<int>(wanted)) return false;
    if (wanted >= 4) {
      for (size_t i = wanted - 4;; --i) {
        if (readLe32(&bytes[i]) == 0x06054B50) {
          const uint64_t eocdOffset = blockStart + i;
          uint8_t eocd[22];
          if (file.seek64(eocdOffset) && file.read(eocd, sizeof(eocd)) == static_cast<int>(sizeof(eocd))) {
            const uint16_t entries = readLe16(eocd + 10);
            const uint32_t centralSize = readLe32(eocd + 12);
            const uint32_t centralOffset = readLe32(eocd + 16);
            if (readLe16(eocd + 4) == 0 && readLe16(eocd + 6) == 0 && entries > 0 && readLe16(eocd + 8) == entries &&
                eocdOffset + sizeof(eocd) + readLe16(eocd + 20) == size &&
                static_cast<uint64_t>(centralOffset) + centralSize == eocdOffset &&
                validateCentralDirectory(file, centralOffset, centralSize, entries)) {
              return true;
            }
          }
        }
        if (i == 0) break;
      }
    }
    if (blockStart == start) break;
    blockEnd = blockStart + 3;
  }
  return false;
}

bool StoreOnlyZipWriter::writeBytes(bobo::storage::File& file, const void* data, const size_t len) {
  return len == 0 || file.write(data, len) == len;
}

bool StoreOnlyZipWriter::writeU16(bobo::storage::File& file, const uint16_t value) {
  const uint8_t bytes[] = {static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8)};
  return writeBytes(file, bytes, sizeof(bytes));
}

bool StoreOnlyZipWriter::writeU32(bobo::storage::File& file, const uint32_t value) {
  const uint8_t bytes[] = {static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8),
                           static_cast<uint8_t>(value >> 16), static_cast<uint8_t>(value >> 24)};
  return writeBytes(file, bytes, sizeof(bytes));
}

bool StoreOnlyZipWriter::begin(const std::string& outputPath, const std::string& centralPath, uint8_t* buffer,
                               const size_t bufferSize) {
  abort();
  if (!buffer || bufferSize == 0) return false;
  outputPath_ = outputPath;
  centralPath_ = centralPath;
  if (bobo::storage::exists(outputPath_.c_str())) bobo::storage::remove(outputPath_.c_str());
  if (bobo::storage::exists(centralPath_.c_str())) bobo::storage::remove(centralPath_.c_str());
  if (!bobo::storage::openFileForWrite("WR", outputPath_, output_) ||
      !bobo::storage::openFileForWrite("WR", centralPath_, central_)) {
    abort();
    return false;
  }
  buffer_ = buffer;
  bufferSize_ = bufferSize;
  entryCount_ = 0;
  active_ = true;
  return true;
}

bool StoreOnlyZipWriter::writeLocalHeader(const char* name, const uint16_t flags, const uint32_t crc,
                                          const uint32_t size) {
  const size_t nameLen = strlen(name);
  return nameLen < sizeof(CentralRecord{}.name) && writeU32(output_, 0x04034B50) && writeU16(output_, 20) &&
         writeU16(output_, flags) && writeU16(output_, 0) && writeU16(output_, 0) && writeU16(output_, 0) &&
         writeU32(output_, crc) && writeU32(output_, size) && writeU32(output_, size) &&
         writeU16(output_, static_cast<uint16_t>(nameLen)) && writeU16(output_, 0) &&
         writeBytes(output_, name, nameLen);
}

bool StoreOnlyZipWriter::appendCentral(const CentralRecord& record) {
  if (entryCount_ == UINT16_MAX || central_.write(&record, sizeof(record)) != sizeof(record)) return false;
  ++entryCount_;
  return true;
}

bool StoreOnlyZipWriter::addBuffer(const char* name, const uint8_t* data, const size_t len) {
  if (!active_ || !name || (!data && len != 0) || len > UINT32_MAX || output_.position() > UINT32_MAX) return false;
  uint32_t crc = WeReadProtocol::crc32Update(0xFFFFFFFF, data, len) ^ 0xFFFFFFFF;
  CentralRecord record;
  if (strlen(name) >= sizeof(record.name)) return false;
  strcpy(record.name, name);
  record.crc = crc;
  record.size = static_cast<uint32_t>(len);
  record.localOffset = static_cast<uint32_t>(output_.position());
  record.flags = 0x0800;  // UTF-8 names
  return writeLocalHeader(name, record.flags, crc, record.size) && writeBytes(output_, data, len) &&
         appendCentral(record);
}

bool StoreOnlyZipWriter::addFile(const char* name, const std::string& sourcePath, const WorkCallback callback,
                                 void* const callbackContext) {
  if (!active_ || !name || output_.position() > UINT32_MAX) return false;
  bobo::storage::File source;
  if (!bobo::storage::openFileForRead("WR", sourcePath, source) || source.fileSize64() > UINT32_MAX) return false;

  CentralRecord record;
  if (strlen(name) >= sizeof(record.name)) return false;
  strcpy(record.name, name);
  record.size = static_cast<uint32_t>(source.fileSize64());
  record.localOffset = static_cast<uint32_t>(output_.position());
  record.flags = 0x0808;  // UTF-8 + data descriptor
  if (!writeLocalHeader(name, record.flags, 0, 0)) return false;

  uint32_t crc = 0xFFFFFFFF;
  uint32_t copied = 0;
  while (copied < record.size) {
    const size_t wanted = std::min<size_t>(bufferSize_, record.size - copied);
    const int got = source.read(buffer_, wanted);
    if (got <= 0 || !writeBytes(output_, buffer_, static_cast<size_t>(got))) return false;
    crc = WeReadProtocol::crc32Update(crc, buffer_, static_cast<size_t>(got));
    copied += static_cast<uint32_t>(got);
    if (callback) callback(callbackContext);
  }
  record.crc = crc ^ 0xFFFFFFFF;
  return writeU32(output_, 0x08074B50) && writeU32(output_, record.crc) && writeU32(output_, record.size) &&
         writeU32(output_, record.size) && appendCentral(record);
}

bool StoreOnlyZipWriter::writeCentralHeader(const CentralRecord& record) {
  const size_t nameLen = strlen(record.name);
  return writeU32(output_, 0x02014B50) && writeU16(output_, 20) && writeU16(output_, 20) &&
         writeU16(output_, record.flags) && writeU16(output_, 0) && writeU16(output_, 0) && writeU16(output_, 0) &&
         writeU32(output_, record.crc) && writeU32(output_, record.size) && writeU32(output_, record.size) &&
         writeU16(output_, static_cast<uint16_t>(nameLen)) && writeU16(output_, 0) && writeU16(output_, 0) &&
         writeU16(output_, 0) && writeU16(output_, 0) && writeU32(output_, 0) &&
         writeU32(output_, record.localOffset) && writeBytes(output_, record.name, nameLen);
}

bool StoreOnlyZipWriter::finish(const WorkCallback callback, void* const callbackContext) {
  if (!active_) return false;
  central_.flush();
  central_.close();
  if (output_.position() > UINT32_MAX) {
    abort();
    return false;
  }
  const uint32_t centralOffset = static_cast<uint32_t>(output_.position());
  bool centralOk = true;
  {
    bobo::storage::File centralRead;
    if (!bobo::storage::openFileForRead("WR", centralPath_, centralRead)) {
      centralOk = false;
    }
    for (uint16_t i = 0; centralOk && i < entryCount_; ++i) {
      CentralRecord record;
      if (centralRead.read(&record, sizeof(record)) != static_cast<int>(sizeof(record)) ||
          !writeCentralHeader(record)) {
        centralOk = false;
      }
      if (callback) callback(callbackContext);
    }
  }
  if (!centralOk || output_.position() > UINT32_MAX) {
    abort();
    return false;
  }
  const uint32_t centralSize = static_cast<uint32_t>(output_.position()) - centralOffset;
  const bool ok = writeU32(output_, 0x06054B50) && writeU16(output_, 0) && writeU16(output_, 0) &&
                  writeU16(output_, entryCount_) && writeU16(output_, entryCount_) && writeU32(output_, centralSize) &&
                  writeU32(output_, centralOffset) && writeU16(output_, 0);
  output_.flush();
  output_.close();
  active_ = false;
  buffer_ = nullptr;
  bufferSize_ = 0;
  bobo::storage::remove(centralPath_.c_str());
  if (!ok) bobo::storage::remove(outputPath_.c_str());
  return ok;
}

void StoreOnlyZipWriter::abort() {
  if (output_.isOpen()) output_.close();
  if (central_.isOpen()) central_.close();
  buffer_ = nullptr;
  bufferSize_ = 0;
  active_ = false;
  entryCount_ = 0;
  if (!outputPath_.empty() && bobo::storage::exists(outputPath_.c_str())) bobo::storage::remove(outputPath_.c_str());
  if (!centralPath_.empty() && bobo::storage::exists(centralPath_.c_str())) bobo::storage::remove(centralPath_.c_str());
}

}  // namespace WeReadStore

#include "ZipFile.h"

#include <bobo/storage.h>
#include <InflateStream.h>
#include <Logging.h>

#include <algorithm>
#include <cstring>
#include <new>

struct ZipInflateCtx {
  bobo::storage::File* file = nullptr;
  size_t fileRemaining = 0;
  uint8_t* readBuf = nullptr;
  size_t readBufSize = 0;
};

namespace {
constexpr uint16_t ZIP_METHOD_STORED = 0;
constexpr uint16_t ZIP_METHOD_DEFLATED = 8;
// Central directory header excluding the filename, extra field, and comment.
constexpr size_t CENTRAL_HEADER_BYTES = 46;
constexpr uint32_t CENTRAL_HEADER_SIGNATURE = 0x02014b50;
constexpr uint32_t END_OF_DIRECTORY_SIGNATURE = 0x06054b50;
constexpr size_t END_OF_DIRECTORY_BYTES = 22;
// The end record follows an archive comment of at most 64 KiB.
constexpr size_t MAX_ARCHIVE_COMMENT = 0xFFFF;

uint16_t readLe16(const uint8_t* bytes) {
  uint16_t value;
  // memcpy to avoid unaligned access issues
  memcpy(&value, bytes, sizeof(value));
  return value;
}

uint32_t readLe32(const uint8_t* bytes) {
  uint32_t value;
  memcpy(&value, bytes, sizeof(value));
  return value;
}

// Reads `nameLen` bytes of an entry name at the file's position and compares them with `target`
// (also `nameLen` bytes) in small pieces, so names of any length are found without a buffer that
// size. False on a mismatch or a short read; the position is then unspecified.
bool entryNameEquals(bobo::storage::File& file, const char* target, size_t nameLen) {
  char piece[64];
  while (nameLen > 0) {
    const size_t n = nameLen < sizeof(piece) ? nameLen : sizeof(piece);
    if (file.read(piece, n) != static_cast<int>(n) || memcmp(piece, target, n) != 0) return false;
    target += n;
    nameLen -= n;
  }
  return true;
}

// FNV-1a 64 over `nameLen` bytes at the file's position (ZipFile::fnvHash64, computed in pieces).
bool hashEntryName(bobo::storage::File& file, size_t nameLen, uint64_t& hash) {
  hash = 14695981039346656037ull;
  char piece[64];
  while (nameLen > 0) {
    const size_t n = nameLen < sizeof(piece) ? nameLen : sizeof(piece);
    if (file.read(piece, n) != static_cast<int>(n)) return false;
    for (size_t i = 0; i < n; i++) {
      hash ^= static_cast<uint8_t>(piece[i]);
      hash *= 1099511628211ull;
    }
    nameLen -= n;
  }
  return true;
}

// RAII zip: opens the zip if not already open, closes on destruction only if
// it performed the open.  Removes the wasOpen/close boilerplate from every method.
class ScopedOpenClose final {
 public:
  [[nodiscard]] explicit ScopedOpenClose(ZipFile& zf) : zf(zf), needsClose(!zf.isOpen()) {
    if (needsClose) ok = zf.open();
  }
  ~ScopedOpenClose() {
    if (needsClose && ok) zf.close();
  }
  ScopedOpenClose(const ScopedOpenClose&) = delete;
  ScopedOpenClose& operator=(const ScopedOpenClose&) = delete;
  ScopedOpenClose(ScopedOpenClose&&) = delete;
  ScopedOpenClose& operator=(ScopedOpenClose&&) = delete;
  explicit operator bool() const { return ok || !needsClose; }

 private:
  ZipFile& zf;
  bool needsClose = false;
  bool ok = true;  // true when zip was already open (no open() call needed)
};

size_t zipFillCallback(void* vctx, const uint8_t** data) {
  auto* ctx = static_cast<ZipInflateCtx*>(vctx);
  if (ctx->fileRemaining == 0) return 0;

  const size_t toRead = ctx->fileRemaining < ctx->readBufSize ? ctx->fileRemaining : ctx->readBufSize;
  const int result = ctx->file->read(ctx->readBuf, toRead);
  // HalFile::read() returns a negative int on error. Treat it as end-of-stream
  // rather than letting the negative-to-size_t conversion underflow fileRemaining
  // and report a huge bytesRead, which would have the inflate library read past
  // the end of readBuf.
  if (result < 0) {
    LOG_ERR("ZIP", "Failed to read compressed data: %d", result);
    return 0;
  }
  const size_t bytesRead = static_cast<size_t>(result);
  ctx->fileRemaining -= bytesRead;

  *data = ctx->readBuf;
  return bytesRead;
}
}  // namespace

bool ZipFile::loadAllFileStatSlims() {
  const ScopedOpenClose zip{*this};
  if (!zip) return false;

  if (!loadZipDetails()) return false;

  uint32_t entryStart = zipDetails.centralDirOffset;
  uint8_t header[CENTRAL_HEADER_BYTES];
  fileStatSlimCache.clear();
  fileStatSlimCache.reserve(zipDetails.totalEntries);

  while (file.seek(entryStart) && file.read(header, sizeof(header)) == static_cast<int>(sizeof(header)) &&
         readLe32(header) == CENTRAL_HEADER_SIGNATURE) {
    FileStatSlim fileStat = {};
    fileStat.method = readLe16(header + 10);
    fileStat.compressedSize = readLe32(header + 20);
    fileStat.uncompressedSize = readLe32(header + 24);
    fileStat.localHeaderOffset = readLe32(header + 42);
    const uint16_t nameLen = readLe16(header + 28);
    entryStart += sizeof(header) + nameLen + readLe16(header + 30) + readLe16(header + 32);

    if (nameLen <= MAX_ENTRY_NAME_BYTES) {
      std::string name(nameLen, '\0');
      if (file.read(name.data(), nameLen) != static_cast<int>(nameLen)) break;
      fileStatSlimCache.emplace(std::move(name), fileStat);
    }
  }

  // Set cursor to start of central directory for sequential access
  lastCentralDirPos = zipDetails.centralDirOffset;
  lastCentralDirPosValid = true;

  return true;
}

bool ZipFile::loadFileStatSlim(const char* filename, FileStatSlim* fileStat) {
  if (!fileStatSlimCache.empty()) {
    const auto it = fileStatSlimCache.find(filename);
    if (it != fileStatSlimCache.end()) {
      *fileStat = it->second;
      return true;
    }
    return false;
  }

  // upstream 87f9c34c (#3955): an extraction right after a size query (the usual pair) reuses the
  // lookup while the archive stays open.
  if (lastLookupValid && lastLookupName == filename) {
    *fileStat = lastLookup;
    return true;
  }

  const ScopedOpenClose zip{*this};
  if (!zip) return false;

  if (!loadZipDetails()) return false;

  // Scan from the entry after the previous match (sequential access while the archive stays open),
  // wrapping once to the start of the directory. One 46-byte read per entry; the name is read only
  // when its length matches, and compared in pieces, so names of any length are found.
  const uint32_t startPos = lastCentralDirPosValid ? lastCentralDirPos : zipDetails.centralDirOffset;
  uint32_t entryStart = startPos;
  bool wrapped = false;
  const size_t targetLen = strlen(filename);
  uint8_t header[CENTRAL_HEADER_BYTES];

  while (true) {
    // stop if we've wrapped and reached our start position
    if (wrapped && entryStart >= startPos) break;

    if (!file.seek(entryStart) || file.read(header, sizeof(header)) != static_cast<int>(sizeof(header)) ||
        readLe32(header) != CENTRAL_HEADER_SIGNATURE) {
      // End of central directory
      if (!wrapped && startPos != zipDetails.centralDirOffset) {
        entryStart = zipDetails.centralDirOffset;
        wrapped = true;
        continue;
      }
      break;
    }

    const uint16_t nameLen = readLe16(header + 28);
    // skip name, extra field + comment
    const uint32_t nextEntry = entryStart + sizeof(header) + nameLen + readLe16(header + 30) + readLe16(header + 32);

    if (nameLen == targetLen && entryNameEquals(file, filename, nameLen)) {
      fileStat->method = readLe16(header + 10);
      fileStat->compressedSize = readLe32(header + 20);
      fileStat->uncompressedSize = readLe32(header + 24);
      fileStat->localHeaderOffset = readLe32(header + 42);
      lastCentralDirPos = nextEntry;
      lastCentralDirPosValid = true;
      lastLookupName.assign(filename, nameLen);
      lastLookup = *fileStat;
      lastLookupValid = true;
      return true;
    }
    entryStart = nextEntry;
  }

  return false;
}

long ZipFile::getDataOffset(const FileStatSlim& fileStat) {
  const ScopedOpenClose zip{*this};
  if (!zip) return -1;

  constexpr auto localHeaderSize = 30;

  uint8_t pLocalHeader[localHeaderSize];
  const uint64_t fileOffset = fileStat.localHeaderOffset;

  file.seek(fileOffset);
  const size_t read = file.read(pLocalHeader, localHeaderSize);

  if (read != localHeaderSize) {
    LOG_ERR("ZIP", "Something went wrong reading the local header");
    return -1;
  }

  if (pLocalHeader[0] + (pLocalHeader[1] << 8) + (pLocalHeader[2] << 16) + (pLocalHeader[3] << 24) !=
      0x04034b50 /* ZIP local file header signature */) {
    LOG_ERR("ZIP", "Not a valid zip file header");
    return -1;
  }

  const uint16_t filenameLength = pLocalHeader[26] + (pLocalHeader[27] << 8);
  const uint16_t extraOffset = pLocalHeader[28] + (pLocalHeader[29] << 8);
  return fileOffset + localHeaderSize + filenameLength + extraOffset;
}

bool ZipFile::loadZipDetails() {
  if (zipDetails.isSet) {
    return true;
  }

  const ScopedOpenClose zip{*this};
  if (!zip) return false;

  const size_t fileSize = file.size();
  if (fileSize < END_OF_DIRECTORY_BYTES) {
    LOG_ERR("ZIP", "File too small to be a valid zip");
    return false;  // Minimum EOCD size is 22 bytes
  }

  // The end-of-central-directory record is the last thing in the file, followed only by the archive
  // comment (up to 64 KiB). Search backwards over at most the last 64 KiB + 22 bytes, 1 KiB at a
  // time; consecutive windows overlap by 3 bytes so a signature across their edge is seen. A record
  // whose comment ends exactly at the end of the file wins; failing that (bytes appended after the
  // archive), the last one whose comment fits and whose directory lies before it.
  constexpr size_t WINDOW = 1024;
  const size_t searchStart = fileSize - std::min(fileSize, MAX_ARCHIVE_COMMENT + END_OF_DIRECTORY_BYTES);
  const auto buffer = static_cast<uint8_t*>(malloc(WINDOW));
  if (!buffer) {
    LOG_ERR("ZIP", "Failed to allocate memory for EOCD scan buffer");
    return false;
  }

  uint8_t record[END_OF_DIRECTORY_BYTES];
  uint8_t fallback[END_OF_DIRECTORY_BYTES];
  bool exact = false;
  bool haveFallback = false;
  size_t windowEnd = fileSize;
  while (!exact) {
    const size_t windowStart = windowEnd - searchStart > WINDOW ? windowEnd - WINDOW : searchStart;
    const size_t len = windowEnd - windowStart;
    if (!file.seek(windowStart) || file.read(buffer, len) != static_cast<int>(len)) break;
    for (size_t i = len >= 4 ? len - 3 : 0; i-- > 0;) {
      if (readLe32(buffer + i) != END_OF_DIRECTORY_SIGNATURE) continue;
      const size_t pos = windowStart + i;
      if (pos + END_OF_DIRECTORY_BYTES > fileSize) continue;
      if (i + END_OF_DIRECTORY_BYTES <= len) {
        memcpy(record, buffer + i, END_OF_DIRECTORY_BYTES);
      } else if (!file.seek(pos) ||
                 file.read(record, END_OF_DIRECTORY_BYTES) != static_cast<int>(END_OF_DIRECTORY_BYTES)) {
        continue;
      }
      const uint32_t dirSize = readLe32(record + 12);
      const uint32_t dirOffset = readLe32(record + 16);
      const size_t recordEnd = pos + END_OF_DIRECTORY_BYTES + readLe16(record + 20);
      if (recordEnd > fileSize) continue;
      if (dirOffset != 0xFFFFFFFFu && static_cast<uint64_t>(dirOffset) + dirSize > pos) continue;
      if (recordEnd == fileSize) {
        exact = true;
        break;
      }
      if (!haveFallback) {
        memcpy(fallback, record, END_OF_DIRECTORY_BYTES);
        haveFallback = true;
      }
    }
    if (windowStart == searchStart) break;
    windowEnd = windowStart + 3;
  }
  free(buffer);

  if (!exact && !haveFallback) {
    LOG_ERR("ZIP", "EOCD signature not found in zip file");
    return false;
  }
  if (!exact) memcpy(record, fallback, END_OF_DIRECTORY_BYTES);

  // Offset 10: total number of entries (2 bytes); offset 16: start of the central directory (4 bytes).
  zipDetails.totalEntries = readLe16(record + 10);
  zipDetails.centralDirOffset = readLe32(record + 16);
  if (zipDetails.centralDirOffset == 0xFFFFFFFFu) {
    // ZIP64 keeps the real values in a ZIP64 end record; not supported (no EPUB needs a 4 GiB archive).
    LOG_ERR("ZIP", "ZIP64 archives are not supported");
    return false;
  }
  zipDetails.isSet = true;
  return true;
}

bool ZipFile::open() {
  if (!bobo::storage::openFileForRead("ZIP", filePath, file)) {
    return false;
  }
  return true;
}

bool ZipFile::close() {
  if (file) {
    // Explicit close() required: member variable persists beyond function scope
    file.close();
  }
  lastCentralDirPos = 0;
  lastCentralDirPosValid = false;
  // the archive may change before the next open
  lastLookupValid = false;
  return true;
}

bool ZipFile::getInflatedFileSize(const char* filename, size_t* size) {
  FileStatSlim fileStat = {};
  if (!loadFileStatSlim(filename, &fileStat)) {
    return false;
  }

  *size = static_cast<size_t>(fileStat.uncompressedSize);
  return true;
}

int ZipFile::fillUncompressedSizes(std::deque<SizeTarget>& targets, std::deque<uint32_t>& sizes) {
  if (targets.empty()) {
    return 0;
  }

  const ScopedOpenClose zip{*this};
  if (!zip) return 0;

  if (!loadZipDetails()) return 0;

  int matched = 0;
  const int targetCount = static_cast<int>(targets.size());
  uint32_t entryStart = zipDetails.centralDirOffset;
  uint8_t header[CENTRAL_HEADER_BYTES];

  while (file.seek(entryStart) && file.read(header, sizeof(header)) == static_cast<int>(sizeof(header)) &&
         readLe32(header) == CENTRAL_HEADER_SIGNATURE) {
    const uint32_t uncompressedSize = readLe32(header + 24);
    const uint16_t nameLen = readLe16(header + 28);
    entryStart += sizeof(header) + nameLen + readLe16(header + 30) + readLe16(header + 32);

    uint64_t hash = 0;
    if (!hashEntryName(file, nameLen, hash)) break;
    SizeTarget key = {hash, nameLen, 0};

    auto it = std::lower_bound(targets.begin(), targets.end(), key, [](const SizeTarget& a, const SizeTarget& b) {
      return a.hash < b.hash || (a.hash == b.hash && a.len < b.len);
    });

    while (it != targets.end() && it->hash == hash && it->len == nameLen) {
      if (it->index < sizes.size()) {
        sizes[it->index] = uncompressedSize;
        matched++;
      }
      ++it;
    }

    if (matched >= targetCount) {
      break;
    }
  }

  return matched;
}

uint8_t* ZipFile::readFileToMemory(const char* filename, size_t* size, const bool trailingNullByte) {
  const ScopedOpenClose zip{*this};
  if (!zip) return nullptr;

  FileStatSlim fileStat = {};
  if (!loadFileStatSlim(filename, &fileStat)) return nullptr;

  const long fileOffset = getDataOffset(fileStat);
  if (fileOffset < 0) return nullptr;

  file.seek(fileOffset);

  const auto deflatedDataSize = fileStat.compressedSize;
  const auto inflatedDataSize = fileStat.uncompressedSize;
  const auto dataSize = trailingNullByte ? inflatedDataSize + 1 : inflatedDataSize;
  const auto data = static_cast<uint8_t*>(malloc(dataSize));
  if (data == nullptr) {
    LOG_ERR("ZIP", "Failed to allocate memory for output buffer (%zu bytes)", dataSize);
    return nullptr;
  }

  if (fileStat.method == ZIP_METHOD_STORED) {
    // no deflation, just read content
    const size_t dataRead = file.read(data, inflatedDataSize);

    if (dataRead != inflatedDataSize) {
      LOG_ERR("ZIP", "Failed to read data");
      free(data);
      return nullptr;
    }

    // Continue out of block with data set
  } else if (fileStat.method == ZIP_METHOD_DEFLATED) {
    auto* fileReadBuffer = static_cast<uint8_t*>(malloc(1024));
    if (!fileReadBuffer) {
      LOG_ERR("ZIP", "Failed to allocate memory for zip file read buffer");
      free(data);
      return nullptr;
    }

    ZipInflateCtx ctx;
    ctx.file = &file;
    ctx.fileRemaining = deflatedDataSize;
    ctx.readBuf = fileReadBuffer;
    ctx.readBufSize = 1024;

    // One-shot mode: `data` holds the entire output, so back-references
    // resolve inside it and no 32KB window is allocated.
    InflateStream inflate;
    if (!inflate.init(false)) {
      LOG_ERR("ZIP", "Failed to init inflate stream for %s", filename);
      free(fileReadBuffer);
      free(data);
      return nullptr;
    }
    inflate.setFill(zipFillCallback, &ctx);

    if (!inflate.read(data, inflatedDataSize)) {
      LOG_ERR("ZIP", "Failed to inflate file");
      free(fileReadBuffer);
      free(data);
      return nullptr;
    }
    free(fileReadBuffer);

    // Continue out of block with data set
  } else {
    LOG_ERR("ZIP", "Unsupported compression method");
    free(data);
    return nullptr;
  }

  if (trailingNullByte) data[inflatedDataSize] = '\0';
  if (size) *size = inflatedDataSize;
  return data;
}

bool ZipFile::readFileToStream(const char* filename, Print& out, const size_t chunkSize, const bool allowEarlyStop) {
  const ScopedOpenClose zip{*this};
  if (!zip) return false;

  FileStatSlim fileStat = {};
  if (!loadFileStatSlim(filename, &fileStat)) return false;

  const long fileOffset = getDataOffset(fileStat);
  if (fileOffset < 0) return false;

  file.seek(fileOffset);
  const auto deflatedDataSize = fileStat.compressedSize;
  const auto inflatedDataSize = fileStat.uncompressedSize;

  if (fileStat.method == ZIP_METHOD_STORED) {
    // no deflation, just read content
    const auto buffer = static_cast<uint8_t*>(malloc(chunkSize));
    if (!buffer) {
      LOG_ERR("ZIP", "Failed to allocate memory for buffer");
      return false;
    }

    size_t remaining = inflatedDataSize;
    while (remaining > 0) {
      // upstream 3c42dfde (#4472): read() returns -1 on an SD error; as a size_t that is SIZE_MAX.
      const int readResult = file.read(buffer, remaining < chunkSize ? remaining : chunkSize);
      if (readResult <= 0) {
        LOG_ERR("ZIP", "Could not read more bytes");
        free(buffer);
        return false;
      }
      const auto dataRead = static_cast<size_t>(readResult);

      if (out.write(buffer, dataRead) != dataRead) {
        free(buffer);
        if (allowEarlyStop) return true;  // sink has what it needs
        LOG_ERR("ZIP", "Failed to write all output bytes to stream");
        return false;
      }
      remaining -= dataRead;
    }

    free(buffer);
    return true;
  }

  if (fileStat.method == ZIP_METHOD_DEFLATED) {
    auto* fileReadBuffer = static_cast<uint8_t*>(malloc(chunkSize));
    if (!fileReadBuffer) {
      LOG_ERR("ZIP", "Failed to allocate memory for zip file read buffer");
      return false;
    }

    auto* outputBuffer = static_cast<uint8_t*>(malloc(chunkSize));
    if (!outputBuffer) {
      LOG_ERR("ZIP", "Failed to allocate memory for output buffer");
      free(fileReadBuffer);
      return false;
    }

    ZipInflateCtx ctx;
    ctx.file = &file;
    ctx.fileRemaining = deflatedDataSize;
    ctx.readBuf = fileReadBuffer;
    ctx.readBufSize = chunkSize;

    InflateStream inflate;
    if (!inflate.init(true)) {
      LOG_ERR("ZIP", "Failed to init inflate stream for %s", filename);
      free(outputBuffer);
      free(fileReadBuffer);
      return false;
    }
    inflate.setFill(zipFillCallback, &ctx);

    bool success = false;
    size_t totalProduced = 0;

    while (true) {
      size_t produced;
      const InflateStream::Status status = inflate.readAtMost(outputBuffer, chunkSize, &produced);

      totalProduced += produced;
      if (totalProduced > static_cast<size_t>(inflatedDataSize)) {
        LOG_ERR("ZIP", "Decompressed size exceeds expected (%zu > %zu)", totalProduced,
                static_cast<size_t>(inflatedDataSize));
        break;
      }

      if (produced > 0) {
        if (out.write(outputBuffer, produced) != produced) {
          if (allowEarlyStop) {
            success = true;  // sink has what it needs
          } else {
            LOG_ERR("ZIP", "Failed to write all output bytes to stream");
          }
          break;
        }
      }

      if (status == InflateStream::Status::Done) {
        if (totalProduced != static_cast<size_t>(inflatedDataSize)) {
          LOG_ERR("ZIP", "Decompressed size mismatch (expected %zu, got %zu)", static_cast<size_t>(inflatedDataSize),
                  totalProduced);
          break;
        }
        LOG_DBG("ZIP", "Decompressed %d bytes into %d bytes", deflatedDataSize, inflatedDataSize);
        success = true;
        break;
      }

      if (status == InflateStream::Status::Error) {
        LOG_ERR("ZIP", "Decompression failed");
        break;
      }
      // InflateStream::Status::Ok: output buffer full, continue
    }

    free(outputBuffer);
    free(fileReadBuffer);
    return success;  // inflate destructor frees the decompressor state + window
  }

  LOG_ERR("ZIP", "Unsupported compression method");
  return false;
}

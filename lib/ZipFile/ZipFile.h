#pragma once
#include <bobo/storage.h>

#include <deque>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <unordered_map>

class ZipFile {
 public:
  struct FileStatSlim {
    uint16_t method;             // Compression method
    uint32_t compressedSize;     // Compressed size
    uint32_t uncompressedSize;   // Uncompressed size
    uint32_t localHeaderOffset;  // Offset of local file header
  };

  struct ZipDetails {
    uint32_t centralDirOffset;
    uint16_t totalEntries;
    bool isSet;
  };

  // Target for batch uncompressed size lookup (sorted by hash, then len)
  struct SizeTarget {
    uint64_t hash;   // FNV-1a 64-bit hash of normalized path
    uint16_t len;    // Length of path for collision reduction
    uint16_t index;  // Caller's index (e.g. spine index)
  };

  // FNV-1a 64-bit hash computed from char buffer (no std::string allocation)
  static uint64_t fnvHash64(const char* s, size_t len) {
    uint64_t hash = 14695981039346656037ull;
    for (size_t i = 0; i < len; i++) {
      hash ^= static_cast<uint8_t>(s[i]);
      hash *= 1099511628211ull;
    }
    return hash;
  }

 private:
  const std::string& filePath;
  bobo::storage::File file;
  ZipDetails zipDetails = {0, 0, false};
  std::unordered_map<std::string, FileStatSlim> fileStatSlimCache;

  // Cursor for sequential central-dir scanning optimization
  uint32_t lastCentralDirPos = 0;
  bool lastCentralDirPosValid = false;
  // Reuse the lookup when extraction follows a size query for the same entry
  // while the archive stays open
  std::string lastLookupName;
  FileStatSlim lastLookup = {};
  bool lastLookupValid = false;

  bool loadFileStatSlim(const char* filename, FileStatSlim* fileStat);
  long getDataOffset(const FileStatSlim& fileStat);
  bool loadZipDetails();

 public:
  // Longest entry name listed (enumerate, preload). Lookups by name have no limit. Chinese file names
  // run past the former 255 bytes (85 hanzi), and such a chapter could not be found at all.
  static constexpr size_t MAX_ENTRY_NAME_BYTES = 1024;

  explicit ZipFile(const std::string& filePath) : filePath(filePath) {}
  ~ZipFile() = default;
  // Zip file can be opened and closed by hand in order to allow for quick calculation of inflated file size
  // It is NOT recommended to pre-open it for any kind of inflation due to memory constraints
  bool isOpen() const { return !!file; }
  bool open();
  bool close();
  bool loadAllFileStatSlims();
  bool getInflatedFileSize(const char* filename, size_t* size);
  // Batch lookup: scan ZIP central dir once and fill sizes for matching targets.
  // targets must be sorted by (hash, len). sizes[target.index] receives uncompressedSize.
  // Returns number of targets matched.
  int fillUncompressedSizes(std::deque<SizeTarget>& targets, std::deque<uint32_t>& sizes);
  // Due to the memory required to run each of these, it is recommended to not preopen the zip file for multiple
  // These functions will open and close the zip as needed
  uint8_t* readFileToMemory(const char* filename, size_t* size = nullptr, bool trailingNullByte = false);
  // allowEarlyStop: a short write from `out` is treated as the sink asking to
  // stop (returns true) instead of a write failure — used by header probes
  // that only need the first bytes of an entry.
  bool readFileToStream(const char* filename, Print& out, size_t chunkSize, bool allowEarlyStop = false);

  template <typename F>
  bool enumerateFilePaths(F&& callback) {
    if (!fileStatSlimCache.empty()) {
      for (const auto& entry : fileStatSlimCache) {
        callback(std::string_view{entry.first});
      }
      return true;
    }

    return enumerateFileEntries([&callback](std::string_view path, uint32_t, uint32_t) { callback(path); });
  }

  // Callback receives (path, crc32, compressedSize) for each central-directory
  // entry. Always scans the central directory: the slim-stat cache does not
  // hold CRCs.
  template <typename F>
  bool enumerateFileEntries(F&& callback) {
    const bool wasOpen = isOpen();
    if (!wasOpen && !open()) {
      return false;
    }

    if (!loadZipDetails()) {
      if (!wasOpen) {
        close();
      }
      return false;
    }

    // One 46-byte header read per entry (fields little-endian, read bytewise), then the name: into
    // the stack buffer, or a heap buffer for the rare long one.
    uint32_t entryStart = zipDetails.centralDirOffset;
    uint8_t header[46];
    char itemName[256];
    std::unique_ptr<char[]> longName;
    const auto le16 = [&header](const size_t at) { return static_cast<uint16_t>(header[at] | header[at + 1] << 8); };
    const auto le32 = [&le16](const size_t at) { return static_cast<uint32_t>(le16(at) | uint32_t{le16(at + 2)} << 16); };

    while (file.seek(entryStart) && file.read(header, sizeof(header)) == static_cast<int>(sizeof(header)) &&
           le32(0) == 0x02014b50) {
      const uint32_t crc32 = le32(16);
      const uint32_t compressedSize = le32(20);
      const uint16_t nameLen = le16(28);
      entryStart += sizeof(header) + nameLen + le16(30) + le16(32);

      char* name = itemName;
      if (nameLen >= sizeof(itemName)) {
        if (nameLen > MAX_ENTRY_NAME_BYTES) continue;
        if (!longName) longName.reset(new (std::nothrow) char[MAX_ENTRY_NAME_BYTES]);
        if (!longName) continue;
        name = longName.get();
      }
      if (file.read(name, nameLen) != static_cast<int>(nameLen)) break;
      callback(std::string_view{name, nameLen}, crc32, compressedSize);
    }

    if (!wasOpen) {
      close();
    }
    return true;
  }
};

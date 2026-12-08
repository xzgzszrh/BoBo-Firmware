#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "WeReadCrypto.h"

#include <bobo/storage_fwd.h>
class InflateStream;

namespace WeReadPrivateCache {
class Writer;
}

namespace WeReadArchive {

// Extractor for the archive `/book/chapterdownload` returns.
//
// That endpoint hands back one ZIP containing many chapters at once. Measured
// against a live account, fifty chapters of a book arrive as a single 280 KB
// response in about 0.2 s, where the per-chapter web endpoint needs fifty round
// trips plus a request per image. This is what makes opening a book feel
// instant on this hardware.
//
// The archive is not a plain ZIP:
//   - Every entry is PKWare ZipCrypto encrypted (local header flag bit 0), and
//     the password is not the user's: it arrives as the `encryptKey` response
//     header, AES-128-CBC encrypted under the account's vid
//     (see WeReadCrypto::decryptEncryptKey).
//   - Entries are deflate (method 8) or stored (method 0).
//   - Sizes live in the local headers, so entries can be walked forward without
//     reading the central directory.
//
// Extraction reads from a file rather than from the socket. That mirrors the
// reference Linux client, which also lands each batch on disk before unpacking
// it, and it is what the decompressor needs: InflateStream treats a fill
// callback returning zero as permanent end-of-input, so it cannot be driven
// from a push-style HTTP sink that runs dry between packets. Keeping the
// archive on the card also means a failed extraction can be retried without
// re-downloading.
class Extractor {
 public:
  Extractor();
  ~Extractor();
  // Decides what to do with an entry whose header has just been read. Fill
  // `destination` with the file to write and return true to extract it; return
  // false to skip the entry without decompressing it. `name` is the ZIP path,
  // e.g. "info.txt", "Text/chapter03.xhtml", "Images/note.png".
  using RouteFn = bool (*)(void* ctx, const char* name, uint32_t uncompressedSize, std::string& destination);

  // Reports an entry whose CRC verified and whose file is now in place.
  using EntryDoneFn = void (*)(void* ctx, const char* name, const std::string& destination);

  // Extracts `archivePath` in full. `password` is the already-decrypted
  // ZipCrypto password. Returns false when the archive is malformed or
  // unreadable; individual corrupt entries are dropped without failing the
  // whole archive (see entriesCorrupt()).
  bool extract(const std::string& archivePath, const char* password, RouteFn route, void* routeCtx,
               EntryDoneFn onEntry = nullptr);

  uint32_t entriesWritten() const { return entriesWritten_; }
  uint32_t entriesSkipped() const { return entriesSkipped_; }
  // Entries whose decompressed bytes did not match the header CRC. Such an
  // entry is discarded and extraction continues, so one bad chapter does not
  // cost the other forty-nine.
  uint32_t entriesCorrupt() const { return entriesCorrupt_; }

 private:
  struct Entry {
    char name[128];
    uint16_t method;
    uint16_t flags;
    uint32_t crc;
    uint32_t compressedSize;
    uint32_t uncompressedSize;
  };

  enum class Step : uint8_t { Entry, EndOfEntries, Error };

  Step readEntryHeader(Entry& entry);
  bool extractEntry(const Entry& entry, const std::string& destination);
  bool skipEntry(const Entry& entry);
  bool extractTar(bobo::storage::File& file, RouteFn route, void* context, EntryDoneFn onEntry);
  // Reads the next `len` bytes of the entry body and runs them through the
  // ZipCrypto keystream. Returns the byte count, which is short only at EOF.
  size_t readPlain(uint8_t* out, size_t len);
  static size_t fillTrampoline(void* ctx, const uint8_t** data);

  static constexpr size_t kStageBytes = 1024;

  bobo::storage::File* file_ = nullptr;
  std::unique_ptr<WeReadPrivateCache::Writer> privateOutput_;
  WeReadCrypto::ZipCryptoStream cipher_;
  // Compressed bytes still unread in the current entry. The inflate fill
  // callback uses this to tell "the entry ended" apart from "this packet ran
  // out", which is the distinction push-style feeding cannot express.
  uint64_t bodyRemaining_ = 0;
  uint8_t stage_[kStageBytes] = {};

  uint32_t entriesWritten_ = 0;
  uint32_t entriesSkipped_ = 0;
  uint32_t entriesCorrupt_ = 0;
};

// Raw CRC-32 (IEEE) table step over a buffer. `seed` continues a running value;
// a standalone checksum starts from 0xFFFFFFFF and is XORed with 0xFFFFFFFF at
// the end, which is the form ZIP headers store.
uint32_t crc32(const uint8_t* data, size_t len, uint32_t seed = 0xFFFFFFFFu);

}  // namespace WeReadArchive

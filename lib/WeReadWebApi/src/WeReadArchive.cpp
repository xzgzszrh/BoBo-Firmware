#include "WeReadArchive.h"

#include <bobo/storage.h>
#include <InflateStream.h>
#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <Memory.h>

#include <algorithm>
#include <cstring>

#include "WeReadArchiveTar.h"
#include "WeReadMultipart.h"
#include "WeReadPrivateCache.h"
#include "WeReadProtocol.h"
#include "WeReadStore.h"

namespace WeReadArchive {
namespace {

constexpr uint32_t kLocalFileSignature = 0x04034B50;   // "PK\3\4"
constexpr uint32_t kCentralDirSignature = 0x02014B50;  // "PK\1\2"
constexpr uint16_t kFlagEncrypted = 0x0001;
constexpr uint16_t kFlagDataDescriptor = 0x0008;
constexpr uint16_t kMethodStore = 0;
constexpr uint16_t kMethodDeflate = 8;
constexpr size_t kCryptHeaderBytes = 12;
constexpr size_t kLocalHeaderBytes = 30;
// A chapter's XHTML runs tens of KB. Anything past this is not something this
// firmware should be writing out of one archive entry.
constexpr uint32_t kMaxEntryBytes = 8u * 1024u * 1024u;
// WeReadProtocol::crc32Update is the bare table step, so this layer owns the
// standard CRC-32 pre-seed and final inversion.
constexpr uint32_t kCrcSeed = 0xFFFFFFFFu;

uint16_t readU16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

uint32_t readU32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

}  // namespace

Extractor::Extractor() = default;
Extractor::~Extractor() = default;

uint32_t crc32(const uint8_t* data, const size_t len, const uint32_t seed) {
  return WeReadProtocol::crc32Update(seed, data, len);
}

size_t Extractor::readPlain(uint8_t* out, const size_t len) {
  const size_t want = static_cast<size_t>(std::min<uint64_t>(len, bodyRemaining_));
  if (want == 0) return 0;
  const size_t got = file_->read(out, want);
  if (got == 0) return 0;
  cipher_.decryptBuffer(out, out, got);
  bodyRemaining_ -= got;
  return got;
}

size_t Extractor::fillTrampoline(void* ctx, const uint8_t** data) {
  auto* self = static_cast<Extractor*>(ctx);
  // Returning 0 tells InflateStream the input is permanently over, so it may
  // only happen once the entry's compressed bytes are genuinely exhausted --
  // never merely because the current read came up short.
  const size_t got = self->readPlain(self->stage_, kStageBytes);
  *data = self->stage_;
  return got;
}

Extractor::Step Extractor::readEntryHeader(Entry& entry) {
  uint8_t header[kLocalHeaderBytes];
  const size_t got = file_->read(header, sizeof(header));
  if (got < 4) {
    LOG_ERR("WRAR", "archive truncated before an entry header");
    return Step::Error;
  }
  const uint32_t signature = readU32(header);
  if (signature == kCentralDirSignature) {
    // Everything past the central directory is bookkeeping this reader never
    // needs: the entries are already on the card.
    return Step::EndOfEntries;
  }
  if (signature != kLocalFileSignature || got < kLocalHeaderBytes) {
    LOG_ERR("WRAR", "bad local header signature %08x", static_cast<unsigned>(signature));
    return Step::Error;
  }

  entry.flags = readU16(header + 6);
  entry.method = readU16(header + 8);
  entry.crc = readU32(header + 14);
  entry.compressedSize = readU32(header + 18);
  entry.uncompressedSize = readU32(header + 22);
  const uint16_t nameLength = readU16(header + 26);
  const uint16_t extraLength = readU16(header + 28);

  // Sizes in the local header are what make a forward-only walk possible. A
  // data descriptor means they are only known after the payload, which this
  // endpoint never uses -- refuse rather than guess where the entry ends.
  if ((entry.flags & kFlagDataDescriptor) != 0) {
    LOG_ERR("WRAR", "entry uses a data descriptor; cannot stream");
    return Step::Error;
  }
  if (entry.method != kMethodStore && entry.method != kMethodDeflate) {
    LOG_ERR("WRAR", "unsupported compression method %u", static_cast<unsigned>(entry.method));
    return Step::Error;
  }
  if (entry.uncompressedSize > kMaxEntryBytes || entry.compressedSize > kMaxEntryBytes) {
    LOG_ERR("WRAR", "entry too large: %u/%u", static_cast<unsigned>(entry.compressedSize),
            static_cast<unsigned>(entry.uncompressedSize));
    return Step::Error;
  }
  if (nameLength == 0 || nameLength >= sizeof(entry.name)) {
    LOG_ERR("WRAR", "entry name length %u out of range", static_cast<unsigned>(nameLength));
    return Step::Error;
  }
  if (file_->read(reinterpret_cast<uint8_t*>(entry.name), nameLength) != nameLength) {
    LOG_ERR("WRAR", "archive truncated inside an entry name");
    return Step::Error;
  }
  entry.name[nameLength] = '\0';
  if (extraLength > 0 && !file_->seek(file_->position() + extraLength)) {
    LOG_ERR("WRAR", "could not skip the extra field of %s", entry.name);
    return Step::Error;
  }

  const bool encrypted = (entry.flags & kFlagEncrypted) != 0;
  if (encrypted && entry.compressedSize < kCryptHeaderBytes) {
    LOG_ERR("WRAR", "encrypted entry %s is shorter than its preamble", entry.name);
    return Step::Error;
  }
  return Step::Entry;
}

bool Extractor::skipEntry(const Entry& entry) {
  ++entriesSkipped_;
  return file_->seek(file_->position() + entry.compressedSize);
}

bool Extractor::extractEntry(const Entry& entry, const std::string& destination) {
  bodyRemaining_ = entry.compressedSize;

  if ((entry.flags & kFlagEncrypted) != 0) {
    // The 12-byte preamble is discarded, but it must pass through the cipher:
    // running it is what advances the keys to the start of the real payload.
    uint8_t preamble[kCryptHeaderBytes];
    if (readPlain(preamble, sizeof(preamble)) != sizeof(preamble)) {
      LOG_ERR("WRAR", "archive truncated in the preamble of %s", entry.name);
      return false;
    }
  }

  const std::string partPath = destination + ".part";
  if (bobo::storage::exists(partPath.c_str())) bobo::storage::remove(partPath.c_str());

  uint32_t runningCrc = kCrcSeed;
  uint32_t written = 0;
  bool ok = true;
  {
    bobo::storage::File out;
    const bool encrypted = WeReadPrivateCache::privatePath(destination);
    if (encrypted && !privateOutput_) privateOutput_ = makeUniqueNoThrow<WeReadPrivateCache::Writer>();
    auto* protectedOut = privateOutput_.get();
    if (encrypted ? (!protectedOut || !protectedOut->begin(partPath, entry.uncompressedSize))
                  : !bobo::storage::openFileForWrite("WRAR", partPath, out)) {
      LOG_ERR("WRAR", "cannot open %s", partPath.c_str());
      return false;
    }

    const auto write = [&](const uint8_t* bytes, size_t size) {
      return encrypted ? protectedOut->write(bytes, size) : out.write(bytes, size);
    };
    if (entry.method == kMethodStore) {
      uint8_t buffer[kStageBytes];
      while (bodyRemaining_ > 0) {
        const size_t got = readPlain(buffer, sizeof(buffer));
        if (got == 0) {
          ok = false;
          break;
        }
        if (write(buffer, got) != got) {
          ok = false;
          break;
        }
        runningCrc = crc32(buffer, got, runningCrc);
        written += static_cast<uint32_t>(got);
      }
    } else {
      InflateStream inflate;
      // Streaming mode: the 32 KB window carries back-references across the
      // many reads a multi-KB chapter needs.
      if (!inflate.init(/*streaming=*/true)) {
        LOG_ERR("WRAR", "OOM: inflate window for %s", entry.name);
        ok = false;
      } else {
        inflate.setFill(fillTrampoline, this);
        uint8_t buffer[kStageBytes];
        while (written < entry.uncompressedSize) {
          size_t produced = 0;
          const auto status = inflate.readAtMost(buffer, sizeof(buffer), &produced);
          if (produced > 0) {
            if (write(buffer, produced) != produced) {
              ok = false;
              break;
            }
            runningCrc = crc32(buffer, produced, runningCrc);
            written += static_cast<uint32_t>(produced);
          }
          if (status == InflateStream::Status::Error) {
            LOG_ERR("WRAR", "inflate failed in %s", entry.name);
            ok = false;
            break;
          }
          if (status == InflateStream::Status::Done) break;
          if (produced == 0) break;
        }
      }
    }
    if (encrypted)
      ok = protectedOut->finish() && ok;
    else
      out.flush();
  }

  // Whatever the decompressor did or did not consume, the next entry starts
  // after this one's declared payload.
  if (bodyRemaining_ > 0 && !file_->seek(file_->position() + bodyRemaining_)) {
    LOG_ERR("WRAR", "could not realign after %s", entry.name);
    ok = false;
  }
  bodyRemaining_ = 0;

  const uint32_t finalCrc = runningCrc ^ kCrcSeed;
  if (!ok || finalCrc != entry.crc || written != entry.uncompressedSize) {
    // A CRC mismatch costs this one entry; the archive carries dozens of
    // independent chapters, so drop the bad file and keep going.
    LOG_ERR("WRAR", "entry %s corrupt: crc %08x/%08x size %u/%u", entry.name, static_cast<unsigned>(finalCrc),
            static_cast<unsigned>(entry.crc), static_cast<unsigned>(written),
            static_cast<unsigned>(entry.uncompressedSize));
    ++entriesCorrupt_;
    if (bobo::storage::exists(partPath.c_str())) bobo::storage::remove(partPath.c_str());
    return true;
  }

  if (!WeReadStore::atomicReplace(partPath, destination)) {
    LOG_ERR("WRAR", "could not publish %s", destination.c_str());
    if (bobo::storage::exists(partPath.c_str())) bobo::storage::remove(partPath.c_str());
    return false;
  }
  ++entriesWritten_;
  return true;
}

bool Extractor::extractTar(bobo::storage::File& file, RouteFn route, void* context, EntryDoneFn onEntry) {
  bool ended = false;
  while (file.available()) {
    if (file.read(stage_, 512) != 512) return false;
    TarEntry entry;
    if (!parseTarHeader(stage_, 512, entry)) return false;
    if (entry.end) {
      ended = true;
      break;
    }
    const uint64_t next = file.position() + ((uint64_t(entry.size) + 511) / 512) * 512;
    if (next > file.fileSize64()) return false;
    std::string destination;
    if (!entry.regular || !route(context, entry.name, entry.size, destination) || destination.empty()) {
      ++entriesSkipped_;
      if (!file.seek64(next)) return false;
      continue;
    }
    LOG_INF("WRAR", "TAR entry: %s bytes=%u", entry.name, entry.size);
    bobo::storage::File out;
    const bool encrypted = WeReadPrivateCache::privatePath(destination);
    const size_t nameLength = strlen(entry.name);
    const bool plainChapter = encrypted && nameLength >= 2 && !strcmp(entry.name + nameLength - 2, "_o");
    if (encrypted && !privateOutput_) privateOutput_ = makeUniqueNoThrow<WeReadPrivateCache::Writer>();
    const auto part = destination + ".part";
    bool ok = plainChapter ? WeReadMultipart::writePlainChapter(file, file.position(), entry.size, part)
              : encrypted  ? privateOutput_ && privateOutput_->begin(part, entry.size)
                           : bobo::storage::openFileForWrite("WRAR", part, out);
    uint32_t left = plainChapter ? 0 : entry.size;
    while (ok && left) {
      const size_t take = std::min<size_t>(left, sizeof(stage_));
      ok = file.read(stage_, take) == take &&
           (encrypted ? privateOutput_->write(stage_, take) : out.write(stage_, take)) == take;
      left -= take;
    }
    if (encrypted && !plainChapter && ok) ok = privateOutput_->finish();
    if (out.isOpen()) out.close();
    if (!ok || !WeReadStore::atomicReplace(part, destination)) {
      bobo::storage::remove(part.c_str());
      return false;
    }
    ++entriesWritten_;
    if (onEntry) onEntry(context, entry.name, destination);
    if (!file.seek64(next)) return false;
  }
  if (!ended || file.fileSize64() % 512) return false;
  while (file.available()) {
    const int got = file.read(stage_, sizeof(stage_));
    if (got <= 0) return false;
    for (int i = 0; i < got; ++i)
      if (stage_[i]) return false;
  }
  return true;
}

bool Extractor::extract(const std::string& archivePath, const char* password, const RouteFn route, void* routeCtx,
                        const EntryDoneFn onEntry) {
  entriesWritten_ = 0;
  entriesSkipped_ = 0;
  entriesCorrupt_ = 0;
  if (!route) return false;

  bobo::storage::File archive;
  if (!bobo::storage::openFileForRead("WRAR", archivePath, archive)) {
    LOG_ERR("WRAR", "cannot open archive %s", archivePath.c_str());
    return false;
  }
  file_ = &archive;
  if (!password || !password[0]) {
    const bool ok = extractTar(archive, route, routeCtx, onEntry);
    file_ = nullptr;
    return ok;
  }

  bool ok = true;
  while (true) {
    Entry entry{};
    const Step step = readEntryHeader(entry);
    if (step == Step::EndOfEntries) break;
    if (step == Step::Error) {
      ok = false;
      break;
    }

    // ZipCrypto restarts its key schedule at every entry, so a skipped entry
    // costs nothing but a seek.
    LOG_INF("WRAR", "archive entry: '%s' uncompressedSize=%u", entry.name,
            static_cast<unsigned>(entry.uncompressedSize));
    std::string destination;
    const bool wanted = route(routeCtx, entry.name, entry.uncompressedSize, destination) && !destination.empty();
    if (!wanted) {
      if (!skipEntry(entry)) {
        ok = false;
        break;
      }
      continue;
    }

    cipher_.init(password);
    const uint32_t before = entriesWritten_;
    if (!extractEntry(entry, destination)) {
      ok = false;
      break;
    }
    if (onEntry && entriesWritten_ > before) onEntry(routeCtx, entry.name, destination);
  }

  file_ = nullptr;
  archive.close();
  LOG_INF("WRAR", "extracted %s: written=%u skipped=%u corrupt=%u ok=%d", archivePath.c_str(),
          static_cast<unsigned>(entriesWritten_), static_cast<unsigned>(entriesSkipped_),
          static_cast<unsigned>(entriesCorrupt_), ok);
  return ok;
}

}  // namespace WeReadArchive

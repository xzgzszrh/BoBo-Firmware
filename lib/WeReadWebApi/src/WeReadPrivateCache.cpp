#include "WeReadPrivateCache.h"

#include <Memory.h>

#include <algorithm>
#include <cstring>

namespace WeReadPrivateCache {
namespace {
constexpr uint32_t MAGIC = 0x314F4242;
constexpr uint32_t MAX_BYTES = 8 * 1024 * 1024;
}  // namespace
// One bounded buffer per open stream amortizes byte parsing and SD mutex calls.
struct Buffer {
  uint8_t bytes[BLOCK_SIZE];
};
bool privatePath(const std::string& path) {
  const auto at = path.rfind(".bwc");
  return at != std::string::npos &&
         (at + 4 == path.size() || path.compare(at + 4, 5, ".part") == 0 || path.compare(at + 4, 7, ".native") == 0);
}
Reader::Reader() = default;
Reader::~Reader() = default;
bool Reader::open(const std::string& path) {
  close();
  if (!bobo::storage::openFileForRead("WRPR", path, file_)) return false;
  const auto length = file_.fileSize64();
  if (privatePath(path)) {
    if (file_.read(&header_, sizeof(header_)) != sizeof(header_) || header_.magic != MAGIC ||
        header_.bytes > MAX_BYTES || header_.check != ~header_.bytes || length != sizeof(Header) + header_.bytes) {
      close();
      return false;
    }
    payloadOffset_ = sizeof(Header);
  } else {
    if (length > MAX_BYTES) {
      close();
      return false;
    }
    header_.bytes = length;
  }
  buffer_ = makeUniqueNoThrow<Buffer>();
  if (!buffer_) {
    close();
    return false;
  }
  open_ = true;
  return true;
}
int Reader::read(void* buffer, size_t requested) {
  if (!open_ || failed_) return -1;
  auto* output = static_cast<uint8_t*>(buffer);
  const size_t wanted = std::min<size_t>(requested, header_.bytes - position_);
  size_t copied = 0;
  while (copied < wanted) {
    const uint32_t block = position_ / BLOCK_SIZE;
    const size_t bytes = std::min<size_t>(BLOCK_SIZE, header_.bytes - block * BLOCK_SIZE);
    if (loadedBlock_ != block) {
      if (!file_.seek(payloadOffset_ + block * BLOCK_SIZE) || file_.read(buffer_->bytes, bytes) != bytes) {
        failed_ = true;
        return -1;
      }
      loadedBlock_ = block;
    }
    const size_t start = position_ % BLOCK_SIZE;
    const size_t take = std::min(wanted - copied, bytes - start);
    memcpy(output + copied, buffer_->bytes + start, take);
    copied += take;
    position_ += take;
  }
  return copied;
}
int Reader::read() {
  uint8_t byte;
  return read(&byte, 1) == 1 ? byte : -1;
}
bool Reader::seek(uint32_t offset) {
  if (!isOpen() || offset > header_.bytes) return false;
  position_ = offset;
  return true;
}
uint32_t Reader::size() const { return open_ ? header_.bytes : 0; }
uint32_t Reader::position() const { return open_ ? position_ : 0; }
bool Reader::available() const { return isOpen() && position_ < header_.bytes; }
bool Reader::isOpen() const { return open_ && !failed_; }
void Reader::close() {
  if (file_.isOpen()) file_.close();
  buffer_.reset();
  header_ = {};
  position_ = payloadOffset_ = 0;
  loadedBlock_ = UINT32_MAX;
  open_ = failed_ = false;
}
Writer::Writer() = default;
Writer::~Writer() = default;
bool Writer::begin(const std::string& path, uint32_t bytes) {
  active_ = false;
  if (file_.isOpen()) file_.close();
  written_ = 0;
  buffered_ = 0;
  failed_ = false;
  header_ = {};
  header_.bytes = bytes;
  header_.check = ~bytes;
  if (bytes > MAX_BYTES) return false;
  if (!buffer_) buffer_ = makeUniqueNoThrow<Buffer>();
  if (!buffer_) return false;
  const auto slash = path.find_last_of('/');
  if (slash != std::string::npos && !bobo::storage::ensureDirectoryExists(path.substr(0, slash).c_str())) return false;
  active_ = bobo::storage::openFileForWrite("WRPR", path, file_) && file_.write(&header_, sizeof(header_)) == sizeof(header_);
  return active_;
}
bool Writer::writeBlock() {
  if (!buffered_) return true;
  if (file_.write(buffer_->bytes, buffered_) != buffered_) {
    failed_ = true;
    return false;
  }
  buffered_ = 0;
  return true;
}
size_t Writer::write(uint8_t byte) { return write(&byte, 1); }
size_t Writer::write(const uint8_t* bytes, size_t size) {
  if (!active_ || failed_ || size > header_.bytes - written_) return 0;
  size_t copied = 0;
  while (copied < size) {
    const size_t take = std::min(size - copied, BLOCK_SIZE - buffered_);
    memcpy(buffer_->bytes + buffered_, bytes + copied, take);
    buffered_ += take;
    copied += take;
    written_ += take;
    if (buffered_ == BLOCK_SIZE && !writeBlock()) return 0;
  }
  return copied;
}
bool Writer::finish() {
  const bool ok = active_ && !failed_ && written_ == header_.bytes && writeBlock() &&
                  file_.fileSize64() == sizeof(Header) + header_.bytes;
  if (file_.isOpen()) {
    file_.flush();
    file_.close();
  }
  active_ = false;
  return ok;
}
bool readToStream(const std::string& path, Print& out, bool allowEarlyStop) {
  auto input = makeUniqueNoThrow<Reader>();
  auto buffer = makeUniqueNoThrow<uint8_t[]>(BLOCK_SIZE);
  if (!input || !buffer || !input->open(path)) return false;
  while (input->available()) {
    const int got = input->read(buffer.get(), BLOCK_SIZE);
    if (got <= 0) return false;
    if (out.write(buffer.get(), got) != static_cast<size_t>(got)) return allowEarlyStop;
  }
  return true;
}
}  // namespace WeReadPrivateCache

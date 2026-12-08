#pragma once
#include <bobo/storage.h>
#include <bobo/text.h>

#include <cstdint>
#include <memory>
#include <string>

namespace WeReadPrivateCache {
constexpr size_t BLOCK_SIZE = 4096;
struct Header {
  uint32_t magic = 0x314F4242, bytes = 0, check = 0;
};
static_assert(sizeof(Header) == 12);
struct Buffer;
bool privatePath(const std::string& path);
// BoBo chapter/resource container. This is a storage format, not encryption.
class Reader {
 public:
  Reader();
  ~Reader();
  bool open(const std::string& path);
  int read(void* buffer, size_t size);
  int read();
  bool seek(uint32_t position);
  uint32_t size() const;
  uint32_t position() const;
  bool available() const;
  bool isOpen() const;
  explicit operator bool() const { return isOpen(); }
  void close();

 private:
  mutable bobo::storage::File file_;
  std::unique_ptr<Buffer> buffer_;
  Header header_;
  uint32_t position_ = 0, loadedBlock_ = UINT32_MAX;
  uint32_t payloadOffset_ = 0;
  bool open_ = false, failed_ = false;
};
class Writer final : public Print {
 public:
  Writer();
  ~Writer();
  bool begin(const std::string& path, uint32_t bytes);
  size_t write(uint8_t byte) override;
  size_t write(const uint8_t* data, size_t bytes) override;
  bool finish();

 private:
  bool writeBlock();
  bobo::storage::File file_;
  std::unique_ptr<Buffer> buffer_;
  Header header_;
  uint32_t written_ = 0;
  size_t buffered_ = 0;
  bool failed_ = false, active_ = false;
};
bool readToStream(const std::string& path, Print& out, bool allowEarlyStop = false);
}  // namespace WeReadPrivateCache

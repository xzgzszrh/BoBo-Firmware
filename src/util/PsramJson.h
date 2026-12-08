#pragma once

#include <ArduinoJson.h>
#include <bobo/mem.h>

// JsonDocument pools come from malloc, i.e. internal RAM for the small blocks
// ArduinoJson asks for. While a TLS session is open internal RAM is down to
// ~20 KB with a ~7 KB largest block, so a 60 KB skill response (reading stats
// with medals and book intros) failed to parse. Put document memory in PSRAM
// where there is one; boards without PSRAM fall back to the normal heap.
class PsramJsonAllocator final : public ArduinoJson::Allocator {
 public:
  void* allocate(size_t size) override {
    void* p = bobo::mem::alloc(size, bobo::mem::Psram | bobo::mem::Byte);
    return p ? p : malloc(size);
  }
  void deallocate(void* pointer) override { bobo::mem::free(pointer); }
  void* reallocate(void* pointer, size_t newSize) override {
    void* p = bobo::mem::realloc(pointer, newSize, bobo::mem::Psram | bobo::mem::Byte);
    return p ? p : realloc(pointer, newSize);
  }
};

inline ArduinoJson::Allocator* psramJson() {
  static PsramJsonAllocator allocator;
  return &allocator;
}

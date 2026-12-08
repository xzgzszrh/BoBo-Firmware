#pragma once

#include <bobo/mem.h>

#include <cstddef>
#include <cstdlib>
#include <string>

// Long-lived text kept out of internal RAM. malloc() serves anything under its
// PSRAM threshold (4 KB) from internal RAM, so thousands of short strings (a
// shelf of titles, a tool catalog) would fill and fragment the heap TLS needs.
// Falls back to the normal heap on boards without PSRAM.
namespace psram {

template <typename T>
struct Allocator {
  using value_type = T;
  Allocator() noexcept = default;
  template <typename U>
  Allocator(const Allocator<U>&) noexcept {}
  T* allocate(std::size_t n) {
    void* p = bobo::mem::alloc(n * sizeof(T), bobo::mem::Psram | bobo::mem::Byte);
    if (!p) p = malloc(n * sizeof(T));
    if (!p) std::abort();  // like operator new without exceptions
    return static_cast<T*>(p);
  }
  void deallocate(T* p, std::size_t) noexcept { bobo::mem::free(p); }
  template <typename U>
  bool operator==(const Allocator<U>&) const noexcept {
    return true;
  }
  template <typename U>
  bool operator!=(const Allocator<U>&) const noexcept {
    return false;
  }
};

using String = std::basic_string<char, std::char_traits<char>, Allocator<char>>;

}  // namespace psram

#pragma once
#include <cstddef>

namespace WeReadUi {
// Fallback page size; Discover passes the slot count its layout fits.
constexpr size_t kBooksPerPage = 4;
// False means the entire batch was displayed, including a short final page.
constexpr bool advanceBatchPage(size_t count, size_t& offset, size_t pageSize = kBooksPerPage) {
  if (pageSize == 0 || offset >= count || count - offset <= pageSize) return false;
  offset += pageSize;
  return true;
}
}  // namespace WeReadUi

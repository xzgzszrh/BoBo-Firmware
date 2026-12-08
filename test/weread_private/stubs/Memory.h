#pragma once
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
template <class T, class... A>
auto makeUniqueNoThrow(A&&... a) {
  if constexpr (std::is_array_v<T>)
    return std::unique_ptr<T>(new (std::nothrow) std::remove_extent_t<T>[(std::forward<A>(a), ...)]());
  else
    return std::unique_ptr<T>(new (std::nothrow) T(std::forward<A>(a)...));
}

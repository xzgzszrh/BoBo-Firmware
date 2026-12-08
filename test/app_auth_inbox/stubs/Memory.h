#pragma once
#include <memory>
#include <new>
#include <utility>
extern bool failAllocation;
template <typename T, typename... Args>
std::unique_ptr<T> makeUniqueNoThrow(Args&&... args) {
  if (failAllocation) {
    failAllocation = false;
    return {};
  }
  return std::unique_ptr<T>(new (std::nothrow) T(std::forward<Args>(args)...));
}

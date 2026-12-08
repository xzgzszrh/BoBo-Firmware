// bobo-hal host backend for <bobo/storage.h> (PC unit tests). The tests already fake the card with their own
// <HalStorage.h> stub (an in-memory card, fault injection) that defines HalFile and the `Storage` object -
// each stub only the members its code under test calls. So every function here forwards to `Storage`, as a
// template: a member is looked up only when a test actually calls it, and a stub needs nothing new. Types a
// stub defines are used as they are (File = HalFile); flags are the stub's O_* names.
#pragma once

#if __has_include(<HalStorage.h>)
#include <HalStorage.h>  // the test's stub; a test may instead define HalFile and Storage before this header
#endif

#include <cstdint>
#include <type_traits>
#include <utility>

// The stubs that need it define `enum class UsbDriveState { ... }` (underlying int); for the others this
// opaque declaration makes the name exist, so the alias below compiles everywhere.
enum class UsbDriveState;

namespace bobo::storage {

using UsbDriveState = ::UsbDriveState;
using ChangeFilter = bool (*)(const char* path);

namespace detail {
// `Storage` is the stub's object (or HalStorage::getInstance()); D only makes the call depend on a template
// parameter, so the member is checked when it is used.
template <class D>
inline auto& card() {
  return Storage;
}
}  // namespace detail

#define BOBO_STORAGE_HOST_FORWARD(name)                                         \
  template <class D = void, class... A>                                         \
  inline decltype(auto) name(A&&... a) {                                        \
    return detail::card<D>().name(std::forward<A>(a)...);                       \
  }
BOBO_STORAGE_HOST_FORWARD(begin)
BOBO_STORAGE_HOST_FORWARD(ready)
BOBO_STORAGE_HOST_FORWARD(prepareForDeepSleep)
BOBO_STORAGE_HOST_FORWARD(freeBytes)
BOBO_STORAGE_HOST_FORWARD(cardSectors)
BOBO_STORAGE_HOST_FORWARD(format)
BOBO_STORAGE_HOST_FORWARD(open)
BOBO_STORAGE_HOST_FORWARD(openFileForRead)
BOBO_STORAGE_HOST_FORWARD(openFileForWrite)
BOBO_STORAGE_HOST_FORWARD(exists)
BOBO_STORAGE_HOST_FORWARD(mkdir)
BOBO_STORAGE_HOST_FORWARD(remove)
BOBO_STORAGE_HOST_FORWARD(rename)
BOBO_STORAGE_HOST_FORWARD(replaceFile)
BOBO_STORAGE_HOST_FORWARD(rmdir)
BOBO_STORAGE_HOST_FORWARD(removeDir)
BOBO_STORAGE_HOST_FORWARD(ensureDirectoryExists)
BOBO_STORAGE_HOST_FORWARD(readFileToString)
BOBO_STORAGE_HOST_FORWARD(readFileToBuffer)
BOBO_STORAGE_HOST_FORWARD(readFile)
BOBO_STORAGE_HOST_FORWARD(writeFile)
BOBO_STORAGE_HOST_FORWARD(readFileToStream)
BOBO_STORAGE_HOST_FORWARD(listFiles)
BOBO_STORAGE_HOST_FORWARD(beginUsbDrive)
BOBO_STORAGE_HOST_FORWARD(disconnectUsbDriveHost)
BOBO_STORAGE_HOST_FORWARD(endUsbDrive)
BOBO_STORAGE_HOST_FORWARD(usbDriveState)
BOBO_STORAGE_HOST_FORWARD(usbDriveHostSuspended)
#undef BOBO_STORAGE_HOST_FORWARD

// Static members of the stub's HalStorage class.
template <class D = void>
inline uint32_t changeCount() {
  return std::remove_reference_t<decltype(detail::card<D>())>::changeCount();
}
template <class D = void>
inline void setChangeFilter(const ChangeFilter filter) {
  std::remove_reference_t<decltype(detail::card<D>())>::setChangeFilter(filter);
}

}  // namespace bobo::storage

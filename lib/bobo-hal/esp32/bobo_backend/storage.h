// bobo-hal ESP32 backend for <bobo/storage.h>: every function is the HalStorage call it stands for
// (lib/hal/HalStorage.cpp: SdFat through freeink-sdk's SDCardManager, the recursive storage lock, the change
// counter, the TinyUSB drive), always inlined, so a converted call site compiles to the call it replaced.
// File, OpenFlags, UsbDriveState and ChangeFilter are HalStorage's own types. Included at the end of
// <bobo/storage.h>.
#pragma once

#include <HalStorage.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

namespace bobo::storage {

using OpenFlags = ::oflag_t;
using UsbDriveState = ::UsbDriveState;
using ChangeFilter = ::HalStorage::ChangeFilter;

namespace detail {
BOBO_INLINE ::HalStorage& card() { return ::HalStorage::getInstance(); }
}  // namespace detail

// ---- the card -----------------------------------------------------------------------------------------
BOBO_INLINE bool begin() { return detail::card().begin(); }
BOBO_INLINE bool ready() { return detail::card().ready(); }
BOBO_INLINE void prepareForDeepSleep() { detail::card().prepareForDeepSleep(); }
BOBO_INLINE uint64_t freeBytes() { return detail::card().freeBytes(); }
BOBO_INLINE uint32_t cardSectors() { return detail::card().cardSectors(); }
BOBO_INLINE bool format(uint32_t expectSectors, Print* progress, uint32_t* sectors = nullptr) {
  return detail::card().format(expectSectors, progress, sectors);
}

// ---- files and directories ----------------------------------------------------------------------------
BOBO_INLINE File open(const char* path, const OpenFlags flags = O_RDONLY) { return detail::card().open(path, flags); }
BOBO_INLINE bool openFileForRead(const char* moduleName, const char* path, File& file) {
  return detail::card().openFileForRead(moduleName, path, file);
}
BOBO_INLINE bool openFileForRead(const char* moduleName, const std::string& path, File& file) {
  return detail::card().openFileForRead(moduleName, path, file);
}
BOBO_INLINE bool openFileForRead(const char* moduleName, const String& path, File& file) {
  return detail::card().openFileForRead(moduleName, path, file);
}
BOBO_INLINE bool openFileForWrite(const char* moduleName, const char* path, File& file) {
  return detail::card().openFileForWrite(moduleName, path, file);
}
BOBO_INLINE bool openFileForWrite(const char* moduleName, const std::string& path, File& file) {
  return detail::card().openFileForWrite(moduleName, path, file);
}
BOBO_INLINE bool openFileForWrite(const char* moduleName, const String& path, File& file) {
  return detail::card().openFileForWrite(moduleName, path, file);
}
BOBO_INLINE bool exists(const char* path) { return detail::card().exists(path); }
BOBO_INLINE bool mkdir(const char* path, const bool parents = true) { return detail::card().mkdir(path, parents); }
BOBO_INLINE bool remove(const char* path) { return detail::card().remove(path); }
BOBO_INLINE bool rename(const char* oldPath, const char* newPath) { return detail::card().rename(oldPath, newPath); }
BOBO_INLINE bool replaceFile(const char* tmpPath, const char* path) { return detail::card().replaceFile(tmpPath, path); }
BOBO_INLINE bool rmdir(const char* path) { return detail::card().rmdir(path); }
BOBO_INLINE bool removeDir(const char* path) { return detail::card().removeDir(path); }
BOBO_INLINE bool ensureDirectoryExists(const char* path) { return detail::card().ensureDirectoryExists(path); }

// ---- whole files --------------------------------------------------------------------------------------
BOBO_INLINE bool readFileToString(const char* moduleName, const std::string& path, size_t cap, std::string& out) {
  return detail::card().readFileToString(moduleName, path, cap, out);
}
BOBO_INLINE size_t readFileToBuffer(const char* path, char* buffer, size_t bufferSize, size_t maxBytes = 0) {
  return detail::card().readFileToBuffer(path, buffer, bufferSize, maxBytes);
}
// Arduino-typed (String / Print): ESP32 only until the Arduino types are gone.
BOBO_INLINE String readFile(const char* path) { return detail::card().readFile(path); }
BOBO_INLINE bool writeFile(const char* path, const String& content) { return detail::card().writeFile(path, content); }
BOBO_INLINE bool readFileToStream(const char* path, Print& out, size_t chunkSize = 256) {
  return detail::card().readFileToStream(path, out, chunkSize);
}
BOBO_INLINE std::vector<String> listFiles(const char* path = "/", int maxFiles = 200) {
  return detail::card().listFiles(path, maxFiles);
}

// ---- USB drive ----------------------------------------------------------------------------------------
BOBO_INLINE bool beginUsbDrive() { return detail::card().beginUsbDrive(); }
BOBO_INLINE bool disconnectUsbDriveHost() { return detail::card().disconnectUsbDriveHost(); }
BOBO_INLINE void endUsbDrive() { detail::card().endUsbDrive(); }
BOBO_INLINE UsbDriveState usbDriveState() { return detail::card().usbDriveState(); }
BOBO_INLINE bool usbDriveHostSuspended() { return detail::card().usbDriveHostSuspended(); }

// ---- change counter -----------------------------------------------------------------------------------
BOBO_INLINE uint32_t changeCount() { return ::HalStorage::changeCount(); }
BOBO_INLINE void setChangeFilter(const ChangeFilter filter) { ::HalStorage::setChangeFilter(filter); }

// ---- volumes: the card; ESP32 has no internal file system (its flash keeps only the NVS KV store) ------
BOBO_INLINE bool mounted(const Volume v) { return v == Volume::Card && ready(); }
BOBO_INLINE File open(const Volume v, const char* path, const OpenFlags flags = O_RDONLY) {
  return v == Volume::Card ? open(path, flags) : File();
}
BOBO_INLINE bool exists(const Volume v, const char* path) { return v == Volume::Card && exists(path); }
BOBO_INLINE bool mkdir(const Volume v, const char* path, const bool parents = true) {
  return v == Volume::Card && mkdir(path, parents);
}
BOBO_INLINE bool remove(const Volume v, const char* path) { return v == Volume::Card && remove(path); }
BOBO_INLINE bool rename(const Volume v, const char* oldPath, const char* newPath) {
  return v == Volume::Card && rename(oldPath, newPath);
}
BOBO_INLINE bool rmdir(const Volume v, const char* path) { return v == Volume::Card && rmdir(path); }

}  // namespace bobo::storage

// Compile-time proof that the types are HalStorage's own (no code or data is emitted).
static_assert(std::is_same_v<bobo::storage::File, HalFile>, "File is HalFile");
static_assert(std::is_same_v<bobo::storage::OpenFlags, oflag_t>, "OpenFlags is SdFat's oflag_t");
static_assert(std::is_same_v<decltype(bobo::storage::open("")), HalFile>, "open() returns HalFile by value");

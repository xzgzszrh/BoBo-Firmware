// bobo-hal: files and directories.
// The other half of storage, the small key-value store (ESP32 NVS / Preferences), is <bobo/kv.h>.
//
// Volumes
//   Card      the removable card (TF/SD, FAT/exFAT): books, caches, fonts, apps, the firmware's data
//             (lib/hal/SdPaths.h). Every path below without a Volume is a Card path, absolute from the
//             card's root ("/.crosspoint/...", "/Books/x.epub") - exactly the paths the firmware uses today.
//   Internal  the on-chip flash file system. ESP32: none (the 20 KiB "nvs" partition is the KV store, there
//             is no FS partition), so mounted(Internal) is false and every Internal call fails. SiFli: the
//             LittleFS on the 256 KiB "settings" partition.
//
// Types (from the backend, <bobo_backend/storage.h>):
//   File           move-only handle of an open file or directory; default-constructed = closed; closing
//                  happens in close() or the destructor. Members (the contract every backend implements):
//                    explicit-ish operator bool / isOpen()      open?
//                    int read(void* buf, size_t n)              bytes read, 0 at the end, <0 error
//                    int read()                                 one byte, -1 at the end
//                    size_t write(const void*|const uint8_t*, size_t n), size_t write(uint8_t)
//                    void flush(); bool close()                 close(): false if a write did not land
//                    size_t size(), fileSize(); uint64_t fileSize64(); size_t position(); int available()
//                    bool seek(size_t), seek64(uint64_t), seekSet(size_t), seekCur(int64_t)
//                    bool truncate(uint64_t length)
//                    size_t getName(char* name, size_t len)     the entry's name (not the path)
//                    uint32_t modificationTime()                FAT stamp: date << 16 | time; 0 = unknown
//                    bool rename(const char* newPath)           rename the open file (keeps it open)
//                    bool isDirectory(); File openNextFile(); void rewindDirectory()   directory walk
//                  ESP32: File is HalFile (lib/hal/HalStorage.h), which also derives from Arduino Print
//                  (print/println/printf, ArduinoJson serializeJson) - an Arduino dependency that a later cut
//                  removes; a SiFli File offers the members above.
//   OpenFlags      open() flags: the POSIX O_RDONLY, O_WRONLY, O_RDWR, O_CREAT, O_TRUNC, O_EXCL, O_APPEND of
//                  the platform's <fcntl.h>, untranslated (ESP32: SdFat's oflag_t, which takes newlib's
//                  values). Use only these names.
//   UsbDriveState  Unsupported, WaitingForHost, Connected, Ejected, Disconnected, IoError
//   ChangeFilter   bool (*)(const char* path): which changed paths changeCount() counts
//
// Functions (namespace bobo::storage; ESP32: the HalStorage method of the same name, always inlined)
//   card            begin(); ready(); prepareForDeepSleep(); freeBytes(); cardSectors();
//                   format(expectSectors, Print* progress, uint32_t* sectors = nullptr)
//   files           open(path, flags = O_RDONLY) -> File
//                   openFileForRead / openFileForWrite(moduleName, path, File& out) -> bool
//                     (path: const char*, std::string, or - ESP32 for now - Arduino String)
//                   exists, mkdir(path, parents = true), remove, rename(from, to), replaceFile(tmp, path),
//                   rmdir (empty directory), removeDir (directory tree), ensureDirectoryExists
//   whole files     readFileToString(moduleName, std::string path, cap, std::string& out);
//                   readFileToBuffer(path, buf, bufSize, maxBytes = 0)
//                   ESP32 only for now (Arduino types): readFile -> String, writeFile(path, String),
//                   readFileToStream(path, Print&, chunk = 256), listFiles -> std::vector<String>
//   USB drive       beginUsbDrive, disconnectUsbDriveHost, endUsbDrive, usbDriveState, usbDriveHostSuspended
//                   (the card handed to the USB host as a mass-storage device; the caller reboots after)
//   change counter  changeCount(), setChangeFilter(ChangeFilter)
//   volumes         mounted(Volume); open/exists/mkdir/remove/rename/rmdir with a leading Volume argument
//
// Semantics every backend keeps (the ESP32 ones, lib/hal/HalStorage.cpp):
//   - Thread safety: one recursive lock serializes every call and every File member except the lock-free
//     size()/fileSize()/fileSize64()/isDirectory()/isOpen(); a File's destructor closes it under the lock.
//     After an unlock the holder yields when another task waits (the lock is not FIFO-fair otherwise).
//   - changeCount() rises once a change to the card has completed and still under the lock (write, truncate,
//     close of a written file, remove, rename, replaceFile, rmdir, removeDir, the end of a USB drive session,
//     format); reads never move it.
//   - rename() never replaces an existing destination; replaceFile() does (FAT: remove, then rename).
//   - mkdir(path, true) creates missing parents; ensureDirectoryExists() succeeds if it already exists.
// The wrappers add no allocation, copy or lock of their own.
#pragma once

#include <bobo/hal.h>
#include <bobo/storage_fwd.h>

#include <cstddef>
#include <cstdint>

namespace bobo::storage {

enum class Volume : uint8_t { Card = 0, Internal = 1 };

}  // namespace bobo::storage

#include <bobo_backend/storage.h>

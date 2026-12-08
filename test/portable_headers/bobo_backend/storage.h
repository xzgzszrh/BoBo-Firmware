#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
namespace bobo::storage {
class File { public: explicit operator bool() const { return false; } int read(void*, size_t) { return 0; } int read() { return -1; } size_t write(const void*, size_t n) { return n; } size_t write(const uint8_t*, size_t n) { return n; } size_t write(uint8_t) { return 1; } bool close() { return true; } size_t size() { return 0; } size_t fileSize() { return 0; } uint64_t fileSize64() { return 0; } size_t position() const { return 0; } int available() const { return 0; } bool seek(size_t) { return true; } bool seekSet(size_t) { return true; } bool seekCur(int64_t) { return true; } bool isDirectory() const { return false; } bool getName(char* n, size_t) { if (n) *n = 0; return false; } bool isOpen() const { return false; } File openNextFile() { return {}; } };
using OpenFlags = int;
bool exists(const char*); File open(const char*, int = 0); bool openFileForRead(const char*, const char*, File&); bool openFileForRead(const char*, const std::string&, File&); bool openFileForWrite(const char*, const char*, File&); bool openFileForWrite(const char*, const std::string&, File&); bool remove(const char*); bool mkdir(const char*, bool = true); bool ensureDirectoryExists(const char*); bool rename(const char*, const char*);
}

#pragma once
#include <WeReadStore.h>

#include <atomic>
#include <cstdint>
#include <string>

namespace WeReadNativeRead {
struct Position {
  uint32_t chapterUid = 0, chapterIndex = 0, chapterOffset = 0;
  uint32_t percent = 0;
};
struct Remote {
  Position position;
  uint32_t readingSeconds = 0, updatedAt = 0;
};
enum class Result { Ok, Network, Authentication, Rejected, InvalidResponse, NoMemory, UnsupportedApi };
bool cachedProfile(std::string& nickname, std::string& avatar);
Result renewStoredSession();
Result completeWebLogin(const WeReadStore::Session& web, const char* code);
Result fetch(const char* bookId, Remote& out, const char* expectedOwner = nullptr);
void inspectProgress(const char* bookId);
Result addToShelf(const char* bookId, const std::atomic<bool>* cancelled = nullptr);
Result report(const char* bookId, const Position& position, uint32_t readingSeconds,
              const char* expectedOwner = nullptr);
}  // namespace WeReadNativeRead

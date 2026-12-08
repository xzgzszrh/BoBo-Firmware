#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// Offline, visible-page thumbnails. No renderer, Wi-Fi, or WeRead session.
namespace covers {
struct Request {
  std::string bookPath;
  int width, height;  // actual slot size in pixels (1..512)
};

namespace CoverJobs {
constexpr size_t kMaxRequests = 12;  // one visible page, never the whole library
// Destination/lookup key for a sized 1-bit BMP; lives in the book cache so
// removing or moving a book also removes/moves all its thumbnail variants.
// Returns empty for an invalid request. Does not probe or create files.
std::string pathFor(const Request& request);
// Lookup only: sized hit, else a valid legacy thumbnail, else empty.
std::string cachedPath(const Request& request);
// Call on the UI thread, outside draw(). Copies the page (duplicates OK).
// Returns a nonzero token, or 0 if busy/invalid/unable to start. One decoder.
uint32_t start(const Request* requests, size_t count);
// UI-thread only. True just once per caller token when the batch has ended
// (including partial success/cancel); clears token. Re-probe visible paths and
// redraw once. A superseded token also completes; never consumes another job.
bool poll(uint32_t& token);
void cancel(uint32_t token);
}  // namespace CoverJobs
}  // namespace covers

#pragma once

#include <atomic>

#include "CoverJobs.h"

// Worker-side only; all callers use the same serialized LocalCovers worker.
// No UI, HTTP, Wi-Fi lease, retry loop, or full-book read.
namespace covers {
bool validRequest(const Request& req);
bool buildLocal(const Request& req, const std::string& destination, const std::atomic<bool>& cancel);
}  // namespace covers

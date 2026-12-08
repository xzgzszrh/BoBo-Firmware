#pragma once

#include <atomic>
#include <string>

namespace ui::CoverService {
// Download into a caller-owned cache directory. No account or shelf lookup.
bool downloadImage(const std::string& bookDir, const std::string& url, bool requireSource = false,
                   const std::atomic<bool>* cancelled = nullptr, bool refresh = false);
}  // namespace ui::CoverService

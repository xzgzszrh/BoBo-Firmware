#pragma once

#include <string>
#include <string_view>

namespace reading::wereadExport {
bool bookId(std::string_view id);
bool legacyPath(const std::string& path, const std::string& id);
// A read error returns false. A readable non-export returns true with an empty id.
bool generatedLegacyId(const std::string& path, std::string& id);
}  // namespace reading::wereadExport

#pragma once

#include <string>

namespace apps {
int compareVersions(const char* a, const char* b);
bool installedAtLeast(const std::string& installed, const std::string& target);
}  // namespace apps

#include "AppVersion.h"

#include <cstdlib>
#include <cstring>

namespace apps {
int compareVersions(const char* a, const char* b) {
  a = a ? a : "";
  b = b ? b : "";
  while (*a || *b) {
    char* endA = nullptr;
    char* endB = nullptr;
    const unsigned long na = strtoul(a, &endA, 10);
    const unsigned long nb = strtoul(b, &endB, 10);
    if (endA == a || endB == b) return strcmp(a, b);  // not numeric: plain text order
    if (na != nb) return na < nb ? -1 : 1;
    a = *endA == '.' ? endA + 1 : endA;
    b = *endB == '.' ? endB + 1 : endB;
    if ((*a && !(*a >= '0' && *a <= '9')) || (*b && !(*b >= '0' && *b <= '9'))) return strcmp(a, b);
  }
  return 0;
}

bool installedAtLeast(const std::string& installed, const std::string& target) {
  return !installed.empty() && !target.empty() && compareVersions(installed.c_str(), target.c_str()) >= 0;
}
}  // namespace apps

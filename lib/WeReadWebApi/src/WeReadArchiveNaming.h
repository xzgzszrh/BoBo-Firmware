#pragma once
#include <strings.h>

#include <cstdint>
#include <cstdlib>
namespace WeReadArchiveNaming {
// Rank stable chapter UIDs above ordinals across the entire batch.
inline int entryRank(const char* base, const char* chapterUid, uint32_t chapterIdx) {
  const char* number = base;
  if (!strncasecmp(number, "chapter", 7))
    number += 7;
  else if (!strncasecmp(number, "ch", 2))
    number += 2;
  else if (*number == 'c' || *number == 'C')
    ++number;
  char* suffix = nullptr;
  const unsigned long value = strtoul(number, &suffix, 10);
  if (suffix == number || (strcasecmp(suffix, ".xhtml") && strcasecmp(suffix, ".html"))) return 0;
  char* uidEnd = nullptr;
  const unsigned long uid = strtoul(chapterUid, &uidEnd, 10);
  if (uidEnd != chapterUid && !*uidEnd && value == uid) return 2;
  return value == chapterIdx ? 1 : 0;
}

}  // namespace WeReadArchiveNaming

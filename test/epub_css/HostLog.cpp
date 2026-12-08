#include <cstdarg>
#include <cstdio>

// The firmware's logger, to stderr.
void logPrintf(const char* level, const char* origin, const char* format, ...) {
  std::fprintf(stderr, "[%s] [%s] ", level, origin);
  va_list args;
  va_start(args, format);
  std::vfprintf(stderr, format, args);
  va_end(args);
}

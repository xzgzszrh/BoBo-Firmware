#include <cassert>
#include <cstdint>
#include <iostream>

#include "src/activities/weread/WeReadReadingTimePolicy.h"

using namespace WeReadReadingTimePolicy;

static_assert(!transportAvailable());
static_assert(allowsReport(0));
static_assert(!allowsReport(1));
static_assert(!allowsReport(300));
static_assert(!allowsReport(UINT32_MAX));

int main() {
  assert(!transportAvailable());
  assert(allowsReport(0));
  const uint32_t blocked[] = {1, 15, 60, 299, 300, 301, UINT32_MAX};
  for (const auto seconds : blocked) assert(!allowsReport(seconds));
  std::cout << "Unavailable reading-time transport rejects duration and preserves position-only reports\n";
}

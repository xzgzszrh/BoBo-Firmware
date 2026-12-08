// Board tag host test: a board accepts its own image and an untagged
// one and rejects every other board's - the SiFli SF32LB57 image carries its own name although it builds with
// FREEINK_DEVICE_METALIO_EINK4PLUS. src/network/FirmwareBoardTag.cpp compiled per board (test/board_tag_host/run.sh).
#include <cstdio>
#include <cstring>
#include <string>

#include "network/FirmwareBoardTag.h"

#ifndef EXPECT_NAME
#error "EXPECT_NAME (the board name this build must carry)"
#endif

namespace {
int failures = 0;

void check(bool ok, const std::string& what) {
  if (!ok) {
    std::printf("FAIL %s\n", what.c_str());
    ++failures;
  }
}

// Fed in 3-byte pieces, so a tag split across reads is covered too.
bool rejects(const std::string& image) {
  board_tag::Scanner scanner;
  for (size_t i = 0; i < image.size(); i += 3) {
    const size_t n = image.size() - i < 3 ? image.size() - i : 3;
    scanner.feed(reinterpret_cast<const uint8_t*>(image.data()) + i, n);
  }
  return scanner.mismatch();
}
}  // namespace

int main() {
  const std::string own(board_tag::boardName(), board_tag::boardNameLen());
  check(own == EXPECT_NAME, "board name " + own + ", expected " EXPECT_NAME);
  check(!rejects("an image without any tag"), "an untagged image is accepted");
  for (const char* board : {"metalio_eink4", "metalio_eink4plus", "sifli_gyd7n6"}) {
    const std::string image = std::string("code ... CROSSPOINT-BOARD-V1:") + board + "; ... data";
    if (own == board)
      check(!rejects(image), own + " accepts its own image");
    else
      check(rejects(image), own + " rejects the " + board + " image");
  }
  std::printf("board_tag_host %s: %d failure(s)\n", own.c_str(), failures);
  return failures ? 1 : 0;
}

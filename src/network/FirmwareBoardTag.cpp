#include "FirmwareBoardTag.h"

#include <BoardConfig.h>

#include <cstring>

// The board name derives from the FREEINK_DEVICE_* build flags so every env
// is tagged automatically.
// SiFli SF32LB57 (gyd7n6) has its own name although it builds with FREEINK_DEVICE_METALIO_EINK4PLUS for the UI
// density: neither board then accepts the other's image (the update checks reject a tag naming another
// board, FirmwareFlasher / OtaUpdater).
#if defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI
#define CROSSPOINT_BOARD_NAME "sifli_gyd7n6"
#elif FREEINK_DEVICE_METALIO_EINK4PLUS
#define CROSSPOINT_BOARD_NAME "metalio_eink4plus"
#elif FREEINK_DEVICE_METALIO_EINK4
#define CROSSPOINT_BOARD_NAME "metalio_eink4"
#elif FREEINK_DEVICE_JIANSHU_Y1
#define CROSSPOINT_BOARD_NAME "jianshu_y1"
#elif FREEINK_DEVICE_E39P1
#define CROSSPOINT_BOARD_NAME "e39p1"
#elif FREEINK_DEVICE_E39P1_42
#define CROSSPOINT_BOARD_NAME "e39p1_42"
#else
#error "FirmwareBoardTag: no FREEINK_DEVICE_* flag set; cannot derive board name"
#endif

namespace board_tag {

namespace {
// The magic's first character must not recur inside it — the scanner restarts
// a failed match with a single-byte lookback, which is only exact then.
constexpr size_t MAGIC_LEN = sizeof("CROSSPOINT-BOARD-V1:") - 1;
}  // namespace

const char TAG[] = "CROSSPOINT-BOARD-V1:" CROSSPOINT_BOARD_NAME ";";

const char* boardName() { return TAG + MAGIC_LEN; }
size_t boardNameLen() { return sizeof(TAG) - 1 - MAGIC_LEN - 1; }  // strip magic and ';'

void Scanner::feed(const uint8_t* data, size_t len) {
  if (mismatchFound) return;
  for (size_t i = 0; i < len; i++) {
    const char c = static_cast<char>(data[i]);
    if (capturing) {
      if (c == ';') {
        capturing = false;
        captured[nameLen] = '\0';
        if (nameLen != boardNameLen() || memcmp(captured, boardName(), nameLen) != 0) {
          mismatchFound = true;
          return;
        }
      } else if (nameLen < MAX_NAME && c > 0x20 && c < 0x7F) {
        captured[nameLen++] = c;
      } else {
        // Overlong or non-printable: a chance byte-collision, not a real tag.
        capturing = false;
      }
      continue;
    }
    if (c == TAG[magicMatched]) {
      if (++magicMatched == MAGIC_LEN) {
        magicMatched = 0;
        capturing = true;
        nameLen = 0;
      }
    } else {
      magicMatched = (c == TAG[0]) ? 1 : 0;
    }
  }
}

}  // namespace board_tag

#include "QrUtils.h"

#include <Utf8.h>
#include <qrcode.h>

#include <algorithm>
#include <memory>

#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <string>

void QrUtils::drawQrCode(const GfxRenderer& renderer, const Rect& bounds, const std::string& textPayload) {
  // Max byte capacities for QR versions 1..40 in 8-bit byte mode with ECC_MEDIUM
  static constexpr uint16_t MAX_BYTES_ECC_M[40] = {
      14, 26, 42, 62, 84, 106, 122, 152, 180, 213,
      251, 287, 331, 362, 412, 450, 504, 560, 624, 666,
      711, 779, 857, 911, 997, 1059, 1125, 1190, 1264, 1370,
      1452, 1538, 1628, 1722, 1809, 1911, 1989, 2099, 2213, 2331
  };
  static constexpr size_t MAX_QR_CAPACITY = 2331;

  // Clear entire bounding box with solid white first
  renderer.fillRect(bounds.x, bounds.y, bounds.width, bounds.height, false);

  size_t len = textPayload.length();
  std::string truncated;
  const char* payload = textPayload.c_str();
  if (len > MAX_QR_CAPACITY) {
    len = utf8SafeTruncateBuffer(textPayload.c_str(), static_cast<int>(MAX_QR_CAPACITY));
    truncated = textPayload.substr(0, len);
    payload = truncated.c_str();
  }

  // Find minimal version that can hold this length in byte mode
  int version = 40;
  for (int v = 1; v <= 40; ++v) {
    if (MAX_BYTES_ECC_M[v - 1] >= len) {
      version = v;
      break;
    }
  }

  uint32_t bufferSize = qrcode_getBufferSize(version);
  auto qrcodeBytes = std::make_unique<uint8_t[]>(bufferSize);

  QRCode qrcode;
  // Initialize QR code with ECC_MEDIUM (15% error recovery)
  int8_t res = qrcode_initText(&qrcode, qrcodeBytes.get(), version, ECC_MEDIUM, payload);

  if (res == 0) {
    const int maxDim = std::min(bounds.width, bounds.height);

    // Standard QR requires a quiet zone (white margin) around all sides (min 4 modules per ISO/IEC 18004)
    constexpr int quietZoneModules = 4;
    const int totalModules = qrcode.size + quietZoneModules * 2;

    int px = maxDim / totalModules;
    if (px < 1) px = 1;

    const int qrWithMargin = totalModules * px;
    const int xOff = bounds.x + (bounds.width - qrWithMargin) / 2;
    const int yOff = bounds.y + (bounds.height - qrWithMargin) / 2;

    // 1. Draw solid white background including quiet zone
    renderer.fillRect(xOff, yOff, qrWithMargin, qrWithMargin, false);

    // 2. Draw black modules
    const int startX = xOff + quietZoneModules * px;
    const int startY = yOff + quietZoneModules * px;
    for (uint8_t cy = 0; cy < qrcode.size; cy++) {
      for (uint8_t cx = 0; cx < qrcode.size; cx++) {
        if (qrcode_getModule(&qrcode, cx, cy)) {
          renderer.fillRect(startX + px * cx, startY + px * cy, px, px, true);
        }
      }
    }
  } else {
    LOG_ERR("QR", "Failed to initialize QR Code: len=%zu, version=%d, res=%d", len, version, res);
  }
}


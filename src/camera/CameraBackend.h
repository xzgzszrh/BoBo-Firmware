#pragma once

#include <sdkconfig.h>

#include <cstdint>
#include <vector>

#include "Camera.h"

// The seam between Camera.cpp (NVS flag, log, test mode) and one board's camera
// driver. A backend implements the two functions below; the 3.97" one is
// UvcCamera.cpp. A 4.7" Plus backend (GC2145 on the DVP port) would be a second
// file compiled for FREEINK_DEVICE_METALIO_EINK4PLUS.
#if FREEINK_DEVICE_METALIO_EINK4 && CONFIG_IDF_TARGET_ESP32S3
#define CAMERA_UVC_BACKEND 1
#else
#define CAMERA_UVC_BACKEND 0
#endif

namespace camera {

// One line for /.bobo/camera.log (and the serial log), printf style.
void log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

namespace backend {

// This board can carry a camera at all.
bool supported();
// One session: power the camera, wait for it, and with `jpeg` grab one frame;
// then release everything it touched before returning. True when a camera
// answered (and, with `jpeg`, a frame was copied). `shot` gets the mode used.
bool run(std::vector<uint8_t>* jpeg, Shot& shot);
// Debugging (CAM:MODE:<width>): the smallest MJPEG mode of at least <width> x <width>*3/4 pixels;
// 0 = the default (320x240).
void setPreferredWidth(uint16_t width);

// The live view: liveBegin() is run()'s bring-up with the stream left running
// (`shot` gets the mode); liveSeq() numbers the newest frame (0: none yet);
// liveFrame() copies it (with the standard Huffman tables) when its number is not
// `seq`, which it then becomes; liveTake() copies the newest one that is not flat
// (it waits while auto exposure settles); liveEnd() is run()'s teardown.
bool liveBegin(Shot& shot);
uint32_t liveSeq();
bool liveFrame(std::vector<uint8_t>& jpeg, uint32_t& seq);
bool liveTake(std::vector<uint8_t>& jpeg);
void liveEnd(Shot& shot);

}  // namespace backend
}  // namespace camera

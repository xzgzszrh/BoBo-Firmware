#pragma once

#include <SdPaths.h>

#include <cstdint>
#include <vector>

// The optional camera for 闪念胶囊 and 瞬间 photos. Only some units carry one: the
// 3.97" Metalio E-Ink 4 can have a USB UVC camera behind its only USB port
// (UvcCamera.cpp); boards without a backend never report one. Main loop only,
// except liveFrame() (any task: the photo page's render).
namespace camera {

struct Shot {
  uint16_t width = 0;   // the MJPEG mode the frame came in
  uint16_t height = 0;
  uint32_t ms = 0;      // the whole session, power-up to the USB port restored
};

// CAM:SHOT's picture: what CAM:FAKE (and MOMENTS:FAKE) use instead of the camera.
constexpr const char* kTestJpeg = sdpaths::kCameraTestJpeg;

// The unit has a camera: what the last probe stored in NVS (false while unknown).
bool present();
// Looks for the camera now and stores the answer. Blocks for up to ~12 s; on the
// 3.97" the console (USB-Serial-JTAG) is gone meanwhile.
bool probe();
// probe() once on a unit where the answer is unknown, and only on battery: never
// while a PC holds the console.
void probeIfUnknown();
// One still JPEG into `jpeg` (PSRAM): the smallest MJPEG mode of at least
// 320x240, the first frame that is not flat after a 1.5 s warm-up (by 4 s the
// largest one). Blocks ~5-12 s; refused while the USB drive runs. docs/camera.md.
bool capture(std::vector<uint8_t>& jpeg, Shot* shot = nullptr);
// A probe or capture is running.
bool busy();
// Test mode (CAM:FAKE): present() is true and capture() returns
// /.bobo/camera-test.jpg without touching the hardware. Not saved.
void setFake(bool on);

// The live view (the photo page's viewfinder). liveStart() powers the camera and
// starts its stream (blocks ~1-3 s; on the 3.97" the console is gone until
// liveStop(), as during capture()). The newest frame is then always at hand:
// liveSeq() numbers it (0 = none yet), liveFrame() copies it when its number is
// not `seq` (which it then becomes). liveShot() copies the newest frame that is
// not flat as the photo (it waits while auto exposure settles). liveStop() ends
// the session; sleep and power-off call it too. With CAM:FAKE camera-test.jpg
// stands in, as a new frame every second.
bool liveStart(Shot* shot = nullptr);
bool live();
uint32_t liveSeq();
bool liveFrame(std::vector<uint8_t>& jpeg, uint32_t& seq);
bool liveShot(std::vector<uint8_t>& jpeg, Shot* shot = nullptr);
void liveStop();

// CAM:PROBE | CAM:SHOT | CAM:LOG | CAM:MODE:<width> | CAM:FAKE:on|off | CAM:LIVE:<ms> (the text
// after "CAM:"). CAM:LIVE streams for <ms> without the page, takes a shot (saved as
// camera-test.jpg, like CAM:SHOT) and reports how many frames came.
void serialCommand(const char* arg);

}  // namespace camera

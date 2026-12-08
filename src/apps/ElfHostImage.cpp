// Images for ELF apps (bobo_image_*, app-sdk/include/bobo_app.h). JPEG and PNG
// go through the firmware's cover converters (the 1-bit Atkinson variants the
// home screen's covers use, or the 2-bit ones for BOBO_IMAGE_GRAY) into a BMP,
// which GfxRenderer::drawBitmap blits. The converters run on a worker task
// with a 16 KB PSRAM stack: the PNG decoder keeps ~5 KB of state on the
// stack, more than the app task's 12 KB leaves room for.
//
// Gray images: a frame draws them in black (the B/W base of the grayscale
// pipeline); at bobo_refresh the host runs the reader's image-page sequence
// (base refresh, LSB/MSB planes of just those images, the gray waveform,
// B/W buffer restored as the panel's differential baseline). Later FAST
// frames that leave them in place do not touch those pixels, so they stay gray.
#include <Arduino.h>
#include <Bitmap.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <bobo/storage.h>
#include <JpegToBmpConverter.h>
#include <Logging.h>
#include <Memory.h>
#include <PngToBmpConverter.h>
#include <bobo/mem.h>
#include <bobo/os.h>

#include <algorithm>
#include <vector>

#include "ElfHost.h"
#include "ai/PsramTask.h"
#include <bobo/time.h>
namespace apps::elfhost {
namespace {

enum class Kind : uint8_t { None, Jpeg, Png, Bmp };
constexpr int kMaxSide = 1024;
constexpr size_t kMaxSourceBytes = 8 * 1024 * 1024;

voice::PsramTask worker{16 * 1024};  // SD card and the converters only, no flash access
bobo::os::SemaphoreHandle workerDone = nullptr;

struct Job {
  bool (*run)(void*);
  void* arg;
  bool result;
};

void workerMain(void* arg) {
  auto* job = static_cast<Job*>(arg);
  job->result = job->run(job->arg);
  bobo::os::sem_give(workerDone);
  voice::PsramTask::finish();
}

// Runs `fn` on the worker and waits for it (inline when the worker cannot start).
template <typename F>
bool onWorker(F& fn) {
  Job job{[](void* a) -> bool { return (*static_cast<F*>(a))(); }, &fn, false};
  if (!workerDone) workerDone = bobo::os::sem_create_binary();
  if (!workerDone || !worker.start(&workerMain, "elf_image", &job, 1, bobo::os::Core::App)) return fn();
  bobo::os::sem_take(workerDone, bobo::os::kForever);
  return job.result;
}

// A gray image as drawn: the BMP, where, and the clip of its box.
struct GrayItem {
  std::string path;
  int x, y, w, h;
  int cx, cy, cw, ch;
  bool operator==(const GrayItem& o) const {
    return path == o.path && x == o.x && y == o.y && w == o.w && h == o.h && cx == o.cx && cy == o.cy &&
           cw == o.cw && ch == o.ch;
  }
};
std::vector<GrayItem> frameGray;  // drawn since the last refresh
std::vector<GrayItem> panelGray;  // shown in gray on the panel now
bool frameCleared = false;

bool contains(const std::vector<GrayItem>& v, const GrayItem& item) {
  return std::find(v.begin(), v.end(), item) != v.end();
}

bool grayUsable(const GfxRenderer& r) {
  const auto caps = r.grayscaleCapabilities(HalDisplay::GrayscaleMode::Overlay);
  return caps.supported() && caps.base == HalDisplay::GrayscaleBase::Separate && !display.isInverted();
}

Kind sniff(bobo::storage::File& file) {
  uint8_t m[8] = {};
  file.seek(0);
  const int n = file.read(m, sizeof(m));
  file.seek(0);
  if (n >= 3 && m[0] == 0xFF && m[1] == 0xD8 && m[2] == 0xFF) return Kind::Jpeg;
  if (n >= 8 && m[0] == 0x89 && m[1] == 'P' && m[2] == 'N' && m[3] == 'G') return Kind::Png;
  if (n >= 2 && m[0] == 'B' && m[1] == 'M') return Kind::Bmp;
  return Kind::None;
}

uint32_t be(const uint8_t* p, const int bytes) {
  uint32_t v = 0;
  for (int i = 0; i < bytes; ++i) v = (v << 8) | p[i];
  return v;
}

// Pixel size from the PNG IHDR or the JPEG frame header.
bool sourceSize(bobo::storage::File& file, const Kind kind, int& w, int& h) {
  uint8_t b[10];
  bool ok = false;
  if (kind == Kind::Png) {
    ok = file.seek(16) && file.read(b, 8) == 8;
    if (ok) {
      w = static_cast<int>(be(b, 4));
      h = static_cast<int>(be(b + 4, 4));
    }
  } else if (kind == Kind::Jpeg) {
    size_t pos = 2;
    const size_t size = file.fileSize();
    for (int guard = 0; guard < 64 && pos + 4 <= size && !ok; ++guard) {
      if (!file.seek(pos) || file.read(b, 4) != 4 || b[0] != 0xFF) break;
      const uint8_t marker = b[1];
      if (marker == 0xFF) {  // fill byte
        ++pos;
        continue;
      }
      const uint32_t len = be(b + 2, 2);
      if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC) {
        ok = file.read(b, 5) == 5;
        if (ok) {
          h = static_cast<int>(be(b + 1, 2));
          w = static_cast<int>(be(b + 3, 2));
        }
        break;
      }
      if (len < 2) break;
      pos += 2 + len;
    }
  }
  file.seek(0);
  return ok && w > 0 && h > 0;
}

// The converter's target: the box (it scales to cover it) or, for FIT, the
// largest box with the image's aspect ratio inside it.
void targetSize(bobo::storage::File& file, const Kind kind, const int w, const int h, const int flags, int& tw, int& th) {
  tw = w;
  th = h;
  int sw = 0, sh = 0;
  if ((flags & BOBO_IMAGE_FILL) || !sourceSize(file, kind, sw, sh)) return;
  const float scale = std::min(static_cast<float>(w) / sw, static_cast<float>(h) / sh);
  tw = std::max(1, static_cast<int>(sw * scale));
  th = std::max(1, static_cast<int>(sh * scale));
}

bool convert(bobo::storage::File& src, const Kind kind, const std::string& dst, const int tw, const int th, const bool gray) {
  const std::string staging = dst + ".tmp";
  bobo::storage::File out;
  if (!bobo::storage::openFileForWrite("ELFIMG", staging, out)) return false;
  auto job = [&]() -> bool {
    if (gray)
      return kind == Kind::Jpeg ? JpegToBmpConverter::jpegFileToBmpStreamWithSize(src, out, tw, th)
                                : PngToBmpConverter::pngFileToBmpStreamWithSize(src, out, tw, th);
    return kind == Kind::Jpeg ? JpegToBmpConverter::jpegFileTo1BitBmpStreamWithSize(src, out, tw, th)
                              : PngToBmpConverter::pngFileTo1BitBmpStreamWithSize(src, out, tw, th);
  };
  const uint32_t t0 = bobo::time::millis();
  bool ok = onWorker(job);
  out.close();
  if (ok) ok = bobo::storage::replaceFile(staging.c_str(), dst.c_str());
  if (!ok) bobo::storage::remove(staging.c_str());
  LOG_INF("ELFIMG", "%s %dx%d %s-bit in %u ms: %s", kind == Kind::Jpeg ? "JPEG" : "PNG", tw, th, gray ? "2" : "1",
          unsigned(bobo::time::millis() - t0), ok ? "ok" : "failed");
  return ok;
}

bool validBox(const int w, const int h) { return w > 0 && h > 0 && w <= kMaxSide && h <= kMaxSide; }

// A 2-bit BMP in black and white: 4x4 ordered dither of its levels (1:1).
bool drawDithered(const GfxRenderer& r, Bitmap& bitmap, const int x, const int y) {
  static constexpr uint8_t kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  static constexpr uint8_t kInk[4] = {16, 11, 5, 0};  // black, dark, light, white: share of 16 inked
  const int w = bitmap.getWidth(), h = bitmap.getHeight();
  const size_t outBytes = (w + 3) / 4;
  auto scratch = makeUniqueNoThrow<uint8_t[]>(outBytes + bitmap.getRowBytes());
  if (!scratch) return false;
  for (int row = 0; row < h; ++row) {
    if (bitmap.readNextRow(scratch.get(), scratch.get() + outBytes) != BmpReaderError::Ok) return false;
    const int sy = y + (bitmap.isTopDown() ? row : h - 1 - row);
    for (int col = 0; col < w; ++col) {
      const uint8_t v = (scratch[col / 4] >> (6 - (col % 4) * 2)) & 3;
      if (kBayer[sy & 3][(x + col) & 3] < kInk[v]) r.drawPixel(x + col, sy, true);
    }
  }
  return true;
}

// Draws a BMP into the box; `grayItem` gets the placement of a 2-bit BMP drawn
// as the base of a gray image.
bool drawBmp(GfxRenderer& r, const std::string& path, const int x, const int y, const int w, const int h,
             const int flags, GrayItem* grayItem) {
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("ELFIMG", path, file)) return false;
  Bitmap bitmap(file);
  if (bitmap.parseHeaders() != BmpReaderError::Ok || bitmap.getWidth() <= 0 || bitmap.getHeight() <= 0) return false;
  const int bw = bitmap.getWidth();
  const int bh = bitmap.getHeight();
  const float fitScale = std::min({1.0f, static_cast<float>(w) / bw, static_cast<float>(h) / bh});
  const float coverScale = std::min(1.0f, std::max(static_cast<float>(w) / bw, static_cast<float>(h) / bh));
  const float scale = (flags & BOBO_IMAGE_FILL) ? coverScale : fitScale;
  const int dw = std::max(1, static_cast<int>(bw * scale));
  const int dh = std::max(1, static_cast<int>(bh * scale));
  const int dx = x + (w - dw) / 2;
  const int dy = y + (h - dh) / 2;
  // The 1-bit path inks black pixels only: clear the image's area first.
  const auto clip = r.getClipRect();
  const int cx0 = std::max(x, clip[0]);
  const int cy0 = std::max(y, clip[1]);
  const int cx1 = std::min(x + w, clip[0] + clip[2]);
  const int cy1 = std::min(y + h, clip[1] + clip[3]);
  if (cx1 <= cx0 || cy1 <= cy0) return true;
  r.setClipRect(cx0, cy0, cx1 - cx0, cy1 - cy0);
  r.fillRect(std::max(dx, cx0), std::max(dy, cy0), std::min(dx + dw, cx1) - std::max(dx, cx0),
             std::min(dy + dh, cy1) - std::max(dy, cy0), false);
  bool ok;
  const bool twoBit = bitmap.getBpp() == 2;
  if (twoBit && grayItem && (flags & BOBO_IMAGE_GRAY) && grayUsable(r)) {
    // Gray: the base inks every non-white pixel; the gray pass lightens them.
    ok = r.drawBitmap(bitmap, dx, dy, dw, dh);
    *grayItem = {path, dx, dy, dw, dh, cx0, cy0, cx1 - cx0, cy1 - cy0};
  } else if (twoBit && dw == bw && dh == bh) {
    ok = drawDithered(r, bitmap, dx, dy);
  } else {
    ok = r.drawBitmap(bitmap, dx, dy, dw, dh);
  }
  r.setClipRect(clip[0], clip[1], clip[2], clip[3]);
  return ok;
}

// One plane of the gray pass for an item (GRAYSCALE_LSB / _MSB render mode set).
void drawGrayPlane(GfxRenderer& r, const GrayItem& item) {
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("ELFIMG", item.path, file)) return;
  Bitmap bitmap(file);
  if (bitmap.parseHeaders() != BmpReaderError::Ok) return;
  const auto clip = r.getClipRect();
  r.setClipRect(item.cx, item.cy, item.cw, item.ch);
  r.drawBitmap(bitmap, item.x, item.y, item.w, item.h);
  r.setClipRect(clip[0], clip[1], clip[2], clip[3]);
}

bool writeScratch(const std::string& path, const uint8_t* data, const size_t size) {
  bobo::storage::File out;
  if (!bobo::storage::openFileForWrite("ELFIMG", path, out)) return false;
  const bool ok = out.write(data, size) == size;
  out.close();
  return ok;
}

// Copies [offset, offset + length) of `path` into `dst` (embedded cover art).
bool copyRange(const std::string& path, const uint32_t offset, const uint32_t length, const std::string& dst) {
  bobo::storage::File in, out;
  if (!bobo::storage::openFileForRead("ELFIMG", path, in) || in.fileSize() < static_cast<size_t>(offset) + length ||
      !in.seek(offset) || !bobo::storage::openFileForWrite("ELFIMG", dst, out))
    return false;
  constexpr size_t kChunk = 8 * 1024;
  auto* buf = static_cast<uint8_t*>(bobo::mem::alloc(kChunk, bobo::mem::Psram | bobo::mem::Byte));
  bool ok = buf != nullptr;
  for (uint32_t left = length; ok && left;) {
    const size_t n = std::min<size_t>(kChunk, left);
    ok = in.read(buf, n) == static_cast<int>(n) && out.write(buf, n) == n;
    left -= n;
  }
  bobo::mem::free(buf);
  out.close();
  return ok;
}

bool saveFrom(const std::string& src, const std::string& dst, const int w, const int h, const int flags) {
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("ELFIMG", src, file)) return false;
  const Kind kind = sniff(file);
  if (kind != Kind::Jpeg && kind != Kind::Png) return false;
  int tw, th;
  targetSize(file, kind, w, h, flags, tw, th);
  return convert(file, kind, dst, tw, th, flags & BOBO_IMAGE_GRAY);
}

}  // namespace

bool imageDraw(GfxRenderer& r, const std::string& path, const int x, const int y, const int w, const int h,
               const int flags, const std::string& scratch) {
  if (!validBox(w, h)) return false;
  Kind kind;
  {
    bobo::storage::File file;
    if (!bobo::storage::openFileForRead("ELFIMG", path, file)) return false;
    kind = sniff(file);
  }
  if (kind == Kind::Bmp) {
    GrayItem item{};
    const bool ok = drawBmp(r, path, x, y, w, h, flags, &item);
    if (ok && !item.path.empty() && !contains(frameGray, item)) frameGray.push_back(item);
    return ok;
  }
  if (kind == Kind::None) return false;
  // A JPEG or PNG straight from its file: dithered (the scratch BMP is reused).
  const std::string bmp = scratch + ".bmp";
  return saveFrom(path, bmp, w, h, flags & ~BOBO_IMAGE_GRAY) && drawBmp(r, bmp, x, y, w, h, flags, nullptr);
}

bool imageDrawMem(GfxRenderer& r, const void* data, const size_t size, const int x, const int y, const int w,
                  const int h, const int flags, const std::string& scratch) {
  if (!data || !size || size > kMaxSourceBytes || !validBox(w, h)) return false;
  const std::string src = scratch + ".src";
  const bool ok = writeScratch(src, static_cast<const uint8_t*>(data), size) &&
                  imageDraw(r, src, x, y, w, h, flags & ~BOBO_IMAGE_GRAY, scratch);
  bobo::storage::remove(src.c_str());
  return ok;
}

bool imageSave(const std::string& path, const uint32_t offset, const uint32_t length, const std::string& dst,
               const int w, const int h, const int flags, const std::string& scratch) {
  if (!validBox(w, h)) return false;
  if (!length) return saveFrom(path, dst, w, h, flags);
  if (length > kMaxSourceBytes) return false;
  const std::string src = scratch + ".src";
  const bool ok = copyRange(path, offset, length, src) && saveFrom(src, dst, w, h, flags);
  bobo::storage::remove(src.c_str());
  return ok;
}

bool imageSaveMem(const void* data, const size_t size, const std::string& dst, const int w, const int h,
                  const int flags, const std::string& scratch) {
  if (!data || !size || size > kMaxSourceBytes || !validBox(w, h)) return false;
  const std::string src = scratch + ".src";
  const bool ok = writeScratch(src, static_cast<const uint8_t*>(data), size) && saveFrom(src, dst, w, h, flags);
  bobo::storage::remove(src.c_str());
  return ok;
}

void imageFrameCleared() {
  frameCleared = true;
  frameGray.clear();
}

void imageForgetPanel() {
  panelGray.clear();
  frameGray.clear();
  frameCleared = false;
}

bool imageRefresh(GfxRenderer& r, int& mode) {
  // What is gray on the panel after this frame: a cleared frame keeps only
  // what it drew again; a partial one adds to what is there.
  std::vector<GrayItem> next = frameCleared ? frameGray : panelGray;
  if (!frameCleared)
    for (const auto& item : frameGray)
      if (!contains(next, item)) next.push_back(item);
  bool vanished = false, fresh = false;
  for (const auto& item : panelGray) vanished |= !contains(next, item);
  for (const auto& item : next) fresh |= !contains(panelGray, item);
  frameGray.clear();
  frameCleared = false;
  // Pixels that were gray and stay black in the new frame are not driven by a
  // FAST refresh (the panel's baseline says black): clean them with HALF.
  if (vanished && mode == BOBO_REFRESH_FAST) mode = BOBO_REFRESH_HALF;
  if (next.empty() || (!fresh && mode == BOBO_REFRESH_FAST)) {
    panelGray = std::move(next);
    return false;
  }
  // The reader's image-page sequence (EpubReaderActivityPageRender.cpp).
  const uint32_t t0 = bobo::time::millis();
  r.displayBuffer(mode == BOBO_REFRESH_FAST ? HalDisplay::FAST_REFRESH : HalDisplay::HALF_REFRESH);
  if (!r.storeBwBuffer()) {
    LOG_ERR("ELFIMG", "no memory for the gray pass; image stays black and white");
    panelGray.clear();
    return true;
  }
  for (const auto plane : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
    r.clearScreen(0x00);
    r.setRenderMode(plane);
    for (const auto& item : next) drawGrayPlane(r, item);
    if (plane == GfxRenderer::GRAYSCALE_LSB)
      r.copyGrayscaleLsbBuffers();
    else
      r.copyGrayscaleMsbBuffers();
  }
  r.displayGrayBuffer();
  r.setRenderMode(GfxRenderer::BW);
  r.restoreBwBuffer();
  LOG_INF("ELFIMG", "gray pass: %u image(s) in %u ms", unsigned(next.size()), unsigned(bobo::time::millis() - t0));
  panelGray = std::move(next);
  return true;
}

}  // namespace apps::elfhost

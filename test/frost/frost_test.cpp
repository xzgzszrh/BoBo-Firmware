// Host test for components/Frost (ui::frost): ink density per region of a synthetic 684x1216 reader page, the
// same page in the panel's physical 1216x684 layout, determinism, polarity, row padding, scratch bounds and
// frostScreen(). --out DIR writes inspection PNGs there; --page FILE.pgm (8-bit) also frosts that page.
#include "components/Frost.h"

#include <GfxRenderer.h>
#include <HalMemory.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

int failures = 0;

#define CHECK(cond)                                                          \
  do {                                                                       \
    if (!(cond)) {                                                           \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      ++failures;                                                            \
    }                                                                        \
  } while (0)

// Packed 1-bit frame like the GfxRenderer framebuffer: MSB first, a 0 bit is ink.
struct Frame {
  int w = 0;
  int h = 0;
  int stride = 0;
  std::vector<uint8_t> bits;

  Frame() = default;
  Frame(const int width, const int height)
      : w(width), h(height), stride((width + 7) / 8), bits(static_cast<size_t>(stride) * height, 0xFF) {}
  bool ink(const int x, const int y) const {
    return !(bits[static_cast<size_t>(y) * stride + (x >> 3)] & (0x80 >> (x & 7)));
  }
  void set(const int x, const int y, const bool black) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    uint8_t& b = bits[static_cast<size_t>(y) * stride + (x >> 3)];
    const uint8_t m = static_cast<uint8_t>(0x80 >> (x & 7));
    b = black ? static_cast<uint8_t>(b & ~m) : static_cast<uint8_t>(b | m);
  }
  void fill(const int x0, const int y0, const int x1, const int y1, const bool black) {
    for (int y = y0; y < y1; ++y)
      for (int x = x0; x < x1; ++x) set(x, y, black);
  }
  // Rounded rectangle [x0, x1) x [y0, y1) with corner radius r.
  void fillRounded(const int x0, const int y0, const int x1, const int y1, const int r, const bool black) {
    for (int y = y0; y < y1; ++y) {
      int inset = 0;
      const int dy = y < y0 + r ? y0 + r - y : (y >= y1 - r ? y - (y1 - r - 1) : 0);
      if (dy > 0) {
        while (inset < r && (r - inset) * (r - inset) + dy * dy > r * r) ++inset;
      }
      for (int x = x0 + inset; x < x1 - inset; ++x) set(x, y, black);
    }
  }
};

struct Rect {
  int x0, y0, x1, y1;
};

double density(const Frame& f, const Rect r) {
  long ink = 0;
  for (int y = r.y0; y < r.y1; ++y)
    for (int x = r.x0; x < r.x1; ++x) ink += f.ink(x, y);
  return static_cast<double>(ink) / (static_cast<double>(r.x1 - r.x0) * (r.y1 - r.y0));
}

// Densest 32x32 window (step 16): a frosted frame never holds a dark blob.
double densestWindow(const Frame& f) {
  double most = 0;
  for (int y = 0; y + 32 <= f.h; y += 16)
    for (int x = 0; x + 32 <= f.w; x += 16) {
      const double d = density(f, {x, y, x + 32, y + 32});
      if (d > most) most = d;
    }
  return most;
}

// Mean and largest density difference of two frames over 32x32 windows: the same grain where it lands.
struct WindowDiff {
  double mean, max;
};
WindowDiff windowDiff(const Frame& a, const Frame& b) {
  double total = 0, most = 0;
  int n = 0;
  for (int y = 0; y + 32 <= a.h; y += 32)
    for (int x = 0; x + 32 <= a.w; x += 32) {
      const double d = std::fabs(density(a, {x, y, x + 32, y + 32}) - density(b, {x, y, x + 32, y + 32}));
      total += d;
      most = std::max(most, d);
      ++n;
    }
  return {total / n, most};
}

uint32_t rngState = 12345;
int randIn(const int lo, const int hi) {
  rngState = rngState * 1664525u + 1013904223u;
  return lo + static_cast<int>((rngState >> 8) % static_cast<uint32_t>(hi - lo + 1));
}

// A CJK-like glyph in a size x size box: a few 3 px horizontal and vertical strokes and a diagonal.
void glyph(Frame& f, const int x, const int y, const int size) {
  constexpr int s = 3;
  for (int i = randIn(2, 4); i > 0; --i) {
    const int gy = y + randIn(1, size - s - 1);
    f.fill(x + randIn(0, size / 3), gy, x + randIn(size * 2 / 3, size), gy + s, true);
  }
  for (int i = randIn(1, 3); i > 0; --i) {
    const int gx = x + randIn(2, size - s - 2);
    f.fill(gx, y + randIn(0, size / 3), gx + s, y + randIn(size * 2 / 3, size), true);
  }
  const int len = randIn(size / 3, size * 2 / 3);
  for (int k = 0; k < len; ++k) f.fill(x + 2 + k, y + size - 3 - k, x + 5 + k, y + size - k, true);
}

// Synthetic Plus reader page (portrait, 684x1216): three paragraphs of body text, a blank band, a black pill.
constexpr int kPageW = 684;
constexpr int kPageH = 1216;
constexpr Rect kText = {72, 144, 600, 830};           // inside the text block, 24 px from its edges
constexpr Rect kBlankTop = {0, 0, kPageW, 92};        // above the first line
constexpr Rect kBlankBand = {0, 900, kPageW, 1060};   // between the last line and the pill
constexpr Rect kMarginLeft = {0, 144, 24, 830};       // beside the text lines
constexpr Rect kMarginRight = {652, 144, kPageW, 830};
constexpr Rect kPillCore = {180, 1130, 504, 1160};    // pill 120..564 x 1100..1190

Frame makePage() {
  rngState = 12345;
  Frame f(kPageW, kPageH);
  constexpr int kLeft = 48, kGlyph = 30, kAdvance = 32, kPitch = 44, kTop = 120, kPerLine = 18;
  for (int line = 0; line < 17; ++line) {
    const bool first = line == 0 || line == 6 || line == 12;
    const bool last = line == 5 || line == 11 || line == 16;
    const int from = first ? 2 : 0;
    const int to = last ? randIn(5, 12) : kPerLine;
    for (int g = from; g < to; ++g) glyph(f, kLeft + g * kAdvance, kTop + line * kPitch, kGlyph);
  }
  f.fillRounded(120, 1100, 564, 1190, 45, true);
  return f;
}

// Physical layout of a portrait page: logical (x, y) -> physical (y, w - 1 - x).
Frame toPhysical(const Frame& f) {
  Frame p(f.h, f.w);
  for (int y = 0; y < f.h; ++y)
    for (int x = 0; x < f.w; ++x) p.set(y, f.w - 1 - x, f.ink(x, y));
  return p;
}

Frame toLogical(const Frame& p) {
  Frame f(p.h, p.w);
  for (int y = 0; y < f.h; ++y)
    for (int x = 0; x < f.w; ++x) f.set(x, y, p.ink(y, f.w - 1 - x));
  return f;
}

// Scratch with guard bytes past both blocks.
struct Scratch {
  static constexpr size_t kGuard = 64;
  std::vector<uint8_t> cells;
  std::vector<int16_t> err;
  size_t cellBytes, errCount;

  Scratch(const int w, const int h, const uint8_t fill = 0)
      : cellBytes(ui::frost::cellScratchBytes(w, h)), errCount(ui::frost::errScratchCount(w)) {
    cells.assign(cellBytes + kGuard, 0xA5);
    err.assign(errCount + kGuard, 0x5A5A);
    std::memset(cells.data(), fill, cellBytes);
    std::memset(err.data(), fill, errCount * sizeof(int16_t));
  }
  bool guardsIntact() const {
    for (size_t i = cellBytes; i < cells.size(); ++i)
      if (cells[i] != 0xA5) return false;
    for (size_t i = errCount; i < err.size(); ++i)
      if (err[i] != 0x5A5A) return false;
    return true;
  }
};

void frost(Frame& f, const bool inkIsZeroBit = true, const uint8_t scratchFill = 0) {
  Scratch s(f.w, f.h, scratchFill);
  ui::frost::frostBits(f.bits.data(), f.w, f.h, f.stride, inkIsZeroBit, s.cells.data(), s.err.data());
  CHECK(s.guardsIntact());
}

// The approved mock's frost() in floating point: gaussian blur
// sigma 7 px (edges clamped), v = 0.035 + 0.32 * (1 - e^(-3c)), serpentine Floyd-Steinberg dropping edge error.
Frame referenceFrost(const Frame& f) {
  constexpr int kRadius = 21;
  float kernel[2 * kRadius + 1];
  float sum = 0;
  for (int i = -kRadius; i <= kRadius; ++i) sum += kernel[i + kRadius] = std::exp(-0.5f * i * i / 49.0f);
  for (float& k : kernel) k /= sum;
  const auto clampTo = [](const int v, const int n) { return v < 0 ? 0 : (v >= n ? n - 1 : v); };
  std::vector<float> a(static_cast<size_t>(f.w) * f.h), b(a.size());
  const auto at = [&f](const int x, const int y) { return static_cast<size_t>(y) * f.w + x; };
  for (int y = 0; y < f.h; ++y)
    for (int x = 0; x < f.w; ++x) a[at(x, y)] = f.ink(x, y) ? 1.0f : 0.0f;
  for (int y = 0; y < f.h; ++y)
    for (int x = 0; x < f.w; ++x) {
      float s = 0;
      for (int i = -kRadius; i <= kRadius; ++i) s += kernel[i + kRadius] * a[at(clampTo(x + i, f.w), y)];
      b[at(x, y)] = s;
    }
  for (int y = 0; y < f.h; ++y)
    for (int x = 0; x < f.w; ++x) {
      float s = 0;
      for (int i = -kRadius; i <= kRadius; ++i) s += kernel[i + kRadius] * b[at(x, clampTo(y + i, f.h))];
      a[at(x, y)] = std::min(1.0f, 0.035f + 0.32f * (1.0f - std::exp(-3.0f * s)));
    }
  Frame out(f.w, f.h);
  for (int y = 0; y < f.h; ++y) {
    const bool ltr = (y & 1) == 0;
    const int d = ltr ? 1 : -1;
    for (int k = 0; k < f.w; ++k) {
      const int x = ltr ? k : f.w - 1 - k;
      float* v = &a[static_cast<size_t>(y) * f.w + x];
      const float ink = *v >= 0.5f ? 1.0f : 0.0f, e = *v - ink;
      out.set(x, y, ink > 0);
      if (x + d >= 0 && x + d < f.w) v[d] += e * 7 / 16;
      if (y + 1 < f.h) {
        if (x - d >= 0 && x - d < f.w) v[f.w - d] += e * 3 / 16;
        v[f.w] += e * 5 / 16;
        if (x + d >= 0 && x + d < f.w) v[f.w + d] += e * 1 / 16;
      }
    }
  }
  return out;
}

// ---- inspection output ----------------------------------------------------------------------------------------

uint32_t crc32(const uint8_t* p, const size_t n, uint32_t c) {
  static uint32_t table[256];
  if (!table[1])
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t v = i;
      for (int k = 0; k < 8; ++k) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1;
      table[i] = v;
    }
  for (size_t i = 0; i < n; ++i) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
  return c;
}

void put32(std::vector<uint8_t>& v, const uint32_t x) {
  for (int s = 24; s >= 0; s -= 8) v.push_back(static_cast<uint8_t>(x >> s));
}

void chunk(std::FILE* out, const char* type, const std::vector<uint8_t>& data) {
  std::vector<uint8_t> c;
  put32(c, static_cast<uint32_t>(data.size()));
  c.insert(c.end(), type, type + 4);
  c.insert(c.end(), data.begin(), data.end());
  put32(c, crc32(c.data() + 4, c.size() - 4, 0xFFFFFFFFu) ^ 0xFFFFFFFFu);
  std::fwrite(c.data(), 1, c.size(), out);
}

// 1-bit greyscale PNG (1 = white, as the frame), stored deflate blocks: no library needed.
bool writePng(const std::string& path, const Frame& f) {
  std::vector<uint8_t> raw;
  for (int y = 0; y < f.h; ++y) {
    raw.push_back(0);
    raw.insert(raw.end(), f.bits.begin() + static_cast<long>(y) * f.stride,
               f.bits.begin() + static_cast<long>(y + 1) * f.stride);
  }
  std::vector<uint8_t> z = {0x78, 0x01};
  for (size_t at = 0; at < raw.size();) {
    const size_t n = raw.size() - at < 65535 ? raw.size() - at : 65535;
    z.push_back(at + n == raw.size() ? 1 : 0);
    z.push_back(static_cast<uint8_t>(n));
    z.push_back(static_cast<uint8_t>(n >> 8));
    z.push_back(static_cast<uint8_t>(~n));
    z.push_back(static_cast<uint8_t>(~n >> 8));
    z.insert(z.end(), raw.begin() + static_cast<long>(at), raw.begin() + static_cast<long>(at + n));
    at += n;
  }
  uint32_t a = 1, b = 0;
  for (const uint8_t v : raw) {
    a = (a + v) % 65521;
    b = (b + a) % 65521;
  }
  put32(z, (b << 16) | a);
  std::vector<uint8_t> ihdr;
  put32(ihdr, static_cast<uint32_t>(f.w));
  put32(ihdr, static_cast<uint32_t>(f.h));
  ihdr.insert(ihdr.end(), {1, 0, 0, 0, 0});
  std::FILE* out = std::fopen(path.c_str(), "wb");
  if (!out) return false;
  static const uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  std::fwrite(kSignature, 1, sizeof(kSignature), out);
  chunk(out, "IHDR", ihdr);
  chunk(out, "IDAT", z);
  chunk(out, "IEND", {});
  return std::fclose(out) == 0;
}

// An opaque white card over the lower part of a frosted portrait page, as a popup draws it.
Frame withCard(Frame f) {
  rngState = 777;
  f.fillRounded(24, 640, f.w - 24, f.h - 24, 28, true);
  f.fillRounded(26, 642, f.w - 26, f.h - 26, 26, false);
  for (int g = 0; g < 4; ++g) glyph(f, f.w / 2 - 64 + g * 32, 672, 28);
  for (int row = 0; row < 7; ++row) {
    const int y = 740 + row * 62;
    for (int g = randIn(4, 9); g > 0; --g) glyph(f, 64 + g * 30, y, 26);
    f.fill(56, y + 46, f.w - 56, y + 47, true);
  }
  return f;
}

bool readPgm(const char* path, Frame& f) {
  std::FILE* in = std::fopen(path, "rb");
  if (!in) return false;
  int values[3] = {0, 0, 0};
  bool ok = std::fgetc(in) == 'P' && std::fgetc(in) == '5';
  for (int i = 0; ok && i < 3; ++i) {
    int c = std::fgetc(in);
    while (c == '#' || c == ' ' || c == '\n' || c == '\r' || c == '\t') {
      if (c == '#')
        while (c != '\n' && c != EOF) c = std::fgetc(in);
      c = std::fgetc(in);
    }
    while (c >= '0' && c <= '9') {
      values[i] = values[i] * 10 + (c - '0');
      c = std::fgetc(in);
    }
    ok = values[i] > 0;
  }
  ok = ok && values[2] == 255;
  if (ok) {
    f = Frame(values[0], values[1]);
    std::vector<uint8_t> grey(static_cast<size_t>(f.w) * f.h);
    ok = std::fread(grey.data(), 1, grey.size(), in) == grey.size();
    for (int y = 0; ok && y < f.h; ++y)
      for (int x = 0; x < f.w; ++x) f.set(x, y, grey[static_cast<size_t>(y) * f.w + x] < 128);
  }
  std::fclose(in);
  return ok;
}

double msPerFrost(const Frame& source, const int runs) {
  Frame work = source;
  Scratch s(source.w, source.h);
  double total = 0;
  for (int i = 0; i < runs; ++i) {
    work.bits = source.bits;
    const auto t0 = std::chrono::steady_clock::now();
    ui::frost::frostBits(work.bits.data(), work.w, work.h, work.stride, true, s.cells.data(), s.err.data());
    total += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  }
  return total / runs;
}

}  // namespace

int main(int argc, char** argv) {
  std::string outDir;
  const char* pagePath = nullptr;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!std::strcmp(argv[i], "--out")) outDir = argv[i + 1];
    if (!std::strcmp(argv[i], "--page")) pagePath = argv[i + 1];
  }

  // The density curve's ends: paper and solid black.
  {
    Frame white(200, 200), black(200, 200);
    black.fill(0, 0, 200, 200, true);
    frost(white);
    frost(black);
    const double dw = density(white, {0, 0, 200, 200}), db = density(black, {0, 0, 200, 200});
    std::printf("uniform: paper %.4f  black %.4f\n", dw, db);
    CHECK(dw > 0.030 && dw < 0.040);
    CHECK(db > 0.320 && db < 0.350);
  }

  // The synthetic page, frosted in portrait (684 px rows: 4 padding bits per row) and in physical layout.
  const Frame page = makePage();
  Frame frosted = page;
  for (int y = 0; y < frosted.h; ++y) {  // padding bits must survive
    uint8_t& last = frosted.bits[static_cast<size_t>(y) * frosted.stride + frosted.stride - 1];
    last = static_cast<uint8_t>((last & 0xF0) | 0x05);
  }
  frost(frosted);
  bool paddingKept = true;
  for (int y = 0; y < frosted.h; ++y) {
    const uint8_t last = frosted.bits[static_cast<size_t>(y) * frosted.stride + frosted.stride - 1];
    paddingKept = paddingKept && (last & 0x0F) == 0x05;
  }
  CHECK(paddingKept);

  Frame physical = toPhysical(page);
  frost(physical);
  const Frame physicalBack = toLogical(physical);

  struct Region {
    const char* name;
    Rect r;
    double lo, hi;
  };
  const Region regions[] = {
      {"text", kText, 0.15, 0.25},          {"blank top", kBlankTop, 0.025, 0.05},
      {"blank band", kBlankBand, 0.025, 0.05}, {"margin left", kMarginLeft, 0.025, 0.05},
      {"margin right", kMarginRight, 0.025, 0.05}, {"pill core", kPillCore, 0.30, 0.36},
  };
  const Frame reference = referenceFrost(page);
  std::printf("%-13s %8s %10s %10s %10s\n", "region", "page", "portrait", "physical", "mock");
  for (const Region& g : regions) {
    const double before = density(page, g.r), a = density(frosted, g.r), b = density(physicalBack, g.r);
    const double mock = density(reference, g.r);
    std::printf("%-13s %8.4f %10.4f %10.4f %10.4f\n", g.name, before, a, b, mock);
    CHECK(a >= g.lo && a <= g.hi);
    CHECK(b >= g.lo && b <= g.hi);
    CHECK(std::fabs(a - mock) <= 0.015 && std::fabs(b - mock) <= 0.015);
  }
  const WindowDiff vsMock = windowDiff(frosted, reference);
  std::printf("32x32 windows vs mock: mean diff %.4f, max diff %.4f\n", vsMock.mean, vsMock.max);
  CHECK(vsMock.mean <= 0.01 && vsMock.max <= 0.04);
  const double densest = densestWindow(frosted);
  std::printf("densest 32x32 window: %.4f\n", densest);
  CHECK(densest <= 0.40);

  // Deterministic, whatever the scratch held before.
  {
    Frame clean = page, dirty = page, again = page;
    frost(clean);
    frost(dirty, true, 0x7E);
    frost(again, true, 0xC3);
    CHECK(clean.bits == dirty.bits && clean.bits == again.bits);
    bool samePixels = true;  // the padding bits set above do not reach the pixels
    for (int y = 0; y < page.h; ++y)
      for (int x = 0; x < page.w; ++x) samePixels = samePixels && clean.ink(x, y) == frosted.ink(x, y);
    CHECK(samePixels);
  }

  // Ink as 1 bits gives the bitwise inverse.
  {
    Frame normal = toPhysical(page);
    Frame inverted = normal;
    for (uint8_t& b : inverted.bits) b = static_cast<uint8_t>(~b);
    frost(normal, true);
    frost(inverted, false);
    bool inverse = true;
    for (size_t i = 0; i < normal.bits.size(); ++i)
      inverse = inverse && inverted.bits[i] == static_cast<uint8_t>(~normal.bits[i]);
    CHECK(inverse);
  }

  // Odd sizes stay inside the frame, its padding and the scratch.
  for (const int w : {1, 2, 3, 4, 5, 7, 8, 9, 13, 17, 33}) {
    for (const int h : {1, 2, 3, 5, 9, 14}) {
      Frame f(w, h);
      for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) f.set(x, y, randIn(0, 2) == 0);
      for (int y = 0; y < h && w % 8; ++y) {
        uint8_t& last = f.bits[static_cast<size_t>(y) * f.stride + f.stride - 1];
        last = static_cast<uint8_t>((last & (0xFF00u >> (w % 8))) | (0x55 & ~(0xFF00u >> (w % 8))));
      }
      frost(f);
      for (int y = 0; y < h && w % 8; ++y)
        CHECK((f.bits[static_cast<size_t>(y) * f.stride + f.stride - 1] & ~(0xFF00u >> (w % 8)) & 0xFF) ==
              (0x55 & ~(0xFF00u >> (w % 8)) & 0xFF));
    }
  }

  // frostScreen: physical framebuffer, PSRAM scratch, the AA canvas merged first; untouched on failure.
  {
    Frame screen = toPhysical(page);
    GfxRenderer r;
    r.frame = screen.bits.data();
    r.width = static_cast<uint16_t>(screen.w);
    r.height = static_cast<uint16_t>(screen.h);
    r.widthBytes = static_cast<uint16_t>(screen.stride);
    const std::vector<uint8_t> before = screen.bits;
    HalMemory::failPsram = true;
    CHECK(!ui::frost::frostScreen(r));
    CHECK(screen.bits == before && r.flattenCalls == 0);
    HalMemory::failPsram = false;
    CHECK(ui::frost::frostScreen(r));
    CHECK(r.flattenCalls == 1);
    CHECK(screen.bits == physical.bits);
    const size_t expected = ui::frost::errScratchCount(screen.w) * sizeof(int16_t) +
                            ui::frost::cellScratchBytes(screen.w, screen.h);
    CHECK(HalMemory::lastPsramRequest == expected);
    const struct {
      int w, h;
    } panels[] = {{1216, 684}, {800, 480}};  // physical Plus and S3 frames
    for (const auto& p : panels) {
      const size_t cells = ui::frost::cellScratchBytes(p.w, p.h);
      const size_t err = ui::frost::errScratchCount(p.w) * sizeof(int16_t);
      std::printf("scratch %dx%d: %zu bytes (cells %zu + error rows %zu)\n", p.w, p.h, cells + err, cells, err);
    }
    GfxRenderer none;
    CHECK(!ui::frost::frostScreen(none));
  }

  {
    const Frame plus = toPhysical(page);
    Frame s3(800, 480);
    for (int y = 0; y < s3.h; ++y)
      for (int x = 0; x < s3.w; ++x) s3.set(x, y, plus.ink(x + 200, y + 100));
    std::printf("host time per frame: Plus 1216x684 %.2f ms, S3 800x480 %.2f ms\n", msPerFrost(plus, 20),
                msPerFrost(s3, 20));
  }

  // The control center's paler glass: about half the ink of the card's.
  {
    Frame white(200, 200), black(200, 200);
    black.fill(0, 0, 200, 200, true);
    for (Frame* f : {&white, &black}) {
      std::vector<uint8_t> cells(ui::frost::cellScratchBytes(f->w, f->h));
      std::vector<int16_t> err(ui::frost::errScratchCount(f->w));
      ui::frost::frostBits(f->bits.data(), f->w, f->h, f->stride, true, cells.data(), err.data(),
                           ui::frost::Glass::Light);
    }
    const double dw = density(white, {0, 0, 200, 200}), db = density(black, {0, 0, 200, 200});
    std::printf("light glass: paper %.4f  black %.4f\n", dw, db);
    CHECK(dw > 0.006 && dw < 0.014);
    CHECK(db > 0.110 && db < 0.140);
  }

  // copyRows: screen rows [top, bottom) of a whole frame, in every orientation, nothing else.
  {
    Frame src(1216, 684), dst(1216, 684);
    for (int y = 0; y < src.h; ++y)
      for (int x = 0; x < src.w; ++x) {
        src.set(x, y, randIn(0, 2) == 0);
        dst.set(x, y, randIn(0, 2) == 0);
      }
    const GfxRenderer::Orientation kinds[] = {GfxRenderer::Portrait, GfxRenderer::PortraitInverted,
                                              GfxRenderer::LandscapeClockwise,
                                              GfxRenderer::LandscapeCounterClockwise};
    const int bands[][2] = {{0, 1}, {0, 517}, {3, 5}, {8, 16}, {9, 23}, {100, 100}, {0, 5000}, {517, 1216}};
    bool exact = true;
    for (const auto kind : kinds) {
      for (const auto& band : bands) {
        Frame out = dst;
        GfxRenderer r;
        r.frame = out.bits.data();
        r.width = static_cast<uint16_t>(out.w);
        r.height = static_cast<uint16_t>(out.h);
        r.widthBytes = static_cast<uint16_t>(out.stride);
        r.orientation = kind;
        ui::frost::copyRows(r, src.bits.data(), band[0], band[1]);
        for (int y = 0; y < out.h && exact; ++y)
          for (int x = 0; x < out.w && exact; ++x) {
            // The screen row this panel pixel shows.
            const int row = kind == GfxRenderer::Portrait            ? x
                            : kind == GfxRenderer::PortraitInverted  ? out.w - 1 - x
                            : kind == GfxRenderer::LandscapeClockwise ? out.h - 1 - y
                                                                      : y;
            const bool inside = row >= band[0] && row < band[1];
            exact = out.ink(x, y) == (inside ? src.ink(x, y) : dst.ink(x, y));
          }
      }
    }
    CHECK(exact);
  }

  if (!outDir.empty()) {
    const bool ok = writePng(outDir + "/synthetic-page.png", page) &&
                    writePng(outDir + "/synthetic-frosted.png", frosted) &&
                    writePng(outDir + "/synthetic-mock.png", reference) &&
                    writePng(outDir + "/synthetic-card.png", withCard(frosted));
    CHECK(ok);
    if (pagePath) {
      Frame real;
      CHECK(readPgm(pagePath, real));
      if (real.w > 0) {
        Frame realFrosted = real;
        frost(realFrosted);
        const Frame realMock = referenceFrost(real);
        const WindowDiff d = windowDiff(realFrosted, realMock);
        std::printf("page %s: ink %.4f -> frosted %.4f (mock %.4f), 32x32 windows vs mock: mean %.4f max %.4f\n",
                    pagePath, density(real, {0, 0, real.w, real.h}), density(realFrosted, {0, 0, real.w, real.h}),
                    density(realMock, {0, 0, real.w, real.h}), d.mean, d.max);
        CHECK(writePng(outDir + "/page-mono.png", real));
        CHECK(writePng(outDir + "/page-frosted.png", realFrosted));
        CHECK(writePng(outDir + "/page-mock.png", realMock));
        CHECK(writePng(outDir + "/page-card.png", withCard(realFrosted)));
      }
    }
    std::printf("images: %s\n", outDir.c_str());
  }

  if (failures) {
    std::fprintf(stderr, "frost: %d check(s) failed\n", failures);
    return 1;
  }
  std::puts("frost: OK");
  return 0;
}

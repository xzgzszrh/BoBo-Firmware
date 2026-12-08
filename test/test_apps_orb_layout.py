"""Offline helper-level tests: python -B test/test_apps_orb_layout.py -v.

Compiles the REAL MainTabBarHelper/MainTab/UiDensity/icon headers for both
screen densities with recording renderer/navigation stubs. Uses a native C++20
compiler or the existing Windows WSL Ubuntu compiler; never installs anything.
Temporary files stay under test/ and are removed. No firmware build or hardware.
This does not test ActivityManager routing or activity content reservations.
"""

import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


STUBS = {
    "MappedInputManager.h": "#pragma once\n",
    "activities/Activity.h": "#pragma once\n",
    "components/themes/BaseTheme.h": "#pragma once\nstruct Rect { int x, y, width, height; };\n",
    "activities/ActivityManager.h": r"""
#pragma once
#include "activities/MainTab.h"
struct ActivityManager {
  int calls = 0;
  MainTab last = MainTab::None;
  void goToMainTab(MainTab tab) { ++calls; last = tab; }
};
inline ActivityManager activityManager;
""",
    "components/UITheme.h": r"""
#pragma once
#include "components/UiDensity.h"
struct ThemeMetrics { int contentSidePadding = ui::pick(16, 20); int chromeStyle = 0; };
struct UITheme {
  ThemeMetrics metrics;
  static UITheme& getInstance() { static UITheme theme; return theme; }
  const ThemeMetrics& getMetrics() const { return metrics; }
};
""",
    "components/UiChrome.h": r"""
#pragma once
#include <GfxRenderer.h>
#include "components/UITheme.h"
namespace ui::chrome {
inline constexpr int kStroke = 2;
inline constexpr int kDot = pick(6, 8);
inline bool braun() { return UITheme::getInstance().metrics.chromeStyle == 1; }
inline void fillCircle(const GfxRenderer& r, int x, int y, int d, bool black = true) {
  r.fillRoundedRect(x, y, d, d, d / 2, black ? Color::Black : Color::White);
}
inline void strokeCircle(const GfxRenderer& r, int x, int y, int d, int stroke, bool black = true) {
  r.drawRoundedRect(x, y, d, d, stroke, d / 2, black);
}
inline void rule(const GfxRenderer& r, int x, int y, int w) {
  r.fillRect(x, y, w, pick(1, 2), true);
}
}
""",
    "GfxRenderer.h": r"""
#pragma once
#include <array>
#include <cassert>
#include <cstdint>
#include "components/themes/BaseTheme.h"
#include "components/UiDensity.h"
#include "BoardGeometry.h"
enum class Color { Black, White, LightGray, DarkGray };
enum class Kind { Fill, RoundedFill, RoundedStroke, Icon, Mask };
struct DrawCall { Kind kind; Rect rect; int radius, stroke; Color color; const uint8_t* icon = nullptr; };
struct GfxRenderer {
  int orientation;
  mutable std::array<DrawCall, 128> calls{};
  mutable int count = 0;
  explicit GfxRenderer(int o) : orientation(o) {}
  int getScreenWidth() const { return screenSizes[ui::kLargeScreen][orientation % 2]; }
  int getScreenHeight() const { return screenSizes[ui::kLargeScreen][1 - orientation % 2]; }
  void getOrientedViewableTRBL(int* t, int* r, int* b, int* l) const {
    const auto& native = portraitInsets[ui::kLargeScreen];
    *t = native[(4 - orientation) % 4]; *r = native[(5 - orientation) % 4];
    *b = native[(6 - orientation) % 4]; *l = native[(7 - orientation) % 4];
  }
  void record(Kind kind, Rect rect, int radius, int stroke, Color color, const uint8_t* icon = nullptr) const {
    assert(count < static_cast<int>(calls.size()));
    calls[count++] = {kind, rect, radius, stroke, color, icon};
  }
  void fillRect(int x, int y, int w, int h, bool black) const {
    record(Kind::Fill, {x,y,w,h}, 0, 0, black ? Color::Black : Color::White);
  }
  void fillRoundedRect(int x, int y, int w, int h, int radius, Color color) const {
    record(Kind::RoundedFill, {x,y,w,h}, radius, 0, color);
  }
  void drawRoundedRect(int x, int y, int w, int h, int stroke, int radius, bool black) const {
    record(Kind::RoundedStroke, {x,y,w,h}, radius, stroke, black ? Color::Black : Color::White);
  }
  void drawIconGray(const uint8_t* icon, int x, int y, int size) const {
    record(Kind::Icon, {x,y,size,size}, 0, 0, Color::Black, icon);
  }
  void drawInkMask(const uint8_t* mask, int x, int y, int w, int h) const {
    record(Kind::Mask, {x,y,w,h}, 0, 0, Color::Black, mask);
  }
};
""",
}

HARNESS = r"""
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include "components/MainTabBarHelper.h"

// The stubs also use fixed storage, so this catches accidental allocations in
// the real helper's drawing, geometry and touch dispatch paths.
static unsigned allocations = 0;
void* operator new(std::size_t n) { ++allocations; if (void* p = std::malloc(n)) return p; std::abort(); }
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace MainTabBarHelper;
static_assert(ORB_DIAMETER == ui::pick(72, 90));
// Pre-rendered masks: the ball covers the orb rect, the active variant its whole touch circle.
static_assert(apps_orb_icon::kBallSize == ORB_DIAMETER);
static_assert(apps_orb_icon::kActiveSize == ORB_DIAMETER + 2 * (ORB_HALO + ORB_ACTIVE_GAP));
static_assert(ORB_RISE == ui::pick(22, 27));
static_assert(ORB_CONTENT_RISE == ui::pick(28, 35));
static_assert(TAB_BAR_HEIGHT == ui::pick(76, 96));
static_assert(ICON_SIZE == 40);

bool same(Rect a, Rect b) {
  return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}
Rect expand(Rect r, int pad) { return {r.x-pad, r.y-pad, r.width+2*pad, r.height+2*pad}; }
bool contains(Rect a, Rect b) {
  return b.x >= a.x && b.y >= a.y && b.x+b.width <= a.x+a.width && b.y+b.height <= a.y+a.height;
}

void layout() {
  const unsigned before = allocations;
  int minClearance = 10000;
  for (int orientation = 0; orientation < 4; ++orientation) {
    GfxRenderer r(orientation);
    const int w = r.getScreenWidth(), h = r.getScreenHeight();
    const Rect bar = getTabBarRect(r), orb = getAppsOrbRect(r);
    assert(same(bar, {0, h-TAB_BAR_HEIGHT, w, TAB_BAR_HEIGHT}));
    const int oldCx = MainTabs::orbInset + MainTabs::orbDiameter/2;
    const int oldCy = bar.y - MainTabs::orbRise + MainTabs::orbDiameter/2;
    assert(orb.x + orb.width/2 - oldCx == ui::pick(6, 8));
    assert(orb.y + orb.height/2 - oldCy == -ui::pick(6, 8));
    assert(orb.x == ui::pick(26, 35));
    int top, right, bottom, left;
    r.getOrientedViewableTRBL(&top, &right, &bottom, &left);
    const Rect safe{left, top, w-left-right, h-top-bottom};
    const Rect ring = expand(orb, ORB_HALO+ORB_ACTIVE_GAP);
    assert(contains(safe, ring));
    assert(ring.y == bar.y - ORB_CONTENT_RISE);
    minClearance = std::min({minClearance, ring.x-left, h-bottom-ring.y-ring.height});
    const auto slot = MainTabs::tabBounds(MainTabs::orbSlot, w);
    assert(ring.x >= slot.left && ring.x+ring.width < slot.right);

    for (int theme = 0; theme < 2; ++theme) {
      UITheme::getInstance().metrics.chromeStyle = theme;
      for (MainTab selected : MainTabs::values) {
        r.count = 0;
        drawBottomBar(r, selected);
        const bool active = selected == MainTab::Apps;
        const Rect outer = expand(orb, ORB_HALO + (active ? ORB_ACTIVE_GAP : 0));
        int footprints = 0, masks = 0, icons = 0, markers = 0;
        for (int i = 0; i < r.count; ++i) {
          const DrawCall& call = r.calls[i];
          const Rect rect = call.rect;
          if (call.kind == Kind::Icon) {
            const auto bounds = MainTabs::tabBounds(++icons, w);
            const int markerH = theme ? ui::chrome::kDot : UNDERLINE_HEIGHT;
            const int groupH = ICON_SIZE + UNDERLINE_GAP + markerH;
            const int iconY = bar.y + std::max(BAR_TOP_GAP, (TAB_BAR_HEIGHT-bottom-groupH)/2);
            assert(same(rect, {(bounds.left+bounds.right-ICON_SIZE)/2, iconY, ICON_SIZE, ICON_SIZE}));
            assert(call.icon == tabIcon(MainTabs::values[icons], selected == MainTabs::values[icons]));
            assert(contains(safe, rect));
            assert(rect.x-UNDERLINE_OVERHANG > ring.x+ring.width);
            continue;
          }
          // Bar and tab art is pure black and white; the orb never falls back to dithered grays.
          assert(call.color != Color::LightGray && call.color != Color::DarkGray);
          // White footprint first: exactly the touch circle (halo, plus the ring gap when active).
          if (call.kind == Kind::RoundedFill && call.color == Color::White && same(rect, outer)) {
            assert(call.radius == rect.width / 2 && masks == 0); ++footprints;
          }
          // Then one pre-rendered ink mask: the ball on the orb rect, or ball + ring on the touch circle.
          if (call.kind == Kind::Mask) {
            assert(footprints == 1);
            assert(same(rect, active ? ring : orb));
            assert(call.icon == (active ? apps_orb_icon::kActiveInk : apps_orb_icon::kBallInk));
            ++masks;
          }
          if (rect.x >= slot.right && call.color == Color::Black &&
              ((call.kind == Kind::Fill && rect.height == UNDERLINE_HEIGHT) ||
               (call.kind == Kind::RoundedFill && rect.width == ui::chrome::kDot))) {
            assert(contains(safe, rect));
            assert(rect.x > ring.x+ring.width); ++markers;
          }
          // All orb paint operations fit its circular footprint's bounding box.
          if (rect.x < slot.right && call.kind != Kind::Icon &&
              !(call.kind == Kind::Fill && rect.width > ORB_DIAMETER)) assert(contains(outer, rect));
        }
        assert(footprints == 1 && masks == 1 && icons == 3);
        assert(markers == (active ? 0 : 1));
      }
    }
  }
  assert(minClearance == ui::pick(11, 15));
  assert(allocations == before);
  std::printf("%s layout: 4 orientations x 2 themes x 4 tabs; min bezel clearance %d px; no allocations\n",
              ui::kLargeScreen ? "S31" : "S3", minClearance);
}

void checkDispatch(GfxRenderer& r, int x, int y, MainTab current, MainTab expected, bool consumed) {
  activityManager = {};
  assert(tabAt(x, y, r, current) == expected);
  assert(handleTouch(x, y, r, current) == consumed);
  const bool navigate = expected != MainTab::None && expected != current;
  assert(activityManager.calls == (navigate ? 1 : 0));
  assert(activityManager.last == (navigate ? expected : MainTab::None));
}

void touch() {
  const unsigned before = allocations;
  unsigned points = 0;
  for (int orientation = 0; orientation < 4; ++orientation) {
    GfxRenderer r(orientation);
    const int w = r.getScreenWidth(), h = r.getScreenHeight();
    const Rect orb = getAppsOrbRect(r), bar = getTabBarRect(r);
    const int cx = orb.x+orb.width/2, cy = orb.y+orb.height/2;
    for (MainTab current : {MainTab::None, MainTab::Apps, MainTab::Recent, MainTab::Tasks, MainTab::Me}) {
      const int pad = ORB_HALO + (current == MainTab::Apps ? ORB_ACTIVE_GAP : 0);
      const double radius = orb.width/2.0 + pad;
      // Exhaust every pixel of the raised band, including the empty bounding-box corners.
      for (int y = orb.y-pad-1; y < bar.y; ++y) {
        for (int x = 0; x < w; ++x) {
          const double dx = x+0.5-cx, dy = y+0.5-cy;
          const bool inside = dx*dx+dy*dy <= radius*radius;
          checkDispatch(r, x, y, current, inside ? MainTab::Apps : MainTab::None, inside);
          ++points;
        }
      }
      // Existing full-width bar touch columns and inter-tab gaps are unchanged.
      for (int y = bar.y; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
          assert(tabAt(x, y, r, current) == MainTabs::fromX(x, w)); ++points;
        }
      }
      for (int x = 0; x < w; ++x) checkDispatch(r, x, bar.y, current, MainTabs::fromX(x, w), true);
      checkDispatch(r, cx, orb.y, current, MainTab::Apps, true);
      checkDispatch(r, cx, cy, current, MainTab::Apps, true);
      checkDispatch(r, orb.x-pad, orb.y-pad, current, MainTab::None, false);
      checkDispatch(r, cx, orb.y-pad-1, current, MainTab::None, false);
      for (int x : {-1, w, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()})
        checkDispatch(r, x, cy, current, MainTab::None, false);
      for (int y : {-1, h, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()})
        checkDispatch(r, cx, y, current, MainTab::None, false);
    }
    const int activeTop = orb.y-ORB_HALO-ORB_ACTIVE_GAP;
    checkDispatch(r, cx, activeTop, MainTab::Apps, MainTab::Apps, true);
    checkDispatch(r, cx, activeTop, MainTab::Recent, MainTab::None, false);
  }
  assert(allocations == before);
  std::printf("%s touch: %u pixel checks; 4 orientations; cap/halo/ring/columns/gaps/reselect/offscreen; no allocations\n",
              ui::kLargeScreen ? "S31" : "S3", points);
}

int main(int argc, char** argv) {
  assert(argc == 2);
  if (std::strcmp(argv[1], "layout") == 0) layout();
  else { assert(std::strcmp(argv[1], "touch") == 0); touch(); }
}
"""


def board_geometry():
    """Read the two live profiles without pulling hardware dependencies into host tests."""
    source = (ROOT / "freeink-sdk/libs/hardware/BoardConfig/include/BoardConfig.h").read_text(encoding="utf-8")
    defaults = source.split("struct ViewableInsets {", 1)[1].split("};", 1)[0]
    default_insets = [int(re.search(rf"\b{field}\s*=\s*(\d+)", defaults)[1])
                      for field in ("top", "right", "bottom", "left")]
    sizes, insets = [], []
    for profile in ("METALIO_EINK4", "METALIO_EINK4PLUS"):
        block = source.split(f"constexpr BoardProfile {profile} = {{", 1)[1].split("};", 1)[0]
        native = re.search(r"DisplayController::\w+,\s*(\d+),\s*(\d+)", block)
        sizes.append([int(native[2]), int(native[1])])
        if profile == "METALIO_EINK4":
            # The {} profile member selects the source-defined ViewableInsets defaults.
            if not re.search(r"\{\},\s*0,\s*\{\},\s*false,\s*NO_I2C_FRONTLIGHT", block):
                raise AssertionError("S3 bezel profile changed; inspect its explicit insets")
            insets.append(default_insets)
        else:
            bezel = re.search(r"// Bezel overlap[^\n]*\n\s*\{(\d+),\s*(\d+),\s*(\d+),\s*(\d+)\}", block)
            if not bezel:
                raise AssertionError("S31 bezel profile changed; inspect its explicit insets")
            insets.append(list(map(int, bezel.groups())))
    def array(rows):
        return "{" + ",".join("{" + ",".join(map(str, row)) + "}" for row in rows) + "}"
    return ("#pragma once\ninline constexpr int screenSizes[2][2] = " + array(sizes) + ";\n"
            "inline constexpr int portraitInsets[2][4] = " + array(insets) + ";\n")


class AppsOrbLayoutTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shutil.which(os.environ.get("CXX", "g++")) or shutil.which("clang++")
        cls.prefix = []
        if compiler:
            target_path = lambda p: str(p)
        elif os.name == "nt" and shutil.which("wsl"):
            cls.prefix = ["wsl", "-d", "Ubuntu", "--exec"]
            compiler = "g++"
            def target_path(path):
                return subprocess.check_output(cls.prefix + ["wslpath", "-u", str(path)], text=True).strip()
        else:
            raise unittest.SkipTest("C++20 compiler unavailable; use native G++/Clang or existing WSL Ubuntu")
        cls.temporary = tempfile.TemporaryDirectory(prefix=".apps-orb-host-", dir=ROOT / "test")
        cls.addClassCleanup(cls.temporary.cleanup)
        directory = Path(cls.temporary.name)
        for name, content in {**STUBS, "BoardGeometry.h": board_geometry(), "check.cpp": HARNESS}.items():
            path = directory / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content, encoding="utf-8")
        cls.executables = []
        for large in (0, 1):
            executable = directory / (f"orb-{large}" + (".exe" if os.name == "nt" and not cls.prefix else ""))
            command = cls.prefix + [compiler, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-pedantic",
                                    "-fno-exceptions", "-fno-rtti", "-O2",
                                    f"-DFREEINK_DEVICE_METALIO_EINK4PLUS={large}",
                                    "-I", target_path(directory), "-I", target_path(ROOT / "src"),
                                    target_path(directory / "check.cpp"), "-o", target_path(executable)]
            result = subprocess.run(command, text=True, capture_output=True, timeout=120, cwd=ROOT)
            if result.returncode:
                raise AssertionError(result.stdout + result.stderr)
            cls.executables.append(target_path(executable))

    def run_mode(self, mode):
        for large, executable in enumerate(self.executables):
            with self.subTest(density="S31" if large else "S3"):
                result = subprocess.run(self.prefix + [executable, mode], text=True, capture_output=True,
                                        timeout=30, cwd=ROOT)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                print(result.stdout, end="", flush=True)

    def test_two_density_layout_and_four_orientations(self):
        self.run_mode("layout")

    def test_two_density_touch_matches_draw_geometry(self):
        self.run_mode("touch")


if __name__ == "__main__":
    unittest.main()

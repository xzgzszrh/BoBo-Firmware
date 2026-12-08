"""Run with python test/test_apps_orb_icon.py; no third-party dependencies.

Checks the pre-rendered Apps orb (src/components/icons/appsOrbIcon.h) against its
generator and the tab bar geometry: both densities, ball and active variants.
"""

import importlib.util
import math
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("orb_icons", ROOT / "scripts/generate_apps_orb_icon.py")
icons = importlib.util.module_from_spec(spec)
spec.loader.exec_module(icons)
HELPER = ROOT / "src/components/MainTabBarHelper.h"


def density_values(name):
    helper = HELPER.read_text(encoding="utf-8")
    match = re.search(rf"\b{re.escape(name)}\s*=\s*ui::pick\((\d+),\s*(\d+)\)", helper)
    if not match:
        raise AssertionError(f"Missing two-density constant: {name}")
    return tuple(map(int, match.groups()))


def header_arrays(text):
    """{(branch, name): byte count} for the S31 (#if) and S3 (#else) blocks."""
    s31, s3 = text.split("#else", 1)
    out = {}
    for branch, block in (("S31", s31), ("S3", s3)):
        for name, body in re.findall(r"inline constexpr uint8_t (k\w+)\[\] = \{(.*?)\};", block, re.S):
            out[(branch, name)] = len(re.findall(r"0x[0-9A-F]{2}", body))
    return out


def variants():
    for d in icons.DENSITIES:
        for active in (False, True):
            yield d, active


def radius_of(x, y, size):
    return math.hypot(x + 0.5 - size / 2, y + 0.5 - size / 2)


class AppsOrbIconTest(unittest.TestCase):
    def test_generated_header_matches_script(self):
        self.assertEqual(icons.OUTPUT.read_text(encoding="utf-8"), icons.render_header())

    def test_library_geometry_and_notice(self):
        stroke, tiles = icons.load_geometry()
        self.assertEqual(stroke, 2)
        self.assertEqual(tiles, [(2, 2, 9, 9, 2), (13, 2, 9, 9, 2), (13, 13, 9, 9, 2), (2, 13, 9, 9, 2)])
        self.assertEqual(icons.lucide_layout(), (9, 2))
        notice = (icons.SOURCE.parent / "LICENSE").read_text(encoding="utf-8")
        self.assertIn("Lucide Contributors 2022", notice)
        self.assertIn("Permission to use, copy, modify", notice)

    def test_densities_match_tab_bar_geometry(self):
        self.assertEqual([d.name for d in icons.DENSITIES], ["S3", "S31"])
        for field, constant in (("diameter", "ORB_DIAMETER"), ("halo", "ORB_HALO"),
                                ("active_gap", "ORB_ACTIVE_GAP")):
            self.assertEqual(tuple(getattr(d, field) for d in icons.DENSITIES), density_values(constant))
        arrays = header_arrays(icons.OUTPUT.read_text(encoding="utf-8"))
        for d in icons.DENSITIES:
            for state, size in (("Ball", d.diameter), ("Active", d.active_size)):
                self.assertEqual(arrays[(d.name, f"k{state}Ink")], (size + 7) // 8 * size)
                self.assertEqual(arrays[(d.name, f"k{state}Gray")], (size + 3) // 4 * size)

    def test_glyph_on_whole_pixels_with_round_inner_corners(self):
        tile, gap = icons.lucide_layout()
        for d in icons.DENSITIES:
            with self.subTest(density=d.name):
                # Centered on whole pixels, Lucide proportions, glyph well inside the ball.
                self.assertEqual((d.diameter - d.glyph_span) % 2, 0)
                self.assertAlmostEqual(d.tile / d.glyph_span, tile / (2 * tile + gap), delta=0.02)
                self.assertLess(d.glyph_span / 2 * math.sqrt(2), d.diameter / 2 - d.stroke)
                # Radius clearly above the stroke: the inner corners keep a radius of 2 px or more.
                self.assertGreaterEqual(d.radius - d.stroke, 2)
                ink = icons.ink_rows(d, False)
                start = (d.diameter - d.glyph_span) // 2
                for tx in (start, start + d.tile + d.tile_gap):
                    for ty in (start, start + d.tile + d.tile_gap):
                        self.assertTrue(ink[ty][tx], "outer tile corner is round (ball shows through)")
                        self.assertFalse(ink[ty + d.stroke][tx + d.stroke], "inner tile corner is round")
                        self.assertFalse(ink[ty][tx + d.tile // 2], "tile edge is white")
                        self.assertTrue(ink[ty + d.tile // 2][tx + d.tile // 2], "tile hole shows the ball")

    def test_bitmaps_symmetric_inside_touch_circle_and_distinguishable(self):
        for d, active in variants():
            with self.subTest(density=d.name, active=active):
                ink = icons.ink_rows(d, active)
                gray = icons.gray_rows(d, active)
                size = d.active_size if active else d.diameter
                self.assertEqual((len(ink), {len(row) for row in ink}), (size, {size}))
                # 1 bpp is exactly the >= 50 % half of the 2 bpp levels.
                self.assertEqual(ink, [[level >= 2 for level in row] for row in gray])
                self.assertEqual(ink, [row[::-1] for row in ink])
                self.assertEqual(ink, ink[::-1])
                self.assertEqual(ink, [list(column) for column in zip(*ink)])
                # Same formula as MainTabBarHelper::tabAt: pixel centers inside the touch circle.
                touch = d.diameter + 2 * (d.halo + (d.active_gap if active else 0))
                for y in range(size):
                    for x in range(size):
                        dx, dy = 2 * x + 1 - size, 2 * y + 1 - size
                        if ink[y][x]:
                            self.assertLessEqual(dx * dx + dy * dy, touch * touch)
                # Solid ball between the glyph and the rim.
                glyph = d.glyph_span / 2 * math.sqrt(2)
                for y in range(size):
                    for x in range(size):
                        r = radius_of(x, y, size)
                        if glyph + 1 < r < d.diameter / 2 - 1:
                            self.assertTrue(ink[y][x])
                        elif d.diameter / 2 + 1 < r < size / 2 - d.ring - 1:
                            self.assertFalse(ink[y][x], "white gap between ball and ring")
                        elif active and size / 2 - d.ring + 0.75 <= r <= size / 2 - 0.75:
                            self.assertTrue(ink[y][x], "selected ring is unbroken")
                        elif not active and r > d.diameter / 2 + 1:
                            self.assertFalse(ink[y][x], "unselected orb has no ring")

        for d in icons.DENSITIES:
            # The active variant is the same ball plus the ring.
            ball, active = icons.ink_rows(d, False), icons.ink_rows(d, True)
            offset = d.halo + d.active_gap
            for y in range(d.diameter):
                for x in range(d.diameter):
                    if radius_of(x, y, d.diameter) < d.diameter / 2 + 1:
                        self.assertEqual(active[y + offset][x + offset], ball[y][x])
            self.assertGreater(sum(map(sum, active)), sum(map(sum, ball)))

    def test_renderer_blits_prerendered_orb(self):
        helper = HELPER.read_text(encoding="utf-8")
        body = helper[helper.index("inline void drawAppsOrb("):helper.index("inline void drawBottomBar(")]
        self.assertIn("renderer.drawInkMask(active ? orb::kActiveInk : orb::kBallInk", body)
        self.assertIn("fillCircle(renderer, cx - footprint / 2, cy - footprint / 2, footprint, false)", body)
        for dithered in ("LightGray", "DarkGray", "sqrt"):
            self.assertNotIn(dithered, body)
        self.assertIn("static_assert(apps_orb_icon::kDiameter == ORB_DIAMETER", helper)
        self.assertNotIn("ORB_PANES", helper)


if __name__ == "__main__":
    unittest.main()

# EINK-4-Plus UI density model

This density guide covers the Metalio E-Ink 4 Plus, a 4.7" ED047TC2 at
1216x684 native, used in portrait as **684 x 1216** at roughly **297 PPI**.
The UI was originally laid out for a 3.97" 480x800 panel at roughly 235 PPI.

## Rules

1. **Physical size, not pixel size.** Text, icons and touch targets keep
   about the same physical size as before, so pixel dimensions scale by
   **1.25x** (297 / 235 = 1.26, rounded down slightly to buy density).
2. **Use the extra area for content.** The new glass is ~13% wider and ~20%
   taller physically. After the 1.25x scale there is still room for about one
   more row of covers or list entries per screen. Prefer counts derived from the
   available height over fixed row/column constants.
3. **Minimum touch target 56 px** (about 4.8 mm). The tab bar and primary
   buttons use 70 px.
4. **Respect the bezel.** The glass is overlapped by 6/8/10/8 px
   (top/right/bottom/left in portrait); always lay out inside
   `renderer.getOrientedViewableTRBL()` or the theme safe area.
5. **Even pixel values** for borders, radii and paddings. The panel is 1-bit
   for chrome, so 1 px hairlines read as broken lines; use 2 px
   (`ui::chrome::kHairline` is 1 px on the S3 screens, 2 px here).
6. **Self-drawn chrome goes through `components/UiChrome.h`** (circles,
   capsules, cards, rules, page dots, grille). The helpers take their shape
   from the active theme, so a screen restyles with the theme instead of
   carrying its own radii and strokes. See docs/braun-ui.md.

## Fonts

UI font roles keep their IDs; the resident glyphs behind them are larger.

| Role | Font ID | Was | Now | Line height |
|---|---|---|---|---|
| Small / captions | `SMALL_FONT_ID` | 8 pt | 10 pt | 24 px |
| Body / list rows | `UI_10_FONT_ID` | 10 pt | 12 pt | 29 px |
| Titles | `UI_12_FONT_ID` | 12 pt | 15 pt | 36 px |

Sizes are FreeType points at 150 DPI (`scripts/generate_system_fonts.py`).
The face is FangZheng ZhongYaSong (Noto Sans SC Regular until 2026-11, which
the generator gave the Song face's ascent and descent), so the line heights
above hold for either face.

## Key metrics

| Element | 480x800 | 684x1216 |
|---|---|---|
| Bottom tab bar | 56 px, 32 px icons | 70 px, 40 px icons |
| Status bar band | 28 px | 34 px |
| Header | 84 px | 100 px |
| List row | 40 / 60 px (with subtitle) | 50 / 74 px |
| Menu row | 64 px | 78 px |
| Side padding | 20 px | 24 px |
| Touch tap slop / swipe minimum | 28 / 60 px | 35 / 76 px |

## Refresh

The EPDiy driver refreshes only changed pixels. `FAST_REFRESH` is DU (about
0.25 s, two-level), `HALF_REFRESH` is GC16 on the changed pixels, and
`FULL_REFRESH` is a full-glass GC16 flash. Anti-aliased text overlays run as
GL16 on the gray edge pixels only.

# BoBo brand

The logo is the device's AI key as a capsule, set before the wordmark "BoBo": one
press of that key talks to the AI, a hold records a 闪念胶囊 (a voice capsule).

| File (docs/brand/) | Use |
|---|---|
| `bobo-lockup.svg` | the lockup in colour (orange capsule half), on white |
| `bobo-lockup-transparent.svg` | the same without a background |
| `bobo-lockup-eink.svg` | one colour: the capsule's top half black |
| `bobo-icon.svg` | the app icon: a black rounded tile, the capsule and a white B |
| `bobo-icon-eink.svg` | the app icon in one colour (the capsule's top half white) |

The SVGs and the firmware (`src/components/BoBoBrand.cpp`: `drawLockup()`,
`drawLogo()`) are built from the same numbers; `dev-tools` regenerates the SVGs.

## Construction

Units: the cap height (the B, the capsule) is 100.

| Part | Value |
|---|---|
| B: width; vertical stroke; horizontal strokes and bowls' outer side | 74; 26; 20 |
| B: two equal bowls, each 60 high, overlapping on the middle bar; counters concentric with the bowls | |
| o: diameter (x-height); counter | 72; 26 |
| letter spacing | 6 |
| capsule: width (ends are semicircles); seam between the halves; the bottom half's outline | 36; 4; 6 |
| capsule to B | 14 |
| lockup width | 360 |
| app icon: tile corner radius; the capsule and B's height | 22% of the tile; 50% of the tile |

## Colour

- Black `#000000`, white `#FFFFFF`, and one accent: safety orange `#FF5A1F`, only on
  the capsule's top half.
- On the e-ink panel the orange half is solid black; the bottom half stays an
  outline, so the capsule never reads as a letter "I".

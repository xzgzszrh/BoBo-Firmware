# Braun UI

The default BoBoOS look follows the BoBoCloud website: Dieter Rams' "less
but better". Warm-white matte surfaces become plain white paper, rounded
rectangles and circular controls sit on a strict grid with generous
whitespace, and there is exactly one accent. On a 1-bit panel the palette is
black, white and the two dither patterns, so:

| Website | E-ink |
|---|---|
| warm white surface | white |
| orange accent (selected, primary) | solid black, text and glyphs inverted to white |
| speaker-grille perforation | dot lattice (`ui::chrome::grille`), the 25% `LightGray` dither for flat fills |
| graphite text | black |

The theme is `BraunTheme` (`src/components/themes/braun/`), selected by
default. Its metrics feed every FreeInkUI screen through `uiThemeTokens()`;
screens that draw their own chrome use the helpers in
`src/components/UiChrome.h`, which take their shape from the active theme, so
Lyra and Classic still look like themselves.

## Switching themes

Settings > Display > UI Theme: **Braun** (default), Lyra, Classic,
RoundedRaff. The change applies immediately. The settings file stores the menu
index under `uiTheme` (0 Braun, 1 Lyra, 2 Classic, 3 RoundedRaff) next to
`uiThemeVersion: 2`; files without the version predate this numbering (they
were locked to the cover-grid Lyra look) and start on Braun once.

RoundedRaff's metrics are bare 480x800 pixel values, so on the Plus it renders
small; it is kept for users who chose it before.

## Tokens

All values come from `ui::pick` / `ui::px` (docs/eink4-plus-ui.md); "S3" is the
480x800 3.97" panel, "Plus" the 684x1216 4.7" one.

| Token | S3 | Plus | Use |
|---|---|---|---|
| `kGrid` | 8 | 10 | layout unit; paddings are multiples |
| side padding (`contentSidePadding`, `headerSidePadding`) | 24 | 30 | content column, header title, tab bar rule |
| `kHairline` | 1 | 2 | rules, list separators, card outlines |
| `kStroke` | 2 | 2 | control outlines (buttons, tiles, capsules) |
| `kCardRadius` (`listRowRadius`, `controlRadius`) | 14 | 18 | cards, selection pill, bubbles |
| `kSmallRadius` | 8 | 10 | small chips |
| `sheetRadius` | 16 | 20 | voice sheet, FUI sheets |
| `popupCornerRadius` | 16 | 20 | option dialogs (white card, 2 px border) |
| `kTouch` | 48 | 60 | minimum touch target / primary button height |
| `kDot` | 6 | 8 | page dots, tab indicator |
| `kChevronHalf` | 6 | 8 | half height of the disclosure chevron |
| `kGrillePitch` / dot | 6 / 2 | 8 / 2 | grille texture |
| list row (buttons / subtitle) | 48 / 64 | 60 / 80 | button-board list rows; touch rows use the SDK touch minimum (70 on Plus) |
| list inset + text inset | 16 + 8 | 20 + 10 | row text lands on the side padding line |
| header band | 84 | 100 | unchanged from Lyra, with a hairline rule at the bottom |

Theme metric flags added for Braun (defaults keep the old look, so other
themes and the cloud-app screens built on `uiThemeTokens()` need no change):

| `ThemeMetrics` field | Braun | Effect |
|---|---|---|
| `buttonRadius` | 255 | FUI buttons are capsules (square buttons become circles) |
| `controlStroke` | 2 | buttons outlined at rest, black when selected/pressed; text fields outlined and rounded |
| `solidFocus` | true | the button cursor fills black instead of the LightGray dither |
| `listSeparators` | true | hairline between list rows |
| `listSlideToggles` | true | toggle rows draw round slide switches (`applyThemeListToggles()`) |
| `chromeStyle` | 1 | self-drawn chrome uses circles, capsules, dots and the grille |

## Components

| Component | Where | Braun look |
|---|---|---|
| Header | `BraunTheme::drawHeader` | left title, status strip (clock left; Wi-Fi + battery right), hairline across the content column; status-only strips stay open |
| Section label | `BraunTheme::drawSubHeader`, `chrome::sectionLabel` | small, letter-spaced (text kept as given: SSIDs and MACs stay exact), on a hairline |
| Lists | `uiThemeTokens()`, `UiListActivity` | inset rows, hairline separators, black pill selection with white text; a page ends on a whole row; a short rounded thumb on the right margin only while the list scrolls (no SDK track) |
| Navigation lists | `UiListActivity::navList` (Settings, settings hubs, update, sync status) | the visible rows sit on one inset card (card radius, hairline border); rows that open a page get a 2 px chevron centered on the row instead of the ">" value |
| Disclosure chevron | `chrome::chevron` | 2 px stroke, `kChevronHalf` 6 / 8 px; also on the Me tab rows |
| Toggles | `applyThemeListToggles()` | capsule track, round knob; on = black track, white knob |
| Buttons | `uiThemeTokens()`, `chrome::pill` | outlined capsule; primary = black capsule |
| Toast | `BraunTheme::drawPopup` / `fillPopupProgress` | black capsule, white text, white ring, white progress bar inside |
| Option dialog | `OptionPopup` (tokens) | white card, 2 px border, black pill on the chosen option |
| Button hints | `BraunTheme::drawButtonHints` | hairline capsules above the bottom bezel (button boards only) |
| Menu | `BraunTheme::drawButtonMenu` | one card, hairline-split rows, black bar on the selected row |
| Tab bar | `MainTabBarHelper::drawBottomBar` | hairline top rule, line icons, solid icon + black dot for the current tab |
| App launcher | `AppsActivity` | ET66 round keys (`components/BraunKeys.h`, 64 / 86 px, 2 px outline, SMALL label); the button cursor fills the key black with a white icon; dot page indicator, grille plate beside the title. Other themes keep the rounded tiles |
| Me tab | `MeActivity`, `components/MePageUi` | Braun layout: one page: profile row, 阅读足迹 with thin numerals, the apps' settings in place under letter-spaced labels (AI 助手: 对话服务, 音色, 说话打断, 联网搜索, 音量 — the fields `AiSettingsActivity` and the 声音与 AI table entry use), the 设置 entry (gear key, title, Wi-Fi state, chevron), spec plate right of the Apps orb; the Plus spends its extra height on the section gaps |
| Control center | `FrontlightPanelActivity` | circular buttons with the label below, capsule wide tiles and sliders, hairline task card |
| Voice sheet | `AiAssistantActivity` | white sheet with a 2 px rounded rim, black status capsule with level bars, black user bubble, outlined reply card |
| BoBo account | `BoBoAccountActivity` | left-aligned text, QR on a card, black capsule for the page's action, spec plate (device, firmware) at the foot |
| Progress dialog | `WeReadUi::drawProgressDialog` | white card, floating capsule fill |

## Typography

The UI face is FangZheng ZhongYaSong (方正中雅宋, licensed), the face of the
built-in reading font, pre-rasterized: 8/10/12 pt on the S3, 10/12/15 pt on the
Plus, 2-bit, DEFLATE-compressed, Latin-1 + the common CJK set + every UI string
(4015 code points). The 259 of them ZhongYaSong lacks (« – • NBSP, accented
capitals, some CJK marks, halfwidth forms) come from Source Han Serif SC.
Line heights: S3 19 / 24 / 29 px, Plus 24 / 29 / 36 px. Bold is still the
regular face. The big numerals (`bobo_digits_*`) are ZhongYaSong too, in the
previous Noto Sans SC Light line box.

Rebuild with `python scripts/generate_system_fonts.py` and
`python scripts/generate_digit_fonts.py` (the fallback face is fetched, pinned
and hash-checked, into the gitignored `tools/cache/`); `--face sans` /
`--face light` rebuild the previous Noto Sans SC glyphs. Provenance and
license: `lib/EpdFont/builtinFonts/source/SourceHanSerifSC/` and
`source/NotoSansSC/`. The reading font in the `fonts` partition (`fonts.bin`,
FZZhongYaSong TTF) is unchanged; UI text falls back to it, glyph by glyph,
for characters outside the resident set. A traditional character neither face
has (a 紅樓夢 title) draws as its simplified form (`builtinFonts/bobo_t2s.h`,
`scripts/generate_t2s_table.py`; rerun it after regenerating the UI glyphs).

## Known limits

- FreeInkUI list separators are a 1 px fill in the SDK (`list.h`), so on the
  Plus they are thinner than the 2 px rule elsewhere. A separator-width token
  belongs in freeink-sdk.
- The SDK list has no trailing accessory or group background, so the card and
  chevrons of `navList` are laid out by re-measuring the visible rows
  (`fui::measureListRow`) around `screen.list()`. Lists outside
  `UiListActivity` (and those using a row provider or item window) keep plain
  rows and, on Braun, no scroll indicator.
- `drawIcon` bitmaps only draw black, so the legacy menu marks its selection
  with a bar instead of a black pill.

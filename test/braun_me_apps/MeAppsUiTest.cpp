// Host checks and previews for the v3 我的 page and the Braun v2 应用 page.
//
// run_tests.py compiles, for one board density, the production renderer
// primitives, UiChrome, BraunKeys, MePageUi and ReadingStatsCore, the
// built-in UI and digits fonts (real glyph tables, bitmaps inflated by the real
// FontDecompressor), and verbatim extracts of MainTabBarHelper.h (tab bar and
// Apps orb), MeActivity::metrics() and AppsActivity's grid geometry. Text is
// drawn from the real glyphs at >= 50 % coverage, as UI frames draw it; only
// the header band is approximated (title and hairline, no status strip).
//
//   me-apps-ui check           layout and pixel checks
//   me-apps-ui preview DIR     also writes 1 bpp PBM previews into DIR
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define private public
#include "GfxRenderer.h"
#undef private
#include <EpdFont.h>
#include <EpdFontFamily.h>
#include <FontDecompressor.h>
#include <Utf8.h>

#include "GfxRendererPrimitives.cpp"
#include "ScreenSize.inc"
#include "activities/MainTab.h"
#include "components/AvatarUi.h"
#include "components/BraunKeys.h"
#include "components/MePageUi.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/icons/appIcons.h"
#include "components/icons/appsOrbIcon.h"
#include "components/icons/tabIcons.h"
#include "fontIds.h"
#include "reading/ReadingStatsCore.h"

#if FREEINK_DEVICE_METALIO_EINK4PLUS
#include <builtinFonts/bobo_digits_24.h>
#include <builtinFonts/bobo_ui_10.h>
#include <builtinFonts/bobo_ui_12.h>
#include <builtinFonts/bobo_ui_15.h>
#define FONT_SMALL bobo_ui_10
#define FONT_BODY bobo_ui_12
#define FONT_TITLE bobo_ui_15
#define FONT_STAT bobo_digits_24
#else
#include <builtinFonts/bobo_digits_19.h>
#include <builtinFonts/bobo_ui_10.h>
#include <builtinFonts/bobo_ui_12.h>
#include <builtinFonts/bobo_ui_8.h>
#define FONT_SMALL bobo_ui_8
#define FONT_BODY bobo_ui_10
#define FONT_TITLE bobo_ui_12
#define FONT_STAT bobo_digits_19
#endif

#define CHECK(cond, ...)                                            \
  do {                                                              \
    if (!(cond)) {                                                  \
      std::printf("FAIL %s:%d: %s\n  ", __FILE__, __LINE__, #cond); \
      std::printf(__VA_ARGS__);                                     \
      std::printf("\n");                                            \
      std::exit(1);                                                 \
    }                                                               \
  } while (0)

// ---- text from the real built-in fonts ------------------------------------------

namespace {
EpdFont smallFont(&FONT_SMALL), bodyFont(&FONT_BODY), titleFont(&FONT_TITLE), statFont(&FONT_STAT);
EpdFontFamily smallFamily(&smallFont), bodyFamily(&bodyFont, &bodyFont), titleFamily(&titleFont, &titleFont),
    statFamily(&statFont, &statFont);
FontDecompressor decompressor;
int missingGlyphs = 0;
std::string missingText;

const EpdFontFamily* family(const int fontId) {
  switch (fontId) {
    case SMALL_FONT_ID:
      return &smallFamily;
    case UI_10_FONT_ID:
      return &bodyFamily;
    case UI_12_FONT_ID:
      return &titleFamily;
    case DIGITS_STAT_FONT_ID:
      return &statFamily;
    default:
      return nullptr;
  }
}
}  // namespace

void GfxRenderer::freeBwBufferChunks() {}
void GfxRenderer::clearScreen(const uint8_t color) const { std::memset(frameBuffer, color, frameBufferSize); }

// Font groups are raw DEFLATE: uzlib's checksum helpers are never reached.
extern "C" uint32_t uzlib_adler32(const void*, unsigned int, uint32_t) { return 0; }
extern "C" uint32_t uzlib_crc32(const void*, unsigned int, uint32_t) { return 0; }

void GfxRenderer::getOrientedViewableTRBL(int* top, int* right, int* bottom, int* left) const {
  *top = *right = *bottom = *left = 0;
}

int GfxRenderer::getLineHeight(const int fontId) const {
  const auto* f = family(fontId);
  return f ? f->getData()->advanceY : 0;
}

int GfxRenderer::getFontAscenderSize(const int fontId) const {
  const auto* f = family(fontId);
  return f ? f->getData()->ascender : 0;
}

int GfxRenderer::getTextWidth(const int fontId, const char* text, const EpdFontFamily::Style,
                              const BidiUtils::BidiBaseDir) const {
  const auto* f = family(fontId);
  if (!f || !text || !*text) return 0;
  int w = 0, h = 0;
  f->getTextDimensions(text, &w, &h);
  return w;
}

int GfxRenderer::getTextAdvanceX(const int fontId, const char* text, const EpdFontFamily::Style, const int8_t tracking,
                                 const BidiUtils::BidiBaseDir, const TextMeasureMode) const {
  const auto* f = family(fontId);
  if (!f || !text) return 0;
  int32_t advance = 0;
  int count = 0;
  const auto* p = reinterpret_cast<const unsigned char*>(text);
  while (const uint32_t cp = utf8NextCodepoint(&p)) {
    if (const EpdGlyph* g = f->getGlyph(cp)) advance += g->advanceX;
    ++count;
  }
  return fp4::toPixel(advance) + std::max(0, count - 1) * tracking;
}

std::string GfxRenderer::truncatedText(const int fontId, const char* text, const int maxWidth,
                                       const EpdFontFamily::Style style) const {
  std::string s = text ? text : "";
  if (getTextWidth(fontId, s.c_str(), style) <= maxWidth) return s;
  while (!s.empty()) {
    // Drop the last code point: its continuation bytes, then its lead byte.
    while (!s.empty() && (static_cast<uint8_t>(s.back()) & 0xC0) == 0x80) s.pop_back();
    if (!s.empty()) s.pop_back();
    const std::string t = s + "\xE2\x80\xA6";
    if (getTextWidth(fontId, t.c_str(), style) <= maxWidth) return t;
  }
  return s;
}

void GfxRenderer::drawText(const int fontId, const int x, const int y, const char* text, const bool black,
                           const EpdFontFamily::Style, const BidiUtils::BidiBaseDir, const int8_t tracking) const {
  const auto* f = family(fontId);
  if (!f || !text) return;
  const EpdFontData* data = f->getData();
  const int baseline = y + data->ascender;
  int penX = x;
  int32_t prevAdvance = 0;
  uint32_t prevCp = 0;
  const auto* p = reinterpret_cast<const unsigned char*>(text);
  while (const uint32_t cp = utf8NextCodepoint(&p)) {
    if (!f->hasCodepoint(cp)) {
      ++missingGlyphs;
      missingText = text;
      continue;
    }
    const EpdGlyph* glyph = f->getGlyph(cp);
    if (!glyph) continue;
    if (prevCp) penX += fp4::toPixel(prevAdvance + f->getKerning(prevCp, cp)) + tracking;
    const uint8_t* bits = data->groups ? decompressor.getBitmap(data, glyph, static_cast<uint32_t>(glyph - data->glyph))
                                       : data->bitmap + glyph->dataOffset;
    if (bits) {
      for (int i = 0; i < glyph->width * glyph->height; ++i) {
        const int v =
            data->is2Bit ? (bits[i >> 2] >> ((3 - (i & 3)) * 2)) & 3 : ((bits[i >> 3] >> (7 - (i & 7))) & 1) * 3;
        if (v >= 2) drawPixel(penX + glyph->left + i % glyph->width, baseline - glyph->top + i / glyph->width, black);
      }
    }
    prevAdvance = glyph->advanceX;
    prevCp = cp;
  }
}

// The account picture is a cached download on the device; draw the outline.
void avatar::draw(const GfxRenderer& renderer, const int x, const int y, const int d) {
  drawDefault(renderer, x, y, d);
}
void avatar::drawDefault(const GfxRenderer& renderer, const int x, const int y, const int d) {
  ui::chrome::strokeCircle(renderer, x, y, d);
  const int head = d * 3 / 10;
  ui::chrome::strokeCircle(renderer, x + (d - head) / 2, y + d / 5, head);
  renderer.drawArc(d * 27 / 100, x + d / 2, y + d * 85 / 100, -1, -1, 2, true);
  renderer.drawArc(d * 27 / 100, x + d / 2, y + d * 85 / 100, 1, -1, 2, true);
}

// ---- production extracts ----------------------------------------------------------

#include "TabBar.inc"  // MainTabBarHelper: tab bar, Apps orb and their constants

class MeActivity {
 public:
  explicit MeActivity(GfxRenderer& r) : renderer(r) {}
  meui::Metrics metrics() const;
  GfxRenderer& renderer;
};
#include "MeMetrics.inc"  // meui::Metrics MeActivity::metrics() const

struct UiScaleSpecStub {
  int titleFontId;
};
inline UiScaleSpecStub uiScaleSpec() { return {UI_12_FONT_ID}; }
class AppsActivity {
 public:
  struct Grid {
    int x, top, bottom, cellW, cellH, cols, tile, headerH;
  };
  explicit AppsActivity(GfxRenderer& r) : renderer(r) {}
  Grid grid() const;
  GfxRenderer& renderer;
};
#include "AppsGrid.inc"  // AppsActivity's constants, drawGrillePlate() and grid()

// ---- panel --------------------------------------------------------------------------

namespace {

constexpr int kPanelW = ui::kLargeScreen ? 1216 : 800;
constexpr int kPanelH = ui::kLargeScreen ? 684 : 480;

struct Panel {
  HalDisplay display;
  std::vector<uint8_t> fb;
  GfxRenderer r;
  Panel() : fb(static_cast<size_t>(kPanelW) * kPanelH / 8, 0xFF), r(display) {
    r.frameBuffer = fb.data();
    r.panelWidth = static_cast<uint16_t>(kPanelW);
    r.panelHeight = static_cast<uint16_t>(kPanelH);
    r.panelWidthBytes = static_cast<uint16_t>(kPanelW / 8);
    r.frameBufferSize = static_cast<uint32_t>(fb.size());
    r.setOrientation(GfxRenderer::Portrait);
  }
  int width() const { return r.getScreenWidth(); }
  int height() const { return r.getScreenHeight(); }
  bool ink(const int x, const int y) const {
    if (x < 0 || y < 0 || x >= width() || y >= height()) return false;
    int px = 0, py = 0;
    gfxInternal::rotateCoordinates(r.getOrientation(), x, y, &px, &py, r.panelWidth, r.panelHeight);
    return ((fb[py * r.panelWidthBytes + px / 8] >> (7 - px % 8)) & 1) == 0;
  }
  int inkIn(const int x, const int y, const int w, const int h) const {
    int n = 0;
    for (int yy = y; yy < y + h; ++yy)
      for (int xx = x; xx < x + w; ++xx) n += ink(xx, yy);
    return n;
  }
  void save(const std::string& path) const {
    FILE* f = std::fopen(path.c_str(), "wb");
    CHECK(f, "cannot write %s", path.c_str());
    std::fprintf(f, "P4\n%d %d\n", width(), height());
    std::vector<uint8_t> row((width() + 7) / 8);
    for (int y = 0; y < height(); ++y) {
      std::fill(row.begin(), row.end(), 0);
      for (int x = 0; x < width(); ++x)
        if (ink(x, y)) row[x / 8] |= static_cast<uint8_t>(0x80 >> (x % 8));
      std::fwrite(row.data(), 1, row.size(), f);
    }
    std::fclose(f);
  }
};

// The Braun header band, approximated: title on the content row, hairline.
void header(const GfxRenderer& r, const char* title) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int rowTop = m.topPadding + m.batteryBarHeight;
  const int rowH = m.headerHeight - m.batteryBarHeight;
  r.drawText(UI_12_FONT_ID, m.headerSidePadding, rowTop + (rowH - r.getLineHeight(UI_12_FONT_ID)) / 2, title);
  ui::chrome::rule(r, m.headerSidePadding,
                   m.topPadding + m.headerHeight - ui::chrome::kHairline - ui::chrome::kGrid / 4,
                   r.getScreenWidth() - m.headerSidePadding * 2);
}

// ---- 我的 ---------------------------------------------------------------------------

// The page of a signed-in account with four apps the AI can use.
meui::Data sampleMe() {
  meui::Data d;
  d.name = "小周";
  d.account = "BoBo 账号 · 已同步";
  d.aiLabel = "我的 AI";
  d.assistant = {"助手", "BoBo AI · 已就绪"};
  d.abilities = {"能力", "4 个应用"};
  for (const char* key : {"微", "天", "手", "记"})
    std::snprintf(d.abilityKeys[d.abilityKeyCount++], sizeof(d.abilityKeys[0]), "%s", key);
  d.keptLabel = "BoBo 记下的";
  d.records[0] = {"胶囊仓", "1 条待上传"};
  d.records[1] = {"手账", "BoBo 每晚写一篇"};
  d.records[2] = {"记忆", "BoBo 记得的事"};
  d.todayLabel = "今天";
  const char* values[] = {"3", "50", "86"};
  const char* units[] = {"条", "分钟", "分钟"};
  const char* labels[] = {"胶囊", "专注", "阅读"};
  for (int i = 0; i < 3; ++i) {
    std::snprintf(d.statValue[i], sizeof(d.statValue[i]), "%s", values[i]);
    d.statUnit[i] = units[i];
    d.statLabel[i] = labels[i];
  }
  d.readingTitle = "阅读统计";
  d.readingValue = "本周 3.5 小时 · 累计 126 小时 · 连续 12 天";
  d.settingsTitle = "设置";
  d.settingsStatus = "Wi-Fi 已连接 · 蓝牙未连接";
  d.plate = ui::kLargeScreen ? "BoBo 4.7 · 2.4.0 (240)" : "BoBo 3.97 · 2.4.0 (240)";
  return d;
}

bool overlaps(const meui::Box& a, const meui::Box& b) {
  return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

void checkMe(const std::string& previewDir) {
  Panel panel;
  const GfxRenderer& r = panel.r;
  const int w = panel.width(), h = panel.height();
  MeActivity activity(panel.r);
  const meui::Metrics m = activity.metrics();
  const meui::Data data = sampleMe();
  const meui::Layout l = meui::layout(m);
  const int column = w - 2 * m.side;
  std::printf("me %dx%d: top %d, contentBottom %d, tabTop %d, plateY %d, settingsBottom %d, spare %d\n", w, h, m.top,
              m.contentBottom, m.tabTop, l.plateY, l.settingsBottom, l.spare);
  std::printf("  profile %d+%d rule %d ai %d/%d+%d kept %d/%d+%d today %d stats %d..%d settings %d/%d..%d\n",
              l.avatarY, l.avatarD, l.ruleY, l.aiLabelY, l.aiCard.y, l.aiCard.h, l.keptLabelY, l.keptCard.y,
              l.keptCard.h, l.todayLabelY, l.statsTop, l.statsBottom, l.settingsRuleY, l.keyTop, l.settingsBottom);

  // It fits: 设置 ends above the orb's ring and leaves air above the plate,
  // which sits on its own line right of the orb, above the tab rule.
  // No font map on the host: statCap is the fallback, which must match the face.
  CHECK(m.statCap == statFamily.getGlyph('0')->top, "stat digit height %d, the face's '0' %d", m.statCap,
        statFamily.getGlyph('0')->top);
  CHECK(l.spare >= 0, "page overflows by %d px", -l.spare);
  CHECK(l.settingsBottom <= m.contentBottom, "settings end at %d, content limit %d", l.settingsBottom,
        m.contentBottom);
  // Top to bottom without overlaps: profile, rule, 我的 AI, BoBo 记下的, 今天, rule, 设置.
  CHECK(l.avatarY >= m.top && l.ruleY > l.avatarY + l.avatarD, "profile row");
  CHECK(l.aiLabelY > l.ruleY && l.aiCard.y >= l.aiLabelY + m.smallH, "我的 AI label over its card");
  CHECK(l.aiCard.h == meui::kAiRows * l.rowH && l.keptCard.h == meui::kRecords * l.rowH, "card heights");
  CHECK(l.keptLabelY >= l.aiCard.y + l.aiCard.h && l.keptCard.y >= l.keptLabelY + m.smallH,
        "BoBo 记下的 label over its card");
  CHECK(l.todayLabelY >= l.keptCard.y + l.keptCard.h && l.statsTop >= l.todayLabelY + m.smallH,
        "今天 under the records");
  CHECK(l.readingY >= l.statsBottom && l.readingBottom > l.readingY + m.smallH, "阅读统计 under the readings");
  CHECK(l.settingsRuleY >= l.readingBottom && l.keyTop > l.settingsRuleY, "settings under the readings");
  CHECK(l.rowH >= ui::chrome::kTouch, "rows of %d px", l.rowH);
  CHECK(l.plateY + m.smallH <= m.tabTop, "plate %d+%d crosses the tab rule %d", l.plateY, m.smallH, m.tabTop);
  CHECK(l.grille.x >= m.plateLeft, "grille at %d, orb ends at %d", l.grille.x, m.plateLeft);
  // On the Plus the extra height goes to the gaps, not to new content.
  if (ui::kLargeScreen) CHECK(l.spare < ui::pick(40, 60) * 4, "%d px left unused at the foot", l.spare);

  // Touch targets: big enough, inside the page, not overlapping.
  for (int i = 0; i < meui::kItemCount; ++i) {
    const meui::Box& b = l.items[i];
    CHECK(b.w >= ui::chrome::kTouch && b.h >= ui::chrome::kTouch, "item %d is %dx%d", i, b.w, b.h);
    CHECK(b.x >= 0 && b.x + b.w <= w && b.y >= m.top && b.y + b.h <= m.contentBottom, "item %d at %d,%d %dx%d", i, b.x,
          b.y, b.w, b.h);
    for (int j = 0; j < i; ++j) CHECK(!overlaps(b, l.items[j]), "items %d and %d overlap", i, j);
  }

  panel.r.clearScreen();
  meui::draw(panel.r, l, data, -1);
  CHECK(missingGlyphs == 0, "%d glyphs missing, e.g. in \"%s\"", missingGlyphs, missingText.c_str());
  // Nothing above the header's foot; below the content limit only the plate.
  CHECK(panel.inkIn(0, 0, w, m.top) == 0, "ink in the header band");
  for (int y = m.contentBottom; y < h; ++y)
    for (int x = 0; x < w; ++x)
      if (panel.ink(x, y)) CHECK(x >= m.plateLeft && y >= l.plateY && y < m.tabTop, "stray ink at %d,%d", x, y);
  // The plate's grille stays left of its text.
  const int plateTextX = m.side + column - r.getTextWidth(SMALL_FONT_ID, data.plate.c_str());
  CHECK(panel.inkIn(l.grille.x, l.grille.y, l.grille.w, l.grille.h) > 0, "no grille on the plate");
  CHECK(l.grille.x + ui::chrome::kGrid < plateTextX, "grille under the plate text");

  // The rules under the profile and over 设置, across the column.
  const int hairline = ui::chrome::kHairline;
  CHECK(panel.inkIn(m.side, l.ruleY, column, hairline) == column * hairline, "profile rule");
  CHECK(panel.inkIn(m.side, l.settingsRuleY, column, hairline) == column * hairline, "settings rule");
  CHECK(panel.inkIn(w - m.side - ui::chrome::kChevronWidth, l.avatarY, ui::chrome::kChevronWidth, l.avatarD) > 0,
        "profile chevron");

  // Readings: each numeral and unit stays in its column, on one baseline
  // (minutes turn to hours from 1000, so three digits is the widest).
  const int colW = column / 3;
  for (int i = 0; i < 3; ++i) {
    const int x = m.side + i * colW + (i ? ui::pick(18, 22) : 0);
    const int right =
        x + r.getTextWidth(DIGITS_STAT_FONT_ID, "999") + ui::pick(4, 5) + r.getTextWidth(SMALL_FONT_ID, data.statUnit[i]);
    CHECK(right < m.side + (i + 1) * colW, "reading %d (999 %s) is %d px past its column", i, data.statUnit[i],
          right - (m.side + (i + 1) * colW));
  }
  // The digits' ink ends on the baseline (round figures may hang below it by
  // the face's own overshoot) and starts statCap above it.
  const int x0 = m.side;
  const int digitsW = r.getTextWidth(DIGITS_STAT_FONT_ID, data.statValue[0]);
  const EpdGlyph* zero = statFamily.getGlyph('0');
  const int overshoot = std::max(0, zero->height - zero->top);
  CHECK(panel.inkIn(x0, l.statsBaseline - m.statCap - 3, digitsW, 2) == 0, "digits taller than statCap");
  CHECK(panel.inkIn(x0, l.statsBaseline - m.statCap - 1, digitsW, 3) > 0, "digits shorter than statCap");
  CHECK(panel.inkIn(x0, l.statsBaseline + overshoot + 1, digitsW, 2) == 0, "digits below the baseline");
  CHECK(panel.inkIn(x0, l.statsBaseline - 2, digitsW, 2) > 0, "digits do not reach the baseline");

  // The cards: labels, outlines, and on every row its title, its value
  // right-aligned before the chevron, and the chevron.
  CHECK(panel.inkIn(m.side, l.aiLabelY, column, m.smallH) > 0, "我的 AI label");
  CHECK(panel.inkIn(m.side, l.keptLabelY, column, m.smallH) > 0, "BoBo 记下的 label");
  CHECK(panel.inkIn(m.side, l.todayLabelY, column, m.smallH) > 0, "今天 label");
  CHECK(panel.ink(l.aiCard.x, l.aiCard.y + l.aiCard.h / 2) && panel.ink(l.keptCard.x, l.keptCard.y + l.keptCard.h / 2),
        "card outlines");
  struct CardRow {
    int y;
    const meui::Row* row;
  };
  const CardRow rows[] = {{l.aiCard.y, &data.assistant},
                          {l.aiCard.y + l.rowH, &data.abilities},
                          {l.keptCard.y, &data.records[0]},
                          {l.keptCard.y + l.rowH, &data.records[1]},
                          {l.keptCard.y + 2 * l.rowH, &data.records[2]}};
  const int inset = ui::chrome::kGrid * 2;
  const int chevronX = m.side + column - inset - ui::chrome::kChevronWidth;
  for (const CardRow& row : rows) {
    CHECK(panel.inkIn(m.side + inset, row.y + 2, column / 4, l.rowH - 4) > 0, "row %s: no title", row.row->title);
    CHECK(panel.inkIn(chevronX, row.y + 2, ui::chrome::kChevronWidth, l.rowH - 4) > 0, "row %s: no chevron",
          row.row->title);
    const int valueRight = chevronX - ui::chrome::kGrid;
    CHECK(panel.inkIn(m.side + column / 2, row.y + 2, valueRight - (m.side + column / 2), l.rowH - 4) > 0,
          "row %s: no value", row.row->title);
    CHECK(panel.inkIn(valueRight + 1, row.y + 2, chevronX - valueRight - 2, l.rowH - 4) == 0,
          "row %s: value runs into the chevron", row.row->title);
  }
  // 能力: the apps' keys between the title and the value, a ring with a letter.
  const int keyD = ui::pick(28, 36);
  const int keyX = m.side + inset + r.getTextWidth(UI_10_FONT_ID, data.abilities.title) + ui::chrome::kGrid * 3;
  const int keyCy = l.aiCard.y + l.rowH + l.rowH / 2;
  CHECK(panel.ink(keyX + keyD / 2, keyCy - keyD / 2) && panel.ink(keyX + keyD / 2, keyCy + keyD / 2 - 1),
        "first ability key ring");
  CHECK(panel.inkIn(keyX + 4, keyCy - keyD / 2 + 4, keyD - 8, keyD - 8) > 0, "first ability key letter");
  const int lastKeyX = keyX + 3 * (keyD + ui::pick(6, 8));
  CHECK(panel.ink(lastKeyX + keyD / 2, keyCy - keyD / 2), "four ability keys");

  // 设置: a 2 px ring with the gear inside, then the title and status lines.
  CHECK(panel.ink(l.keyCx, l.keyTop) && panel.ink(l.keyCx, l.keyTop + 1), "settings key ring");
  CHECK(!panel.ink(l.keyCx, l.keyTop + ui::chrome::kStroke + 1), "settings key ring too thick");
  CHECK(panel.inkIn(l.keyCx - ui::keys::kGlyphBox / 2, l.keyCy - ui::keys::kGlyphBox / 2, ui::keys::kGlyphBox,
                    ui::keys::kGlyphBox) > 30,
        "settings key glyph");
  CHECK(l.settingsTextX >= l.keyCx + l.keyD / 2, "settings title under the key");
  CHECK(panel.inkIn(l.settingsTextX, l.settingsTitleY, w - m.side - l.settingsTextX, m.titleH) > 0, "settings title");
  CHECK(panel.inkIn(l.settingsTextX, l.settingsStatusY, w - m.side - l.settingsTextX, m.smallH) > 0,
        "settings status");
  if (!previewDir.empty()) {
    header(panel.r, "我的");
    MainTabBarHelper::drawBottomBar(panel.r, MainTab::Me);
    panel.save(previewDir + "/me.pbm");
  }

  // Button cursor: the settings key fills black with the gear in white; a row
  // gets a bar in the left margin, the other rows none.
  panel.r.clearScreen();
  meui::draw(panel.r, l, data, meui::kSettings);
  CHECK(panel.ink(l.keyCx, l.keyTop + ui::chrome::kStroke + 2), "focused key is not filled");
  CHECK(panel.inkIn(l.keyCx - ui::keys::kGlyphBox / 2, l.keyCy - ui::keys::kGlyphBox / 2, ui::keys::kGlyphBox,
                    ui::keys::kGlyphBox) < ui::keys::kGlyphBox * ui::keys::kGlyphBox - 30,
        "focused key has no white glyph");
  panel.r.clearScreen();
  meui::draw(panel.r, l, data, meui::kJournal);
  const meui::Box row = l.items[meui::kJournal];
  CHECK(panel.inkIn(0, row.y, m.side - 2, row.h) > 0, "selected row has no bar");
  const meui::Box other = l.items[meui::kCapsules];
  CHECK(panel.inkIn(0, other.y, m.side - 2, other.h) == 0, "a bar beside a row that is not selected");
  if (!previewDir.empty()) {
    meui::draw(panel.r, l, data, meui::kJournal);
    header(panel.r, "我的");
    MainTabBarHelper::drawBottomBar(panel.r, MainTab::Me);
    panel.save(previewDir + "/me-cursor.pbm");
  }
}

// ---- 应用 ---------------------------------------------------------------------------

void checkApps(const std::string& previewDir) {
  Panel panel;
  const GfxRenderer& r = panel.r;
  const int w = panel.width();
  AppsActivity activity(panel.r);
  const AppsActivity::Grid g = activity.grid();
  std::printf("apps: key %d, cell %dx%d, top %d, bottom %d\n", g.tile, g.cellW, g.cellH, g.top, g.bottom);
  CHECK(g.tile == ui::keys::kAppKey && g.cols == 4, "Braun grid uses 4 columns of round keys");
  CHECK(g.cellW >= g.tile + ui::chrome::kGrid, "keys touch at %d px cells", g.cellW);
  const int labelH = r.getLineHeight(SMALL_FONT_ID);
  CHECK(g.tile + kKeyLabelGap + labelH + ui::chrome::kGrid <= g.cellH, "label runs into the next row");

  // A page like the launcher's first: the built-ins, then the installed section.
  struct App {
    const freeink::Icon* icon;
    const char* label;
  };
  const App apps[] = {{&icon_app_weread, "微信读书"}, {&icon_app_inbox, "胶囊仓"},      {&icon_app_journal, "手账"},
                      {&icon_app_memory, "记忆"},     {&icon_app_assistant, "AI 助手"}, {&icon_app_transfer, "传书"},
                      {&icon_app_store, "应用商店"}};
  const int count = static_cast<int>(sizeof(apps) / sizeof(apps[0]));
  panel.r.clearScreen();
  header(panel.r, "应用");
  drawGrillePlate(panel.r, UITheme::getInstance().getMetrics(), "应用");
  int y = g.top;
  const auto heading = [&](const char* text) {
    const int ly = y + (g.headerH - labelH) / 2;
    ui::chrome::sectionLabel(r, g.x, ly, text);
    const int ruleX = g.x + ui::chrome::sectionLabelWidth(r, text) + ui::chrome::kGrid;
    ui::chrome::rule(r, ruleX, ly + labelH / 2, w - g.x - ruleX);
    y += g.headerH;
  };
  heading("内置应用  7");
  for (int i = 0; i < count; ++i) {
    const int col = i % g.cols;
    if (i && col == 0) y += g.cellH;
    ui::keys::Face face;
    face.icon = apps[i].icon;
    const int cx = g.x + col * g.cellW + g.cellW / 2;
    ui::keys::roundKey(r, cx, y + g.tile / 2, g.tile, face, i == 0);
    ui::keys::label(r, cx, y + g.tile + kKeyLabelGap, g.cellW - ui::pick(6, 8), apps[i].label);
    if (i == 0) {
      const int inner = g.tile / 3;
      CHECK(panel.ink(cx, y + ui::chrome::kStroke + 2), "focused app key is not black");
      CHECK(panel.inkIn(cx - inner / 2, y + (g.tile - inner) / 2, inner, inner) < inner * inner,
            "focused app glyph is not white");
    } else {
      CHECK(panel.ink(cx, y) && !panel.ink(cx, y + ui::chrome::kStroke + 1), "app key %d ring", i);
    }
  }
  y += g.cellH;
  heading("已安装  1");
  // An installed app without an icon shows its first character.
  ui::keys::Face letter;
  letter.text = "米";
  letter.textFont = UI_12_FONT_ID;
  ui::keys::roundKey(r, g.x + g.cellW / 2, y + g.tile / 2, g.tile, letter, false);
  ui::keys::label(r, g.x + g.cellW / 2, y + g.tile + kKeyLabelGap, g.cellW - ui::pick(6, 8), "米家");
  y += g.cellH;
  CHECK(y <= g.bottom, "the sample page overflows (%d > %d)", y, g.bottom);
  CHECK(missingGlyphs == 0, "%d glyphs missing, e.g. in \"%s\"", missingGlyphs, missingText.c_str());
  if (!previewDir.empty()) {
    MainTabBarHelper::drawBottomBar(panel.r, MainTab::Apps);
    panel.save(previewDir + "/apps.pbm");
  }
}

// The four device glyphs in a 1 px grid, for review in the log.
void printGlyphs() {
  Panel panel;
  const int box = ui::keys::kGlyphBox;
  const ui::keys::Glyph glyphs[] = {ui::keys::Glyph::Wifi, ui::keys::Glyph::Display, ui::keys::Glyph::Sleep,
                                    ui::keys::Glyph::System};
  for (int i = 0; i < 4; ++i) ui::keys::drawGlyph(panel.r, glyphs[i], box / 2 + i * (box + 4), box / 2, true);
  for (int y = 0; y < box; ++y) {
    std::string line;
    for (int x = 0; x < 4 * (box + 4); ++x) line += panel.ink(x, y) ? '#' : '.';
    std::printf("  %s\n", line.c_str());
  }
  int gear = 0;
  for (int y = 0; y < box; ++y)
    for (int x = 3 * (box + 4); x < 3 * (box + 4) + box; ++x) gear += panel.ink(x, y);
  CHECK(gear > 60 && gear < box * box / 2, "gear glyph has %d px", gear);
}

}  // namespace

int main(const int argc, char** argv) {
  CHECK(argc >= 2, "usage: me-apps-ui check | preview DIR");
  const std::string mode = argv[1];
  const std::string dir = mode == "preview" && argc >= 3 ? argv[2] : "";
  CHECK(decompressor.init(), "font decompressor");
  printGlyphs();
  checkMe(dir);
  checkApps(dir);
  std::printf("PASS braun_me_apps/%s\n", ui::kLargeScreen ? "plus" : "s3");
  return 0;
}

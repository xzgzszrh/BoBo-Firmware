#include "MePageUi.h"

#include <GfxRenderer.h>

#include <algorithm>

#include "components/AvatarUi.h"
#include "components/BraunKeys.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"

namespace meui {

namespace chrome = ui::chrome;

namespace {

// Sizes on the S3; the Plus is about 1.25x.
constexpr int kAvatar = ui::pick(56, 70);
constexpr int kAvatarTextGap = ui::pick(16, 20);
constexpr int kNameGap = ui::pick(3, 4);
// A section's label sits this far above its card; the rows are the touch minimum.
constexpr int kLabelGap = ui::pick(7, 9);
constexpr int kRowH = ui::pick(48, 60);
// 能力's keys: small discs with an app's first character, after the title.
constexpr int kAbilityKey = ui::pick(28, 36);
constexpr int kAbilityGap = ui::pick(6, 8);
// 今天: the numerals under their label, each column's label under its numeral.
constexpr int kLabelToStats = ui::pick(14, 18);
constexpr int kStatLabelGap = ui::pick(8, 10);
constexpr int kStatInset = ui::pick(18, 22);
constexpr int kUnitGap = ui::pick(4, 5);
// 阅读统计's line: this far under the numerals' labels, a little air under it.
constexpr int kReadingGap = ui::pick(6, 8);
constexpr int kReadingPad = ui::pick(2, 3);
// The spec plate: its text sits this far above the tab rule, with at least
// kPlateAir between it and the 设置 band.
constexpr int kPlateGap = ui::pick(8, 10);
constexpr int kPlateAir = ui::pick(20, 26);
constexpr int kGrilleW = ui::pick(60, 76);
constexpr int kGrilleH = ui::pick(14, 18);
// Button cursor on the profile and the card rows: a bar in the left margin.
constexpr int kBarInset = ui::pick(10, 12);
constexpr int kBarW = ui::pick(3, 4);
constexpr int kBarH = ui::pick(26, 32);

// Gaps between the blocks, from the S3 mockup; the page's spare height is spread over them.
enum Gap { kTopGap, kProfileGap, kRuleGap, kAiGap, kKeptGap, kStatsGap, kSettingsGap, kGapCount };
constexpr int kBaseGaps[kGapCount] = {ui::pick(12, 15), ui::pick(12, 15), ui::pick(12, 15), ui::pick(14, 18),
                                      ui::pick(14, 18), ui::pick(8, 10),  ui::pick(10, 12)};
// A stretched gap stays under this multiple of its base; the rest stays at the foot.
constexpr int kMaxStretch = 3;

// Where a card row left room between its title and its value.
struct Span {
  int left = 0, right = 0;
};

// One card row: the title at the left, the value and a chevron at the right,
// an inset hairline above every row but the first.
Span drawRow(const GfxRenderer& renderer, const Box& card, const int rowY, const int rowH, const bool first,
             const Row& row) {
  const int inset = chrome::kGrid * 2;
  if (!first) chrome::rule(renderer, card.x + inset, rowY, card.w - inset * 2);
  const int titleX = card.x + inset;
  const int accessoryRight = card.x + card.w - inset;
  chrome::chevron(renderer, accessoryRight, rowY + rowH / 2);
  const int valueRight = accessoryRight - chrome::kChevronWidth - chrome::kGrid;
  const char* title = row.title ? row.title : "";
  const int titleW = std::max(0, std::min(renderer.getTextWidth(UI_10_FONT_ID, title), valueRight - titleX));
  renderer.drawText(UI_10_FONT_ID, titleX, chrome::textTop(renderer, UI_10_FONT_ID, rowY, rowH),
                    renderer.truncatedText(UI_10_FONT_ID, title, titleW).c_str());
  Span span{titleX + titleW, valueRight};
  const int valueLeft = span.left + chrome::kGrid * 2;
  if (!row.value.empty() && valueRight > valueLeft) {
    const auto value = renderer.truncatedText(SMALL_FONT_ID, row.value.c_str(), valueRight - valueLeft);
    span.right = valueRight - renderer.getTextWidth(SMALL_FONT_ID, value.c_str());
    renderer.drawText(SMALL_FONT_ID, span.right, chrome::textTop(renderer, SMALL_FONT_ID, rowY, rowH), value.c_str());
  }
  return span;
}

}  // namespace

int statFont() { return DIGITS_STAT_FONT_ID; }

// The thin digits keep the face's own line box (taller than the figures), so
// the numerals are placed by their baseline and this measured digit height,
// never by the line height.
int statCap(const GfxRenderer& renderer) {
  const auto& fonts = renderer.getFontMap();
  const auto it = fonts.find(DIGITS_STAT_FONT_ID);
  if (it != fonts.end())
    if (const EpdGlyph* zero = it->second.getGlyph('0')) return zero->top;
  return ui::pick(31, 39);
}

Layout layout(const Metrics& m) {
  Layout l;
  const int column = m.width - 2 * m.side;
  const int keyD = ui::keys::kDeviceKey;
  l.rowH = kRowH;
  l.plateY = m.tabTop - kPlateGap - m.smallH;
  const int bottom = std::min(m.contentBottom, l.plateY - kPlateAir);

  // Fixed blocks, then the gaps: stretched on a tall screen, squeezed (to at
  // most half) on a short one.
  const int labelH = m.smallH + kLabelGap;
  const int blocks = kAvatar + chrome::kHairline + labelH + kAiRows * kRowH + labelH + kRecords * kRowH +
                     m.smallH + kLabelToStats + m.statCap + kStatLabelGap + m.smallH + kReadingGap + m.smallH +
                     kReadingPad + chrome::kHairline + keyD;
  int gaps[kGapCount];
  int gapSum = 0;
  for (int i = 0; i < kGapCount; ++i) gapSum += (gaps[i] = kBaseGaps[i]);
  const int spare = bottom - (m.top + blocks + gapSum);
  if (spare > 0) {
    const int share = spare / kGapCount;
    for (int i = 0; i < kGapCount; ++i)
      gaps[i] += std::min(share + (i < spare % kGapCount ? 1 : 0), kBaseGaps[i] * (kMaxStretch - 1));
  } else if (spare < 0) {
    int deficit = -spare;
    for (int i = 0; i < kGapCount && deficit > 0; ++i) {
      const int cut = std::min(deficit, kBaseGaps[i] / 2);
      gaps[i] -= cut;
      deficit -= cut;
    }
  }

  // Profile row; its target reaches halfway into the gaps around it.
  int y = m.top + gaps[kTopGap];
  l.avatarX = m.side;
  l.avatarY = y;
  l.avatarD = kAvatar;
  l.textX = m.side + kAvatar + kAvatarTextGap;
  l.nameY = y + (kAvatar - (m.titleH + kNameGap + m.smallH)) / 2;
  l.accountY = l.nameY + m.titleH + kNameGap;
  l.items[kProfile] = {0, y - gaps[kTopGap] / 2, m.width, kAvatar + (gaps[kTopGap] + gaps[kProfileGap]) / 2};
  y += kAvatar + gaps[kProfileGap];
  l.ruleY = y;
  y += chrome::kHairline + gaps[kRuleGap];

  // 我的 AI: 助手, 能力.
  l.aiLabelY = y;
  l.aiCard = {m.side, y + labelH, column, kAiRows * kRowH};
  l.items[kAssistant] = {0, l.aiCard.y, m.width, kRowH};
  l.items[kAbilities] = {0, l.aiCard.y + kRowH, m.width, kRowH};
  y = l.aiCard.y + l.aiCard.h + gaps[kAiGap];

  // BoBo 记下的: 胶囊仓, 手账, 记忆.
  l.keptLabelY = y;
  l.keptCard = {m.side, y + labelH, column, kRecords * kRowH};
  for (int i = 0; i < kRecords; ++i) l.items[kCapsules + i] = {0, l.keptCard.y + i * kRowH, m.width, kRowH};
  y = l.keptCard.y + l.keptCard.h + gaps[kKeptGap];

  // 今天: label, numerals, their labels.
  l.todayLabelY = y;
  y += m.smallH + kLabelToStats;
  l.statsTop = y;
  l.statsBaseline = y + m.statCap;
  l.statsLabelY = l.statsBaseline + kStatLabelGap;
  l.statsBottom = l.statsLabelY + m.smallH;
  // 阅读统计: one line under the numerals; the block from the numerals down opens it.
  l.readingY = l.statsBottom + kReadingGap;
  l.readingBottom = l.readingY + m.smallH + kReadingPad;
  l.items[kReading] = {0, l.statsTop, m.width, l.readingBottom - l.statsTop};
  y = l.readingBottom + gaps[kStatsGap];

  // 设置 under a rule: the gear key, then the title over the status line,
  // centred on the key like the profile row. The target spans the page from
  // the rule down.
  l.settingsRuleY = y;
  y += chrome::kHairline + gaps[kSettingsGap];
  l.keyD = keyD;
  l.keyTop = y;
  l.keyCx = m.side + keyD / 2;
  l.keyCy = y + keyD / 2;
  l.settingsBottom = y + keyD;
  l.settingsTextX = m.side + keyD + kAvatarTextGap;
  l.settingsTitleY = l.keyCy - (m.titleH + kNameGap + m.smallH) / 2;
  l.settingsStatusY = l.settingsTitleY + m.titleH + kNameGap;
  const int hitTop = l.settingsRuleY + chrome::kHairline;
  l.items[kSettings] = {0, hitTop, m.width, l.settingsBottom - hitTop};
  l.spare = bottom - l.settingsBottom;

  // Spec plate: the grille starts clear of the orb, centred on the text line.
  l.grille = {m.plateLeft + chrome::kGrid * 3, l.plateY + (m.smallH - kGrilleH) / 2, kGrilleW, kGrilleH};
  return l;
}

void draw(const GfxRenderer& renderer, const Layout& l, const Data& d, const int selected) {
  const int side = l.avatarX;
  const int right = renderer.getScreenWidth() - side;
  const int column = right - side;
  const auto bar = [&](const int centerY) {
    renderer.fillRect(side - kBarInset, centerY - kBarH / 2, kBarW, kBarH, true);
  };

  // Profile: avatar, name, account line, chevron.
  avatar::draw(renderer, l.avatarX, l.avatarY, l.avatarD);
  const int textW = right - chrome::kChevronWidth - chrome::kGrid * 2 - l.textX;
  renderer.drawText(UI_12_FONT_ID, l.textX, l.nameY,
                    renderer.truncatedText(UI_12_FONT_ID, d.name.c_str(), textW, EpdFontFamily::BOLD).c_str(), true,
                    EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, l.textX, l.accountY,
                    renderer.truncatedText(SMALL_FONT_ID, d.account.c_str(), textW).c_str());
  chrome::chevron(renderer, right, l.avatarY + l.avatarD / 2);
  if (selected == kProfile) bar(l.avatarY + l.avatarD / 2);
  chrome::rule(renderer, side, l.ruleY, column);

  // 我的 AI: 助手 with the service and its state; 能力 with a small key per
  // app the AI can use (as many as fit before the value) and their count.
  chrome::sectionLabel(renderer, side, l.aiLabelY, d.aiLabel);
  chrome::card(renderer, Rect{l.aiCard.x, l.aiCard.y, l.aiCard.w, l.aiCard.h});
  drawRow(renderer, l.aiCard, l.aiCard.y, l.rowH, true, d.assistant);
  const int abilitiesY = l.aiCard.y + l.rowH;
  const Span span = drawRow(renderer, l.aiCard, abilitiesY, l.rowH, false, d.abilities);
  int keyX = span.left + chrome::kGrid * 3;
  for (int i = 0; i < std::min(d.abilityKeyCount, kMaxAbilityKeys); ++i) {
    if (keyX + kAbilityKey > span.right - chrome::kGrid) break;
    ui::keys::Face face;
    face.text = d.abilityKeys[i];
    face.textFont = SMALL_FONT_ID;
    ui::keys::roundKey(renderer, keyX + kAbilityKey / 2, abilitiesY + l.rowH / 2, kAbilityKey, face, false);
    keyX += kAbilityKey + kAbilityGap;
  }
  if (selected == kAssistant) bar(l.aiCard.y + l.rowH / 2);
  if (selected == kAbilities) bar(abilitiesY + l.rowH / 2);

  // BoBo 记下的: 胶囊仓, 手账, 记忆, each with its status line.
  chrome::sectionLabel(renderer, side, l.keptLabelY, d.keptLabel);
  chrome::card(renderer, Rect{l.keptCard.x, l.keptCard.y, l.keptCard.w, l.keptCard.h});
  for (int i = 0; i < kRecords; ++i) {
    const int rowY = l.keptCard.y + i * l.rowH;
    drawRow(renderer, l.keptCard, rowY, l.rowH, i == 0, d.records[i]);
    if (selected == kCapsules + i) bar(rowY + l.rowH / 2);
  }

  // 今天 and three readings: a thin numeral, its unit on the same baseline,
  // the label under it; hairlines between the columns.
  chrome::sectionLabel(renderer, side, l.todayLabelY, d.todayLabel);
  const int font = statFont();
  const int valueTop = l.statsBaseline - renderer.getFontAscenderSize(font);
  const int unitTop = l.statsBaseline - renderer.getFontAscenderSize(SMALL_FONT_ID);
  const int colW = column / 3;
  for (int i = 0; i < 3; ++i) {
    const int x = side + i * colW + (i ? kStatInset : 0);
    if (i) renderer.fillRect(side + i * colW, l.statsTop, chrome::kHairline, l.statsBottom - l.statsTop, true);
    renderer.drawText(font, x, valueTop, d.statValue[i]);
    const int valueW = renderer.getTextWidth(font, d.statValue[i]);
    if (d.statUnit[i] && *d.statUnit[i])
      renderer.drawText(SMALL_FONT_ID, x + valueW + kUnitGap, unitTop, d.statUnit[i]);
    if (d.statLabel[i]) renderer.drawText(SMALL_FONT_ID, x, l.statsLabelY, d.statLabel[i]);
  }

  // 阅读统计: the name, then this week · total · streak right-aligned before a chevron.
  if (d.readingTitle && *d.readingTitle) {
    const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
    const int centerY = l.readingY + smallH / 2;
    chrome::chevron(renderer, right, centerY);
    const int valueRight = right - chrome::kChevronWidth - chrome::kGrid;
    const int titleW = std::min(renderer.getTextWidth(SMALL_FONT_ID, d.readingTitle, EpdFontFamily::BOLD),
                                valueRight - side);
    renderer.drawText(SMALL_FONT_ID, side, l.readingY,
                      renderer.truncatedText(SMALL_FONT_ID, d.readingTitle, titleW, EpdFontFamily::BOLD).c_str(), true,
                      EpdFontFamily::BOLD);
    const int valueLeft = side + titleW + chrome::kGrid * 2;
    if (!d.readingValue.empty() && valueRight > valueLeft) {
      const auto value = renderer.truncatedText(SMALL_FONT_ID, d.readingValue.c_str(), valueRight - valueLeft);
      renderer.drawText(SMALL_FONT_ID, valueRight - renderer.getTextWidth(SMALL_FONT_ID, value.c_str()), l.readingY,
                        value.c_str());
    }
    if (selected == kReading) bar(centerY);
  }

  // 设置: a rule, the gear key (black under the button cursor), title,
  // status, chevron.
  chrome::rule(renderer, side, l.settingsRuleY, column);
  ui::keys::Face gear;
  gear.glyph = ui::keys::Glyph::System;
  ui::keys::roundKey(renderer, l.keyCx, l.keyCy, l.keyD, gear, selected == kSettings);
  const int settingsTextW = right - chrome::kChevronWidth - chrome::kGrid * 2 - l.settingsTextX;
  const char* settingsTitle = d.settingsTitle ? d.settingsTitle : "";
  renderer.drawText(
      UI_12_FONT_ID, l.settingsTextX, l.settingsTitleY,
      renderer.truncatedText(UI_12_FONT_ID, settingsTitle, settingsTextW, EpdFontFamily::BOLD).c_str(), true,
      EpdFontFamily::BOLD);
  if (!d.settingsStatus.empty())
    renderer.drawText(SMALL_FONT_ID, l.settingsTextX, l.settingsStatusY,
                      renderer.truncatedText(SMALL_FONT_ID, d.settingsStatus.c_str(), settingsTextW).c_str());
  chrome::chevron(renderer, right, l.keyCy);

  // Spec plate right of the orb: grille, then the model and firmware.
  if (!d.plate.empty()) {
    const int plateW = renderer.getTextWidth(SMALL_FONT_ID, d.plate.c_str());
    const int textX = right - plateW;
    renderer.drawText(SMALL_FONT_ID, textX, l.plateY, d.plate.c_str());
    const int grilleW = std::min(l.grille.w, textX - chrome::kGrid * 2 - l.grille.x);
    if (grilleW >= chrome::kGrillePitch * 2)
      chrome::grille(renderer, Rect{l.grille.x, l.grille.y, grilleW, l.grille.h});
  }
}

}  // namespace meui

#pragma once

#include <cstdint>
#include <string>

class GfxRenderer;

// 我的, v3, one page: the profile row (the
// BoBo account); 我的 AI, a card of 助手 (the voice service in use) and 能力
// (the apps the AI can use, as small keys); BoBo 记下的, a card of 胶囊仓, 手账
// and 记忆; 今天, three thin numerals (capsules, focus, reading) over the
// 阅读统计 line (this week, the total, the streak; it opens the app); the 设置
// band (an ET66 gear key, the title, the Wi-Fi and Bluetooth state), the one
// way into the settings tree; the spec plate right of the Apps orb. MeActivity
// owns input and data; this lays the page out and draws a snapshot. layout()
// is pure arithmetic so the host tests can check that the page fits both boards.
namespace meui {

// Touch and button targets, in button order.
enum Item : int { kProfile, kAssistant, kAbilities, kCapsules, kJournal, kMemory, kReading, kSettings, kItemCount };
inline constexpr int kAiRows = 2;      // 助手, 能力
inline constexpr int kRecords = 3;     // 胶囊仓, 手账, 记忆
inline constexpr int kMaxAbilityKeys = 4;

struct Box {
  int x = 0, y = 0, w = 0, h = 0;
  bool contains(const int px, const int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// Screen, theme and font numbers the layout depends on.
struct Metrics {
  int width = 0, height = 0;
  int top = 0;            // first y below the header band
  int side = 0;           // content side padding
  int contentBottom = 0;  // page content ends above this (clear of the Apps orb's ring)
  int tabTop = 0;         // y of the tab bar's rule
  int plateLeft = 0;      // first x right of the Apps orb's footprint
  int smallH = 0, bodyH = 0, titleH = 0;
  int statCap = 0;  // visible height of the numerals
};

// A card row: its title, and at the right a short value before the chevron.
struct Row {
  const char* title = "";
  std::string value;
};

// What the page shows, as display strings (MeActivity fills it on entry).
struct Data {
  std::string name;
  std::string account;
  const char* aiLabel = "";  // 我的 AI
  Row assistant;             // the service and its state
  Row abilities;             // how many apps the AI can use
  // The first character of each of those apps (at most kMaxAbilityKeys), drawn
  // as small keys between the 能力 title and its value.
  char abilityKeys[kMaxAbilityKeys][8] = {};
  int abilityKeyCount = 0;
  const char* keptLabel = "";  // BoBo 记下的
  Row records[kRecords];
  const char* todayLabel = "";  // 今天
  char statValue[3][12] = {};
  const char* statUnit[3] = {};
  const char* statLabel[3] = {};
  // 阅读统计 under the numerals: its name and this week · total · streak.
  const char* readingTitle = "";
  std::string readingValue;
  const char* settingsTitle = "";
  std::string settingsStatus;  // the Wi-Fi and Bluetooth state
  std::string plate;
};

struct Layout {
  Box items[kItemCount];  // touch targets
  int avatarX = 0, avatarY = 0, avatarD = 0;
  int textX = 0, nameY = 0, accountY = 0;
  int ruleY = 0;  // under the profile
  // The two cards, each under its label; rows of rowH.
  int rowH = 0;
  int aiLabelY = 0;
  Box aiCard;
  int keptLabelY = 0;
  Box keptCard;
  // 今天: the label, then numerals on one baseline with their labels under them.
  int todayLabelY = 0;
  int statsTop = 0, statsBaseline = 0, statsLabelY = 0, statsBottom = 0;
  // The 阅读统计 line's text top and the foot of the 今天 block (its target
  // spans the numerals and the line).
  int readingY = 0, readingBottom = 0;
  int settingsRuleY = 0;  // over the 设置 band
  // 设置: the gear key (diameter keyD, centred on keyCx/keyCy), the title and
  // status lines right of it, the chevron at the column's right edge.
  int keyD = 0, keyTop = 0, keyCx = 0, keyCy = 0, settingsBottom = 0;
  int settingsTextX = 0, settingsTitleY = 0, settingsStatusY = 0;
  int plateY = 0;  // top of the spec plate's text line
  Box grille;      // the plate's grille, before it is clipped to the text
  int spare = 0;   // px left between 设置 and the plate's air; < 0 does not fit
};

Layout layout(const Metrics& m);

// The numerals: the thin digits face (DIGITS_STAT_FONT_ID).
int statFont();
// Visible height of statFont()'s digits, from their top to the baseline.
// Measured from the face's '0' (the built-in figure when it is not registered).
int statCap(const GfxRenderer& renderer);

// selected: the button cursor's item, or -1 (touch boards draw none).
void draw(const GfxRenderer& renderer, const Layout& layout, const Data& data, int selected);

}  // namespace meui

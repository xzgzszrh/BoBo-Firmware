#pragma once

#include <cstdint>
#include <cstring>

// 主题与设置's themes: three presets and three
// slots the reader fills in (自定义一 .. 自定义三, renamable). A theme is a Look: the text and layout
// it sets, what it does to the front light and to night mode (keep / on / off), and, for a slot,
// the page-turn settings. Pure data and templates over the reader's text draft, host-tested
// (test/reader_themes). The values are CrossPointSettings' own encodings; the reader
// static_asserts the enums the presets name.
//
//   preset  line spacing  margin  paragraph gap  justify  bold  footer   light                 night
//   原始    normal        6       1/2 line       yes      no    shown    keep                  keep
//   安静    wide (1.3x)   18      1/2 line       yes      no    hidden   on, 30 %, warm (80)   keep
//   粗体    normal        6       1/2 line       yes      yes   shown    keep                  keep
//
// A preset leaves the font family and size, 文字下划线 and 使用出版方字体 as they are; a slot sets
// them too. Leaving a theme that set the light (or night mode) for one that keeps it gives back the
// light as it was before (Restore, kept by the reader with the slots).
namespace readerthemes {

enum Theme : uint8_t { Original = 0, Quiet, Bold, Slot1, Slot2, Slot3, kCount };
inline constexpr int kPresets = 3;
inline constexpr int kSlots = 3;
inline constexpr bool isSlot(const int t) { return t >= Slot1 && t < kCount; }
inline constexpr int slotOf(const int t) { return t - Slot1; }
inline Theme clampTheme(const int t) { return t >= 0 && t < kCount ? static_cast<Theme>(t) : Original; }

// The light / night mode a theme asks for.
enum class Tri : uint8_t { Keep = 0, On = 1, Off = 2 };
inline Tri clampTri(const int v) { return v == 1 ? Tri::On : v == 2 ? Tri::Off : Tri::Keep; }

// CrossPointSettings encodings the presets use.
inline constexpr uint8_t kTight = 0, kNormal = 1, kWide = 2;  // LINE_COMPRESSION
inline constexpr uint8_t kJustified = 0;                      // PARAGRAPH_ALIGNMENT
inline constexpr uint8_t kCharSpacingOffset = 2;              // characterSpacing 0..4 = -2..+2 px
inline constexpr uint8_t kNameMax = 32;                       // bytes: 10 hanzi and the NUL

struct Look {
  // 文字: "" / 0 leave the family / the size as they are (the presets).
  char family[64] = {};
  uint8_t fontPointSize = 0;
  uint8_t boldText = 0;
  int8_t textRuledLines = -1;  // -1: as it is (the presets)
  int8_t publisherFonts = -1;  // -1: as it is
  // 排版
  uint8_t lineSpacing = kNormal;
  uint8_t screenMargin = 6;
  uint8_t paragraphIndentSpaces = 2;
  uint8_t paragraphSpacingLevel = 2;  // quarter lines
  uint8_t paragraphAlignment = kJustified;
  uint8_t characterSpacing = kCharSpacingOffset;
  uint8_t wordSpacing = 100;
  uint8_t focusChrome = 0;  // the page footer hidden
  // 灯光
  Tri light = Tri::Keep;
  uint8_t brightness = 50;
  uint8_t warmth = 50;  // 0 cool .. 100 warm
  Tri night = Tri::Keep;
  // 翻页 (a slot only; turnSet false: as they are)
  bool turnSet = false;
  uint8_t pageTurnAnimation = 1;
  uint8_t fastPageTurn = 0;
  uint8_t refreshFrequency = 0;
  uint8_t pageTurnGesture = 0;
  uint8_t tiltPageTurn = 0;
};

// A slot: a Look the reader made, its name ("" = 自定义一 .. 自定义三) and whether it was set at all
// (an empty slot's tile is a dashed 长按设置).
struct Slot {
  bool defined = false;
  char name[kNameMax] = {};
  Look look;
};

// The light and night mode as they were before a theme took them over.
struct Restore {
  bool light = false;
  uint8_t lightOn = 0, brightness = 50, warmth = 50;
  bool night = false;
  uint8_t screenInverted = 0;
};

inline Look preset(const Theme t) {
  Look l;
  if (t == Quiet) {
    l.lineSpacing = kWide;
    l.screenMargin = 18;
    l.focusChrome = 1;
    l.light = Tri::On;
    l.brightness = 30;
    l.warmth = 80;
  } else if (t == Bold) {
    l.boldText = 1;
  }
  return l;
}

// The Look of theme `t`: a preset, or the slot (an empty slot is 原始).
inline Look lookOf(const Theme t, const Slot* slots) {
  if (isSlot(t)) return slots && slots[slotOf(t)].defined ? slots[slotOf(t)].look : preset(Original);
  return preset(t);
}

// Puts a Look's text and layout into a draft (fields as ReaderTextDraft's). `snapSize` maps a slot's
// size into the family's sizes (the family may lack it).
template <typename Draft, typename SnapSize>
void applyText(const Look& l, Draft& d, SnapSize snapSize) {
  if (l.family[0]) {
    static_assert(sizeof(d.sdFontFamilyName) == sizeof(l.family), "family name");
    memcpy(d.sdFontFamilyName, l.family, sizeof(d.sdFontFamilyName));
  }
  if (l.fontPointSize) d.fontPointSize = snapSize(d, l.fontPointSize);
  d.boldText = l.boldText;
  if (l.textRuledLines >= 0) d.textRuledLines = static_cast<uint8_t>(l.textRuledLines);
  if (l.publisherFonts >= 0) d.publisherFonts = static_cast<uint8_t>(l.publisherFonts);
  d.lineSpacing = l.lineSpacing;
  d.screenMargin = l.screenMargin;
  d.paragraphIndentSpaces = l.paragraphIndentSpaces;
  d.paragraphSpacingLevel = l.paragraphSpacingLevel;
  d.paragraphAlignment = l.paragraphAlignment;
  d.characterSpacing = l.characterSpacing;
  d.wordSpacing = l.wordSpacing;
  d.focusChrome = l.focusChrome;
}

// True while a draft still shows a Look's text and layout as it sets them (else 已修改, and 还原
// has something to do).
template <typename Draft>
bool matchesText(const Look& l, const Draft& d) {
  if (l.family[0] && strncmp(l.family, d.sdFontFamilyName, sizeof(l.family)) != 0) return false;
  if (l.fontPointSize && l.fontPointSize != d.fontPointSize) return false;
  if (l.textRuledLines >= 0 && static_cast<uint8_t>(l.textRuledLines) != d.textRuledLines) return false;
  if (l.publisherFonts >= 0 && static_cast<uint8_t>(l.publisherFonts) != d.publisherFonts) return false;
  return d.boldText == l.boldText && d.lineSpacing == l.lineSpacing && d.screenMargin == l.screenMargin &&
         d.paragraphIndentSpaces == l.paragraphIndentSpaces && d.paragraphSpacingLevel == l.paragraphSpacingLevel &&
         d.paragraphAlignment == l.paragraphAlignment && d.characterSpacing == l.characterSpacing &&
         d.wordSpacing == l.wordSpacing && d.focusChrome == l.focusChrome;
}

// A slot's Look taken from a draft (all text fields, nothing left "as it is").
template <typename Draft>
void captureText(const Draft& d, Look& l) {
  memcpy(l.family, d.sdFontFamilyName, sizeof(l.family));
  l.family[sizeof(l.family) - 1] = '\0';
  l.fontPointSize = d.fontPointSize;
  l.boldText = d.boldText;
  l.textRuledLines = static_cast<int8_t>(d.textRuledLines);
  l.publisherFonts = static_cast<int8_t>(d.publisherFonts);
  l.lineSpacing = d.lineSpacing;
  l.screenMargin = d.screenMargin;
  l.paragraphIndentSpaces = d.paragraphIndentSpaces;
  l.paragraphSpacingLevel = d.paragraphSpacingLevel;
  l.paragraphAlignment = d.paragraphAlignment;
  l.characterSpacing = d.characterSpacing;
  l.wordSpacing = d.wordSpacing;
  l.focusChrome = d.focusChrome;
}

// What switching from a theme that asks `from` to one that asks `to` does to one of light / night:
// Save the current state first (then set `to`), Set it (the state is already saved), Restore the
// saved state, or Nothing.
enum class Step : uint8_t { Nothing, SaveAndSet, Set, Restore };
inline Step step(const bool saved, const Tri to) {
  if (to == Tri::Keep) return saved ? Step::Restore : Step::Nothing;
  return saved ? Step::Set : Step::SaveAndSet;
}

}  // namespace readerthemes

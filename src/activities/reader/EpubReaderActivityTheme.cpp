#include <EpdFontFamily.h>
#include <Epub/Page.h>
#include <Epub/ParsedText.h>
#include <Epub/ReaderRenderSpec.h>
#include <Epub/blocks/BlockStyle.h>
#include <Epub/blocks/TextBlock.h>
#include <GfxRenderer.h>
#include <HalFrontlight.h>
#include <I18n.h>
#include <Utf8.h>
#include <bobo/log.h>
#include <bobo/time.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "EpubReaderActivity.h"
#include "MappedInputManager.h"
#include "ReaderChromeUi.h"
#include "ReaderFontSizes.h"
#include "ReaderThemeStore.h"
#include "ReaderThemes.h"
#include "SdCardFontSystem.h"
#include "activities/boboread/BoBoTitleFont.h"
#include "activities/settings/FontDownloadActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UiDensity.h"

// 主题与设置 and 自定义: one card over the lower page. A theme (or any
// change on 自定义) goes into the text draft; above 自定义 the page's own text is laid out again with it at
// once (above 主题与设置 too while the page is not frosted, SETTINGS.frostedPopups); the chapter is laid out
// anew only when the card closes. Light, night mode and page turning act at once, as in the control centre.

namespace {
namespace themes = readerthemes;

std::vector<uint8_t> familySizes(const ReaderTextDraft& d) {
  return readerFontPointSizes(&sdFontSystem.registry(), d.sdFontFamilyName);
}
uint8_t snapSize(const ReaderTextDraft& d, const uint8_t want) {
  const auto sizes = familySizes(d);
  return sizes.empty() ? want : snapToNearestPointSize(sizes, want);
}

static_assert(themes::kTight == CrossPointSettings::TIGHT && themes::kNormal == CrossPointSettings::NORMAL &&
                  themes::kWide == CrossPointSettings::WIDE,
              "theme line spacing");
static_assert(themes::kJustified == CrossPointSettings::JUSTIFIED, "theme alignment");
static_assert(themes::kCharSpacingOffset == CrossPointSettings::CHARACTER_SPACING_OFFSET, "theme character spacing");
static_assert(sizeof(ReaderTextDraft::sdFontFamilyName) == sizeof(CrossPointSettings::sdFontFamilyName),
              "draft font name");

// The draft lays the page out differently from the settings (else only drawn differently, or not at all).
bool draftChangesLayout(const ReaderTextDraft& d) {
  return d.fontPointSize != SETTINGS.fontPointSize || d.lineSpacing != SETTINGS.lineSpacing ||
         d.screenMargin != SETTINGS.screenMargin || d.paragraphIndentSpaces != SETTINGS.paragraphIndentSpaces ||
         d.paragraphSpacingLevel != SETTINGS.paragraphSpacingLevel ||
         d.paragraphAlignment != SETTINGS.paragraphAlignment || d.characterSpacing != SETTINGS.characterSpacing ||
         d.wordSpacing != SETTINGS.wordSpacing || d.publisherFonts != SETTINGS.publisherFonts ||
         strncmp(d.sdFontFamilyName, SETTINGS.sdFontFamilyName, sizeof(d.sdFontFamilyName)) != 0;
}
bool draftShowsDifferently(const ReaderTextDraft& d) {
  return draftChangesLayout(d) || d.boldText != SETTINGS.readerBoldText || d.textRuledLines != SETTINGS.textRuledLines;
}

float lineCompression(const uint8_t lineSpacing) {
  switch (lineSpacing) {
    case CrossPointSettings::TIGHT:
      return 0.95f;
    case CrossPointSettings::WIDE:
      return 1.3f;
    case CrossPointSettings::EXTRA_WIDE:
      return 1.6f;
    default:
      return 1.0f;
  }
}

int fontChoiceCount() { return static_cast<int>(sdFontSystem.registry().getFamilies().size()); }
const char* fontChoiceName(const int choice) { return sdFontSystem.registry().getFamilies()[choice].name.c_str(); }
const char* fontChoiceLabel(const int choice) { return sdFontSystem.registry().getFamilies()[choice].label(); }
int currentFontChoice(const char* name) {
  const auto& families = sdFontSystem.registry().getFamilies();
  for (size_t i = 0; i < families.size(); ++i) {
    if (families[i].name == name) return static_cast<int>(i);
  }
  return 0;
}
void selectFontChoice(const int choice, ReaderTextDraft& d) {
  snprintf(d.sdFontFamilyName, sizeof(d.sdFontFamilyName), "%s", fontChoiceName(choice));
  d.fontPointSize = snapSize(d, d.fontPointSize);
}

bool cjkLanguage(const std::string& lang) {
  if (lang.size() < 2) return false;
  const char a = static_cast<char>(lang[0] | 0x20), b = static_cast<char>(lang[1] | 0x20);
  return (a == 'z' && b == 'h') || (a == 'j' && b == 'a') || (a == 'k' && b == 'o');
}

// First / last code point of a UTF-8 word.
uint32_t firstCp(const std::string& s) {
  const char* p = s.c_str();
  return s.empty() ? 0 : utf8NextCodepoint(reinterpret_cast<const unsigned char**>(&p));
}
uint32_t lastCp(const std::string& s) {
  if (s.empty()) return 0;
  size_t i = s.size() - 1;
  while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) --i;
  const char* p = s.c_str() + i;
  return utf8NextCodepoint(reinterpret_cast<const unsigned char**>(&p));
}
bool wide(const uint32_t cp) { return cp >= 0x2E80; }
// A word's width in half-em cells, near enough: a full-width character two, any other one.
int halfEms(const std::string& word) {
  int cells = 0;
  const unsigned char* p = reinterpret_cast<const unsigned char*>(word.c_str());
  while (*p) cells += wide(utf8NextCodepoint(&p)) ? 2 : 1;
  return cells;
}

// The rows of 自定义 (and of a slot being edited), by tab.
enum CustomId : uint8_t {
  kFont, kSize, kBold, kPublisher, kRuled,                       // 文字
  kLine, kChar, kWord, kPara, kIndent, kMargin, kJustify,        // 排版
  kLightOn, kLightMode, kBright, kWarm, kNight, kNightMode,      // 灯光
  kAnim, kFast, kRefresh, kGesture, kFooter, kTilt,              // 翻页
};
constexpr int kMarginSteps = (CrossPointSettings::SCREEN_MARGIN_MAX - CrossPointSettings::SCREEN_MARGIN_MIN) /
                                 CrossPointSettings::SCREEN_MARGIN_STEP +
                             1;
constexpr int kIndentMax = 4;
constexpr StrId kRefreshLabels[] = {StrId::STR_PAGES_1,  StrId::STR_PAGES_5,  StrId::STR_PAGES_10,
                                    StrId::STR_PAGES_15, StrId::STR_PAGES_30, StrId::STR_NEVER};
constexpr StrId kGestureLabels[] = {StrId::STR_TAP_AND_SWIPE, StrId::STR_TAP_ONLY, StrId::STR_SWIPE_ONLY,
                                    StrId::STR_INVERTED_TAP, StrId::STR_DISABLED};
constexpr StrId kParaLabels[] = {StrId::STR_PARA_SPACING_QUARTER, StrId::STR_PARA_SPACING_HALF,
                                 StrId::STR_PARA_SPACING_THREE_QUARTERS, StrId::STR_PARA_SPACING_ONE_LINE};
constexpr const char* kLineValues[CrossPointSettings::LINE_COMPRESSION_COUNT] = {"0.95×", "1.0×", "1.3×", "1.6×"};

void setLight(const bool on, const uint8_t brightness, const uint8_t warmth) {
  Frontlight.setBrightness(brightness);
  if (Frontlight.hasColorTemperature()) Frontlight.setWarmth(warmth);
  Frontlight.setOn(on);
  SETTINGS.frontlightOn = on ? 1 : 0;
  SETTINGS.frontlightBrightness = brightness;
  SETTINGS.frontlightWarmth = warmth;
}
}  // namespace

// --- The draft -----------------------------------------------------------------------------------

void EpubReaderActivity::beginTextDraft() {
  textDraft_.fontPointSize = SETTINGS.fontPointSize;
  textDraft_.lineSpacing = SETTINGS.lineSpacing;
  textDraft_.screenMargin = SETTINGS.screenMargin;
  textDraft_.paragraphIndentSpaces = SETTINGS.paragraphIndentSpaces;
  textDraft_.paragraphSpacingLevel = SETTINGS.paragraphSpacingLevel;
  textDraft_.textRuledLines = SETTINGS.textRuledLines;
  memcpy(textDraft_.sdFontFamilyName, SETTINGS.sdFontFamilyName, sizeof(textDraft_.sdFontFamilyName));
  textDraft_.paragraphAlignment = SETTINGS.paragraphAlignment;
  textDraft_.characterSpacing = SETTINGS.characterSpacing;
  textDraft_.wordSpacing = SETTINGS.wordSpacing;
  textDraft_.boldText = SETTINGS.readerBoldText;
  textDraft_.focusChrome = SETTINGS.readerFocusChrome;
  textDraft_.theme = themes::clampTheme(SETTINGS.readerTheme);
  textDraft_.publisherFonts = SETTINGS.publisherFonts;
  textDraftDirty_ = false;
}

bool EpubReaderActivity::storeTextDraft() {
  if (!textDraftDirty_) return false;
  textDraftDirty_ = false;
  SETTINGS.fontPointSize = textDraft_.fontPointSize;
  SETTINGS.lineSpacing = textDraft_.lineSpacing;
  SETTINGS.screenMargin = textDraft_.screenMargin;
  SETTINGS.paragraphIndentSpaces = textDraft_.paragraphIndentSpaces;
  SETTINGS.paragraphSpacingLevel = textDraft_.paragraphSpacingLevel;
  SETTINGS.textRuledLines = textDraft_.textRuledLines;
  memcpy(SETTINGS.sdFontFamilyName, textDraft_.sdFontFamilyName, sizeof(SETTINGS.sdFontFamilyName));
  SETTINGS.paragraphAlignment = textDraft_.paragraphAlignment;
  SETTINGS.characterSpacing = textDraft_.characterSpacing;
  SETTINGS.wordSpacing = textDraft_.wordSpacing;
  SETTINGS.readerBoldText = textDraft_.boldText;
  SETTINGS.readerFocusChrome = textDraft_.focusChrome;
  SETTINGS.readerTheme = textDraft_.theme;
  SETTINGS.publisherFonts = textDraft_.publisherFonts;
  const auto theme = themes::clampTheme(textDraft_.theme);
  SETTINGS.readerThemeEdited = themes::matchesText(themes::lookOf(theme, themes::store::slots()), textDraft_) ? 0 : 1;
  return true;
}

bool EpubReaderActivity::commitTextDraft() {
  const bool relayout = textDraftDirty_ && draftChangesLayout(textDraft_);
  if (!storeTextDraft()) return false;
  releasePreviewFont();  // its memory back before the reader face is loaded anew
  {
    RenderLock lock;
    settleOverlayRefresh();
  }
  discardOverlayPage();  // drawn (or laid out) with the old settings
  previewShown_ = false;
  if (relayout) {
    applyReaderTextSettings();
  } else {
    SETTINGS.saveToFile();  // 粗体文本 / 安静 / 文字下划线: drawn with the page, no new layout
  }
  return true;
}

void EpubReaderActivity::applyReaderTextSettings() {
  SETTINGS.saveToFile();
  // (Re)load the selected font for the current family / size: the reader otherwise only loads it on book open.
  sdFontSystem.ensureLoaded(renderer);
  RenderLock lock;
  keepReadingPosition();
  resetSection();  // force re-pagination with the new settings
}

// The cloud font library: download (or delete) fonts, then back to 自定义, whose 字体 list then lists them.
void EpubReaderActivity::openFontLibrary() {
  storeTextDraft();  // the return applies the sheet's choices
  releasePreviewFont();
  overlay = Overlay::None;
  overlayPopup.dismiss();
  discardOverlayPage();
  {
    RenderLock lock;
    settleOverlayRefresh();
  }
  startActivityForResult(std::make_unique<FontDownloadActivity>(renderer, mappedInput), [this](const ActivityResult&) {
    applyReaderTextSettings();
    beginTextDraft();
    overlay = Overlay::Custom;
    customSlot_ = -1;
    customTab_ = 0;
    themeFocusHit_ = readerchrome::Hit::RowOpen;
    themeFocusIndex_ = 0;  // 字体
    if (toolbarUi) toolbarUi->begin();
    requestUpdate();
  });
}

// --- The preview ---------------------------------------------------------------------------------

int EpubReaderActivity::draftFontId() {
  const ReaderTextDraft& d = textDraft_;
  const bool sameFace = d.fontPointSize == SETTINGS.fontPointSize && d.publisherFonts == SETTINGS.publisherFonts &&
                        strncmp(d.sdFontFamilyName, SETTINGS.sdFontFamilyName, sizeof(d.sdFontFamilyName)) == 0;
  if (sameFace) return SETTINGS.getReaderFontId();
  if (previewFontId_ && previewSize_ == d.fontPointSize && previewFamily_ == d.sdFontFamilyName) return previewFontId_;
  // Replaces the face it had; another size of the same family keeps the open file.
  const uint32_t startedAt = bobo::time::millis();
  previewFontId_ = sdFontSystem.loadPreview(d.sdFontFamilyName, d.fontPointSize, renderer);
  LOG_INF("THEME", "preview face %s %upt in %lu ms", d.sdFontFamilyName, d.fontPointSize,
          static_cast<unsigned long>(bobo::time::millis() - startedAt));
  previewFamily_ = d.sdFontFamilyName;
  previewSize_ = d.fontPointSize;
  if (!previewFontId_) LOG_ERR("THEME", "Preview face %s %upt did not load", d.sdFontFamilyName, d.fontPointSize);
  return previewFontId_ ? previewFontId_ : SETTINGS.getReaderFontId();
}

void EpubReaderActivity::releasePreviewFont() {
  if (!previewFontId_) return;
  sdFontSystem.unloadPreview(renderer);
  previewFontId_ = 0;
  previewFamily_.clear();
  previewSize_ = 0;
}

// The page's own text, paragraph by paragraph, laid out with the draft and drawn above the card: the
// lines that fit, from the page's first character (a paragraph the page continues starts unindented).
// Not the chapter: that is laid out once, when the card closes. Caller holds the RenderLock.
void EpubReaderActivity::renderThemePreview(const int limitY) {
  const ReaderTextDraft& d = textDraft_;
  if (!draftShowsDifferently(d)) return;  // the page as stored (renderThemeSheet put it back)
  if (!section || limitY <= 0) return;
  const uint32_t startedAt = bobo::time::millis();
  auto page = section->loadPage(section->currentPage);
  // A page with a picture (a cover, a figure) stays as it is: laying its text out again would wipe the picture.
  if (!page || page->hasImages()) return;
  const int fontId = draftFontId();
  if (!fontId) return;

  int top = 0, right = 0, bottom = 0, left = 0;
  renderer.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  top += d.screenMargin;
  left += d.screenMargin;
  right += d.screenMargin;
  const int width = renderer.getScreenWidth() - left - right;
  if (width <= 0) return;
  const float compression = lineCompression(d.lineSpacing);
  const int lineH = renderer.getTextHeight(fontId);
  const int advance = std::max(1, renderer.getLineHeight(fontId, compression));
  // Only the text that can show above the card is laid out: at a new face or size every glyph is drawn afresh
  // (a few ms each, from the card), and the page's text runs on well past the card's top. In half-em cells: the
  // lines that fit, and half as much again so that the cut falls below the card.
  const int em = std::max(1, renderer.getTextWidth(fontId, "\xE5\x9B\xBD"));  // 国: one full-width cell
  int budget = ((limitY - top) / advance + 1) * (2 * width / em) * 3 / 2 + 16;

  // Paragraphs: a line that starts indented, or after a gap wider than a line, starts one.
  struct Para {
    std::string text;
    std::vector<EpdFontFamily::Style> styles;  // unused for now: the words' own styles below
    bool continues = false;
    CssTextAlign align = CssTextAlign::Justify;
    std::vector<std::pair<std::string, EpdFontFamily::Style>> words;
  };
  std::vector<Para> paras;
  int prevY = -10000, prevStep = 0;
  for (const auto& element : page->elements) {
    if (budget <= 0) break;
    if (element->getTag() != TAG_PageLine) continue;
    const auto* line = static_cast<const PageLine*>(element.get());
    const TextBlock* block = line->getBlock();
    if (!block || !block->valid() || block->wordCount() == 0) continue;
    const int y = line->yPos;
    const bool indented = block->wordXpos(0) > ui::px(6);
    const bool gap = prevStep > 0 && y - prevY > prevStep + prevStep / 3;
    const bool first = paras.empty();
    if (first || indented || gap) {
      paras.emplace_back();
      paras.back().continues = first && !indented;
      const CssTextAlign a = block->getBlockStyle().alignment;
      paras.back().align = (a == CssTextAlign::Center || a == CssTextAlign::Right) ? a : CssTextAlign::Justify;
    }
    if (prevY > -10000) prevStep = std::max(1, y - prevY);
    prevY = y;
    for (uint16_t i = 0; i < block->wordCount() && budget > 0; ++i) {
      std::string text(block->wordText(i));
      budget -= halfEms(text);
      paras.back().words.emplace_back(std::move(text), block->wordStyle(i));
    }
  }

  if (paras.empty()) return;  // no text on the page (a rule, a blank page)
  renderer.fillRect(0, 0, renderer.getScreenWidth(), limitY, false);
  const int gapPx = paragraphGapPx(advance, std::min<uint8_t>(d.paragraphSpacingLevel, ReaderRenderSpec::PARAGRAPH_SPACING_MAX));
  const int8_t charSpacing = static_cast<int8_t>(d.characterSpacing - CrossPointSettings::CHARACTER_SPACING_OFFSET);
  int y = top;
  for (const Para& p : paras) {
    if (y + lineH > limitY) break;
    BlockStyle style;
    style.alignment = p.align == CssTextAlign::Justify
                          ? (d.paragraphAlignment == CrossPointSettings::BOOK_STYLE
                                 ? CssTextAlign::Justify
                                 : static_cast<CssTextAlign>(d.paragraphAlignment))
                          : p.align;
    style.textAlignDefined = true;
    ParsedText parsed(SETTINGS.focusReadingEnabled != 0, style, p.continues ? 0 : d.paragraphIndentSpaces);
    // Words as the page had them: CJK runs and punctuation joined, a space between other words; addWord
    // splits CJK again.
    std::string word;
    EpdFontFamily::Style wordStyle = EpdFontFamily::REGULAR;
    for (size_t i = 0; i < p.words.size(); ++i) {
      const auto& w = p.words[i];
      if (!word.empty() && (w.second != wordStyle || !(wide(lastCp(word)) || wide(firstCp(w.first))))) {
        parsed.addWord(word, wordStyle);
        word.clear();
      }
      if (word.empty()) wordStyle = w.second;
      word += w.first;
    }
    if (!word.empty()) parsed.addWord(word, wordStyle);
    bool stop = false;
    parsed.layoutAndExtractLines(
        renderer, fontId, static_cast<uint16_t>(width),
        [&](std::unique_ptr<TextBlock> line, uint32_t) {
          if (stop || !line) return;
          if (y + lineH > limitY) {
            stop = true;
            return;
          }
          line->render(renderer, fontId, left, y);
          if (d.boldText) line->render(renderer, fontId, left + 1, y);
          if (d.textRuledLines) line->renderRule(renderer, fontId, left, y);
          y += advance;
        },
        true, charSpacing, d.wordSpacing);
    if (stop) break;
    y += gapPx;
  }
  previewShown_ = true;
  LOG_INF("THEME", "preview: %u paragraphs laid out to y=%d in %lu ms (font %d)", static_cast<unsigned>(paras.size()), y,
          static_cast<unsigned long>(bobo::time::millis() - startedAt), fontId);
}

// --- Themes --------------------------------------------------------------------------------------

void EpubReaderActivity::applyThemeExtras(const themes::Look& look) {
  themes::Restore& saved = themes::store::restore();
  bool changed = false;
  if (Frontlight.present()) {
    switch (themes::step(saved.light, look.light)) {
      case themes::Step::SaveAndSet:
        saved.light = true;
        saved.lightOn = SETTINGS.frontlightOn;
        saved.brightness = SETTINGS.frontlightBrightness;
        saved.warmth = SETTINGS.frontlightWarmth;
        [[fallthrough]];
      case themes::Step::Set:
        setLight(look.light == themes::Tri::On, look.brightness, look.warmth);
        changed = true;
        break;
      case themes::Step::Restore:
        setLight(saved.lightOn != 0, saved.brightness, saved.warmth);
        saved.light = false;
        changed = true;
        break;
      default:
        break;
    }
  }
  const uint8_t inverted = SETTINGS.screenInverted;
  switch (themes::step(saved.night, look.night)) {
    case themes::Step::SaveAndSet:
      saved.night = true;
      saved.screenInverted = SETTINGS.screenInverted;
      [[fallthrough]];
    case themes::Step::Set:
      SETTINGS.screenInverted = look.night == themes::Tri::On ? 1 : 0;
      changed = true;
      break;
    case themes::Step::Restore:
      SETTINGS.screenInverted = saved.screenInverted;
      saved.night = false;
      changed = true;
      break;
    default:
      break;
  }
  if (look.turnSet) {
    SETTINGS.pageTurnAnimation = look.pageTurnAnimation;
#if FREEINK_DEVICE_METALIO_EINK4PLUS
    SETTINGS.fastPageTurn = look.fastPageTurn;
#endif
    SETTINGS.refreshFrequency = look.refreshFrequency;
    SETTINGS.pageTurnGesture = look.pageTurnGesture;
    SETTINGS.tiltPageTurn = look.tiltPageTurn;
    changed = true;
  }
  if (changed) {
    SETTINGS.saveToFile();
    themes::store::save();
  }
  if (SETTINGS.screenInverted != inverted) discardOverlayPage();  // the page comes back inverted (requestUpdate)
}

void EpubReaderActivity::pickTheme(const int theme) {
  const auto t = themes::clampTheme(theme);
  const themes::Look look = themes::lookOf(t, themes::store::slots());
  themes::applyText(look, textDraft_, snapSize);
  textDraft_.theme = t;
  textDraftDirty_ = true;
  const uint8_t inverted = SETTINGS.screenInverted;
  applyThemeExtras(look);
  if (SETTINGS.screenInverted != inverted) {
    requestUpdate();  // night mode: the page anew, the sheet and its preview over it
    return;
  }
  redrawOverlay();
}

// --- 主题与设置 -------------------------------------------------------------------------------------

// A previewed page that the draft no longer differs from: the stored page back under the card (before the
// card is drawn: the restore takes the whole frame). Caller holds the RenderLock.
static void pageBackUnderSheet(GfxRenderer& renderer, bool& previewShown, bool& pageStored, const bool differs) {
  if (!previewShown || differs) return;
  if (pageStored) {
    renderer.restoreBwBuffer(/*resyncPanelBaseline=*/false);
    pageStored = renderer.storeBwBuffer();
  }
  previewShown = false;
}

void EpubReaderActivity::renderThemeSheet(const bool pageClean) {
  auto& edges = toolbarUi->chromeEdges();
  bool measure = pageClean;
  // The page above frosted, as under 更多 (the sheet's top found on the clean page first); only 自定义 shows
  // the draft through it.
  if (SETTINGS.frostedPopups && backdropDirty_) {
    backdropDirty_ = false;
    if (pageClean) readerchrome::measureSheet(renderer, edges);
    if (frostBackdrop()) {
      previewShown_ = false;  // the clean page under the frost
      measure = false;
    }
  }
  if (!frostShown_) pageBackUnderSheet(renderer, previewShown_, overlayPageStored, draftShowsDifferently(textDraft_));
  themes::Slot* slots = themes::store::slots();
  readerchrome::ThemeModel sheet;
  sheet.title = tr(STR_READER_THEME_SETTINGS);
  static char aside[48];
  const int pageCount = section->estimatedTotalPages();
  if (Frontlight.present() && themes::store::restore().light && Frontlight.isOn()) {
    snprintf(aside, sizeof(aside), tr(STR_THEME_LIGHT_FMT), static_cast<unsigned>(SETTINGS.frontlightBrightness));
    sheet.aside = aside;
  } else if (pageCount > 0) {
    snprintf(aside, sizeof(aside), tr(STR_READER_CHAPTER_LEFT_FMT), std::max(0, pageCount - (section->currentPage + 1)));
    sheet.aside = aside;
  }
  static constexpr StrId kPresetNames[themes::kPresets] = {StrId::STR_THEME_ORIGINAL, StrId::STR_THEME_QUIET,
                                                            StrId::STR_THEME_BOLD};
  for (int i = 0; i < readerchrome::kThemeTiles; ++i) {
    const bool slot = themes::isSlot(i);
    const themes::Look look = themes::lookOf(static_cast<themes::Theme>(i), slots);
    sheet.names[i] = slot ? themes::store::displayName(themes::slotOf(i)) : I18N.get(kPresetNames[i]);
    sheet.empty[i] = slot && !slots[themes::slotOf(i)].defined;
    sheet.badgeLight[i] = Frontlight.present() && look.light != themes::Tri::Keep;
    sheet.badgeNight[i] = look.night != themes::Tri::Keep;
    sheet.weight[i] = look.boldText;
  }
  sheet.emptyHint = tr(STR_THEME_HOLD_TO_SET);
  sheet.editedMark = tr(STR_THEME_EDITED);
  sheet.theme = textDraft_.theme;
  sheet.edited = !themes::matchesText(themes::lookOf(themes::clampTheme(textDraft_.theme), slots), textDraft_);
  sheet.sampleFont = boboread::titleFont();
  sheet.light = Frontlight.present();
  sheet.lightOn = Frontlight.isOn();
  sheet.night = SETTINGS.screenInverted != 0;
  sheet.brightness = SETTINGS.frontlightBrightness;
  sheet.custom = tr(STR_CUSTOM);
  sheet.more = tr(STR_TOOL_MORE);
  sheet.measure = measure;
  sheet.pressed = themePressed_;
  if (panelCursorShown) {
    sheet.focusHit = themeFocusHit_;
    sheet.focusIndex = themeFocusIndex_;
  }
  readerchrome::drawThemeSheet(renderer, sheet, edges, toolbarUi->beginChrome());
  // The page above as the last frame left it while a button shows its press.
  if (!frostShown_ && themePressed_ == readerchrome::Hit::None) renderThemePreview(edges.sheet - ui::px(6));
}

void EpubReaderActivity::flashThemeButton(const readerchrome::Hit hit) {
  themePressed_ = hit;
  redrawOverlay();  // the next redraw waits for this refresh, so the black half shows for one whole refresh
  themePressed_ = readerchrome::Hit::None;
}

void EpubReaderActivity::closeThemeSheet() { closeOverlayToPage(); }

void EpubReaderActivity::handleThemeInput(const ReaderToolbarUi::Routed& routed) {
  using readerchrome::Hit;
  if (routed.event == ReaderToolbarUi::Event::Chrome) {
    runThemeTarget(static_cast<Hit>(routed.value), routed.index, routed.permille, routed.hold);
    return;
  }
  if (routed.routed) return;  // a touch frame on the card's dead space
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    closeThemeSheet();
    return;
  }
  const bool left = mappedInput.wasReleased(MappedInputManager::Button::Left);
  const bool right = mappedInput.wasReleased(MappedInputManager::Button::Right);
  if ((left || right) && panelCursorShown && themeFocusHit_ == Hit::Brightness) {
    const int level = std::clamp(SETTINGS.frontlightBrightness + (right ? 10 : -10), 0, 100);
    runThemeTarget(Hit::Brightness, 0, level * 10, false);
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (panelCursorShown && themeFocusHit_ != Hit::Brightness) {
      runThemeTarget(themeFocusHit_, themeFocusIndex_, -1, confirmHeld());
    } else if (!panelCursorShown) {
      stepCardFocus(false, false, false, true);
    }
    return;
  }
  stepCardFocus(mappedInput.wasReleased(MappedInputManager::Button::Up),
                mappedInput.wasReleased(MappedInputManager::Button::Down), left, right);
}

void EpubReaderActivity::runThemeTarget(const readerchrome::Hit hit, const int index, const int permille,
                                         const bool hold) {
  using readerchrome::Hit;
  if (hit != Hit::SheetClose && hit != Hit::None) {
    themeFocusHit_ = hit;
    themeFocusIndex_ = index;
  }
  switch (hit) {
    case Hit::SheetClose:
      closeThemeSheet();
      return;
    case Hit::Smaller:
    case Hit::Larger: {
      // 小 A | 大 A: black for a moment (also at the end of the range), then one step through the sizes the
      // family ships.
      flashThemeButton(hit);
      const auto sizes = familySizes(textDraft_);
      if (!sizes.empty()) {
        const uint8_t current = snapToNearestPointSize(sizes, textDraft_.fontPointSize);
        const auto it = std::find(sizes.begin(), sizes.end(), current);
        const int at = it == sizes.end() ? 0 : static_cast<int>(it - sizes.begin());
        const int to = std::clamp(at + (hit == Hit::Larger ? 1 : -1), 0, static_cast<int>(sizes.size()) - 1);
        if (sizes[to] != textDraft_.fontPointSize) {
          textDraft_.fontPointSize = sizes[to];
          textDraftDirty_ = true;
        }
      }
      redrawOverlay();
      return;
    }
    case Hit::Light: {
      const bool lightOn = !Frontlight.isOn();
      Frontlight.setOn(lightOn);
      SETTINGS.frontlightOn = lightOn ? 1 : 0;
      SETTINGS.saveToFile();
      redrawOverlay();
      return;
    }
    case Hit::Brightness: {
      if (permille < 0) return;
      const int level = std::clamp((permille + 5) / 10, 0, 100);
      if (level == SETTINGS.frontlightBrightness && Frontlight.isOn()) return;
      SETTINGS.frontlightBrightness = static_cast<uint8_t>(level);
      Frontlight.setBrightness(static_cast<uint8_t>(level));
      if (!Frontlight.isOn()) {
        Frontlight.setOn(true);
        SETTINGS.frontlightOn = 1;
      }
      SETTINGS.saveToFile();
      redrawOverlay();
      return;
    }
    case Hit::Night:
      SETTINGS.screenInverted = SETTINGS.screenInverted == 0 ? 1 : 0;
      SETTINGS.saveToFile();
      discardOverlayPage();
      requestUpdate();  // the page inverted, the sheet over it
      return;
    case Hit::Rotate:
      showOrientationPopup();
      return;
    case Hit::Preset: {
      // A slot: held (or never set) it opens for editing; tapped it is picked. A preset: picked.
      if (themes::isSlot(index) && (hold || !themes::store::slots()[themes::slotOf(index)].defined)) {
        openSlotEditor(themes::slotOf(index));
        return;
      }
      pickTheme(index);
      return;
    }
    case Hit::Custom:
      customSlot_ = -1;
      customTab_ = 0;
      openOverlay(Overlay::Custom);
      return;
    case Hit::MoreMenu:
      openOverlay(Overlay::More);  // the draft applies on the way
      return;
    default:
      return;
  }
}

// --- 自定义 and a slot ---------------------------------------------------------------------------

void EpubReaderActivity::openSlotEditor(const int slot) {
  if (slot < 0 || slot >= themes::kSlots) return;
  slotBackup_ = textDraft_;
  slotBackupDirty_ = textDraftDirty_;
  customSlot_ = slot;
  customTab_ = 0;
  const themes::Slot& s = themes::store::slots()[slot];
  if (s.defined) {
    slotLook_ = s.look;
    themes::applyText(slotLook_, textDraft_, snapSize);
    textDraftDirty_ = true;
  } else {
    // A new slot starts from the page as it is: its text, the light as it is (kept), the page turning.
    slotLook_ = themes::Look{};
    themes::captureText(textDraft_, slotLook_);
    slotLook_.brightness = SETTINGS.frontlightBrightness;
    slotLook_.warmth = SETTINGS.frontlightWarmth;
  }
  if (!slotLook_.turnSet) {
    slotLook_.turnSet = true;
    slotLook_.pageTurnAnimation = SETTINGS.pageTurnAnimation;
    slotLook_.fastPageTurn = SETTINGS.fastPageTurn;
    slotLook_.refreshFrequency = SETTINGS.refreshFrequency;
    slotLook_.pageTurnGesture = SETTINGS.pageTurnGesture;
    slotLook_.tiltPageTurn = SETTINGS.tiltPageTurn;
  }
  snprintf(slotName_, sizeof(slotName_), "%s", s.name);
  openOverlay(Overlay::Custom);
}

void EpubReaderActivity::closeCustom(const bool keep) {
  if (customSlot_ < 0) {
    openOverlay(Overlay::Text);  // ‹: the tiles, the draft as 自定义 left it
    return;
  }
  const int slot = customSlot_;
  customSlot_ = -1;
  if (!keep) {
    textDraft_ = slotBackup_;
    textDraftDirty_ = slotBackupDirty_;
    openOverlay(Overlay::Text);
    return;
  }
  // 完成: the slot saved as edited, then picked.
  themes::Slot& s = themes::store::slots()[slot];
  themes::captureText(textDraft_, slotLook_);
  s.look = slotLook_;
  s.defined = true;
  utf8CopyTruncated(s.name, sizeof(s.name), slotName_);
  themes::store::save();
  overlay = Overlay::Text;
  themeFocusHit_ = readerchrome::Hit::Preset;
  themeFocusIndex_ = themes::Slot1 + slot;
  pickTheme(themes::Slot1 + slot);
}

void EpubReaderActivity::saveAsSlot() {
  std::vector<std::string> names;
  for (int s = 0; s < themes::kSlots; ++s) names.emplace_back(themes::store::displayName(s));
  overlayPopup.show(StrId::STR_THEME_SAVE_AS, names, std::max(0, themes::clampTheme(textDraft_.theme) - themes::Slot1),
                    [this](int idx) {
                      if (idx < 0 || idx >= themes::kSlots) return;
                      themes::Slot& s = themes::store::slots()[idx];
                      themes::Look l;
                      themes::captureText(textDraft_, l);
                      if (Frontlight.present()) {
                        l.light = Frontlight.isOn() ? themes::Tri::On : themes::Tri::Off;
                        l.brightness = SETTINGS.frontlightBrightness;
                        l.warmth = SETTINGS.frontlightWarmth;
                      }
                      l.night = SETTINGS.screenInverted ? themes::Tri::On : themes::Tri::Off;
                      l.turnSet = true;
                      l.pageTurnAnimation = SETTINGS.pageTurnAnimation;
                      l.fastPageTurn = SETTINGS.fastPageTurn;
                      l.refreshFrequency = SETTINGS.refreshFrequency;
                      l.pageTurnGesture = SETTINGS.pageTurnGesture;
                      l.tiltPageTurn = SETTINGS.tiltPageTurn;
                      s.look = l;
                      s.defined = true;
                      themes::store::save();
                      textDraft_.theme = static_cast<uint8_t>(themes::Slot1 + idx);
                      textDraftDirty_ = true;
                    });
  paintOverlayPopup();
}

void EpubReaderActivity::renameSlot() {
  if (customSlot_ < 0) return;
  const std::string current = slotName_[0] ? slotName_ : themes::store::displayName(customSlot_);
  overlay = Overlay::None;
  overlayPopup.dismiss();
  discardOverlayPage();
  {
    RenderLock lock;
    settleOverlayRefresh();
  }
  startActivityForResult(
      std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_RENAME), current, themes::kNameMax - 1,
                                              InputType::Text),
      [this](const ActivityResult& result) {
        if (!result.isCancelled) {
          utf8CopyTruncated(slotName_, sizeof(slotName_), std::get<KeyboardResult>(result.data).text.c_str());
        }
        overlay = Overlay::Custom;
        if (toolbarUi) toolbarUi->begin();
        requestUpdate();
      });
}

void EpubReaderActivity::renderCustomSheet(const bool pageClean) {
  (void)pageClean;
  pageBackUnderSheet(renderer, previewShown_, overlayPageStored, draftShowsDifferently(textDraft_));
  buildCustomModel();
  customModel_.focusHit = panelCursorShown ? themeFocusHit_ : readerchrome::Hit::None;
  customModel_.focusIndex = themeFocusIndex_;
  auto& edges = toolbarUi->chromeEdges();
  readerchrome::drawCustomSheet(renderer, customModel_, edges, toolbarUi->beginChrome());
  renderThemePreview(edges.sheet - ui::px(6));
}

void EpubReaderActivity::buildCustomModel() {
  using readerchrome::RowKind;
  const bool slot = customSlot_ >= 0;
  const ReaderTextDraft& d = textDraft_;
  readerchrome::CustomModel& m = customModel_;
  m = readerchrome::CustomModel{};
  m.slot = slot;
  static char subtitle[64];
  static char title[themes::kNameMax];
  if (slot) {
    snprintf(title, sizeof(title), "%s", slotName_[0] ? slotName_ : themes::store::displayName(customSlot_));
    m.title = title;
    snprintf(subtitle, sizeof(subtitle), tr(STR_THEME_SLOT_SUB_FMT), themes::store::displayName(customSlot_));
    // The default name says which slot it is; a named one says it as well.
    if (!slotName_[0]) snprintf(subtitle, sizeof(subtitle), "%s", tr(STR_THEME_RENAME_HINT));
    m.subtitle = subtitle;
    m.action = tr(STR_DONE);
  } else {
    const auto theme = themes::clampTheme(d.theme);
    static constexpr StrId kPresetNames[themes::kPresets] = {StrId::STR_THEME_ORIGINAL, StrId::STR_THEME_QUIET,
                                                              StrId::STR_THEME_BOLD};
    const char* base = themes::isSlot(theme) ? themes::store::displayName(themes::slotOf(theme)) : I18N.get(kPresetNames[theme]);
    const bool edited = !themes::matchesText(themes::lookOf(theme, themes::store::slots()), d);
    snprintf(subtitle, sizeof(subtitle), edited ? tr(STR_THEME_BASED_EDITED_FMT) : tr(STR_THEME_BASED_FMT), base);
    m.title = tr(STR_CUSTOM);
    m.subtitle = subtitle;
    m.restore = edited ? tr(STR_THEME_RESTORE) : nullptr;
    m.action = tr(STR_THEME_SAVE_AS_SHORT);
  }
  m.tabs[0] = tr(STR_THEME_TAB_TEXT);
  m.tabs[1] = tr(STR_THEME_TAB_LAYOUT);
  m.tabs[2] = tr(STR_THEME_TAB_LIGHT);
  m.tabs[3] = tr(STR_THEME_TAB_TURN);
  m.tab = std::clamp(customTab_, 0, readerchrome::kCustomTabs - 1);

  // The rows of this tab.
  uint8_t ids[readerchrome::kMaxCustomRows];
  int n = 0;
  const auto add = [&](const CustomId id) {
    if (n < readerchrome::kMaxCustomRows) ids[n++] = id;
  };
  const bool latin = !epub || !cjkLanguage(epub->getLanguage());
  switch (m.tab) {
    case 0:
      add(kFont);
      add(kSize);
      add(kBold);
      add(kPublisher);
      add(kRuled);
      break;
    case 1:
      add(kLine);
      add(kChar);
      if (latin) add(kWord);
      add(kPara);
      add(kIndent);
      add(kMargin);
      add(kJustify);
      break;
    case 2:
      if (Frontlight.present()) {
        add(slot ? kLightMode : kLightOn);
        add(kBright);
        if (Frontlight.hasColorTemperature()) add(kWarm);
      }
      add(slot ? kNightMode : kNight);
      m.note = slot ? tr(STR_THEME_LIGHT_NOTE_SLOT) : tr(STR_THEME_LIGHT_NOTE);
      break;
    default:
      add(kAnim);
#if FREEINK_DEVICE_METALIO_EINK4PLUS
      add(kFast);
#endif
      add(kRefresh);
      if (mappedInput.hasTouch()) add(kGesture);
      add(kFooter);
      add(kTilt);
      break;
  }

  for (int i = 0; i < n; ++i) {
    readerchrome::CustomRow& row = m.rows[i];
    char* value = customValues_[i];
    value[0] = '\0';
    row = readerchrome::CustomRow{};
    customIds_[i] = ids[i];
    const auto segs3 = [&](const themes::Tri t) {
      row.kind = RowKind::Segmented;
      row.segments[0] = tr(STR_THEME_KEEP);
      row.segments[1] = tr(STR_STATE_ON);
      row.segments[2] = tr(STR_STATE_OFF);
      row.segmentCount = 3;
      row.segment = static_cast<int>(t);
    };
    switch (ids[i]) {
      case kFont: {
        row.kind = RowKind::Open;
        row.label = tr(STR_FONT);
        const auto bookFont = d.publisherFonts && SETTINGS.publisherFonts ? sdFontSystem.bookFontState()
                                                                          : SdCardFontSystem::BookFontState::Off;
        snprintf(value, sizeof(customValues_[i]), "%s",
                 bookFont == SdCardFontSystem::BookFontState::Active ? tr(STR_WRUI_PUBLISHER_FONT)
                                                                     : fontChoiceLabel(currentFontChoice(d.sdFontFamilyName)));
        break;
      }
      case kSize:
        row.label = tr(STR_THEME_SIZE);
        snprintf(value, sizeof(customValues_[i]), "%u", static_cast<unsigned>(d.fontPointSize));
        break;
      case kBold:
        row.kind = RowKind::Toggle;
        row.label = tr(STR_CT_BOLD_TEXT);
        row.on = d.boldText != 0;
        break;
      case kPublisher: {
        row.kind = RowKind::Toggle;
        row.label = tr(STR_PUBLISHER_FONTS);
        row.on = d.publisherFonts != 0;
        const auto bookFont = d.publisherFonts && SETTINGS.publisherFonts ? sdFontSystem.bookFontState()
                                                                          : SdCardFontSystem::BookFontState::Off;
        if (bookFont == SdCardFontSystem::BookFontState::NoEmbeddedFont) {
          snprintf(value, sizeof(customValues_[i]), "%s", tr(STR_PUBLISHER_FONT_NONE));
        } else if (bookFont == SdCardFontSystem::BookFontState::Unsupported) {
          snprintf(value, sizeof(customValues_[i]), "%s", tr(STR_PUBLISHER_FONT_UNSUPPORTED));
        } else if (bookFont == SdCardFontSystem::BookFontState::Failed) {
          snprintf(value, sizeof(customValues_[i]), "%s", tr(STR_PUBLISHER_FONT_FAILED));
        }
        break;
      }
      case kRuled:
        row.kind = RowKind::Toggle;
        row.label = tr(STR_TEXT_RULED_LINES);
        row.on = d.textRuledLines != 0;
        break;
      case kLine:
        row.label = tr(STR_THEME_LINE);
        snprintf(value, sizeof(customValues_[i]), "%s", kLineValues[std::clamp<int>(d.lineSpacing, 0, 3)]);
        break;
      case kChar: {
        row.label = tr(STR_THEME_CHAR);
        const int c = static_cast<int>(d.characterSpacing) - CrossPointSettings::CHARACTER_SPACING_OFFSET;
        snprintf(value, sizeof(customValues_[i]), c == 0 ? "0" : "%+d", c);
        break;
      }
      case kWord:
        row.label = tr(STR_WORD_SPACING);
        snprintf(value, sizeof(customValues_[i]), "%u%%", static_cast<unsigned>(d.wordSpacing));
        break;
      case kPara:
        row.label = tr(STR_THEME_PARA);
        snprintf(value, sizeof(customValues_[i]), "%s",
                 d.paragraphSpacingLevel == 0 ? "0" : I18N.get(kParaLabels[std::min<int>(d.paragraphSpacingLevel, 4) - 1]));
        break;
      case kIndent:
        row.label = tr(STR_PARAGRAPH_INDENTATION);
        snprintf(value, sizeof(customValues_[i]), tr(STR_CT_INDENT_FMT), static_cast<int>(d.paragraphIndentSpaces));
        break;
      case kMargin:
        row.label = tr(STR_THEME_MARGIN);
        snprintf(value, sizeof(customValues_[i]), "%u", static_cast<unsigned>(d.screenMargin));
        break;
      case kJustify:
        row.kind = RowKind::Toggle;
        row.label = tr(STR_THEME_JUSTIFY);
        row.on = d.paragraphAlignment == CrossPointSettings::JUSTIFIED;
        break;
      case kLightOn:
        row.kind = RowKind::Toggle;
        row.label = tr(STR_FRONTLIGHT);
        row.on = Frontlight.isOn();
        break;
      case kLightMode:
        row.label = tr(STR_FRONTLIGHT);
        segs3(slotLook_.light);
        break;
      case kBright: {
        row.kind = RowKind::Track;
        row.label = tr(STR_BRIGHTNESS);
        const int b = slot ? slotLook_.brightness : SETTINGS.frontlightBrightness;
        row.permille = b * 10;
        snprintf(value, sizeof(customValues_[i]), "%d%%", b);
        break;
      }
      case kWarm: {
        row.kind = RowKind::Track;
        row.label = tr(STR_THEME_WARMTH);
        const int w = slot ? slotLook_.warmth : SETTINGS.frontlightWarmth;
        row.permille = w * 10;
        row.left = tr(STR_THEME_COOL);
        row.right = tr(STR_THEME_WARM);
        snprintf(value, sizeof(customValues_[i]), "%d%%", w);
        break;
      }
      case kNight:
        row.kind = RowKind::Toggle;
        row.label = tr(STR_NIGHT_MODE);
        row.on = SETTINGS.screenInverted != 0;
        break;
      case kNightMode:
        row.label = tr(STR_NIGHT_MODE);
        segs3(slotLook_.night);
        break;
      case kAnim:
        row.kind = RowKind::Segmented;
        row.label = tr(STR_PAGE_TURN_ANIM);
        row.segments[0] = tr(STR_THEME_RIPPLE);
        row.segments[1] = tr(STR_STATE_OFF);
        row.segmentCount = 2;
        row.segment = (slot ? slotLook_.pageTurnAnimation : SETTINGS.pageTurnAnimation) ? 0 : 1;
        break;
      case kFast:
        row.kind = RowKind::Toggle;
        row.label = tr(STR_THEME_FAST_TURN);
        row.on = (slot ? slotLook_.fastPageTurn : SETTINGS.fastPageTurn) != 0;
        break;
      case kRefresh: {
        row.label = tr(STR_REFRESH_FREQ);
        const int f = std::clamp<int>(slot ? slotLook_.refreshFrequency : SETTINGS.refreshFrequency, 0,
                                      static_cast<int>(std::size(kRefreshLabels)) - 1);
        snprintf(value, sizeof(customValues_[i]), "%s", I18N.get(kRefreshLabels[f]));
        break;
      }
      case kGesture: {
        row.kind = RowKind::Open;
        row.label = tr(STR_NEXT_PAGE_GESTURE);
        const int g = std::clamp<int>(slot ? slotLook_.pageTurnGesture : SETTINGS.pageTurnGesture, 0,
                                      static_cast<int>(std::size(kGestureLabels)) - 1);
        snprintf(value, sizeof(customValues_[i]), "%s", I18N.get(kGestureLabels[g]));
        break;
      }
      case kFooter:
        row.kind = RowKind::Segmented;
        row.label = tr(STR_THEME_FOOTER);
        row.segments[0] = tr(STR_THEME_SHOW);
        row.segments[1] = tr(STR_THEME_HIDE);
        row.segmentCount = 2;
        row.segment = d.focusChrome ? 1 : 0;
        break;
      case kTilt:
        row.kind = RowKind::Toggle;
        row.label = tr(STR_TILT_PAGE_TURN);
        row.on = (slot ? slotLook_.tiltPageTurn : SETTINGS.tiltPageTurn) != CrossPointSettings::TILT_OFF;
        break;
      default:
        break;
    }
    row.value = value[0] ? value : nullptr;
  }
  m.rowCount = n;
}

void EpubReaderActivity::stepCustomRow(const int row, const int direction) {
  if (row < 0 || row >= customModel_.rowCount) return;
  ReaderTextDraft& d = textDraft_;
  const bool slot = customSlot_ >= 0;
  const auto clampStep = [&](const int v, const int lo, const int hi) { return std::clamp(v + direction, lo, hi); };
  switch (customIds_[row]) {
    case kSize: {
      const auto sizes = familySizes(d);
      if (sizes.empty()) return;
      const uint8_t current = snapToNearestPointSize(sizes, d.fontPointSize);
      const auto it = std::find(sizes.begin(), sizes.end(), current);
      const int at = it == sizes.end() ? 0 : static_cast<int>(it - sizes.begin());
      d.fontPointSize = sizes[std::clamp(at + direction, 0, static_cast<int>(sizes.size()) - 1)];
      break;
    }
    case kLine:
      d.lineSpacing = static_cast<uint8_t>(clampStep(d.lineSpacing, 0, CrossPointSettings::LINE_COMPRESSION_COUNT - 1));
      break;
    case kChar:
      d.characterSpacing = static_cast<uint8_t>(clampStep(d.characterSpacing, 0, 2 * CrossPointSettings::CHARACTER_SPACING_OFFSET));
      break;
    case kWord:
      d.wordSpacing = static_cast<uint8_t>(std::clamp(d.wordSpacing + direction * CrossPointSettings::WORD_SPACING_STEP,
                                                      static_cast<int>(CrossPointSettings::WORD_SPACING_MIN),
                                                      static_cast<int>(CrossPointSettings::WORD_SPACING_MAX)));
      break;
    case kPara:
      d.paragraphSpacingLevel = static_cast<uint8_t>(clampStep(d.paragraphSpacingLevel, 0, ReaderRenderSpec::PARAGRAPH_SPACING_MAX));
      break;
    case kIndent:
      d.paragraphIndentSpaces = static_cast<uint8_t>(clampStep(d.paragraphIndentSpaces, 0, kIndentMax));
      break;
    case kMargin:
      d.screenMargin = static_cast<uint8_t>(std::clamp(d.screenMargin + direction * CrossPointSettings::SCREEN_MARGIN_STEP,
                                                       static_cast<int>(CrossPointSettings::SCREEN_MARGIN_MIN),
                                                       static_cast<int>(CrossPointSettings::SCREEN_MARGIN_MAX)));
      break;
    case kRefresh: {
      uint8_t& f = slot ? slotLook_.refreshFrequency : SETTINGS.refreshFrequency;
      f = static_cast<uint8_t>(clampStep(f, 0, static_cast<int>(std::size(kRefreshLabels)) - 1));
      if (!slot) SETTINGS.saveToFile();
      redrawOverlay();
      return;
    }
    default:
      return;
  }
  textDraftDirty_ = true;
  redrawOverlay();
}

void EpubReaderActivity::toggleCustomRow(const int row) {
  if (row < 0 || row >= customModel_.rowCount) return;
  ReaderTextDraft& d = textDraft_;
  const bool slot = customSlot_ >= 0;
  switch (customIds_[row]) {
    case kBold:
      d.boldText = d.boldText ? 0 : 1;
      break;
    case kPublisher:
      d.publisherFonts = d.publisherFonts ? 0 : 1;
      break;
    case kRuled:
      d.textRuledLines = d.textRuledLines ? 0 : 1;
      break;
    case kJustify:
      d.paragraphAlignment =
          d.paragraphAlignment == CrossPointSettings::JUSTIFIED ? CrossPointSettings::LEFT_ALIGN : CrossPointSettings::JUSTIFIED;
      break;
    case kLightOn: {
      const bool on = !Frontlight.isOn();
      Frontlight.setOn(on);
      SETTINGS.frontlightOn = on ? 1 : 0;
      SETTINGS.saveToFile();
      redrawOverlay();
      return;
    }
    case kNight:
      SETTINGS.screenInverted = SETTINGS.screenInverted ? 0 : 1;
      SETTINGS.saveToFile();
      discardOverlayPage();
      requestUpdate();
      return;
    case kFast: {
      uint8_t& v = slot ? slotLook_.fastPageTurn : SETTINGS.fastPageTurn;
      v = v ? 0 : 1;
      if (!slot) SETTINGS.saveToFile();
      redrawOverlay();
      return;
    }
    case kTilt: {
      uint8_t& v = slot ? slotLook_.tiltPageTurn : SETTINGS.tiltPageTurn;
      v = v == CrossPointSettings::TILT_OFF ? CrossPointSettings::TILT_NORMAL : CrossPointSettings::TILT_OFF;
      if (!slot) SETTINGS.saveToFile();
      redrawOverlay();
      return;
    }
    default:
      return;
  }
  textDraftDirty_ = true;
  redrawOverlay();
}

void EpubReaderActivity::segmentCustomRow(const int row, const int segment) {
  if (row < 0 || row >= customModel_.rowCount) return;
  const bool slot = customSlot_ >= 0;
  switch (customIds_[row]) {
    case kLightMode:
      slotLook_.light = themes::clampTri(segment);
      break;
    case kNightMode:
      slotLook_.night = themes::clampTri(segment);
      break;
    case kAnim: {
      uint8_t& v = slot ? slotLook_.pageTurnAnimation : SETTINGS.pageTurnAnimation;
      v = segment == 0 ? 1 : 0;
      if (!slot) SETTINGS.saveToFile();
      break;
    }
    case kFooter:
      textDraft_.focusChrome = segment == 1 ? 1 : 0;
      textDraftDirty_ = true;
      break;
    default:
      return;
  }
  redrawOverlay();
}

void EpubReaderActivity::trackCustomRow(const int row, const int permille) {
  if (row < 0 || row >= customModel_.rowCount || permille < 0) return;
  const bool slot = customSlot_ >= 0;
  const uint8_t level = static_cast<uint8_t>(std::clamp((permille + 5) / 10, 0, 100));
  switch (customIds_[row]) {
    case kBright:
      if (slot) {
        slotLook_.brightness = level;
      } else {
        SETTINGS.frontlightBrightness = level;
        Frontlight.setBrightness(level);
        if (!Frontlight.isOn()) {
          Frontlight.setOn(true);
          SETTINGS.frontlightOn = 1;
        }
        SETTINGS.saveToFile();
      }
      break;
    case kWarm:
      if (slot) {
        slotLook_.warmth = level;
      } else {
        SETTINGS.frontlightWarmth = level;
        Frontlight.setWarmth(level);
        SETTINGS.saveToFile();
      }
      break;
    default:
      return;
  }
  redrawOverlay();
}

void EpubReaderActivity::openCustomRow(const int row) {
  if (row < 0 || row >= customModel_.rowCount) return;
  switch (customIds_[row]) {
    case kFont:
      showFontPopup();
      return;
    case kGesture: {
      const bool slot = customSlot_ >= 0;
      std::vector<std::string> labels;
      for (const StrId id : kGestureLabels) labels.emplace_back(I18N.get(id));
      overlayPopup.show(StrId::STR_NEXT_PAGE_GESTURE, labels, slot ? slotLook_.pageTurnGesture : SETTINGS.pageTurnGesture,
                        [this, slot](int idx) {
                          if (slot) {
                            slotLook_.pageTurnGesture = static_cast<uint8_t>(idx);
                          } else {
                            SETTINGS.pageTurnGesture = static_cast<uint8_t>(idx);
                            SETTINGS.saveToFile();
                          }
                        });
      paintOverlayPopup();
      return;
    }
    default:
      return;
  }
}

void EpubReaderActivity::showFontPopup() {
  const int count = fontChoiceCount();
  std::vector<std::string> labels;
  labels.reserve(count + 1);
  for (int i = 0; i < count; ++i) labels.emplace_back(fontChoiceLabel(i));
  labels.emplace_back(tr(STR_WRUI_MORE_FONTS));  // the cloud font library
  overlayPopup.show(StrId::STR_FONT, labels, currentFontChoice(textDraft_.sdFontFamilyName), [this, count](int idx) {
    if (idx >= count) {
      fontLibraryRequested_ = customSlot_ < 0;  // after the list has closed (handleOverlayInput)
      return;
    }
    if (idx == currentFontChoice(textDraft_.sdFontFamilyName)) return;
    selectFontChoice(idx, textDraft_);
    textDraftDirty_ = true;
  });
  paintOverlayPopup();
}

void EpubReaderActivity::runCustomTarget(const readerchrome::Hit hit, const int index, const int permille) {
  using readerchrome::Hit;
  if (hit != Hit::None && hit != Hit::SheetClose) {
    themeFocusHit_ = hit;
    themeFocusIndex_ = index;
  }
  switch (hit) {
    case Hit::SheetClose:
      if (customSlot_ >= 0) {
        closeCustom(false);
      } else {
        closeOverlayToPage();
      }
      return;
    case Hit::CustomBack:
      closeCustom(false);
      return;
    case Hit::CustomAction:
      if (customSlot_ >= 0) {
        closeCustom(true);
      } else {
        saveAsSlot();
      }
      return;
    case Hit::CustomRestore: {
      const auto theme = themes::clampTheme(textDraft_.theme);
      themes::applyText(themes::lookOf(theme, themes::store::slots()), textDraft_, snapSize);
      textDraftDirty_ = true;
      redrawOverlay();
      return;
    }
    case Hit::CustomName:
      renameSlot();
      return;
    case Hit::CustomTab:
      if (index == customTab_) return;
      customTab_ = std::clamp(index, 0, readerchrome::kCustomTabs - 1);
      redrawOverlay();
      return;
    case Hit::RowMinus:
    case Hit::RowPlus:
      stepCustomRow(index, hit == Hit::RowPlus ? 1 : -1);
      return;
    case Hit::RowToggle:
      toggleCustomRow(index);
      return;
    case Hit::RowOpen:
      openCustomRow(index);
      return;
    case Hit::RowSegment:
      segmentCustomRow(index / 8, index % 8);
      return;
    case Hit::RowTrack:
      trackCustomRow(index, permille);
      return;
    default:
      return;
  }
}

void EpubReaderActivity::handleCustomInput(const ReaderToolbarUi::Routed& routed) {
  using readerchrome::Hit;
  if (routed.event == ReaderToolbarUi::Event::Chrome) {
    runCustomTarget(static_cast<Hit>(routed.value), routed.index, routed.permille);
    return;
  }
  // Swipe left / right turns the tab.
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Left || swipe == MappedInputManager::SwipeDir::Right) {
    const int tab = std::clamp(customTab_ + (swipe == MappedInputManager::SwipeDir::Left ? 1 : -1), 0,
                               readerchrome::kCustomTabs - 1);
    if (tab != customTab_) runCustomTarget(Hit::CustomTab, tab, -1);
    return;
  }
  if (routed.routed) return;
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    closeCustom(false);
    return;
  }
  const bool left = mappedInput.wasReleased(MappedInputManager::Button::Left);
  const bool right = mappedInput.wasReleased(MappedInputManager::Button::Right);
  // On a track, Left / Right move it.
  if ((left || right) && panelCursorShown && themeFocusHit_ == Hit::RowTrack) {
    const int row = themeFocusIndex_;
    if (row >= 0 && row < customModel_.rowCount) {
      trackCustomRow(row, std::clamp(customModel_.rows[row].permille + (right ? 100 : -100), 0, 1000));
    }
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (panelCursorShown) runCustomTarget(themeFocusHit_, themeFocusIndex_, -1);
    else stepCardFocus(false, false, false, true);
    return;
  }
  stepCardFocus(mappedInput.wasReleased(MappedInputManager::Button::Up),
                mappedInput.wasReleased(MappedInputManager::Button::Down), left, right);
}

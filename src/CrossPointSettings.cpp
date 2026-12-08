#include "CrossPointSettings.h"

#include <HalBuiltinFont.h>
#include <I18n.h>
#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ObfuscationUtils.h>
#include <Utf8.h>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>

#include "I18nKeys.h"
#include "ReaderFontSizes.h"
#include "SettingsList.h"
#include "activities/weread/WeReadReadingTimePolicy.h"
#include "ai/AiProviderSettings.h"
#include "fontIds.h"
#include "util/BlackDepthLevels.h"
#include "util/ParagraphIndentMigration.h"

namespace {

// Stack buffer for "<key>_obf" key construction — avoids a std::string
// allocation per obfuscated setting on every save and load.
constexpr size_t OBF_KEY_BUF = 64;

// Pixel density the saved reader sizes were chosen on. Files without
// "panelPpi" come from the ~235 PPI EINK-4 panel.
#if defined(FREEINK_DEVICE_METALIO_EINK4PLUS) && FREEINK_DEVICE_METALIO_EINK4PLUS
constexpr int PANEL_PPI = 297;  // 4.7" EINK-4 Plus
#else
constexpr int PANEL_PPI = 235;  // 3.97" S3 panels
#endif
// Every build before "panelPpiActual" wrote "panelPpi": 297 on all boards; keep
// writing that so an older firmware reading this file never rescales it.
constexpr int LEGACY_WRITTEN_PPI = 297;
constexpr int LEGACY_PANEL_PPI = 235;

int rescaleToPanel(const int value, const int savedPpi) { return (value * PANEL_PPI + savedPpi / 2) / savedPpi; }

// Null-terminated copy into a fixed-size settings field.
void copyToField(char* dest, const char* src, const size_t maxLen) {
  memset(dest, 0, maxLen);               // the zero padding strncpy gave
  utf8CopyTruncated(dest, maxLen, src);  // a cut keeps whole characters
}

}  // namespace

void CrossPointSettings::validateFrontButtonMapping(CrossPointSettings& settings) {
  const uint8_t mapping[] = {settings.frontButtonBack, settings.frontButtonConfirm, settings.frontButtonLeft,
                             settings.frontButtonRight};
  for (size_t i = 0; i < 4; i++) {
    for (size_t j = i + 1; j < 4; j++) {
      if (mapping[i] == mapping[j]) {
        settings.frontButtonBack = FRONT_HW_BACK;
        settings.frontButtonConfirm = FRONT_HW_CONFIRM;
        settings.frontButtonLeft = FRONT_HW_LEFT;
        settings.frontButtonRight = FRONT_HW_RIGHT;
        return;
      }
    }
  }
}

uint8_t CrossPointSettings::sleepTimeoutEnumToMinutes(const uint8_t legacyValue) {
  switch (legacyValue) {
    case SLEEP_1_MIN:
      return 1;
    case SLEEP_5_MIN:
      return 5;
    case SLEEP_15_MIN:
      return 15;
    case SLEEP_30_MIN:
      return 30;
    case SLEEP_10_MIN:
    default:
      return 10;
  }
}

void CrossPointSettings::toJson(JsonDocument& doc) const {
  const CrossPointSettings& s = *this;

  for (const auto& info : getSettingsList()) {
    if (!info.key) continue;
    // Dynamic entries are persisted by their own owners — skip.
    if (!info.valuePtr && !info.stringOffset) continue;

    if (info.stringOffset) {
      const char* strPtr = (const char*)&s + info.stringOffset;
      if (info.obfuscated) {
        char obfKey[OBF_KEY_BUF];
        snprintf(obfKey, sizeof(obfKey), "%s_obf", info.key);
        doc[obfKey] = obfuscation::obfuscateToBase64(strPtr);
      } else {
        doc[info.key] = strPtr;
      }
    } else {
      doc[info.key] = s.*(info.valuePtr);
    }
  }

  // Front button remap — managed by RemapFrontButtons sub-activity, not in SettingsList.
  doc["frontButtonBack"] = frontButtonBack;
  doc["frontButtonConfirm"] = frontButtonConfirm;
  doc["frontButtonLeft"] = frontButtonLeft;
  doc["frontButtonRight"] = frontButtonRight;
  // Font size uses a dynamic getter/setter in SettingsList (the option list
  // depends on the font registry), so the generic loop skips it.
  doc["fontSize"] = fontPointSize;
  // The 段落额外间距 switch older firmware reads (2.5.5 and before): on for any 段间距 level but 0.
  doc["extraParagraphSpacing"] = paragraphSpacingLevel != 0 ? 1 : 0;
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  // 2.5's key, the nearest of its three presets, so a downgrade reads a sane value.
  doc["panelBlackDepth"] = blackdepth::toLegacyIndex(panelBlackDepth);
#endif
  doc["panelPpi"] = LEGACY_WRITTEN_PPI;
  doc["panelPpiActual"] = PANEL_PPI;
  // SD card font family name — not in SettingsList, save manually
  doc["sdFontFamilyName"] = sdFontFamilyName;
  doc["boboBundledFontApplied"] = boboDefaultFontApplied;
  doc["latinFontFamilyName"] = latinFontFamilyName;

  // Language -- managed by LanguageSelectActivity, not in SettingsList.
  // Stored as ISO code string ("EN", "DE", ...) for stability across enum reorders.
  doc["language"] = (language < getLanguageCount()) ? LANGUAGE_CODES[language] : "EN";

  doc["wereadReadingTimeSync"] = WeReadReadingTimePolicy::transportAvailable() && wereadReadingTimeSync.load();
  doc["wereadNetworkMode"] = wereadNetworkMode;
  doc["netTransport"] = netTransport;
  doc["wereadSyncScope"] = wereadSyncScope;
  if (wereadLegacyKey[0]) {  // only until moved to BoBo Cloud or deleted
    doc["wereadApiKey"] = wereadLegacyKey;
    doc["wereadKeyMove"] = wereadKeyMove;
    if (wereadKeyRetryAt) doc["wereadKeyRetryAt"] = wereadKeyRetryAt;
  }
  doc["aiVoiceRoute"] = aiVoiceRoute;
  doc["aiService"] = aiService;
  doc["aiServiceName"] = aiServiceName;
  doc["aiServiceCaps"] = aiServiceCaps;
  doc["aiBargeIn"] = aiBargeIn;
  doc["aiWebSearch"] = aiWebSearch;
  doc["aiVoice"] = aiVoice;
  doc["aiVoiceName"] = aiVoiceName;
  doc["boboSetupComplete"] = boboSetupComplete;
  doc["skippedUpdateBuild"] = skippedUpdateBuild;
  doc["todayFocus"] = todayFocus;
  // 2.5.6: a key of its own, so a module saved by an earlier version (the old default 日程) does not hide 最近在读.
  doc["todayLower256"] = todayLower;
  doc["vibrationDefaultMigrated"] = 1;
  doc["clockHeaderMigrated"] = 1;
  doc["todaySleepMigrated"] = 1;
  doc["languageDefaultMigrated"] = 1;
  doc["homeButtonVersion"] = 1;
}

bool CrossPointSettings::fromJson(JsonVariantConst doc) {
  CrossPointSettings& s = *this;
  // Loading an older backup into a running instance must also default to
  // paging, not retain the previous file's volume-key opt-in.
  backgroundPlaybackKeys = PLAYBACK_KEYS_PAGE;
  bool needsResave = false;

  auto clamp = [](uint8_t val, uint8_t maxVal, uint8_t def) -> uint8_t { return val < maxVal ? val : def; };

  for (const auto& info : getSettingsList()) {
    if (!info.key) continue;
    // Dynamic entries are persisted by their own owners — skip.
    if (!info.valuePtr && !info.stringOffset) continue;

    if (info.stringOffset) {
      // destPtr starts out holding the struct-initializer default; it stays that
      // way unless the document actually carries a value for this key.
      char* destPtr = (char*)&s + info.stringOffset;
      if (info.stringMaxLen == 0) {
        LOG_ERR("CPS", "Misconfigured SettingInfo: stringMaxLen is 0 for key '%s'", info.key);
        destPtr[0] = '\0';
        needsResave = true;
        continue;
      }

      bool loaded = false;
      if (info.obfuscated) {
        char obfKey[OBF_KEY_BUF];
        snprintf(obfKey, sizeof(obfKey), "%s_obf", info.key);
        bool ok = false;
        bool tooLong = false;
        const std::string decoded =
            obfuscation::deobfuscateFromBase64(doc[obfKey] | "", info.stringMaxLen - 1, &ok, &tooLong);
        if (tooLong) {
          LOG_ERR("CPS", "Oversized obfuscated value for key '%s'", info.key);
          needsResave = true;
        }
        if (ok && !decoded.empty()) {
          copyToField(destPtr, decoded.c_str(), info.stringMaxLen);
          loaded = true;
        }
      }
      if (!loaded) {
        // Read as const char*, never `| std::string(...)`: ArduinoJson's
        // std::string converter drags a per-TU copy of the serializer into
        // flash. See the note in PersistableStore.h.
        const char* raw = doc[info.key].is<const char*>() ? doc[info.key].as<const char*>() : nullptr;
        if (raw) {
          // Obfuscated field recovered from a legacy plaintext value -> resave.
          if (info.obfuscated && strcmp(raw, destPtr) != 0) needsResave = true;
          copyToField(destPtr, raw, info.stringMaxLen);
        }
      }
    } else {
      const uint8_t fieldDefault = s.*(info.valuePtr);  // struct-initializer default, read before we overwrite it
      uint8_t v = doc[info.key] | fieldDefault;
      if (info.type == SettingType::ENUM) {
        v = clamp(v, (uint8_t)info.enumLabels().size(), fieldDefault);
      } else if (info.type == SettingType::TOGGLE) {
        v = clamp(v, (uint8_t)2, fieldDefault);
      } else if (info.type == SettingType::VALUE) {
        if (v < info.valueRange.min)
          v = info.valueRange.min;
        else if (v > info.valueRange.max)
          v = info.valueRange.max;
      }
      s.*(info.valuePtr) = v;
    }
  }

  // 段间距: the level when the file has one, else the old 段落额外间距 switch (no longer in the list).
  extraParagraphSpacing = clamp(doc["extraParagraphSpacing"] | (uint8_t)1, 2, 1);
  const auto spacingLevel = doc["paragraphSpacingLevel"];
  const bool hasSpacingLevel = spacingLevel.is<int>();
  paragraphSpacingLevel = migrateParagraphSpacingLevel(hasSpacingLevel, hasSpacingLevel ? spacingLevel.as<int>() : 0,
                                                       extraParagraphSpacing != 0);
  if (!hasSpacingLevel) needsResave = true;

  const auto indentSpaces = doc["paragraphIndentSpaces"];
  const bool hasSavedWidth = indentSpaces.is<int>();
  const int savedWidth = hasSavedWidth ? indentSpaces.as<int>() : 0;
  paragraphIndentSpaces = migrateParagraphIndentSpaces(hasSavedWidth, savedWidth, extraParagraphSpacing != 0);
  if (!hasSavedWidth || savedWidth < 0 || savedWidth > 5) needsResave = true;

  // Older files stored one combined touch mode under "touchReaderControls":
  // 0=off, 1=tap, 2=swipe, 3=inverted tap. Split it into the master toggle
  // plus the per-direction gesture pair (the generic loop above already folded
  // out-of-range toggle values back to the On default).
  if (doc["pageTurnGesture"].isNull() && doc["previousPageGesture"].isNull() &&
      doc["touchReaderControls"].is<uint8_t>()) {
    const uint8_t mode = doc["touchReaderControls"].as<uint8_t>();
    if (mode >= 1 && mode <= 3) {
      touchReaderControls = TOUCH_READER_ON;
      pageTurnGesture = mode == 1 ? TAP_ONLY : mode == 2 ? SWIPE_ONLY : INVERTED_TAP;
      previousPageGesture = pageTurnGesture;
      needsResave = true;
    }
  }

  if (doc["sleepTimeoutMinutes"].isNull() && !doc["sleepTimeout"].isNull()) {
    const uint8_t legacyValue =
        clamp(doc["sleepTimeout"] | (uint8_t)SLEEP_10_MIN, SLEEP_TIMEOUT_COUNT, (uint8_t)SLEEP_10_MIN);
    sleepTimeoutMinutes = sleepTimeoutEnumToMinutes(legacyValue);
    needsResave = true;
  }
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  // 黑色深度: 2.5 stored one of three vendor presets under "panelBlackDepth" (0/1/2 =
  // 1.2/1.6/2.0 V); 2.6 stores the level 0..4 (1.2-1.6 V) under "panelBlackDepthLevel".
  // A 2.5 file moves once to the nearest level (2.0 V -> 1.6 V).
  if (doc["panelBlackDepthLevel"].isNull() && doc["panelBlackDepth"].is<uint8_t>()) {
    panelBlackDepth = blackdepth::fromLegacyIndex(doc["panelBlackDepth"].as<uint8_t>());
    needsResave = true;
  }
#endif
  // Front button remap — managed by RemapFrontButtons sub-activity, not in SettingsList.
  frontButtonBack = clamp(doc["frontButtonBack"] | (uint8_t)FRONT_HW_BACK, FRONT_BUTTON_HARDWARE_COUNT, FRONT_HW_BACK);
  frontButtonConfirm =
      clamp(doc["frontButtonConfirm"] | (uint8_t)FRONT_HW_CONFIRM, FRONT_BUTTON_HARDWARE_COUNT, FRONT_HW_CONFIRM);
  frontButtonLeft = clamp(doc["frontButtonLeft"] | (uint8_t)FRONT_HW_LEFT, FRONT_BUTTON_HARDWARE_COUNT, FRONT_HW_LEFT);
  frontButtonRight =
      clamp(doc["frontButtonRight"] | (uint8_t)FRONT_HW_RIGHT, FRONT_BUTTON_HARDWARE_COUNT, FRONT_HW_RIGHT);
  validateFrontButtonMapping(s);

  // Reader font size — an actual point size since 1.5. Files written by 1.4 and
  // earlier hold the old SMALL/MEDIUM/LARGE/EXTRA_LARGE slot in 0..3; no font is
  // renderable at those sizes, so the range is unambiguous and folds to the
  // point sizes those slots used to mean. Drop this once 1.4 upgrades are done.
  uint8_t storedFontSize = doc["fontSize"] | DEFAULT_FONT_POINT_SIZE;
  if (storedFontSize <= LEGACY_FONT_SIZE_MAX) {
    storedFontSize = 12 + storedFontSize * 2;  // 0,1,2,3 -> 12,14,16,18
    needsResave = true;
  }
  fontPointSize = storedFontSize;

  // Reader size and margin are physical choices: rescale them once when the
  // file was saved on a panel of another pixel density.
  // "panelPpiActual" names the density the values were chosen on. A file with
  // only "panelPpi" came from a build that wrote 297 everywhere, so it is taken
  // as written on this board; a file with neither predates the Plus (235 PPI).
  const int savedPpi = !doc["panelPpiActual"].isNull() ? (doc["panelPpiActual"] | PANEL_PPI)
                       : !doc["panelPpi"].isNull()     ? PANEL_PPI
                                                       : LEGACY_PANEL_PPI;
  if (!doc["fontSize"].isNull() && savedPpi > 0 && savedPpi != PANEL_PPI) {
    constexpr int maxPointSize = VECTOR_READER_POINT_SIZES[std::size(VECTOR_READER_POINT_SIZES) - 1];
    fontPointSize = static_cast<uint8_t>(std::min(rescaleToPanel(fontPointSize, savedPpi), maxPointSize));
    const int margin =
        (rescaleToPanel(screenMargin, savedPpi) + SCREEN_MARGIN_STEP / 2) / SCREEN_MARGIN_STEP * SCREEN_MARGIN_STEP;
    screenMargin = static_cast<uint8_t>(std::clamp<int>(margin, SCREEN_MARGIN_MIN, SCREEN_MARGIN_MAX));
    needsResave = true;
  }

  // Files without "longPressAction" stored the long-press function under
  // "longPressMenuFunction", numbered with the retired KOReader sync (0) and
  // dictionary (3) actions.
  if (doc["longPressAction"].isNull() && doc["longPressMenuFunction"].is<uint8_t>()) {
    const uint8_t legacy = doc["longPressMenuFunction"].as<uint8_t>();
    longPressMenuFunction = legacy == 2 ? LP_MENU_BOOKMARK : legacy == 4 ? LP_MENU_READER_MENU : LP_MENU_DISABLED;
    if (bobo::input::boardHasHomeKey() && doc["homeButtonLongPressAction"].isNull()) {
      homeButtonLongPressAction = static_cast<uint8_t>(legacy == 2   ? HomeButtonAction::Bookmark
                                                       : legacy == 4 ? HomeButtonAction::ReaderMenu
                                                                     : HomeButtonAction::Ignore);
    }
    needsResave = true;
  }
  // Files without "homeButtonVersion" numbered the Home key actions with the
  // retired KOReader sync (6) and dictionary (8) actions.
  if (doc["homeButtonVersion"].isNull()) {
    for (unsigned i = 0; i < std::size(home_button::KEYS); ++i) {
      if (!doc[home_button::KEYS[i]].is<uint8_t>()) continue;
      static constexpr HomeButtonAction LEGACY[] = {
          HomeButtonAction::Home,       HomeButtonAction::Ignore,          HomeButtonAction::NextPage,
          HomeButtonAction::Refresh,    HomeButtonAction::Footnotes,       HomeButtonAction::Confirm,
          HomeButtonAction::Ignore,     HomeButtonAction::Bookmark,        HomeButtonAction::Ignore,
          HomeButtonAction::ReaderMenu, HomeButtonAction::ToggleFrontlight};
      const uint8_t legacy = doc[home_button::KEYS[i]].as<uint8_t>();
      if (legacy < std::size(LEGACY)) s.*(home_button::FIELDS[i]) = static_cast<uint8_t>(LEGACY[legacy]);
    }
    needsResave = true;
  }

  // SD card font family name — not in SettingsList, load manually
  boboDefaultFontApplied = doc["boboBundledFontApplied"] | false;
  const char* sfn = doc["sdFontFamilyName"] | DEFAULT_SD_FONT_FAMILY;
  copyToField(latinFontFamilyName, doc["latinFontFamilyName"] | "", sizeof(latinFontFamilyName));
  strncpy(sdFontFamilyName, sfn, sizeof(sdFontFamilyName) - 1);
  sdFontFamilyName[sizeof(sdFontFamilyName) - 1] = '\0';
  // Files from when Noto Serif / Noto Sans were built in can name no family.
  if (sdFontFamilyName[0] == '\0') {
    strncpy(sdFontFamilyName, DEFAULT_SD_FONT_FAMILY, sizeof(sdFontFamilyName) - 1);
    needsResave = true;
  }
  // Language -- stored as code string for stability across enum reorders.
  // Files written before languageDefaultMigrated still carry upstream
  // CrossPoint's default "EN", which moves to Chinese once. After that "EN" is
  // a deliberate choice and survives restarts.
  const char* langStr = doc["language"] | "";
  const bool legacyFile = doc["languageDefaultMigrated"].isNull();
  if (!langStr[0] || (legacyFile && strcmp(langStr, "EN") == 0)) {
    language = static_cast<uint8_t>(Language::ZH_CN);
  } else {
    language = static_cast<uint8_t>(I18n::languageFromCode(langStr));
  }
  if (legacyFile) needsResave = true;

  const auto readingTimeSync = doc["wereadReadingTimeSync"];
  const bool requestedReadingTimeSync = readingTimeSync.is<bool>() && readingTimeSync.as<bool>();
  wereadReadingTimeSync.store(WeReadReadingTimePolicy::transportAvailable() && requestedReadingTimeSync);
  // Clear unsupported opt-ins on disk; a future update must not silently enable them.
  if ((!readingTimeSync.isNull() && !readingTimeSync.is<bool>()) ||
      (requestedReadingTimeSync && !WeReadReadingTimePolicy::transportAvailable()))
    needsResave = true;

  uint8_t rawMode = doc["wereadNetworkMode"] | (uint8_t)WEREAD_NETWORK_ONLINE;
  if (rawMode >= 2) rawMode = WEREAD_NETWORK_ONLINE;
  wereadNetworkMode = clamp(rawMode, WEREAD_NETWORK_MODE_COUNT, (uint8_t)WEREAD_NETWORK_ONLINE);
  netTransport = clamp(doc["netTransport"] | (uint8_t)0, 2, (uint8_t)0);
  wereadSyncScope = clamp(doc["wereadSyncScope"] | (uint8_t)WEREAD_SYNC_SCOPE_ALL, WEREAD_SYNC_SCOPE_COUNT,
                          (uint8_t)WEREAD_SYNC_SCOPE_ALL);
  copyToField(wereadLegacyKey, doc["wereadApiKey"] | "", sizeof(wereadLegacyKey));
  wereadKeyMove = wereadLegacyKey[0] && (doc["wereadKeyMove"] | 0) == 1;
  wereadKeyRetryAt = wereadKeyMove ? (doc["wereadKeyRetryAt"] | 0U) : 0U;
  boboSetupComplete = doc["boboSetupComplete"] | (wereadLegacyKey[0] != 0);
  // 2.3 and older: wereadSyncInterval 0-3 synced every 5/10/15 minutes or per chapter, 4 was off.
  if (doc["wereadAutoSync"].isNull() && !doc["wereadSyncInterval"].isNull()) {
    wereadAutoSync = (doc["wereadSyncInterval"] | 0) != 4;
    needsResave = true;
  }
  aiVoiceRoute = clamp(doc["aiVoiceRoute"] | (uint8_t)0, 3, (uint8_t)0);
  // S7: identity fields must not be truncated to the name of another provider.
  const auto service = doc["aiService"].as<JsonString>();
  voice::settings::loadServiceSlug(aiService, service.isNull()
      ? std::string_view(doc["aiService"].isNull() ? "" : "?")
      : std::string_view(service.c_str(), service.size()));
  copyToField(aiServiceName, doc["aiServiceName"] | "", sizeof(aiServiceName));
  aiServiceCaps = doc["aiServiceCaps"] | (uint8_t)7;
  // 2 was "full duplex": without echo cancellation it never was one on these
  // boards and behaved as voice barge-in, which it is now.
  aiBargeIn = clamp(doc["aiBargeIn"] | (uint8_t)1, 3, (uint8_t)1) == 0 ? 0 : 1;
  aiWebSearch = clamp(doc["aiWebSearch"] | (uint8_t)1, 2, (uint8_t)1);
  copyToField(aiVoice, doc["aiVoice"] | "", sizeof(aiVoice));
  copyToField(aiVoiceName, doc["aiVoiceName"] | "", sizeof(aiVoiceName));
  skippedUpdateBuild = doc["skippedUpdateBuild"] | static_cast<uint32_t>(0);
  // A saved choice stays (the former defaults 自动 / 今天的日程 included); a file
  // without one, or with a value out of range, gets the 2.5.5 default 最近阅读.
  todayFocus =
      clamp(doc["todayFocus"] | (uint8_t)TODAY_FOCUS_READING, TODAY_FOCUS_COUNT, (uint8_t)TODAY_FOCUS_READING);
  todayLower =
      clamp(doc["todayLower256"] | (uint8_t)TODAY_LOWER_READING, TODAY_LOWER_COUNT, (uint8_t)TODAY_LOWER_READING);

  if (doc["vibrationDefaultMigrated"].isNull()) {
    vibration = VIBRATION_TOUCH;
    needsResave = true;
  }
  // The Today page became the sleep screen; only the former default moves.
  if (doc["todaySleepMigrated"].isNull()) {
    if (sleepScreen == BOBO_WALLPAPER) sleepScreen = TODAY_PAGE;
    needsResave = true;
  }
  if (doc["clockHeaderMigrated"].isNull()) {
    clockShowInHeader = 1;
    needsResave = true;
  }

  if (needsResave) {
    LOG_DBG("CPS", "Resaving settings to update format");
    requestResave();
  }

  LOG_DBG("CPS", "Settings loaded from file");

  return true;
}

CrossPointSettings::StatusBarSpec CrossPointSettings::statusBarSpec() const {
  StatusBarSpec spec;
  spec.showChapterPageCount = statusBarChapterPageCount != 0;
  spec.showBookProgressPercent = statusBarBookProgressPercentage != 0;
  spec.titleMode = statusBarTitle;
  spec.showBattery = statusBarBattery != 0;
  spec.showBatteryPercent = hideBatteryPercentage == HIDE_NEVER;
  spec.clockMode = statusBarClock;
  spec.clock12h = clockFormat == 1;
  spec.progressBarMode = statusBarProgressBar;
  spec.progressBarHeightPx =
      statusBarProgressBar != HIDE_PROGRESS ? static_cast<uint8_t>((statusBarProgressBarThickness + 1) * 2) : 0;
  return spec;
}

ReaderRenderSpec CrossPointSettings::readerRenderSpec(const uint16_t viewportWidth,
                                                      const uint16_t viewportHeight) const {
  ReaderRenderSpec spec;
  spec.fontId = getReaderFontId();
  spec.lineCompression = getReaderLineCompression();
  spec.characterSpacing = getCharacterSpacing();
  spec.wordSpacingPercent = wordSpacing;
  spec.paragraphSpacing = std::min<uint8_t>(paragraphSpacingLevel, ReaderRenderSpec::PARAGRAPH_SPACING_MAX);
  spec.paragraphIndentSpaces = paragraphIndentSpaces;
  spec.paragraphAlignment = paragraphAlignment;
  spec.viewportWidth = viewportWidth;
  spec.viewportHeight = viewportHeight;
  spec.embeddedStyle = embeddedStyle != 0;
  spec.imageRendering = imageRendering;
  spec.focusReadingEnabled = focusReadingEnabled != 0;
  return spec;
}

float CrossPointSettings::getReaderLineCompression() const {
  // The faces carry their own (often generous) natural line height, so the
  // steps are wide: at 12pt in portrait (~760px viewport) this scale spans
  // ~26/24/19/15 lines per page — each step reads as a clearly different density.
  switch (lineSpacing) {
    case TIGHT:
      return 0.95f;
    case NORMAL:
    default:
      return 1.0f;
    case WIDE:
      return 1.3f;
    case EXTRA_WIDE:
      return 1.6f;
  }
}

unsigned long CrossPointSettings::getSleepTimeoutMs() const {
  if (sleepTimeoutMinutes >= SLEEP_TIMEOUT_NEVER_MINUTES) return 0UL;
  const uint8_t minutes =
      std::clamp(sleepTimeoutMinutes, MIN_SLEEP_TIMEOUT_MINUTES, static_cast<uint8_t>(SLEEP_TIMEOUT_NEVER_MINUTES - 1));
  return static_cast<unsigned long>(minutes) * 60UL * 1000UL;
}

int CrossPointSettings::getRefreshFrequency() const {
  switch (refreshFrequency) {
    case REFRESH_1:
      return 1;
    case REFRESH_5:
      return 5;
    case REFRESH_10:
      return 10;
    case REFRESH_15:
    default:
      return 15;
    case REFRESH_30:
      return 30;
    case REFRESH_NEVER:
      // Effectively disables the periodic full refresh; the page counter
      // counts down from here and never reaches the threshold in practice.
      return std::numeric_limits<int>::max();
  }
}

static_assert(std::string_view(CrossPointSettings::DEFAULT_SD_FONT_FAMILY) == HalBuiltinFont::FAMILY,
              "the default reader family is the built-in font");

bool CrossPointSettings::resetReaderFont() {
  if (strcmp(sdFontFamilyName, DEFAULT_SD_FONT_FAMILY) == 0) return false;
  strncpy(sdFontFamilyName, DEFAULT_SD_FONT_FAMILY, sizeof(sdFontFamilyName) - 1);
  sdFontFamilyName[sizeof(sdFontFamilyName) - 1] = '\0';
  fontPointSize =
      snapToNearestPointSize(VECTOR_READER_POINT_SIZES, std::size(VECTOR_READER_POINT_SIZES), fontPointSize);
  saveToFile();
  return true;
}

int CrossPointSettings::getReaderFontId() const {
  if (sdFontFamilyName[0] != '\0' && sdFontIdResolver) {
    const int id = sdFontIdResolver(sdFontResolverCtx, sdFontFamilyName, fontPointSize);
    if (id != 0) return id;
  }
  // The family is not loaded (yet, or it failed): the resident Chinese UI face
  // is the one reading font always there.
  return CJK_UI_12_FONT_ID;
}

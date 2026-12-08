#include "ReaderThemeStore.h"

#include <ArduinoJson.h>
#include <I18n.h>
#include <Logging.h>
#include <PersistableStore.h>
#include <SdPaths.h>

#include <cstdio>

#include "util/PsramJson.h"

namespace readerthemes::store {
namespace {

Slot gSlots[kSlots];
Restore gRestore;
bool gLoaded = false;

uint8_t u8(JsonVariantConst v, const uint8_t fallback) { return v.is<int>() ? static_cast<uint8_t>(v.as<int>()) : fallback; }
int8_t i8(JsonVariantConst v, const int8_t fallback) { return v.is<int>() ? static_cast<int8_t>(v.as<int>()) : fallback; }

void readLook(JsonObjectConst o, Look& l) {
  const Look d;
  snprintf(l.family, sizeof(l.family), "%s", o["family"] | "");
  l.fontPointSize = u8(o["size"], d.fontPointSize);
  l.boldText = u8(o["bold"], d.boldText);
  l.textRuledLines = i8(o["ruled"], d.textRuledLines);
  l.publisherFonts = i8(o["publisher"], d.publisherFonts);
  l.lineSpacing = u8(o["line"], d.lineSpacing);
  l.screenMargin = u8(o["margin"], d.screenMargin);
  l.paragraphIndentSpaces = u8(o["indent"], d.paragraphIndentSpaces);
  l.paragraphSpacingLevel = u8(o["para"], d.paragraphSpacingLevel);
  l.paragraphAlignment = u8(o["align"], d.paragraphAlignment);
  l.characterSpacing = u8(o["char"], d.characterSpacing);
  l.wordSpacing = u8(o["word"], d.wordSpacing);
  l.focusChrome = u8(o["quiet"], d.focusChrome);
  l.light = clampTri(u8(o["light"], 0));
  l.brightness = u8(o["brightness"], d.brightness);
  l.warmth = u8(o["warmth"], d.warmth);
  l.night = clampTri(u8(o["night"], 0));
  l.turnSet = o["turn"].is<JsonObjectConst>();
  if (l.turnSet) {
    JsonObjectConst t = o["turn"];
    l.pageTurnAnimation = u8(t["animation"], d.pageTurnAnimation);
    l.fastPageTurn = u8(t["fast"], d.fastPageTurn);
    l.refreshFrequency = u8(t["refresh"], d.refreshFrequency);
    l.pageTurnGesture = u8(t["gesture"], d.pageTurnGesture);
    l.tiltPageTurn = u8(t["tilt"], d.tiltPageTurn);
  }
}

void writeLook(JsonObject o, const Look& l) {
  o["family"] = l.family;
  o["size"] = l.fontPointSize;
  o["bold"] = l.boldText;
  o["ruled"] = l.textRuledLines;
  o["publisher"] = l.publisherFonts;
  o["line"] = l.lineSpacing;
  o["margin"] = l.screenMargin;
  o["indent"] = l.paragraphIndentSpaces;
  o["para"] = l.paragraphSpacingLevel;
  o["align"] = l.paragraphAlignment;
  o["char"] = l.characterSpacing;
  o["word"] = l.wordSpacing;
  o["quiet"] = l.focusChrome;
  o["light"] = static_cast<uint8_t>(l.light);
  o["brightness"] = l.brightness;
  o["warmth"] = l.warmth;
  o["night"] = static_cast<uint8_t>(l.night);
  if (l.turnSet) {
    JsonObject t = o["turn"].to<JsonObject>();
    t["animation"] = l.pageTurnAnimation;
    t["fast"] = l.fastPageTurn;
    t["refresh"] = l.refreshFrequency;
    t["gesture"] = l.pageTurnGesture;
    t["tilt"] = l.tiltPageTurn;
  }
}

void load() {
  if (gLoaded) return;
  gLoaded = true;
  JsonDocument doc(psramJson());
  if (!PersistableStoreBase::readDocFromFile(sdpaths::kReaderThemesFile, doc)) return;  // none yet: empty slots
  JsonArrayConst arr = doc["slots"];
  int i = 0;
  for (JsonObjectConst o : arr) {
    if (i >= kSlots) break;
    Slot& s = gSlots[i++];
    s.defined = o["defined"] | false;
    snprintf(s.name, sizeof(s.name), "%s", o["name"] | "");
    if (o["look"].is<JsonObjectConst>()) readLook(o["look"], s.look);
  }
  JsonObjectConst r = doc["restore"];
  gRestore.light = r["light"] | false;
  gRestore.lightOn = u8(r["lightOn"], 0);
  gRestore.brightness = u8(r["brightness"], 50);
  gRestore.warmth = u8(r["warmth"], 50);
  gRestore.night = r["night"] | false;
  gRestore.screenInverted = u8(r["inverted"], 0);
}

}  // namespace

Slot* slots() {
  load();
  return gSlots;
}

Restore& restore() {
  load();
  return gRestore;
}

bool save() {
  load();
  JsonDocument doc(psramJson());
  JsonArray arr = doc["slots"].to<JsonArray>();
  for (const Slot& s : gSlots) {
    JsonObject o = arr.add<JsonObject>();
    o["defined"] = s.defined;
    o["name"] = s.name;
    writeLook(o["look"].to<JsonObject>(), s.look);
  }
  JsonObject r = doc["restore"].to<JsonObject>();
  r["light"] = gRestore.light;
  r["lightOn"] = gRestore.lightOn;
  r["brightness"] = gRestore.brightness;
  r["warmth"] = gRestore.warmth;
  r["night"] = gRestore.night;
  r["inverted"] = gRestore.screenInverted;
  const bool ok = PersistableStoreBase::writeDocToFile(sdpaths::kReaderThemesFile, doc);
  if (!ok) LOG_ERR("THEME", "reader-themes.json not written");
  return ok;
}

const char* displayName(const int slot) {
  static constexpr StrId kDefaults[kSlots] = {StrId::STR_THEME_SLOT_1, StrId::STR_THEME_SLOT_2,
                                              StrId::STR_THEME_SLOT_3};
  if (slot < 0 || slot >= kSlots) return "";
  const Slot& s = slots()[slot];
  return s.name[0] ? s.name : I18N.get(kDefaults[slot]);
}

}  // namespace readerthemes::store

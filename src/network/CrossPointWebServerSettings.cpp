// Settings, Wi-Fi credential and SD font routes.
#include <ArduinoJson.h>
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <Utf8.h>

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "CrossPointWebServer.h"
#include "CrossPointWebServerInternal.h"
#include "FontInstaller.h"
#include "SdCardFontSystem.h"
#include "SettingsList.h"
#include "apps/WeReadInstall.h"
#include "activities/RenderLock.h"
#include "fonts/FontCoverage.h"
#include "fonts/SystemFont.h"
#include "WifiCredentialStore.h"
#include "html/FontsPageHtml.generated.h"
#include "html/SettingsPageHtml.generated.h"
#include "util/TaskWatchdog.h"
#include "util/Timezones.h"

using namespace webserver;

bool CrossPointWebServer::readPlainJsonBody(JsonDocument& out) const {
  if (!server->hasArg("plain")) {
    server->send(400, "text/plain", "Missing JSON body");
    return false;
  }
  const DeserializationError err = deserializeJson(out, server->arg("plain"));
  if (err) {
    server->send(400, "text/plain", String("Invalid JSON: ") + err.c_str());
    return false;
  }
  return true;
}

void CrossPointWebServer::sendJson(const JsonDocument& doc) const {
  String out;
  if (!out.reserve(measureJson(doc))) {
    LOG_ERR("WEB", "OOM: JSON response");
    server->send(503, "application/json", "{\"error\":\"out of memory\"}");
    return;
  }
  serializeJson(doc, out);
  server->send(200, "application/json", out);
}

void CrossPointWebServer::handleSettingsPage() const {
  sendStaticContent(server.get(), SettingsPageHtml, sizeof(SettingsPageHtml), SettingsPageHtmlETag, "text/html");
  LOG_DBG("WEB", "Served settings page");
}

namespace {
// The web page shows the device pages' persisted settings, one card per page.
bool onWebPage(const SettingInfo& s) {
  return s.key && !s.webHidden && s.page != SettingPage::Root && settingShown(s);
}
}  // namespace

void CrossPointWebServer::handleGetSettings() const {
  // Pass the font registry: the fontFamily setting lists its families (the
  // built-in one and those downloaded to the SD card).
  const auto& settings = getSettingsList(&sdFontSystem.registry());

  JsonArrayStream out(*server);
  JsonDocument doc;

  for (const auto& s : settings) {
    if (!onWebPage(s)) continue;

    doc.clear();
    doc["key"] = s.key;
    doc["name"] = I18N.get(s.nameId);
    // The table is in page order, so the cards come in device order.
    doc["category"] = I18N.get(settingPageTitle(s.page));
    doc["page"] = static_cast<int>(s.page);

    switch (s.type) {
      case SettingType::TOGGLE: {
        doc["type"] = "toggle";
        if (s.valuePtr) {
          doc["value"] = static_cast<int>(SETTINGS.*(s.valuePtr));
        }
        break;
      }
      case SettingType::ENUM: {
        doc["type"] = "enum";
        if (s.valuePtr) {
          doc["value"] = static_cast<int>(SETTINGS.*(s.valuePtr));
        } else if (s.valueGetter) {
          doc["value"] = static_cast<int>(s.valueGetter());
        }
        JsonArray options = doc["options"].to<JsonArray>();
        if (!s.enumStringValues.empty()) {
          for (const auto& opt : s.enumStringValues) {
            options.add(opt);
          }
        } else {
          for (const auto& opt : s.enumLabels()) {
            options.add(I18N.get(opt));
          }
        }
        break;
      }
      case SettingType::VALUE: {
        doc["type"] = "value";
        if (s.valuePtr) {
          doc["value"] = static_cast<int>(SETTINGS.*(s.valuePtr));
        }
        doc["min"] = s.valueRange.min;
        doc["max"] = s.valueRange.max;
        doc["step"] = s.valueRange.step;
        break;
      }
      case SettingType::STRING: {
        doc["type"] = "string";
        if (s.obfuscated) {
          // Device-bound credentials may contain invalid text after an SD card move.
          doc["value"] = nullptr;
          doc["hasPassword"] =
              s.stringGetter
                  ? !s.stringGetter().empty()
                  : s.stringMaxLen > 0 && *(reinterpret_cast<const char*>(&SETTINGS) + s.stringOffset) != '\0';
        } else if (s.stringGetter) {
          doc["value"] = s.stringGetter();
        } else if (s.stringMaxLen > 0) {
          doc["value"] = reinterpret_cast<const char*>(&SETTINGS) + s.stringOffset;
        }
        break;
      }
      default:
        continue;
    }

    if (!out.add(doc)) {
      LOG_DBG("WEB", "Skipping oversized setting JSON for: %s", s.key);
    }
  }

  out.finish();
  LOG_DBG("WEB", "Served settings API");
}

void CrossPointWebServer::handlePostSettings() {
  JsonDocument doc;
  if (!readPlainJsonBody(doc)) return;

  // Reading-time consent belongs to the device UI, never the generic settings API.
  for (JsonPairConst entry : doc.as<JsonObjectConst>()) {
    if (strcmp(entry.key().c_str(), "wereadReadingTimeSync") == 0) {
      server->send(403, "text/plain", tr(STR_CFG_TIME_REMOTE_DISABLED));
      return;
    }
  }

  auto settings = getSettingsList(&sdFontSystem.registry());
  if (!weread::installed()) {
    // Reject the whole POST before saving anything (including a mixed local/WeRead request).
    for (const auto& s : settings) {
      if (s.page == SettingPage::WeRead && s.key && !doc[s.key].isNull()) {
        server->send(403, "text/plain", "weread_not_installed");
        return;
      }
    }
  }
  int applied = 0;
  bool clockChanged = false;

  const auto apply = [&](const SettingInfo& s) {
    if (!onWebPage(s) || !doc[s.key].is<JsonVariant>()) return;
    switch (s.type) {
      case SettingType::TOGGLE: {
        if (s.valuePtr) SETTINGS.*(s.valuePtr) = doc[s.key].as<int>() ? 1 : 0;
        break;
      }
      case SettingType::ENUM: {
        const int val = doc[s.key].as<int>();
        if (val < 0 || val >= s.optionCount()) return;
        if (s.valuePtr) {
          SETTINGS.*(s.valuePtr) = static_cast<uint8_t>(val);
        } else if (s.valueSetter) {
          s.valueSetter(static_cast<uint8_t>(val));
        }
        break;
      }
      case SettingType::VALUE: {
        const int val = doc[s.key].as<int>();
        if (val < s.valueRange.min || val > s.valueRange.max) return;
        if (s.valuePtr) SETTINGS.*(s.valuePtr) = static_cast<uint8_t>(val);
        break;
      }
      case SettingType::STRING: {
        const std::string val = doc[s.key].as<std::string>();
        if (s.stringSetter) {
          s.stringSetter(val);
        } else if (s.stringMaxLen > 0) {
          char* ptr = reinterpret_cast<char*>(&SETTINGS) + s.stringOffset;
          memset(ptr, 0, s.stringMaxLen);                        // the zero padding strncpy gave
          utf8CopyTruncated(ptr, s.stringMaxLen, val.c_str());  // a cut keeps whole characters
        }
        break;
      }
      default:
        return;
    }
    if (s.valuePtr == &CrossPointSettings::clockDst) clockChanged = true;
    applied++;
  };

  // The family decides which sizes exist: apply it first, then rebuild the
  // list so fontSize resolves against the new family's sizes.
  const auto isFamily = [](const SettingInfo& s) { return s.key && strcmp(s.key, "fontFamily") == 0; };
  if (doc["fontFamily"].is<JsonVariant>()) {
    for (const auto& s : settings) {
      if (isFamily(s)) apply(s);
    }
    settings = getSettingsList(&sdFontSystem.registry());
  }
  for (const auto& s : settings) {
    if (!isFamily(s)) apply(s);
  }

  SETTINGS.saveToFile();
  if (clockChanged) timezones::applyToClock();

  LOG_DBG("WEB", "Applied %d setting(s)", applied);
  server->send(200, "text/plain", String("Applied ") + String(applied) + " setting(s)");
}

// ---- Wi-Fi Credentials API ----

void CrossPointWebServer::handleGetWifiNetworks() const {
  const auto credentials = WIFI_STORE.getCredentialSummaries();

  // Stream JSON array incrementally to avoid allocating the full response in memory
  JsonArrayStream out(*server);
  JsonDocument doc;

  for (size_t i = 0; i < credentials.size(); i++) {
    doc.clear();
    doc["index"] = i;
    doc["ssid"] = credentials[i].ssid;
    // Never expose Wi-Fi passwords over the API — only indicate whether one is set
    doc["hasPassword"] = credentials[i].hasPassword;
    doc["isLastConnected"] = credentials[i].isLastConnected;
    out.add(doc);
  }

  out.finish();
  LOG_DBG("WEB", "Served Wi-Fi credentials API (%zu network(s))", credentials.size());
}

void CrossPointWebServer::handlePostWifiNetwork() {
  JsonDocument doc;
  if (!readPlainJsonBody(doc)) return;

  std::string ssid = doc["ssid"] | std::string("");
  if (ssid.empty()) {
    server->send(400, "text/plain", "SSID is required");
    return;
  }

  // The password field is optional in the JSON payload. When absent (vs. present but empty),
  // preserve the existing password for updates. Empty passwords are valid for open networks.
  bool hasPasswordField = doc["password"].is<const char*>() || doc["password"].is<std::string>();
  std::string password = doc["password"] | std::string("");

  if (doc["index"].is<int>()) {
    int idx = doc["index"].as<int>();
    if (idx < 0) {
      server->send(400, "text/plain", "Invalid network index");
      return;
    }
    const auto credential = WIFI_STORE.getCredentialAt(static_cast<size_t>(idx));
    if (!credential) {
      server->send(400, "text/plain", "Invalid network index");
      return;
    }

    const std::string oldSsid = credential->ssid;
    if (!hasPasswordField) {
      password = credential->password;
    }

    bool ok = true;
    if (oldSsid != ssid) {
      ok = WIFI_STORE.removeCredential(oldSsid) && WIFI_STORE.addCredential(ssid, password);
    } else {
      ok = WIFI_STORE.addCredential(ssid, password);
    }

    if (!ok) {
      server->send(400, "text/plain", "Failed to update Wi-Fi network");
      return;
    }

    LOG_DBG("WEB", "Updated Wi-Fi network at index %d (SSID: %s)", idx, ssid.c_str());
  } else {
    if (!WIFI_STORE.addCredential(ssid, password)) {
      server->send(400, "text/plain", "Cannot add network (limit reached)");
      return;
    }
    LOG_DBG("WEB", "Added Wi-Fi network: %s", ssid.c_str());
  }

  server->send(200, "text/plain", "OK");
}

// Uses POST (not HTTP DELETE) because ESP32 WebServer doesn't support DELETE with body.
void CrossPointWebServer::handleDeleteWifiNetwork() {
  JsonDocument doc;
  if (!readPlainJsonBody(doc)) return;

  if (!doc["index"].is<int>()) {
    server->send(400, "text/plain", "Missing index");
    return;
  }

  int idx = doc["index"].as<int>();
  if (idx < 0) {
    server->send(400, "text/plain", "Invalid network index");
    return;
  }
  const auto ssid = WIFI_STORE.getSsidAt(static_cast<size_t>(idx));
  if (!ssid) {
    server->send(400, "text/plain", "Invalid network index");
    return;
  }

  if (!WIFI_STORE.removeCredential(*ssid)) {
    server->send(400, "text/plain", "Failed to delete Wi-Fi network");
    return;
  }

  LOG_DBG("WEB", "Deleted Wi-Fi network at index %d (SSID: %s)", idx, ssid->c_str());
  server->send(200, "text/plain", "OK");
}

// --- Font management handlers ---

// main.cpp's: open handles on a family are released under the render lock.
extern GfxRenderer renderer;

namespace {
// Room the card keeps beyond an upload (name.txt, receipt, coverage.txt, FAT rounding).
constexpr uint64_t kUploadSpareBytes = 256 * 1024;

// The page shows its own (translated) text per code; this is the fallback.
const char* uploadErrorMessage(const std::string& code) {
  if (code == "type") return "Only .ttf, .otf or .cpfont files can be uploaded";
  if (code == "cff") return "CFF (PostScript outline) OpenType fonts are not supported yet; convert it to TrueType (.ttf)";
  if (code == "ttc") return "Font collections (.ttc) are not supported; upload a single .ttf";
  if (code == "format") return "Not a TrueType font file";
  if (code == "space") return "Not enough free space on the SD card";
  if (code == "memory") return "Out of memory";
  if (code == "name") return "Invalid file or family name";
  if (code == "full") return "Too many font families";
  if (code == "aborted") return "Upload cancelled";
  return "Could not write to the SD card";
}

std::string lowerExt(const std::string& name) {
  const size_t dot = name.rfind('.');
  if (dot == std::string::npos || dot == 0) return "";
  std::string ext = name.substr(dot);
  for (char& c : ext) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
  return ext;
}

// Coverage of an installed family: its coverage.txt, else its regular face
// measured once and cached there. False for .cpfont families and loose files.
bool familyCoverage(const SdCardFontFamilyInfo& family, FontCoverageInfo& out) {
  if (family.builtin || family.files.empty()) return false;
  const std::string& regular = family.files.front().path;  // role 0 first (refineVectorStyles)
  const size_t slash = regular.rfind('/');
  if (slash == std::string::npos) return false;
  const std::string dir = regular.substr(0, slash);
  const bool ownDir = dir != SdCardFontRegistry::FONTS_DIR_HIDDEN && dir != SdCardFontRegistry::FONTS_DIR_VISIBLE;
  if (ownDir && fontcoverage::loadCached(dir.c_str(), out)) return true;
  if (!family.vector) return false;
  if (!fontcoverage::analyze(regular.c_str(), out) || !out.cmapRead) return false;
  if (ownDir) fontcoverage::saveCached(dir.c_str(), out);
  return true;
}

void addCoverage(JsonObject parent, const uint32_t hanzi, const uint16_t gb2312) {
  JsonObject c = parent["coverage"].to<JsonObject>();
  c["hanzi"] = hanzi;
  c["gb2312"] = static_cast<float>(static_cast<uint32_t>(gb2312) * 1000 / FontCoverageInfo::kGb2312Hanzi) / 10.0f;
  c["gb2312Count"] = gb2312;
  c["latinOnly"] = hanzi < FontCoverageInfo::kLatinOnlyBelow;
}
}  // namespace

void CrossPointWebServer::handleFontsPage() const {
  sendStaticContent(server.get(), FontsPageHtml, sizeof(FontsPageHtml), FontsPageHtmlETag, "text/html");
  LOG_DBG("WEB", "Served fonts page");
}

void CrossPointWebServer::handleFontList() const {
  // Pick up any uploads/deletes that happened since the last reader load.
  sdFontSystem.refreshIfDirty();
  const auto& registry = sdFontSystem.registry();
  const std::string systemFamily = sysfont::family();

  JsonDocument doc;
  doc["maxFamilies"] = SdCardFontRegistry::MAX_SD_FAMILIES;
  doc["freeBytes"] = static_cast<double>(bobo::storage::freeBytes());
  doc["systemFamily"] = systemFamily;
  doc["readerFamily"] = SETTINGS.sdFontFamilyName;
  JsonArray arr = doc["families"].to<JsonArray>();

  for (const auto& family : registry.getFamilies()) {
    resetTaskWatchdogIfSubscribed();
    JsonObject fObj = arr.add<JsonObject>();
    fObj["name"] = family.name;
    fObj["displayName"] = family.label();
    fObj["builtin"] = family.builtin;
    fObj["system"] = family.name == systemFamily;
    fObj["vector"] = family.vector;

    JsonArray sizes = fObj["sizes"].to<JsonArray>();
    if (!family.vector) {
      for (uint8_t s : family.availableSizes()) sizes.add(s);
    }

    JsonArray files = fObj["files"].to<JsonArray>();
    if (family.builtin) continue;
    for (const auto& file : family.files) {
      JsonObject fileObj = files.add<JsonObject>();
      const char* name = strrchr(file.path.c_str(), '/');
      fileObj["name"] = name ? name + 1 : file.path.c_str();
      bobo::storage::File f;
      if (bobo::storage::openFileForRead("WEB", file.path.c_str(), f)) {
        fileObj["size"] = static_cast<unsigned long>(f.size());
        f.close();
      } else {
        fileObj["size"] = 0;
      }
    }
    FontCoverageInfo coverage;
    if (familyCoverage(family, coverage)) addCoverage(fObj, coverage.hanzi, coverage.gb2312);
  }

  // Files discovery skipped: named, so the page can say why they are not listed.
  JsonArray unsupported = doc["unsupported"].to<JsonArray>();
  for (const auto& font : registry.getUnsupported()) {
    JsonObject u = unsupported.add<JsonObject>();
    u["path"] = font.path;
    u["family"] = font.family;
    u["reason"] = font.reason;
  }

  sendJson(doc);
}

void CrossPointWebServer::failFontUpload(const char* code) {
  if (fontUpload.error.empty()) fontUpload.error = code;
  if (fontUpload.valid) LOG_ERR("WEB", "Font upload rejected: %s", code);
  fontUpload.valid = false;
}

// POST /api/fonts/upload?name=<file name, UTF-8>&size=<bytes>[&family=<folder>]
// One font file per request. A TrueType file (.ttf / TrueType-flavoured .otf)
// lands in a family folder named after the file (ASCII; a Chinese name is
// kept in name.txt), or in ?family= to add a style to an installed family. The
// upload is staged, checked (magic, outlines, SHA-256 on the fly, cmap), and
// only then moves into the family, after the reader released its handles.
void CrossPointWebServer::handleFontUploadData() {
  HTTPUpload& upload = server->upload();

  switch (upload.status) {
    case UPLOAD_FILE_START: {
      resetTaskWatchdogIfSubscribed();
      if (fontUpload.file) fontUpload.file.close();
      fontUpload.file = bobo::storage::File();
      fontUpload.familyName.clear();
      fontUpload.displayName.clear();
      fontUpload.fileName.clear();
      fontUpload.filePath.clear();
      fontUpload.error.clear();
      fontUpload.valid = true;  // until a check fails
      fontUpload.committed = false;
      fontUpload.magicChecked = false;
      fontUpload.cpfont = false;
      fontUpload.bytesWritten = 0;
      fontUpload.bufferPos = 0;
      fontUpload.buffer.reset();
      fontUpload.sha.reset();
      fontUpload.hanzi = 0;
      fontUpload.gb2312 = 0;
      fontUpload.coverageRead = false;

      // The page sends the original (UTF-8, possibly Chinese) name URL-encoded
      // in ?name=; the multipart filename is the fallback.
      std::string original = server->hasArg("name") ? server->arg("name").c_str() : upload.filename.c_str();
      const size_t slash = original.find_last_of("/\\");
      if (slash != std::string::npos) original.erase(0, slash + 1);
      const std::string ext = lowerExt(original);
      if (ext == ".ttc" || ext == ".otc") {
        failFontUpload("ttc");
        break;
      }
      if (ext != ".ttf" && ext != ".otf" && ext != ".cpfont") {
        failFontUpload("type");
        break;
      }
      fontUpload.cpfont = ext == ".cpfont";
      const std::string stem = original.substr(0, original.size() - ext.size());
      std::string family = server->hasArg("family") ? server->arg("family").c_str() : "";
      if (fontUpload.cpfont) {
        // <Family>_<size>.cpfont: the name is the font's identity, kept as it is.
        fontUpload.fileName = original;
        if (family.empty()) {
          const size_t cut = stem.find_last_of("_-");
          family = FontInstaller::safeName(cut != std::string::npos && cut > 0 ? stem.substr(0, cut) : stem);
        }
      } else {
        const std::string base = FontInstaller::familyStem(original);
        fontUpload.fileName = FontInstaller::safeName(stem) + ext;
        if (family.empty()) {
          family = FontInstaller::safeName(base.empty() ? stem : base);
          fontUpload.displayName = base.empty() ? stem : base;
          if (fontUpload.displayName == family) fontUpload.displayName.clear();
        }
      }
      if (!FontInstaller::isValidFamilyName(family.c_str()) ||
          !FontInstaller::isValidFontFilename(fontUpload.fileName.c_str())) {
        LOG_ERR("WEB", "Invalid font names: %s / %s", family.c_str(), fontUpload.fileName.c_str());
        failFontUpload("name");
        break;
      }
      const auto& registry = sdFontSystem.registry();
      if (!registry.findFamily(family) && registry.getFamilyCount() >= SdCardFontRegistry::MAX_SD_FAMILIES) {
        failFontUpload("full");
        break;
      }
      // The staged copy and a replaced file briefly coexist; the margin covers the rest.
      const uint64_t size = server->hasArg("size") ? strtoull(server->arg("size").c_str(), nullptr, 10) : 0;
      const uint64_t free = bobo::storage::freeBytes();
      if (free != 0 && free < size + kUploadSpareBytes) {
        LOG_ERR("WEB", "SD card full: %llu free, %llu needed", static_cast<unsigned long long>(free),
                static_cast<unsigned long long>(size));
        failFontUpload("space");
        break;
      }
      fontUpload.familyName = family;

      FontInstaller installer(sdFontSystem.registry());
      if (!installer.beginUpload(family.c_str())) {
        failFontUpload("sd");
        break;
      }
      fontUpload.buffer = makeUniqueNoThrow<uint8_t[]>(FontUploadState::BUFFER_SIZE);
      fontUpload.sha = makeUniqueNoThrow<crypto::Sha256>();
      if (!fontUpload.buffer || !fontUpload.sha) {
        LOG_ERR("WEB", "OOM: font upload buffer");
        failFontUpload("memory");
        break;
      }
      char path[192];
      FontInstaller::buildUploadPath(family.c_str(), fontUpload.fileName.c_str(), path, sizeof(path));
      fontUpload.filePath = path;
      if (!bobo::storage::openFileForWrite("WEB", path, fontUpload.file)) {
        LOG_ERR("WEB", "Failed to open font file for write: %s", path);
        failFontUpload("sd");
        break;
      }
      LOG_INF("WEB", "Font upload started: %s -> %s", original.c_str(), path);
      break;
    }

    case UPLOAD_FILE_WRITE: {
      if (dropUploadIfCancelled() || !fontUpload.valid) break;
      resetTaskWatchdogIfSubscribed();

      // The first chunk says what the file is: a CFF or a collection stops here.
      const bool firstChunk = fontUpload.bytesWritten == 0 && fontUpload.bufferPos == 0;
      if (!fontUpload.magicChecked && firstChunk && upload.currentSize >= 8) {
        const char* bad = nullptr;
        switch (FontInstaller::sniffFormat(upload.buf, upload.currentSize)) {
          case FontInstaller::FontFormat::CpFont:
            if (!fontUpload.cpfont) bad = "format";
            break;
          case FontInstaller::FontFormat::TrueType:
            if (fontUpload.cpfont) bad = "format";
            break;
          case FontInstaller::FontFormat::Cff:
            bad = "cff";
            break;
          case FontInstaller::FontFormat::Collection:
            bad = "ttc";
            break;
          case FontInstaller::FontFormat::Unknown:
            bad = "format";
            break;
        }
        if (bad) {
          failFontUpload(bad);
          break;
        }
        fontUpload.magicChecked = true;
      }
      fontUpload.sha->update(upload.buf, upload.currentSize);

      // Buffer writes for efficiency
      size_t remaining = upload.currentSize;
      const uint8_t* src = upload.buf;
      while (remaining > 0) {
        size_t space = FontUploadState::BUFFER_SIZE - fontUpload.bufferPos;
        size_t chunk = (remaining < space) ? remaining : space;
        memcpy(fontUpload.buffer.get() + fontUpload.bufferPos, src, chunk);
        fontUpload.bufferPos += chunk;
        src += chunk;
        remaining -= chunk;

        if (fontUpload.bufferPos >= FontUploadState::BUFFER_SIZE) {
          if (fontUpload.file.write(fontUpload.buffer.get(), fontUpload.bufferPos) != fontUpload.bufferPos) {
            LOG_ERR("WEB", "Font upload write failed: %s", fontUpload.filePath.c_str());
            const uint64_t free = bobo::storage::freeBytes();
            failFontUpload(free != 0 && free < FontUploadState::BUFFER_SIZE * 4 ? "space" : "sd");
            break;
          }
          fontUpload.bytesWritten += fontUpload.bufferPos;
          fontUpload.bufferPos = 0;
          resetTaskWatchdogIfSubscribed();
        }
      }
      break;
    }

    case UPLOAD_FILE_END: {
      if (fontUpload.valid && fontUpload.bufferPos > 0) {
        if (fontUpload.file.write(fontUpload.buffer.get(), fontUpload.bufferPos) != fontUpload.bufferPos) {
          LOG_ERR("WEB", "Font upload write failed: %s", fontUpload.filePath.c_str());
          failFontUpload("sd");
        }
        fontUpload.bytesWritten += fontUpload.bufferPos;
        fontUpload.bufferPos = 0;
      }
      if (fontUpload.file.isOpen()) fontUpload.file.close();
      fontUpload.buffer.reset();
      if (fontUpload.valid && !fontUpload.magicChecked) failFontUpload("format");  // under 8 bytes

      // The whole file: TrueType outlines (a CFF table without glyf is no
      // TrueType either) and the Chinese it covers.
      if (fontUpload.valid && !fontUpload.cpfont) {
        resetTaskWatchdogIfSubscribed();
        FontCoverageInfo info;
        if (!fontcoverage::analyze(fontUpload.filePath.c_str(), info)) {
          failFontUpload("sd");
        } else if (info.outline == FontCoverageInfo::Outline::Cff) {
          failFontUpload("cff");
        } else if (info.outline != FontCoverageInfo::Outline::TrueType) {
          failFontUpload("format");
        } else {
          fontUpload.hanzi = info.hanzi;
          fontUpload.gb2312 = info.gb2312;
          fontUpload.coverageRead = info.cmapRead;
        }
      }
      uint8_t sha[32];
      if (fontUpload.valid && !fontUpload.sha->finish(sha)) failFontUpload("memory");

      FontInstaller installer(sdFontSystem.registry());
      if (fontUpload.valid) {
        const char* family = fontUpload.familyName.c_str();
        {
          RenderLock lock;  // the reader / Latin chain may stream the file being replaced
          sdFontSystem.releaseFamily(family, renderer);
        }
        const char* label = fontUpload.displayName.empty() ? nullptr : fontUpload.displayName.c_str();
        if (installer.commitUpload(family, fontUpload.fileName.c_str(), sha, label)) {
          fontUpload.committed = true;
          if (fontUpload.coverageRead) {
            char dir[160];
            FontInstaller::buildFamilyDir(family, dir, sizeof(dir));
            FontCoverageInfo info;
            info.outline = FontCoverageInfo::Outline::TrueType;
            info.cmapRead = true;
            info.hanzi = fontUpload.hanzi;
            info.gb2312 = fontUpload.gb2312;
            fontcoverage::saveCached(dir, info);
          }
          sdFontSystem.markRegistryDirty();
          // The system font uploaded from a PC: the boot check sees it now.
          if (sysfont::isEditionFamily(fontUpload.familyName)) sysfont::check(false);
        } else {
          failFontUpload("sd");
        }
      }
      if (!fontUpload.committed && !fontUpload.familyName.empty()) {
        if (!fontUpload.filePath.empty() && bobo::storage::exists(fontUpload.filePath.c_str())) {
          bobo::storage::remove(fontUpload.filePath.c_str());
        }
        installer.abortUpload(fontUpload.familyName.c_str());
      }
      fontUpload.sha.reset();
      LOG_INF("WEB", "Font upload end: %s, %zu bytes, %s", fontUpload.fileName.c_str(), fontUpload.bytesWritten,
              fontUpload.committed ? "installed" : fontUpload.error.c_str());
      break;
    }

    case UPLOAD_FILE_ABORTED: {
      fontUpload.bufferPos = 0;
      fontUpload.buffer.reset();
      fontUpload.sha.reset();
      if (fontUpload.file) fontUpload.file.close();
      if (!fontUpload.filePath.empty()) bobo::storage::remove(fontUpload.filePath.c_str());
      if (!fontUpload.familyName.empty()) {
        FontInstaller installer(sdFontSystem.registry());
        installer.abortUpload(fontUpload.familyName.c_str());
      }
      failFontUpload("aborted");
      LOG_DBG("WEB", "Font upload aborted");
      break;
    }
  }
}

void CrossPointWebServer::handleFontUpload() {
  JsonDocument doc;
  if (fontUpload.committed) {
    doc["ok"] = true;
    doc["family"] = fontUpload.familyName;
    doc["displayName"] = fontUpload.displayName.empty() ? fontUpload.familyName : fontUpload.displayName;
    doc["file"] = fontUpload.fileName;
    doc["system"] = fontUpload.familyName == sysfont::family();
    if (fontUpload.coverageRead) addCoverage(doc.as<JsonObject>(), fontUpload.hanzi, fontUpload.gb2312);
    LOG_DBG("WEB", "Font upload complete: %s", fontUpload.filePath.c_str());
    sendJson(doc);
    return;
  }
  const std::string code = fontUpload.error.empty() ? "sd" : fontUpload.error;
  doc["ok"] = false;
  doc["error"] = code;
  doc["message"] = uploadErrorMessage(code);
  String out;
  serializeJson(doc, out);
  server->send(400, "application/json", out);
}

void CrossPointWebServer::handleFontDelete() {
  String body = server->arg("plain");
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, body);

  if (err || !doc["family"].is<const char*>()) {
    server->send(400, "application/json", "{\"error\":\"Invalid request\"}");
    return;
  }

  const char* familyName = doc["family"];
  {
    RenderLock lock;  // the reader / Latin chain / a preview may stream its files
    sdFontSystem.releaseFamily(familyName, renderer);
  }
  FontInstaller installer(sdFontSystem.registry());
  auto result = installer.deleteFamily(familyName);

  if (result == FontInstaller::Error::OK) {
    sdFontSystem.markRegistryDirty();
    if (sysfont::isEditionFamily(familyName)) sysfont::check(false);
    server->send(200, "application/json", "{\"ok\":true}");
    LOG_DBG("WEB", "Deleted font family: %s", familyName);
  } else {
    server->send(500, "application/json", "{\"error\":\"Delete failed\"}");
    LOG_ERR("WEB", "Failed to delete font family: %s", familyName);
  }
}

// POST /api/fonts/rename {"family": "<folder>", "displayName": "<any UTF-8>"}:
// the name lists show (name.txt); "" goes back to the folder name.
void CrossPointWebServer::handleFontRename() {
  JsonDocument doc;
  if (!readPlainJsonBody(doc)) return;
  const char* familyName = doc["family"] | "";
  std::string label = doc["displayName"] | "";
  while (!label.empty() && isspace(static_cast<unsigned char>(label.back()))) label.pop_back();
  size_t lead = 0;
  while (lead < label.size() && isspace(static_cast<unsigned char>(label[lead]))) ++lead;
  label.erase(0, lead);
  sdFontSystem.refreshIfDirty();
  const auto* family = sdFontSystem.registry().findFamily(familyName);
  if (!family || family->builtin || !FontInstaller::isValidFamilyName(familyName)) {
    server->send(404, "application/json", "{\"error\":\"not_found\"}");
    return;
  }
  if (label.size() > 63) {
    server->send(400, "application/json", "{\"error\":\"too_long\"}");
    return;
  }
  FontInstaller installer(sdFontSystem.registry());
  if (!installer.writeDisplayName(familyName, label.c_str())) {
    server->send(500, "application/json", "{\"error\":\"write_failed\"}");
    return;
  }
  sdFontSystem.markRegistryDirty();
  server->send(200, "application/json", "{\"ok\":true}");
}

#include "MomentStore.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <ArduinoJson.h>
#include <HalMemory.h>
#include <bobo/storage.h>
#include <JpegToBmpConverter.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <esp_random.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "ai/CapsuleQueue.h"
#include "ai/CapsuleRecorder.h"
#include "camera/Camera.h"
#include "util/PsramJson.h"
#include <bobo/time.h>
namespace moments {
namespace {

constexpr const char* kTag = "MOMENT";
constexpr size_t kMetaCap = 1024;
constexpr size_t kCopyChunk = 4096;

// `<startedAt>-<4 hex digits>`
bool validId(const char* name) {
  const char* dash = strchr(name, '-');
  if (!dash || dash == name || dash - name > 10 || strlen(dash + 1) != 4) return false;
  for (const char* p = name; p < dash; ++p)
    if (!isdigit(static_cast<unsigned char>(*p))) return false;
  for (const char* p = dash + 1; *p; ++p)
    if (!isxdigit(static_cast<unsigned char>(*p))) return false;
  return true;
}

std::string metaPath(const std::string& id) { return dir(id) + "/meta.json"; }

bool writeMeta(const Moment& m) {
  JsonDocument doc(psramJson());
  doc["narration"] = m.narration;
  doc["ms"] = m.narrationMs;
  doc["sent"] = m.sent;
  doc["n"] = m.sentPhotos;
  doc["done"] = m.done;
  std::string text;
  serializeJson(doc, text);
  const std::string path = metaPath(m.id);
  const std::string tmp = path + ".tmp";
  bobo::storage::File file;
  if (!bobo::storage::openFileForWrite(kTag, tmp, file)) return false;
  const bool ok = file.write(text.data(), text.size()) == text.size();
  file.close();
  return ok && bobo::storage::replaceFile(tmp.c_str(), path.c_str());
}

// The queue's file of a send: the narration (0), then photo 1 .. n.
std::string queuedName(const std::string& base, const int part) {
  if (part == 0) return base + ".jcap";
  return part == 1 ? base + ".jpg" : base + "-" + std::to_string(part) + ".jpg";
}

bool inFolder(const char* folder, const std::string& name) {
  return bobo::storage::exists((std::string(folder) + "/" + name).c_str());
}

// Local until sent; then Sending while a copy waits in the queue, Failed when the
// cloud refused one, else Journaled (stored, so it is never looked up again).
void refresh(Moment& m) {
  if (m.sent.empty()) {
    m.state = State::Local;
    return;
  }
  if (m.done) {
    m.state = State::Journaled;
    return;
  }
  bool failed = false;
  for (int part = 0; part <= m.sentPhotos; ++part) {
    const std::string name = queuedName(m.sent, part);
    if (inFolder(voice::capsule::kDir, name)) {
      m.state = State::Sending;
      return;
    }
    failed = failed || inFolder(voice::capsule::kFailedDir, name);
  }
  if (failed) {
    m.state = State::Failed;
    return;
  }
  m.done = true;
  m.state = State::Journaled;
  if (writeMeta(m))
    LOG_INF(kTag, "%s is in the journal", m.id.c_str());
  else
    LOG_ERR(kTag, "%s: journal state not stored", m.id.c_str());
}

bool copyFile(const std::string& from, const std::string& to) {
  auto buffer = HalMemory::allocatePsram(kCopyChunk);
  bobo::storage::File in;
  bobo::storage::File out;
  if (!buffer || !bobo::storage::openFileForRead(kTag, from, in) || !bobo::storage::openFileForWrite(kTag, to, out)) return false;
  bool ok = true;
  for (;;) {
    const int n = in.read(buffer.get(), kCopyChunk);
    if (n <= 0) {
      ok = n == 0;
      break;
    }
    if (out.write(buffer.get(), static_cast<size_t>(n)) != static_cast<size_t>(n)) {
      ok = false;
      break;
    }
  }
  out.close();
  if (!ok) bobo::storage::remove(to.c_str());
  return ok;
}

const char* stateName(const State state) {
  switch (state) {
    case State::Local:
      return "local";
    case State::Sending:
      return "sending";
    case State::Journaled:
      return "journaled";
    case State::Failed:
      return "failed";
  }
  return "?";
}

}  // namespace

std::vector<std::string> list() {
  std::vector<std::string> ids;
  bobo::storage::File root = bobo::storage::open(kRoot);
  if (!root || !root.isDirectory()) return ids;
  for (bobo::storage::File entry = root.openNextFile(); entry; entry = root.openNextFile()) {
    char name[24];
    if (entry.isDirectory() && entry.getName(name, sizeof(name)) && validId(name)) ids.emplace_back(name);
  }
  root.close();
  std::sort(ids.begin(), ids.end(), [](const std::string& a, const std::string& b) {
    const unsigned long ta = strtoul(a.c_str(), nullptr, 10);
    const unsigned long tb = strtoul(b.c_str(), nullptr, 10);
    return ta != tb ? ta > tb : a > b;
  });
  return ids;
}

bool load(const std::string& id, Moment& out) {
  out = Moment{};
  if (!validId(id.c_str())) return false;
  out.id = id;
  out.startedAt = static_cast<uint32_t>(strtoul(id.c_str(), nullptr, 10));
  while (out.photos < kMaxPhotos && bobo::storage::exists(photoPath(id, out.photos + 1).c_str())) ++out.photos;
  if (!out.photos) return false;
  std::string text;
  if (bobo::storage::exists(metaPath(id).c_str()) && bobo::storage::readFileToString(kTag, metaPath(id), kMetaCap, text)) {
    JsonDocument doc(psramJson());
    if (!deserializeJson(doc, text)) {
      out.narration = doc["narration"] | "";
      out.narrationMs = doc["ms"] | 0u;
      out.sent = doc["sent"] | "";
      out.sentPhotos = doc["n"] | 0;
      out.done = doc["done"] | false;
    }
  }
  if (!out.narration.empty() && !bobo::storage::exists((dir(id) + "/" + out.narration).c_str())) {
    out.narration.clear();
    out.narrationMs = 0;
  }
  refresh(out);
  return true;
}

std::string newId() {
  const int64_t now = trustedtime::trustedNow();
  char id[24] = {};
  for (int attempt = 0; attempt < 8; ++attempt) {
    snprintf(id, sizeof(id), "%lu-%04lx", static_cast<unsigned long>(now > 0 ? now : 0),
             static_cast<unsigned long>(esp_random() & 0xFFFF));
    if (!bobo::storage::exists(dir(id).c_str())) break;
  }
  return id;
}

std::string dir(const std::string& id) { return std::string(kRoot) + "/" + id; }

std::string photoPath(const std::string& id, const int n) { return dir(id) + "/" + std::to_string(n) + ".jpg"; }

std::string previewPath(const std::string& id, const int n) { return dir(id) + "/" + std::to_string(n) + ".bmp"; }

std::string thumbPath(const std::string& id) { return dir(id) + "/thumb.bmp"; }

bool created(const std::string& id) {
  Moment m;
  m.id = id;
  const bool meta = writeMeta(m);
  const bool thumb = makeBmp(photoPath(id, 1), thumbPath(id), kThumbWidth, kThumbHeight);
  LOG_INF(kTag, "new moment %s (meta %d, thumbnail %d)", id.c_str(), meta, thumb);
  return meta;
}

bool setNarration(const std::string& id, const char* savedName) {
  Moment m;
  if (!savedName || !savedName[0] || !load(id, m)) return false;
  const std::string previous = m.narration;
  m.narration = std::string(savedName) + ".bcap";
  // `<startedAtMs>-<durationMs>-<rand8hex>`
  const char* dash = strchr(savedName, '-');
  m.narrationMs = dash ? static_cast<uint32_t>(strtoul(dash + 1, nullptr, 10)) : 0;
  if (!writeMeta(m)) return false;
  if (!previous.empty() && previous != m.narration) bobo::storage::remove((dir(id) + "/" + previous).c_str());
  LOG_INF(kTag, "%s: narration %lu ms", id.c_str(), static_cast<unsigned long>(m.narrationMs));
  return true;
}

bool send(const std::string& id) {
  Moment m;
  if (!load(id, m) || !m.editable() || m.narration.empty()) return false;
  // The moment's time decides the journal day: the shot's, or the narration's
  // when the clock was unknown at the shot. A fresh tag per send: a send after
  // a refusal is a new capture for the cloud.
  uint64_t atMs = static_cast<uint64_t>(m.startedAt) * 1000;
  if (!atMs) atMs = strtoull(m.narration.c_str(), nullptr, 10);
  char tag[12];
  snprintf(tag, sizeof(tag), "%08lx", static_cast<unsigned long>(esp_random()));
  const std::string base = std::to_string(atMs) + "-" + std::to_string(m.narrationMs) + "-" + tag;
  // Copies inside the moment's folder first (the slow part), then a rename each
  // into the queue, the narration first.
  const std::string folder = dir(id);
  std::vector<std::string> copies;
  bool ok = bobo::storage::ensureDirectoryExists(voice::capsule::kDir);
  for (int part = 0; ok && part <= m.photos; ++part) {
    copies.push_back(folder + "/send-" + std::to_string(part) + ".tmp");
    ok = copyFile(part == 0 ? folder + "/" + m.narration : photoPath(id, part), copies.back());
  }
  const std::string queue = std::string(voice::capsule::kDir) + "/";
  const bool queued = ok && bobo::storage::rename(copies[0].c_str(), (queue + queuedName(base, 0)).c_str());
  for (int part = 1; queued && part <= m.photos; ++part)
    if (!bobo::storage::rename(copies[part].c_str(), (queue + queuedName(base, part)).c_str()))
      LOG_ERR(kTag, "%s: photo %d not queued", id.c_str(), part);
  for (const auto& copy : copies)
    if (bobo::storage::exists(copy.c_str())) bobo::storage::remove(copy.c_str());
  if (!queued) {
    LOG_ERR(kTag, "%s: not sent (copy failed)", id.c_str());
    return false;
  }
  m.sent = base;
  m.sentPhotos = m.photos;
  m.done = false;
  if (!writeMeta(m)) LOG_ERR(kTag, "%s: sent, but the state was not stored", id.c_str());
  LOG_INF(kTag, "%s sent as %s (%d photos)", id.c_str(), base.c_str(), m.photos);
  voice::capsule::kick();
  return true;
}

bool remove(const std::string& id) {
  if (!validId(id.c_str())) return false;
  const std::string folder = dir(id);
  if (!bobo::storage::exists(folder.c_str())) return true;
  const bool ok = bobo::storage::removeDir(folder.c_str());
  LOG_INF(kTag, "%s deleted: %d", id.c_str(), ok);
  return ok;
}

bool makeBmp(const std::string& jpg, const std::string& bmp, const int maxWidth, const int maxHeight) {
  bobo::storage::File in;
  bobo::storage::File out;
  if (!bobo::storage::openFileForRead(kTag, jpg, in) || !bobo::storage::openFileForWrite(kTag, bmp, out)) return false;
  const bool ok = JpegToBmpConverter::jpegFileTo1BitBmpStreamWithSize(in, out, maxWidth, maxHeight);
  out.close();
  if (!ok) bobo::storage::remove(bmp.c_str());
  return ok;
}

void serialCommand(const char* arg) {
  namespace capsule = voice::capsule;
  if (!strcmp(arg, "FAKE")) {
    // A moment from the CAM:FAKE picture, without the camera.
    const std::string id = newId();
    const bool ok = bobo::storage::ensureDirectoryExists(dir(id).c_str()) && copyFile(camera::kTestJpeg, photoPath(id, 1)) &&
                    created(id);
    if (ok) {
      logSerial.printf("OK:MOMENTS_FAKE %s\n", id.c_str());
    } else {
      remove(id);
      logSerial.printf("ERR:MOMENTS_FAKE needs %s (CAM:SHOT makes it)\n", camera::kTestJpeg);
    }
  } else if (!strncmp(arg, "PHOTO:", 6)) {
    const std::string id = arg + 6;
    Moment m;
    const bool ok = load(id, m) && m.editable() && m.photos < kMaxPhotos &&
                    copyFile(camera::kTestJpeg, photoPath(id, m.photos + 1));
    logSerial.printf("%s:MOMENTS_PHOTO %s photos=%d\n", ok ? "OK" : "ERR", id.c_str(), m.photos + (ok ? 1 : 0));
  } else if (!strncmp(arg, "VOICE:", 6)) {
    // VOICE:<id>:<seconds>: the microphone records that long as the narration,
    // as if the AI key were held (blocks meanwhile).
    std::string id = arg + 6;
    const size_t colon = id.find(':');
    const unsigned long asked = colon == std::string::npos ? 3 : strtoul(id.c_str() + colon + 1, nullptr, 10);
    if (colon != std::string::npos) id.resize(colon);
    Moment m;
    if (!load(id, m) || !m.editable()) {
      logSerial.printf("ERR:MOMENTS_VOICE %s: no such moment, or it was sent\n", id.c_str());
      return;
    }
    capsule::cancelUpload();
    const int64_t now = trustedtime::trustedNow();
    const capsule::Blocker why = capsule::startInto(dir(id).c_str(), now > 0 ? now * 1000 : 0);
    if (why != capsule::Blocker::None) {
      logSerial.printf("ERR:MOMENTS_VOICE blocker=%d\n", static_cast<int>(why));
      return;
    }
    bobo::time::delay(std::clamp<unsigned long>(asked, 1, 60) * 1000);
    capsule::stop();
    const bool saved = capsule::waitIdle(5000) && capsule::status() == capsule::Status::Saved &&
                       setNarration(id, capsule::savedName());
    logSerial.printf("%s:MOMENTS_VOICE %s status=%d\n", saved ? "OK" : "ERR", id.c_str(),
                     static_cast<int>(capsule::status()));
  } else if (!strncmp(arg, "SEND:", 5)) {
    logSerial.println(send(arg + 5) ? "OK:MOMENTS_SEND" : "ERR:MOMENTS_SEND (no narration, already sent, or a copy failed)");
  } else if (!strcmp(arg, "LIST")) {
    for (const auto& id : list()) {
      Moment m;
      if (!load(id, m)) continue;
      logSerial.printf("MOMENT %s photos=%d narration=%lums state=%s sent=%s\n", id.c_str(), m.photos,
                       static_cast<unsigned long>(m.narrationMs), stateName(m.state),
                       m.sent.empty() ? "-" : m.sent.c_str());
    }
    logSerial.println("MOMENTS:LIST end");
  } else {
    logSerial.println("MOMENTS: FAKE | PHOTO:<id> | VOICE:<id>:<seconds> | SEND:<id> | LIST | OPEN:<id>");
  }
}

}  // namespace moments

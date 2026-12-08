#include "SupportUpload.h"
#include "apps/WeReadInstall.h"

#include <ArduinoJson.h>
#include <Logging.h>
#include <Memory.h>
#include <WeReadStore.h>
#include <esp_random.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "Diagnostics.h"
#include "network/BoBoCloud.h"

namespace support {
namespace {
// ArduinoJson's allocator owns these C allocations. Length headers allow every
// pool/string (including copies made during reallocation) to be wiped on free.
// Cap the complete document allocation at 32 KB, independent of server input.
class WipingAllocator final : public ArduinoJson::Allocator {
  struct alignas(std::max_align_t) Header {
    size_t size;
  };
  size_t used = 0;

 public:
  void* allocate(size_t size) override {
    if (size > 32768 - used) return nullptr;
    auto* h = static_cast<Header*>(malloc(sizeof(Header) + size));
    if (!h) return nullptr;
    h->size = size;
    used += size;
    return h + 1;
  }
  void deallocate(void* ptr) override {
    if (!ptr) return;
    auto* h = static_cast<Header*>(ptr) - 1;
    used -= h->size;
    wipe(ptr, h->size);
    free(h);
  }
  void* reallocate(void* ptr, size_t size) override {
    if (!ptr) return allocate(size);
    auto* h = static_cast<Header*>(ptr) - 1;
    void* next = allocate(size);
    if (!next) return nullptr;
    memcpy(next, ptr, std::min(h->size, size));
    deallocate(ptr);
    return next;
  }
};
struct SensitiveBuffer {
  std::unique_ptr<char[]> data;
  size_t size;
  explicit SensitiveBuffer(size_t size) : data(makeUniqueNoThrow<char[]>(size)), size(size) {}
  ~SensitiveBuffer() {
    if (data) wipe(data.get(), size);
  }
};

bool capabilities(Work& work, char* response, size_t capacity) {
  const int status = bobocloud::supportRequest(false, nullptr, 0, response, capacity, work.cancel);
  if (status == 401 || status == 403) {
    work.outcome = Outcome::LoginRequired;
    return false;
  }
  WipingAllocator allocator;
  JsonDocument doc(&allocator);
  if (status != 200 || deserializeJson(doc, response) != DeserializationError::Ok || doc.overflowed()) return false;
  if (strcmp(doc["policyVersion"] | "", POLICY_VERSION) != 0 || !doc["credentialUploadEnabled"].is<bool>() ||
      !doc["maxRequestBytes"].is<unsigned int>() || !doc["credentialRetentionHours"].is<unsigned int>())
    return false;
  work.capabilities.maxRequestBytes = doc["maxRequestBytes"].as<size_t>();
  work.capabilities.available = work.capabilities.maxRequestBytes > 0;
  work.capabilities.credentials = work.capabilities.available && doc["credentialUploadEnabled"].as<bool>() &&
                                  doc["credentialRetentionHours"].as<unsigned int>() == 24;
  return work.capabilities.available;
}

void perform(Work& work) {
  SensitiveBuffer response(4096);
  if (!response.data) {
    LOG_ERR("SUPPORT", "OOM: response");
    work.outcome = Outcome::NoMemory;
    return;
  }
  if (!capabilities(work, response.data.get(), response.size)) {
    record(Event::CapabilitiesFailed);
    return;
  }
  record(Event::CapabilitiesOk);
  if (!work.upload) {
    work.outcome = Outcome::Ok;
    return;
  }
  if (work.cancel.load()) return;
  // Re-check at submission, never silently strip a checked credential.
  if (work.consent.wereadToken && (!weread::installed() || !work.capabilities.credentials)) {
    work.outcome = Outcome::CredentialsUnavailable;
    return;
  }
  if (work.category >= sizeof(CATEGORIES) / sizeof(CATEGORIES[0])) return;
  SensitiveBuffer cookie(1024);
  SensitiveBuffer body(MAX_BODY);
  if (!cookie.data || !body.data) {
    LOG_ERR("SUPPORT", "OOM: payload");
    work.outcome = Outcome::NoMemory;
    return;
  }
  WipingAllocator allocator;
  JsonDocument doc(&allocator);
  doc["clientRequestId"] = work.requestId;
  char title[80];
  snprintf(title, sizeof(title), "BoBoOS / %s", CATEGORIES[work.category]);
  doc["title"] = title;
  doc["category"] = CATEGORIES[work.category];
  doc["description"] = work.description;
  auto consent = doc["consent"].to<JsonObject>();
  consent["policyVersion"] = POLICY_VERSION;
  consent["diagnostics"] = work.consent.diagnostics;
  consent["wereadToken"] = work.consent.wereadToken;
  consent["skillApiKey"] = false;  // the Skill API Key lives in BoBo Cloud: nothing on the device to attach
  if (work.consent.diagnostics) snapshot(doc["snapshot"].to<JsonObject>());
  // Only this worker, started by the independent on-device final confirmation,
  // may dereference credential getters. No diagnostic/USB path calls these.
  if (work.consent.wereadToken) {
    if (!WeReadStore::copyCachedSessionCookie(cookie.data.get(), cookie.size)) {
      work.outcome = Outcome::CredentialMissing;
      return;
    }
    doc["credentials"]["wereadToken"] = cookie.data.get();
  }
  const size_t size = measureJson(doc);
  if (doc.overflowed() || size >= MAX_BODY || size > work.capabilities.maxRequestBytes) return;
  if (serializeJson(doc, body.data.get(), body.size) != size || work.cancel.load()) return;
  // Destroy JSON copies before TLS. The selected credentials remain only in
  // the bounded body until the request completes; no SD, logging or retry.
  doc.clear();
  wipe(cookie.data.get(), cookie.size);
  wipe(response.data.get(), response.size);
  const int status = bobocloud::supportRequest(true, reinterpret_cast<const uint8_t*>(body.data.get()), size,
                                               response.data.get(), response.size, work.cancel);
  wipe(body.data.get(), body.size);
  if (status == 401 || status == 403) {
    work.outcome = Outcome::LoginRequired;
    return;
  }
  if ((status != 200 && status != 201) || deserializeJson(doc, response.data.get()) != DeserializationError::Ok ||
      doc.overflowed())
    return;
  const char* id = doc["ticket"]["id"] | "";
  if (!validTicketId(id)) return;
  char expected[96];
  snprintf(expected, sizeof(expected), "/support/%s", id);
  if (strcmp(doc["url"] | "", expected) != 0) return;
  snprintf(work.ticketId, sizeof(work.ticketId), "%s", id);
  work.outcome = Outcome::Ok;
}
}  // namespace

void makeRequestId(char (&out)[37]) {
  uint8_t bytes[16];
  esp_fill_random(bytes, sizeof(bytes));
  bytes[6] = (bytes[6] & 0x0f) | 0x40;
  bytes[8] = (bytes[8] & 0x3f) | 0x80;
  snprintf(out, sizeof(out), "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", bytes[0], bytes[1],
           bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7], bytes[8], bytes[9], bytes[10], bytes[11],
           bytes[12], bytes[13], bytes[14], bytes[15]);
}
void run(Work& work) {
  perform(work);
  if (work.cancel.load()) work.outcome = Outcome::Cancelled;
  if (work.upload) record(work.outcome == Outcome::Ok ? Event::UploadOk : Event::UploadFailed);
  if (work.outcome == Outcome::Cancelled) record(Event::Cancelled);
  wipe(work.description, sizeof(work.description));
  work.consent.reset();
}
}  // namespace support

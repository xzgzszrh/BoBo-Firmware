#include "CapsuleVaultActivity.h"

#include <I18n.h>
#include <Memory.h>
#include <bobo/input.h>

#include <cstdio>
#include <string>

#include "activities/planner/CapsuleDetailActivity.h"
#include "activities/planner/PlannerTextActivity.h"
#include "ai/CapsuleQueue.h"
#include "camera/Camera.h"

namespace {
// List rows are single lines; the agent's replies can span several.
std::string oneLine(const char* text) {
  std::string out(text ? text : "");
  for (char& c : out)
    if (c == '\n' || c == '\r' || c == '\t') c = ' ';
  return out;
}

// " · N 张照片" after a capture's subtitle (inbox `images`), empty for none.
std::string photosSuffix(const int images) {
  if (images <= 0) return {};
  char text[48];
  snprintf(text, sizeof(text), tr(STR_CAM_PHOTOS_FMT), images);
  return std::string(" · ") + text;
}
}  // namespace

CapsuleVaultActivity::CapsuleVaultActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : PlannerListActivity("Inbox", renderer, mappedInput, tr(STR_APP_INBOX), "inbox", "inbox") {}

const char* CapsuleVaultActivity::emptyText() const { return tr(STR_INBOX_EMPTY); }

void CapsuleVaultActivity::onEnter() {
  voice::capsule::kick();
  shownPending_ = voice::capsule::pendingCount();
  shownPhotos_ = voice::capsule::pendingPhotos();
  PlannerListActivity::onEnter();
}

void CapsuleVaultActivity::loop() {
  const int pending = voice::capsule::pendingCount();
  const int photos = voice::capsule::pendingPhotos();
  if (pending != shownPending_ || photos != shownPhotos_) {
    const bool uploaded = pending < shownPending_ || photos < shownPhotos_;
    shownPending_ = pending;
    shownPhotos_ = photos;
    // An upload landed: the cloud list now has the new capture.
    if (uploaded)
      reload();
    else
      rebuild();
  }
  PlannerListActivity::loop();
}

void CapsuleVaultActivity::fill(const JsonVariantConst data) {
  if (shownPending_ > 0) {
    char pending[64];
    snprintf(pending, sizeof(pending), tr(STR_INBOX_PENDING_FMT), shownPending_);
    rows_.add(pending);  // ref -1: informational, not a capture
  }
  if (shownPhotos_ > 0) {
    char photos[64];
    snprintf(photos, sizeof(photos), tr(STR_CAM_PENDING_FMT), shownPhotos_);
    rows_.add(photos);
  }
  const int working = data["counts"]["working"] | 0;
  const int manual = data["counts"]["manual"] | 0;
  for (JsonVariantConst c : data["captures"].as<JsonArrayConst>()) {
    const char* reply = c["reply"] | "";
    const int refs = c["refs"] | 0;
    char filed[48] = {};
    if (refs > 0) snprintf(filed, sizeof(filed), tr(STR_INBOX_FILED_FMT), refs);
    std::string subtitle = c["time"] | "";
    const char* outcome = reply[0] ? reply : filed;
    if (outcome[0]) subtitle += std::string(" · ") + oneLine(outcome);
    const int images = c["images"] | 0;
    subtitle += photosSuffix(images);
    auto& e = rows_.add(oneLine(c["text"] | ""), std::move(subtitle), c["statusLabel"] | "");
    if (working + manual > 0) {
      char heading[64];
      snprintf(heading, sizeof(heading), tr(STR_INBOX_SUMMARY_FMT), working, manual);
      e.heading = heading;
    }
    e.id = c["id"] | "";
    e.ref = images;  // >= 0: a capture; the photos it has
  }
}

void CapsuleVaultActivity::open(const PlannerRows::Entry& entry) {
  // Camera units: the detail with 补一张照片.
  if (camera::present() && !entry.id.empty()) {
    std::string meta = entry.subtitle;
    const std::string suffix = photosSuffix(entry.ref);
    if (!suffix.empty() && meta.size() >= suffix.size() &&
        meta.compare(meta.size() - suffix.size(), suffix.size(), suffix) == 0)
      meta.resize(meta.size() - suffix.size());
    auto page = makeUniqueNoThrow<CapsuleDetailActivity>(renderer, mappedInput, title_, entry.label, std::move(meta),
                                                         entry.id, entry.ref);
    if (page) startActivityForResult(std::move(page), [this](const ActivityResult&) { requestUpdate(); });
    return;
  }
  std::string text = entry.label;
  if (!entry.subtitle.empty()) text += "\n\n" + entry.subtitle;
  // A capture: a capsule recording on its page adds to it (长按胶囊键追加).
  if (!entry.id.empty())
    text += std::string("\n\n") +
            (bobo::input::caps().aiKey ? tr(STR_CAPSULE_APPEND_HINT) : tr(STR_CAPSULE_APPEND_HINT_NO_KEY));
  auto page = makeUniqueNoThrow<PlannerTextActivity>(renderer, mappedInput, title_, std::move(text));
  if (!page) return;
  page->setCapsuleRef(entry.id, entry.label);
  startActivityForResult(std::move(page), [this](const ActivityResult&) { requestUpdate(); });
}

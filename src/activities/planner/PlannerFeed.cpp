#include "PlannerFeed.h"

#include <I18n.h>
#include <Logging.h>
#include <bobo/net_wifi.h>
#include <bobo/time.h>
void PlannerFeed::tryLoad() {
  lastAttempt_ = bobo::time::millis();
  job_ = planner::start("GET", path_, {}, cacheName_.empty() ? nullptr : cacheName_.c_str());
  pendingLoad_ = !job_;
}

void PlannerFeed::load(std::string path, const char* cacheName) {
  if (path != path_) {
    hasData_ = false;
    doc_.clear();
  }
  path_ = std::move(path);
  cacheName_ = cacheName ? cacheName : "";
  error_.clear();
  if (!hasData_ && cacheName && planner::loadCache(cacheName, doc_)) hasData_ = true;
  state_ = State::Loading;
  // Release obsolete queued work immediately, rather than waiting behind it.
  job_.reset();
  tryLoad();
}

bool PlannerFeed::poll() {
  if (pendingLoad_ && bobo::time::millis() - lastAttempt_ >= 1000) tryLoad();
  if (!job_ || !job_->done.load()) return false;
  const planner::JobPtr job = std::move(job_);
  if (job->path != path_) {
    // The screen moved on (another tab, a reload) while this ran.
    load(path_, cacheName_.empty() ? nullptr : cacheName_.c_str());
    return false;
  }
  if (job->ok()) {
    // A coalesced GET can have other consumers; never move its shared result.
    if (!doc_.set(job->doc.as<JsonVariantConst>())) {
      doc_.clear();
      hasData_ = false;
      state_ = State::Failed;
      error_ = tr(STR_PLANNER_FAILED);
      LOG_ERR("PLAN", "OOM: feed response copy");
      return true;
    }
    hasData_ = true;
    state_ = State::Ready;
    error_.clear();
  } else {
    state_ = State::Failed;
    error_ = job->errorText();
  }
  return true;
}

void PlannerFeed::release(GfxRenderer&) {
  pendingLoad_ = false;
  job_.reset();
  state_ = State::Idle;
}

PlannerRows::Entry& PlannerRows::add(std::string label, std::string subtitle, std::string value) {
  Entry& e = entries.emplace_back();
  e.label = std::move(label);
  e.subtitle = std::move(subtitle);
  e.value = std::move(value);
  return e;
}

void PlannerRows::bind() {
  items.assign(entries.size(), freeink::ui::ListItem{});
  const std::string* lastHeading = nullptr;
  for (size_t i = 0; i < entries.size(); ++i) {
    const Entry& e = entries[i];
    auto& item = items[i];
    item.label = e.label.c_str();
    item.subtitle = e.subtitle.empty() ? nullptr : e.subtitle.c_str();
    item.value = e.value.empty() ? nullptr : e.value.c_str();
    item.actionValue = static_cast<int16_t>(i);
    item.toggle = e.toggle;
    item.toggleChecked = e.checked;
    if (!e.heading.empty() && (!lastHeading || *lastHeading != e.heading)) item.sectionHeading = e.heading.c_str();
    if (!e.heading.empty()) lastHeading = &e.heading;
  }
}

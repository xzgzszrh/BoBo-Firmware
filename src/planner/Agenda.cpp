#include "Agenda.h"

#include <algorithm>

namespace planner {

Glyph glyphOf(const Origin origin) {
  switch (origin) {
    case Origin::Ai:
      return Glyph::Ai;
    case Origin::Mixed:
      return Glyph::Mixed;
    default:
      return Glyph::Human;
  }
}

Glyph glyphOf(const Row& row) {
  if (row.needsReview) return Glyph::Mixed;
  if (row.event) return Glyph::Event;
  if (row.job) return Glyph::Ai;
  return glyphOf(row.origin);
}

GlyphState stateOf(const Row& row) {
  if (row.done()) return GlyphState::Done;
  if (row.status == "doing") return GlyphState::Doing;
  return GlyphState::Todo;
}

int clockMinutes(const std::string& time) {
  const size_t colon = time.find(':');
  if (colon == std::string::npos || colon == 0 || colon > 2 || time.size() != colon + 3) return -1;
  int value[2] = {0, 0};
  for (size_t i = 0; i < time.size(); ++i) {
    if (i == colon) continue;
    if (time[i] < '0' || time[i] > '9') return -1;
    int& part = value[i > colon];
    part = part * 10 + (time[i] - '0');
  }
  if (value[0] > 23 || value[1] > 59) return -1;
  return value[0] * 60 + value[1];
}

int agendaKey(const Row& row) {
  // Group 0: waiting for a yes; 1: has a clock time (ordered by it); 2: the rest.
  if (row.needsReview) return 0;
  const int minutes = clockMinutes(row.time);
  return minutes < 0 ? 2 * 24 * 60 + 1 : 24 * 60 + minutes;
}

void sortAgenda(std::vector<const Row*>& rows) {
  std::stable_sort(rows.begin(), rows.end(), [](const Row* a, const Row* b) { return agendaKey(*a) < agendaKey(*b); });
}

void sortAgenda(std::vector<Row>& rows) {
  std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return agendaKey(a) < agendaKey(b); });
}

std::vector<AgendaEntry> todayAgenda(const Today& today, const std::vector<std::string>& shown, const size_t limit) {
  std::vector<AgendaEntry> out;
  if (!today.valid || limit == 0) return out;
  out.reserve(limit);
  for (const Ask& ask : today.asks) {
    if (out.size() == limit) return out;
    out.push_back({nullptr, nullptr, &ask});
  }
  for (const Card& card : today.cards) {
    if (out.size() == limit) return out;
    out.push_back({nullptr, &card, nullptr});
  }
  // Open rows in agenda order; BoBo's delivered jobs (done 早报 / 晚报) after them.
  std::vector<const Row*> rows, delivered;
  rows.reserve(today.eventRows.size() + today.taskRows.size() + today.jobRows.size() + 1);
  // In the focus slot, or asked about above.
  auto listed = [&](const Row& r) {
    if (r.id.empty()) return false;
    if (std::find(shown.begin(), shown.end(), r.id) != shown.end()) return true;
    return std::any_of(today.asks.begin(), today.asks.end(), [&](const Ask& a) { return a.id == r.id; });
  };
  // Each id once: a job may come in both a list and jobRows, the focus row in the tasks.
  auto seen = [&](const Row& r) {
    if (r.id.empty()) return false;
    for (const auto* list : {&rows, &delivered})
      for (const Row* other : *list)
        if (other->id == r.id) return true;
    return false;
  };
  auto add = [&](const Row& r) {
    if (listed(r) || seen(r)) return;
    (r.job && r.done() ? delivered : rows).push_back(&r);
  };
  for (const auto* list : {&today.eventRows, &today.taskRows})
    for (const Row& r : *list) add(r);
  // The focus row is not in the cloud's tasks; it is a row whenever the slot does not show it.
  if (today.hasFocus && !today.focus.id.empty() && !today.focus.done()) add(today.focus);
  for (const Row& r : today.jobRows) add(r);
  sortAgenda(rows);
  sortAgenda(delivered);
  for (const auto* list : {&rows, &delivered})
    for (const Row* r : *list) {
      if (out.size() == limit) return out;
      out.push_back({r, nullptr, nullptr});
    }
  return out;
}

bool awaitsAnswer(const Row& row) { return row.turn == "me" && !row.id.empty() && !row.job && !row.done(); }

bool showsAskCount(const Today& today) { return today.valid && today.askCount > 1 && !today.asks.empty(); }

bool todayHasOpen(const Today& today) {
  if (!today.valid) return false;
  if (today.tasks > 0 || today.events > 0 || !today.cards.empty() || !today.asks.empty()) return true;
  if (today.hasFocus && !today.focus.done()) return true;
  for (const auto* list : {&today.eventRows, &today.taskRows, &today.jobRows})
    for (const Row& r : *list)
      if (!r.done()) return true;
  // BoBo's picks for today are open items too (the cloud keeps only unfinished ones).
  const bool briefToday = today.brief.valid && (today.brief.day.empty() || today.brief.day == today.day);
  if (briefToday)
    for (const BriefItem& item : today.brief.items)
      if (!item.id.empty()) return true;
  return false;
}

int todayLeft(const Today& today) { return today.valid ? std::max(0, today.tasks + today.events) : 0; }

int todayTotal(const Today& today) { return today.valid ? todayLeft(today) + std::max(0, today.done) : 0; }

}  // namespace planner

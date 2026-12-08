#include "PodcastLibrary.h"

#include <algorithm>
#include <utility>

namespace media::podcast {
namespace {
using View = std::string_view;
bool digit(char c) { return c >= '0' && c <= '9'; }
bool lower(char c) { return c >= 'a' && c <= 'z'; }
bool hex(char c) { return digit(c) || (c >= 'a' && c <= 'f'); }
View text(JsonString s) { return s ? View(s.c_str(), s.size()) : View{}; }
bool validState(const JsonDocument& d, View scope) {
  if (d.overflowed() || d.size() != 4 || d["version"] != 1 || text(d["scope"].as<JsonString>()) != scope ||
      !d["seq"].is<uint32_t>() || !d["seq"].as<uint32_t>())
    return false;
  const auto marks = d["marks"].as<JsonObjectConst>();
  if (!marks || marks.size() > kMaxMarks) return false;
  for (JsonPairConst p : marks) {
    const Kind kind = kindOf(text(p.key()));
    if (kind == Kind::None || !p.value().is<uint32_t>() || !p.value().as<uint32_t>() ||
        (kind != Kind::Episode && p.value().as<uint32_t>() != 1))
      return false;
  }
  return true;
}
// The shared catalog also serves devices with AAC. Filter the view, not the cache or private marks.
bool visible(Kind kind, JsonVariantConst item) {
  if (!item.is<JsonObjectConst>()) return false;
  return kind == Kind::Show || ((kind == Kind::Radio || kind == Kind::Episode) && text(item["codec"].as<JsonString>()) == "mp3");
}
Row row(const std::string& id, JsonVariantConst item, JsonObjectConst marks) {
  return {id, item["title"] | "", marks[id].as<uint32_t>()};
}
}  // namespace

Kind kindOf(View id) {
  const size_t pos = id.find('.');
  if (pos == View::npos) return Kind::None;
  const View prefix = id.substr(0, pos), tail = id.substr(pos + 1);
  if (prefix == "episode")
    return tail.size() == 64 && std::all_of(tail.begin(), tail.end(), hex) ? Kind::Episode : Kind::None;
  if (tail.empty() || tail.size() > 48 || !(lower(tail.front()) || digit(tail.front())) ||
      !std::all_of(tail.begin(), tail.end(), [](char c) { return lower(c) || digit(c) || c == '-' || c == '_'; }))
    return Kind::None;
  return prefix == "show" ? Kind::Show : prefix == "radio" ? Kind::Radio : Kind::None;
}

bool list(const JsonDocument& catalog, JsonObjectConst marks, const std::string& selection, unsigned offset,
          Page& out) {
  out = {};
  const auto items = catalog["items"].as<JsonObjectConst>();
  if (!items) return false;
  if (!selection.empty()) {
    const auto item = items[selection];
    const Kind kind = kindOf(selection);
    if (!visible(kind, item)) return false;
    if (kind == Kind::Episode && !items[item["show"].as<JsonString>()].is<JsonObjectConst>()) return false;
    out.parent = row(selection, item, marks);
    if (kind != Kind::Show) return true;
  }
  for (JsonPairConst p : items) {
    const auto id = text(p.key());
    const Kind kind = kindOf(id);
    if (selection.empty() ? (kind != Kind::Show && kind != Kind::Radio)
                          : (kind != Kind::Episode || text(p.value()["show"].as<JsonString>()) != selection))
      continue;
    if (!visible(kind, p.value())) continue;
    if (offset) {
      --offset;
      continue;
    }
    if (out.count == kPageSize) {
      out.more = true;
      break;
    }
    out.rows[out.count++] = row(std::string(id), p.value(), marks);
  }
  return true;
}

Change setMark(JsonObject marks, const std::string& id, uint32_t value) {
  const Kind kind = kindOf(id);
  if (!marks || kind == Kind::None || (kind != Kind::Episode && value > 1)) return Change::Invalid;
  if (marks[id].as<uint32_t>() == value) return Change::Unchanged;
  if (!value)
    marks.remove(id);
  else {
    if (!marks[id].is<uint32_t>() && marks.size() >= kMaxMarks) return Change::Full;
    if (!marks[id].set(value)) return Change::Full;
  }
  return Change::Updated;
}

bool LocalState::load(Slots& disk, const std::string& scope) {
  active_ = -1;
  ready_ = false;
  doc_.clear();
  if (scope.size() != 64 || !std::all_of(scope.begin(), scope.end(), hex)) return false;
  for (unsigned i = 0; i != 2; ++i) {
    JsonDocument candidate(doc_.allocator());
    const Read r = disk.read(i, candidate);
    if (r == Read::Missing) continue;
    if (r != Read::Ok || !validState(candidate, scope)) return false;
    const uint32_t seq = candidate["seq"], prev = doc_["seq"].as<uint32_t>();
    if (seq == prev) return false;
    if (seq > prev) {
      active_ = i;
      doc_ = std::move(candidate);
    }
  }
  if (active_ == -1) {
    doc_["version"] = 1;
    doc_["scope"] = scope;
    doc_["seq"] = 0;
    doc_["marks"].to<JsonObject>();
  }
  return ready_ = !doc_.overflowed();
}

Change LocalState::save(Slots& disk, const std::string& id, uint32_t absolute) {
  if (!ready_) return Change::Invalid;
  const Change change = setMark(doc_["marks"].as<JsonObject>(), id, absolute);
  if (change != Change::Updated) return change;
  const uint32_t seq = doc_["seq"].as<uint32_t>() + 1;
  const int target = active_ == 0 ? 1 : 0;
  doc_["seq"] = seq;
  if (!seq || doc_.overflowed() || measureJson(doc_) > kStateBytes || !disk.replace(target, doc_)) {
    ready_ = false;  // reload before showing or editing anything
    return Change::Invalid;
  }
  active_ = target;
  return Change::Updated;
}
}  // namespace media::podcast

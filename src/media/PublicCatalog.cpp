#include "PublicCatalog.h"

#include <algorithm>

namespace media::catalog {
namespace {
using View = std::string_view;
View text(JsonVariantConst v) {
  const auto s = v.as<JsonString>();
  return s ? View(s.c_str(), s.size()) : View{};
}
bool digit(char c) { return c >= '0' && c <= '9'; }
bool lower(char c) { return c >= 'a' && c <= 'z'; }
bool hex(char c) { return digit(c) || (c >= 'a' && c <= 'f'); }
bool slug(View s) {
  return !s.empty() && s.size() <= 48 && (digit(s[0]) || lower(s[0])) &&
         std::all_of(s.begin(), s.end(), [](char c) { return digit(c) || lower(c) || c == '-' || c == '_'; });
}
View kind(View id) {
  const auto dot = id.find('.');
  if (dot == View::npos) return {};
  View k = id.substr(0, dot), s = id.substr(dot + 1);
  if (k == "episode") return s.size() == 64 && std::all_of(s.begin(), s.end(), hex) ? k : View{};
  return (k == "show" || k == "radio") && slug(s) ? k : View{};
}
// This parser only stores metadata. Downloads need their own TLS and resolved-address checks.
bool validValue(View k, JsonObjectConst v) {
  const View title = text(v["title"]);
  if (k.empty() || k != text(v["kind"]) || title.empty() || title.size() > 240 ||
      std::any_of(title.begin(), title.end(), [](unsigned char c) { return c < 32 || c == 127; })) return false;
  if (k == "show") return v.size() == 2;
  const View codec = text(v["codec"]), url = text(v["url"]);
  if ((codec != "mp3" && codec != "aac") || url.size() > 512 || url.substr(0, 8) != "https://") return false;
  const auto slash = url.find('/', 8);
  if (slash == View::npos) return false;
  View host = url.substr(8, slash - 8), path = url.substr(slash + 1);
  if (host.find('.') == View::npos || host.size() > 253) return false;
  while (true) {
    const auto dot = host.find('.');
    const auto label = host.substr(0, dot);
    if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-' ||
        !std::all_of(label.begin(), label.end(), [](char c) { return lower(c) || digit(c) || c == '-'; })) return false;
    if (dot == View::npos) {
      if (label.size() < 2 || !std::all_of(label.begin(), label.end(), lower) ||
          label == "local" || label == "localhost" || label == "internal") return false;
      break;
    }
    host.remove_prefix(dot + 1);
  }
  while (true) {
    const auto sep = path.find('/');
    const auto part = path.substr(0, sep);
    if (part.empty() || part.front() == '.' || part.back() == '.' ||
        !std::all_of(part.begin(), part.end(), [](char c) {
          return lower(c) || digit(c) || (c >= 'A' && c <= 'Z') || c == '-' || c == '_' || c == '~' || c == '.';
        })) return false;
    if (sep == View::npos) break;
    path.remove_prefix(sep + 1);
  }
  return k == "radio" ? v.size() == 4 : v.size() == 5 && kind(text(v["show"])) == "show";
}
bool validState(const JsonDocument& state) {
  if (!validCursor(text(state["cursor"])) || !state["items"].is<JsonObjectConst>()) return false;
  const auto items = state["items"].as<JsonObjectConst>();
  if (items.size() > kMaxEntries) return false;
  for (JsonPairConst p : items) {
    if (!validValue(kind({p.key().c_str(), p.key().size()}), p.value().as<JsonObjectConst>())) return false;
  }
  return true;
}
struct Slots {
  Slot slot[3]{};
  bool scan(Store& disk, bool writing) {
    for (int i = 0; i < 3; ++i) {
      if (disk.inspect(i, slot[i])) continue;
      if (writing) return false;  // Don't overwrite a slot whose contents are unknown.
      slot[i] = {};
    }
    return true;
  }
  int newest(bool completeOnly) const {
    int best = -1;
    for (int i = 0; i < 3; ++i)
      if (slot[i].generation && (!completeOnly || slot[i].complete) &&
          (best < 0 || slot[i].generation > slot[best].generation)) best = i;
    return best;
  }
  bool load(Store& disk, bool completeOnly, bool writing, JsonDocument& doc, int& index) {
    while ((index = newest(completeOnly)) >= 0) {
      doc.clear();
      auto r = disk.load(index, doc);
      if (r == Read::Ok && validState(doc)) return true;
      if (r == Read::Error && writing) return false;  // Transient I/O/OOM isn't a tombstone.
      slot[index] = {};
    }
    doc.clear();
    return true;
  }
};
}  // namespace

bool validCursor(View cursor) {
  if (cursor.size() < 34 || cursor.size() > 49 || cursor[32] != ':' ||
      !std::all_of(cursor.begin(), cursor.begin() + 32, hex)) return false;
  const auto rev = cursor.substr(33);
  return (rev.size() == 1 || rev[0] != '0') && std::all_of(rev.begin(), rev.end(), digit) &&
         (rev.size() < 16 || rev <= "9007199254740991");
}

bool latest(Store& store, JsonDocument& published) {
  published.clear();
  Slots s;
  int live;
  if (s.scan(store, false) && s.load(store, true, false, published, live) && live >= 0) return true;
  published.clear();
  return false;
}

Step advance(Store& store, Fetch fetch, ArduinoJson::Allocator* allocator) {
  Slots s;
  if (!fetch || !s.scan(store, true)) return Step::Failed;
  JsonDocument state(allocator), page(allocator);
  int live, head;
  if (!s.load(store, true, true, state, live)) return Step::Failed;
  head = s.newest(false);
  if (head != live && !s.load(store, false, true, state, head)) return Step::Failed;
  View cursor = text(state["cursor"]);
  int status = fetch(cursor, page);
  if (status == 409 && !cursor.empty() && text(page["error"]) == "media_catalog_reset") {
    state.clear();
    page.clear();
    cursor = {};
    status = fetch(cursor, page);
  }
  const auto next = text(page["next"]);
  const auto changes = page["changes"].as<JsonArrayConst>();
  if (status != 200 || !validCursor(next) || !changes || changes.size() > kPageSize || !page["more"].is<bool>())
    return Step::Failed;
  const bool more = page["more"].as<bool>();
  const View rev = next.substr(33);
  if (!cursor.empty()) {
    const auto last = cursor.substr(33);
    if (cursor.substr(0, 32) != next.substr(0, 32) || rev.size() < last.size() ||
        (rev.size() == last.size() && rev < last) || ((rev == last) != (changes.size() == 0))) return Step::Failed;
  } else if ((rev == "0") != (changes.size() == 0)) return Step::Failed;
  if (changes.size() == 0 && more) return Step::Failed;
  if (!cursor.empty() && changes.size() == 0 && live == head) return Step::Unchanged;
  auto items = state["items"].as<JsonObject>();
  if (!items) items = state["items"].to<JsonObject>();
  for (JsonVariantConst c : changes) {
    const View id = text(c["id"]), k = kind(id), op = text(c["op"]);
    if (k.empty()) return Step::Failed;
    if (op == "del" && c.size() == 2) items.remove(id.data());
    else if (op == "put" && c.size() == 3 && validValue(k, c["value"].as<JsonObjectConst>())) {
      if (!items[c["id"].as<JsonString>()].set(c["value"])) return Step::Failed;
    } else return Step::Failed;
  }
  if (!state["cursor"].set(page["next"]) || state.overflowed() || items.size() > kMaxEntries ||
      measureJson(state) > kMaxBytes) return Step::Failed;
  const uint32_t seq = head < 0 ? 1 : s.slot[head].generation + 1;
  int target = -1;
  for (int i = 0; i < 3; ++i)
    if (i != head && i != live && (target < 0 || s.slot[i].generation < s.slot[target].generation)) target = i;
  if (!seq || !store.write(target, {seq, !more}, state)) return Step::Failed;
  return more ? Step::Staged : Step::Published;
}
}  // namespace media::catalog

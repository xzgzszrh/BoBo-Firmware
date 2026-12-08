#include "CloudUi.h"

#include <I18n.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "util/HtmlToPlainText.h"
#include "util/PsramJson.h"
#include "util/TimeUtils.h"

namespace apps::cloudui {
namespace {

using sv = std::string_view;

constexpr size_t kJsonTextCap = 256;  // objects shown inline as text
constexpr int kMaxDepth = 8;          // `**` and `*auto` search depth

bool isSpace(const char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

sv trim(sv s) {
  while (!s.empty() && isSpace(s.front())) s.remove_prefix(1);
  while (!s.empty() && isSpace(s.back())) s.remove_suffix(1);
  return s;
}

bool isDigits(const sv s) {
  if (s.empty()) return false;
  for (const char c : s)
    if (c < '0' || c > '9') return false;
  return true;
}

// Calls fn(part) for each part of `s` split at `sep` outside quotes.
template <typename Fn>
void splitTop(const sv s, const sv sep, Fn&& fn) {
  char quote = 0;
  size_t start = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (quote) {
      if (c == quote) quote = 0;
      continue;
    }
    if (c == '\'' || c == '"') {
      quote = c;
      continue;
    }
    if (s.compare(i, sep.size(), sep) == 0) {
      fn(s.substr(start, i - start));
      i += sep.size() - 1;
      start = i + 1;
    }
  }
  fn(s.substr(start));
}

// Position of `op` outside quotes, or npos.
size_t findTop(const sv s, const sv op) {
  char quote = 0;
  for (size_t i = 0; i + op.size() <= s.size(); ++i) {
    const char c = s[i];
    if (quote) {
      if (c == quote) quote = 0;
      continue;
    }
    if (c == '\'' || c == '"') {
      quote = c;
      continue;
    }
    if (s.compare(i, op.size(), op) == 0) return i;
  }
  return sv::npos;
}

bool quoted(const sv s) { return s.size() >= 2 && (s.front() == '\'' || s.front() == '"') && s.back() == s.front(); }

constexpr const char* kNamespaces[] = {"params", "state", "input", "item", "result", "app"};

bool namespaced(const sv path) {
  const sv head = path.substr(0, path.find('.'));
  for (const char* ns : kNamespaces)
    if (head == ns) return true;
  return false;
}

JsonVariantConst member(JsonVariantConst node, const sv key) {
  if (node.is<JsonObjectConst>()) return node[std::string(key)];
  if (node.is<JsonArrayConst>() && isDigits(key)) return node[static_cast<size_t>(atoi(std::string(key).c_str()))];
  return JsonVariantConst();
}

// First array under `node` (itself included), shallow ones first.
JsonVariantConst firstArray(JsonVariantConst node, const int depth) {
  if (node.is<JsonArrayConst>()) return node;
  if (depth >= kMaxDepth || !node.is<JsonObjectConst>()) return JsonVariantConst();
  for (JsonPairConst kv : node.as<JsonObjectConst>())
    if (kv.value().is<JsonArrayConst>()) return kv.value();
  for (JsonPairConst kv : node.as<JsonObjectConst>()) {
    JsonVariantConst found = firstArray(kv.value(), depth + 1);
    if (!found.isNull()) return found;
  }
  return JsonVariantConst();
}

// The first non-null `key` at any depth (depth-first, objects before arrays).
JsonVariantConst deepFind(JsonVariantConst node, const sv key, const int depth) {
  if (depth >= kMaxDepth) return JsonVariantConst();
  if (node.is<JsonObjectConst>()) {
    JsonVariantConst direct = node[std::string(key)];
    if (!direct.isNull()) return direct;
    for (JsonPairConst kv : node.as<JsonObjectConst>()) {
      if (!kv.value().is<JsonObjectConst>() && !kv.value().is<JsonArrayConst>()) continue;
      JsonVariantConst found = deepFind(kv.value(), key, depth + 1);
      if (!found.isNull()) return found;
    }
  } else if (node.is<JsonArrayConst>()) {
    size_t n = 0;
    for (JsonVariantConst el : node.as<JsonArrayConst>()) {
      if (++n > 32) break;
      JsonVariantConst found = deepFind(el, key, depth + 1);
      if (!found.isNull()) return found;
    }
  }
  return JsonVariantConst();
}

bool parseNumber(const Value& v, double& out) {
  switch (v.type) {
    case Value::Type::Int:
      out = static_cast<double>(v.i);
      return true;
    case Value::Type::Real:
      out = v.d;
      return true;
    case Value::Type::Text: {
      const char* p = v.text.c_str();
      while (*p == ' ' || *p == '+') ++p;
      // ¥ (U+00A5) or ￥ (U+FFE5)
      if (!strncmp(p, "\xC2\xA5", 2)) p += 2;
      if (!strncmp(p, "\xEF\xBF\xA5", 3)) p += 3;
      char* end = nullptr;
      const double d = strtod(p, &end);
      if (end == p) return false;
      out = d;
      return true;
    }
    default:
      return false;
  }
}

std::string formatNumber(const double n) {
  char buf[40];
  if (std::fabs(n) < 1e15 && n == std::floor(n)) {
    snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(n));
    return buf;
  }
  snprintf(buf, sizeof(buf), "%.2f", n);
  std::string s = buf;
  while (!s.empty() && s.back() == '0') s.pop_back();
  if (!s.empty() && s.back() == '.') s.pop_back();
  return s;
}

std::string formatMoney(const double yuan) {
  char buf[40];
  snprintf(buf, sizeof(buf), "%.2f", yuan);
  std::string s = buf;
  if (s.size() > 3 && s.compare(s.size() - 3, 3, ".00") == 0) s.resize(s.size() - 3);
  return "\xC2\xA5" + s;  // ¥
}

// mode: 0 date, 1 date+time, 2 time
std::string formatDate(const Value& v, const int mode) {
  const bool digits = v.type == Value::Type::Text && isDigits(v.text) && v.text.size() >= 9;
  if (v.type == Value::Type::Int || v.type == Value::Type::Real || digits) {
    double n = 0;
    if (!parseNumber(v, n)) return v.str();
    long long sec = static_cast<long long>(n);
    if (sec > 100000000000LL) sec /= 1000;  // milliseconds
    std::tm tm{};
    if (sec <= 0 || !TimeUtils::getLocalDateTime(static_cast<uint32_t>(sec), tm)) return v.str();
    char buf[24];
    if (mode == 0)
      snprintf(buf, sizeof(buf), "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    else if (mode == 1)
      snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
               tm.tm_min);
    else
      snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
    return buf;
  }
  std::string s = v.str();
  for (char& c : s)
    if (c == 'T') c = ' ';
  if (mode == 0) return s.size() > 10 && s[4] == '-' ? s.substr(0, 10) : s;
  if (mode == 1) return s.size() > 16 && s[4] == '-' ? s.substr(0, 16) : s;
  const size_t space = s.find(' ');
  return space != std::string::npos && s.size() >= space + 6 ? s.substr(space + 1, 5) : s;
}

size_t codepoints(const std::string& s) {
  size_t n = 0;
  for (const unsigned char c : s)
    if ((c & 0xC0) != 0x80) ++n;
  return n;
}

void writeValue(const Value& v, JsonVariant out) {
  switch (v.type) {
    case Value::Type::Null:
      out.set(nullptr);
      break;
    case Value::Type::Text:
      out.set(v.text);
      break;
    case Value::Type::Int:
      out.set(v.i);
      break;
    case Value::Type::Real:
      out.set(v.d);
      break;
    case Value::Type::Bool:
      out.set(v.b);
      break;
    case Value::Type::Json:
      out.set(v.json);
      break;
    case Value::Type::Source: {
      JsonDocument parsed(psramJson());
      if (deserializeJson(parsed, v.text) == DeserializationError::Ok)
        out.set(parsed.as<JsonVariantConst>());
      else
        out.set(v.text);
      break;
    }
  }
}

Value applyFilter(Value v, const sv name, const sv arg, const Scope& scope) {
  double n = 0;
  if (name == "default") {
    if (v.missing()) return Value::ofText(std::string(arg));
  } else if (name == "yuan") {
    if (parseNumber(v, n)) return Value::ofText(formatMoney(n));
  } else if (name == "fen") {
    if (parseNumber(v, n)) return Value::ofText(formatMoney(n / 100.0));
  } else if (name == "money") {
    // Integers are fen (order and price APIs), strings and decimals yuan.
    if (parseNumber(v, n)) return Value::ofText(formatMoney(v.type == Value::Type::Int ? n / 100.0 : n));
  } else if (name == "num") {
    if (parseNumber(v, n)) {
      Value out;
      if (n == std::floor(n) && std::fabs(n) < 1e15) {
        out.type = Value::Type::Int;
        out.i = static_cast<long long>(n);
      } else {
        out.type = Value::Type::Real;
        out.d = n;
      }
      return out;
    }
  } else if (name == "int") {
    if (parseNumber(v, n)) {
      Value out;
      out.type = Value::Type::Int;
      out.i = static_cast<long long>(n);
      return out;
    }
  } else if (name == "bool") {
    if (!v.missing()) {
      Value out;
      out.type = Value::Type::Bool;
      out.b = v.truthy();
      return out;
    }
  } else if (name == "date" || name == "datetime" || name == "time") {
    if (!v.missing()) return Value::ofText(formatDate(v, name == "date" ? 0 : name == "datetime" ? 1 : 2));
  } else if (name == "minutes") {
    // Seconds (route durations) as "N 分钟" / "H 小时 M 分".
    if (parseNumber(v, n) && n >= 0) {
      const long long m = static_cast<long long>(n / 60.0 + 0.5);
      char buf[32];
      if (m < 60)
        snprintf(buf, sizeof(buf), tr(STR_WRX_MINUTES_FMT), m < 1 ? 1LL : m);
      else
        snprintf(buf, sizeof(buf), tr(STR_WRX_HOURS_MIN_FMT), m / 60, m % 60);
      return Value::ofText(buf);
    }
  } else if (name == "km") {
    // Meters as "800 米" / "1.2 公里".
    if (parseNumber(v, n) && n >= 0) {
      char buf[32];
      if (n < 1000)
        snprintf(buf, sizeof(buf), tr(STR_WRX_METERS_FMT), static_cast<long long>(n + 0.5));
      else
        snprintf(buf, sizeof(buf), tr(STR_WRX_KM_FMT), n / 1000.0);
      return Value::ofText(buf);
    }
  } else if (name == "trunc") {
    if (!v.missing()) return Value::ofText(truncateText(v.str(), static_cast<size_t>(atoi(std::string(arg).c_str()))));
  } else if (name == "map") {
    JsonVariantConst table = scope.maps[std::string(arg)];
    if (table.is<JsonObjectConst>() && !v.missing()) {
      JsonVariantConst hit = table[v.str()];
      if (hit.is<const char*>()) return Value::ofText(hit.as<const char*>());
      JsonVariantConst fallback = table["*"];
      if (fallback.is<const char*>()) return Value::ofText(fallback.as<const char*>());
    }
  } else if (name == "len" || name == "count") {
    Value out;
    out.type = Value::Type::Int;
    if (v.type == Value::Type::Json && v.json.is<JsonArrayConst>())
      out.i = static_cast<long long>(v.json.as<JsonArrayConst>().size());
    else if (v.type == Value::Type::Json && v.json.is<JsonObjectConst>())
      out.i = static_cast<long long>(v.json.as<JsonObjectConst>().size());
    else if (v.missing())
      return Value();
    else
      out.i = static_cast<long long>(codepoints(v.str()));
    return out;
  } else if (name == "strip") {
    if (!v.missing()) return Value::ofText(plainText(v.str()));
  } else if (name == "json") {
    JsonDocument doc(psramJson());
    writeValue(v, doc.to<JsonVariant>());
    std::string text;
    serializeJson(doc, text);
    return Value::ofText(std::move(text));
  } else if (name == "parse") {
    if (!v.missing()) {
      Value out;
      out.type = Value::Type::Source;
      out.text = v.str();
      return out;
    }
  } else if (name == "prefix") {
    if (!v.missing()) return Value::ofText(std::string(arg) + v.str());
  } else if (name == "suffix") {
    if (!v.missing()) return Value::ofText(v.str() + std::string(arg));
  } else if (name == "first") {
    if (v.type == Value::Type::Json && v.json.is<JsonArrayConst>()) return Value::of(v.json[static_cast<size_t>(0)]);
  } else if (name == "join") {
    if (v.type == Value::Type::Json && v.json.is<JsonArrayConst>()) {
      const std::string sep = arg.empty() ? std::string("\xE3\x80\x81") : std::string(arg);  // 、
      std::string out;
      for (JsonVariantConst el : v.json.as<JsonArrayConst>()) {
        const std::string text = el.is<JsonObjectConst>() ? guessTitle(el) : scalarText(el);
        if (text.empty()) continue;
        if (!out.empty()) out += sep;
        out += text;
      }
      return Value::ofText(std::move(out));
    }
  }
  return v;
}

Value evalAtom(const sv atom, const Scope& scope) {
  if (quoted(atom)) return Value::ofText(std::string(atom.substr(1, atom.size() - 2)));
  Value v;
  if (atom == "index") {
    if (scope.index >= 0) {
      v.type = Value::Type::Int;
      v.i = scope.index;
    }
    return v;
  }
  if (atom == "key") return scope.key ? Value::ofText(scope.key) : v;
  if (atom == "page") {
    v.type = Value::Type::Int;
    v.i = scope.page;
    return v;
  }
  const char first = atom.empty() ? 0 : atom.front();
  if ((first >= '0' && first <= '9') || (first == '-' && atom.size() > 1)) {
    const std::string text(atom);
    char* end = nullptr;
    const double d = strtod(text.c_str(), &end);
    if (end && *end == '\0') {
      if (text.find('.') == std::string::npos) {
        v.type = Value::Type::Int;
        v.i = static_cast<long long>(d);
      } else {
        v.type = Value::Type::Real;
        v.d = d;
      }
      return v;
    }
  }
  return Value::of(lookup(atom, scope));
}

// The text of a comparison's right-hand side: a literal unless it names a scope path.
std::string operandText(const sv s, const Scope& scope) {
  if (quoted(s)) return std::string(s.substr(1, s.size() - 2));
  if (namespaced(s)) return eval(s, scope).str();
  return std::string(s);
}

bool singleTemplate(const sv s) {
  return s.size() >= 4 && s.compare(0, 2, "{{") == 0 && s.compare(s.size() - 2, 2, "}}") == 0 &&
         s.find("{{", 2) == sv::npos && s.find("}}") == s.size() - 2;
}

// Inline markdown: **bold**, __b__, `code` and [text](url) / ![alt](url).
std::string inlineMarkdown(const std::string& line) {
  std::string out;
  out.reserve(line.size());
  for (size_t i = 0; i < line.size(); ++i) {
    const char c = line[i];
    if ((c == '*' || c == '_') && i + 1 < line.size() && line[i + 1] == c) {
      ++i;
      continue;
    }
    if (c == '`') continue;
    if (c == '!' && i + 1 < line.size() && line[i + 1] == '[') continue;
    if (c == '[') {
      const size_t close = line.find(']', i + 1);
      if (close != std::string::npos && close + 1 < line.size() && line[close + 1] == '(') {
        const size_t paren = line.find(')', close + 2);
        if (paren != std::string::npos) {
          out.append(line, i + 1, close - i - 1);
          i = paren;
          continue;
        }
      }
    }
    out += c;
  }
  return out;
}

}  // namespace

// --- Value -------------------------------------------------------------------

Value Value::of(JsonVariantConst v) {
  Value out;
  if (v.isNull()) return out;
  if (v.is<const char*>()) {
    out.type = Type::Text;
    out.text = v.as<const char*>();
  } else if (v.is<bool>()) {
    out.type = Type::Bool;
    out.b = v.as<bool>();
  } else if (v.is<long long>()) {
    out.type = Type::Int;
    out.i = v.as<long long>();
  } else if (v.is<double>()) {
    out.type = Type::Real;
    out.d = v.as<double>();
  } else {
    out.type = Type::Json;
    out.json = v;
  }
  return out;
}

Value Value::ofText(std::string s) {
  Value out;
  out.type = Type::Text;
  out.text = std::move(s);
  return out;
}

bool Value::missing() const {
  return type == Type::Null || ((type == Type::Text || type == Type::Source) && text.empty());
}

bool Value::truthy() const {
  switch (type) {
    case Type::Null:
      return false;
    case Type::Text:
      return !text.empty() && text != "0" && text != "false";
    case Type::Source:
      return !text.empty();
    case Type::Int:
      return i != 0;
    case Type::Real:
      return d != 0;
    case Type::Bool:
      return b;
    case Type::Json:
      if (json.is<JsonArrayConst>()) return json.as<JsonArrayConst>().size() > 0;
      if (json.is<JsonObjectConst>()) return json.as<JsonObjectConst>().size() > 0;
      return !json.isNull();
  }
  return false;
}

std::string Value::str() const {
  switch (type) {
    case Type::Null:
      return std::string();
    case Type::Text:
    case Type::Source:
      return text;
    case Type::Int:
      return std::to_string(i);
    case Type::Real:
      return formatNumber(d);
    case Type::Bool:
      return b ? "true" : "false";
    case Type::Json:
      return scalarText(json);
  }
  return std::string();
}

// --- evaluation --------------------------------------------------------------

JsonVariantConst find(JsonVariantConst root, const sv path) {
  JsonVariantConst node = root;
  size_t pos = 0;
  while (pos < path.size() && !node.isNull()) {
    size_t dot = path.find('.', pos);
    if (dot == sv::npos) dot = path.size();
    const sv seg = path.substr(pos, dot - pos);
    pos = dot + 1;
    if (seg.empty()) continue;
    if (seg == "*auto") {
      node = firstArray(node, 0);
    } else if (seg == "**") {
      if (pos >= path.size()) break;
      size_t next = path.find('.', pos);
      if (next == sv::npos) next = path.size();
      node = deepFind(node, path.substr(pos, next - pos), 0);
      pos = next + 1;
    } else {
      node = member(node, seg);
    }
  }
  return node;
}

JsonVariantConst lookup(const sv path, const Scope& scope) {
  const size_t dot = path.find('.');
  const sv head = path.substr(0, dot);
  const sv rest = dot == sv::npos ? sv() : path.substr(dot + 1);
  if (head == "params") return find(scope.params, rest);
  if (head == "input") return find(scope.input, rest);
  if (head == "item") return find(scope.item, rest);
  if (head == "result") return find(scope.result, rest);
  if (head == "app") return find(scope.app, rest);
  if (head == "state") {
    JsonVariantConst v = find(scope.state, rest);
    if (v.isNull() || (v.is<const char*>() && !v.as<const char*>()[0])) v = find(scope.stateDefaults, rest);
    return v;
  }
  return JsonVariantConst();
}

JsonVariantConst resolveData(const sv rawPath, const Scope& scope) {
  std::string expanded;
  sv path = rawPath;
  if (path.find("{{") != sv::npos) {
    expanded = expand(path, scope);
    path = expanded;
  }
  JsonVariantConst found;
  splitTop(path, "??", [&](const sv part) {
    if (!found.isNull()) return;
    const sv p = trim(part);
    if (p.empty()) return;
    found = namespaced(p) ? lookup(p, scope) : find(scope.result, p);
  });
  return found;
}

Value eval(const sv expr, const Scope& scope) {
  Value value;
  bool first = true;
  splitTop(expr, "|", [&](const sv part) {
    if (first) {
      first = false;
      splitTop(part, "??", [&](const sv alt) {
        if (!value.missing()) return;
        const sv a = trim(alt);
        if (!a.empty()) value = evalAtom(a, scope);
      });
      return;
    }
    const sv f = trim(part);
    const size_t colon = f.find(':');
    const sv name = trim(f.substr(0, colon));
    const sv arg = colon == sv::npos ? sv() : f.substr(colon + 1);
    value = applyFilter(std::move(value), name, arg, scope);
  });
  return value;
}

std::string expand(const sv tmpl, const Scope& scope) {
  std::string out;
  out.reserve(tmpl.size());
  size_t pos = 0;
  while (pos < tmpl.size()) {
    const size_t open = tmpl.find("{{", pos);
    if (open == sv::npos) {
      out.append(tmpl.substr(pos));
      break;
    }
    out.append(tmpl.substr(pos, open - pos));
    const size_t close = tmpl.find("}}", open + 2);
    if (close == sv::npos) {
      out.append(tmpl.substr(open));
      break;
    }
    out += eval(tmpl.substr(open + 2, close - open - 2), scope).str();
    pos = close + 2;
  }
  return out;
}

std::string expand(JsonVariantConst tmpl, const Scope& scope) {
  if (!tmpl.is<const char*>()) return std::string();
  return expand(sv(tmpl.as<const char*>()), scope);
}

bool expandValue(JsonVariantConst tmpl, const Scope& scope, JsonVariant out) {
  if (tmpl.is<const char*>()) {
    const sv s = trim(tmpl.as<const char*>());
    if (singleTemplate(s)) {
      const Value v = eval(s.substr(2, s.size() - 4), scope);
      if (v.missing()) return false;
      writeValue(v, out);
      return true;
    }
    std::string text = expand(s, scope);
    if (text.empty()) return false;
    out.set(text);
    return true;
  }
  if (tmpl.is<JsonObjectConst>()) {
    JsonObjectConst obj = tmpl.as<JsonObjectConst>();
    if (obj["if"].is<const char*>() && (!obj["then"].isNull() || !obj["else"].isNull())) {
      JsonVariantConst branch = test(obj["if"].as<const char*>(), scope) ? obj["then"] : obj["else"];
      if (branch.isNull()) return false;
      return expandValue(branch, scope, out);
    }
    JsonObject o = out.to<JsonObject>();
    for (JsonPairConst kv : obj) {
      JsonVariant child = o[kv.key()].to<JsonVariant>();
      if (!expandValue(kv.value(), scope, child)) o.remove(kv.key());
    }
    return true;
  }
  if (tmpl.is<JsonArrayConst>()) {
    JsonArray a = out.to<JsonArray>();
    for (JsonVariantConst el : tmpl.as<JsonArrayConst>()) {
      JsonVariant child = a.add<JsonVariant>();
      if (!expandValue(el, scope, child)) a.remove(a.size() - 1);
    }
    return true;
  }
  if (tmpl.isNull()) return false;
  out.set(tmpl);
  return true;
}

bool test(const char* cond, const Scope& scope) {
  if (!cond) return true;
  sv c = trim(cond);
  if (c.empty()) return true;
  bool negate = false;
  if (c.front() == '!' && !(c.size() > 1 && c[1] == '=')) {
    negate = true;
    c = trim(c.substr(1));
  }
  bool result;
  size_t at = findTop(c, "==");
  bool notEqual = false;
  if (at == sv::npos) {
    at = findTop(c, "!=");
    notEqual = at != sv::npos;
  }
  if (at != sv::npos) {
    const std::string lhs = eval(trim(c.substr(0, at)), scope).str();
    const std::string rhs = operandText(trim(c.substr(at + 2)), scope);
    result = (lhs == rhs) != notEqual;
  } else {
    result = eval(c, scope).truthy();
  }
  return negate ? !result : result;
}

bool test(JsonVariantConst cond, const Scope& scope) {
  if (cond.isNull()) return true;
  if (cond.is<bool>()) return cond.as<bool>();
  if (cond.is<const char*>()) return test(cond.as<const char*>(), scope);
  return true;
}

// --- text helpers --------------------------------------------------------------

std::string scalarText(JsonVariantConst v) {
  if (v.isNull()) return std::string();
  if (v.is<const char*>()) return v.as<const char*>();
  if (v.is<bool>()) return v.as<bool>() ? "true" : "false";
  if (v.is<long long>()) return std::to_string(v.as<long long>());
  if (v.is<double>()) return formatNumber(v.as<double>());
  std::string text;
  serializeJson(v, text);
  if (text.size() > kJsonTextCap) text = truncateText(text, kJsonTextCap);
  return text;
}

std::string truncateText(const std::string& s, const size_t maxCodepoints) {
  if (maxCodepoints == 0) return s;
  size_t count = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    if ((static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) continue;
    if (count == maxCodepoints) return s.substr(0, i) + "\xE2\x80\xA6";  // …
    ++count;
  }
  return s;
}

std::string plainText(const std::string& markup) {
  std::string text = markup;
  if (text.find('<') != std::string::npos &&
      (text.find("</") != std::string::npos || text.find("<br") != std::string::npos ||
       text.find("<p") != std::string::npos || text.find("<div") != std::string::npos))
    text = htmlToPlainText(text);

  std::string out;
  out.reserve(text.size());
  int blank = 0;
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(pos, end - pos);
    pos = end + 1;
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    size_t lead = 0;
    while (lead < line.size() && (line[lead] == ' ' || line[lead] == '\t')) ++lead;
    line.erase(0, lead);
    if (!line.empty() && line[0] == '|') {
      // Table: drop the |---| rule, cells separated by spaces.
      if (line.find_first_not_of("|-: ") == std::string::npos) continue;
      std::string cells;
      for (const char ch : line) cells += ch == '|' ? ' ' : ch;
      line = cells;
      while (!line.empty() && line.front() == ' ') line.erase(0, 1);
      while (!line.empty() && line.back() == ' ') line.pop_back();
    }
    if (line.find_first_not_of("-*_ ") == std::string::npos && line.size() >= 3) line.clear();  // --- rule
    size_t hashes = 0;
    while (hashes < line.size() && line[hashes] == '#') ++hashes;
    if (hashes > 0 && hashes < line.size() && line[hashes] == ' ') line.erase(0, hashes + 1);
    if (line.size() >= 2 && line[0] == '>' && line[1] == ' ') line.erase(0, 2);
    if (line.size() >= 2 && (line[0] == '-' || line[0] == '*' || line[0] == '+') && line[1] == ' ')
      line = "\xC2\xB7 " + line.substr(2);  // · (Latin-1: every UI font has it)
    line = inlineMarkdown(line);
    if (line.empty()) {
      if (++blank > 1 || out.empty()) continue;
    } else {
      blank = 0;
    }
    out += line;
    out += '\n';
    if (pos > text.size()) break;
  }
  while (!out.empty() && out.back() == '\n') out.pop_back();
  return out;
}

namespace {
constexpr const char* kTitleKeys[] = {
    "name",        "title",   "label",   "storeName",    "productName",  "mealName",  "goodsName",   "couponName",
    "couponTitle", "spuName", "skuName", "activityName", "campaignName", "orderName", "addressName", "nickName",
    "nickname",    "content", "text",    "orderId",      "code",         "id"};
constexpr const char* kSubtitleKeys[] = {
    "subtitle",  "address",    "storeAddress", "fullAddress", "desc",      "description", "validDate",
    "validTime", "expireTime", "endTime",      "endDate",     "beginTime", "startTime",   "createTime",
    "date",      "time",       "status",       "statusName",  "price",     "point",       "points"};

bool usable(JsonVariantConst v) {
  if (v.is<const char*>()) return v.as<const char*>()[0] != '\0';
  return v.is<long long>() || v.is<double>();
}
}  // namespace

std::string guessTitle(JsonVariantConst item) {
  if (!item.is<JsonObjectConst>()) return item.is<JsonArrayConst>() ? std::string() : scalarText(item);
  for (const char* key : kTitleKeys)
    if (usable(item[key])) return scalarText(item[key]);
  for (JsonPairConst kv : item.as<JsonObjectConst>())
    if (kv.value().is<const char*>() && kv.value().as<const char*>()[0]) return kv.value().as<const char*>();
  return std::string();
}

std::string guessSubtitle(JsonVariantConst item) {
  if (!item.is<JsonObjectConst>()) return std::string();
  const std::string title = guessTitle(item);
  for (const char* key : kSubtitleKeys) {
    if (!usable(item[key])) continue;
    std::string text = scalarText(item[key]);
    if (text != title) return text;
  }
  bool skippedTitle = false;
  for (JsonPairConst kv : item.as<JsonObjectConst>()) {
    if (!kv.value().is<const char*>() || !kv.value().as<const char*>()[0]) continue;
    if (!skippedTitle && title == kv.value().as<const char*>()) {
      skippedTitle = true;
      continue;
    }
    return kv.value().as<const char*>();
  }
  return std::string();
}

}  // namespace apps::cloudui

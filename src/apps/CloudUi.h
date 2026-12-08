#pragma once

#include <ArduinoJson.h>

#include <cstdint>
#include <string>
#include <string_view>

// The template, path and formatter language of ui.json (docs/apps-platform.md,
// "ui.json"). Pure functions over ArduinoJson values: no I/O, any task.
namespace apps::cloudui {

// What a template can reach. Unset members are null.
struct Scope {
  JsonVariantConst params;         // values passed in by the screen that opened this one
  JsonVariantConst state;          // the app's persisted values (state.json)
  JsonVariantConst stateDefaults;  // ui.json "state": defaults for unset state keys
  JsonVariantConst input;          // form inputs
  JsonVariantConst item;           // the current row
  JsonVariantConst result;         // the screen's tool result (or an action's call result)
  JsonVariantConst maps;           // ui.json "maps", for |map:<name>
  JsonVariantConst app;            // {"id", "name"}
  int index = -1;                  // row index
  const char* key = nullptr;       // row key when iterating an object
  int page = 0;                    // server page of a paged list
};

// A template value: a JSON value from the scope, or one a filter computed.
struct Value {
  enum class Type : uint8_t { Null, Text, Int, Real, Bool, Json, Source };
  Type type = Type::Null;
  std::string text;  // Text; Source: JSON source text (|parse)
  long long i = 0;
  double d = 0;
  bool b = false;
  JsonVariantConst json;  // Json

  static Value of(JsonVariantConst v);
  static Value ofText(std::string s);
  // Null or empty text: what `??` skips and `|default` replaces.
  bool missing() const;
  bool truthy() const;
  // Display/comparison text.
  std::string str() const;
};

// One expression: `path ?? path ?? 'literal' | filter:arg | filter`.
Value eval(std::string_view expr, const Scope& scope);
// Text with {{expr}} placeholders.
std::string expand(std::string_view tmpl, const Scope& scope);
// A string node expanded, anything else as "".
std::string expand(JsonVariantConst tmpl, const Scope& scope);
// Builds a JSON value (tool args, params, set): objects and arrays recurse;
// a string that is exactly one {{expr}} keeps the value's JSON type;
// {"if": cond, "then": x, "else": y} picks a branch. False when the value is
// dropped (empty/missing, or a branch that is absent).
bool expandValue(JsonVariantConst tmpl, const Scope& scope, JsonVariant out);
// `[!]expr`, `expr == literal`, `expr != literal`. Null/empty -> true.
bool test(const char* cond, const Scope& scope);
bool test(JsonVariantConst cond, const Scope& scope);
// A namespaced path (params., state., input., item., result., app.).
JsonVariantConst lookup(std::string_view path, const Scope& scope);
// A dotted path inside `root`: numeric segments index arrays, `**.key` finds
// the first `key` at any depth, `*auto` the first array.
JsonVariantConst find(JsonVariantConst root, std::string_view path);
// A path like `items`/`lookup` in ui.json: namespaced, or relative to result.
JsonVariantConst resolveData(std::string_view path, const Scope& scope);

// Scalar as display text; objects/arrays as compact JSON (capped).
std::string scalarText(JsonVariantConst v);
// Markdown/HTML to plain text.
std::string plainText(const std::string& markup);
// At most `maxCodepoints` UTF-8 code points, with an ellipsis when cut.
std::string truncateText(const std::string& s, size_t maxCodepoints);
// Best-guess title/subtitle of an object of unknown shape.
std::string guessTitle(JsonVariantConst item);
std::string guessSubtitle(JsonVariantConst item);

}  // namespace apps::cloudui

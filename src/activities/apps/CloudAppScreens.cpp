// CloudAppActivity: building the rows of each screen kind and drawing them.
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <I18n.h>

#include <algorithm>
#include <cstring>

#include "CloudAppActivity.h"
#include "activities/weread/WeReadHeaderAction.h"
#include "components/HeaderBackTapTarget.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "util/PsramJson.h"
#include "util/QrUtils.h"

namespace fui = freeink::ui;
namespace cui = apps::cloudui;

namespace {

constexpr size_t kMaxRows = 300;
constexpr size_t kMaxTabs = 12;
constexpr size_t kMaxButtons = 3;
constexpr size_t kMaxCards = 4;
constexpr int kVisibleTabs = 4;
// A text row: wraps to well under the list's 12-line label cap on both screens.
constexpr size_t kParagraphChunk = 160;
// Values longer than this go under their label instead of beside it.
constexpr size_t kInlineValueMax = 14;
// Values longer than this open in full on a text page when tapped.
constexpr size_t kLongValue = 90;
// Outline of buttons, cards and banners: even, so it never reads as a broken hairline.
constexpr uint8_t kStroke = static_cast<uint8_t>(ui::sz(2));

size_t codepoints(const std::string& s) {
  size_t n = 0;
  for (const unsigned char c : s)
    if ((c & 0xC0) != 0x80) ++n;
  return n;
}

// Outlined buttons whatever the theme's resting style: a borderless white
// button is invisible on paper.
fui::StyleSet outlinedStyles(const fui::ThemeTokens& theme) {
  fui::StyleSet s = theme.button.unset() ? fui::defaultButtonStyles() : theme.button;
  if (s.normal.border.kind == fui::PaintKind::None) {
    for (fui::BoxStyle* box : {&s.normal, &s.selected, &s.focused, &s.active, &s.disabled}) {
      box->border = fui::Paint::solid(fui::Color::Black);
      box->borderWidth = kStroke;
    }
  }
  s.explicitlySet = true;
  return s;
}

}  // namespace

// --- rows ---------------------------------------------------------------------------

bool CloudAppActivity::gateOpen(const Frame& frame, int& failed) const {
  JsonArrayConst gates = frame.def["requires"].as<JsonArrayConst>();
  if (gates.isNull()) return true;
  const cui::Scope scope = scopeFor(frame);
  int i = 0;
  for (JsonVariantConst r : gates) {
    if (!cui::test(r["if"], scope)) {
      failed = i;
      return false;
    }
    ++i;
  }
  return true;
}

void CloudAppActivity::rebuild(Frame& frame) {
  Rows rows;
  std::vector<Button> buttons;
  std::vector<Card> cards;
  std::vector<std::string> tabs;
  JsonDocument tabParams(psramJson());
  JsonDocument options(psramJson());
  bool newTabs = false;
  bool newOptions = false;
  std::string note;
  std::string description;
  std::vector<int16_t> formFields;
  std::string title = frame.title;
  const cui::Scope scope = scopeFor(frame);
  if (frame.def.is<JsonObjectConst>() && frame.kind != Kind::Picker) {
    std::string expanded = cui::expand(frame.def["title"], scope);
    if (!expanded.empty()) title = std::move(expanded);
  }

  int failedGate = -1;
  if (!gateOpen(frame, failedGate)) {
    JsonVariantConst req = frame.def["requires"][static_cast<size_t>(failedGate)];
    note = cui::expand(req["text"], scope);
    if (hasAction(req)) {
      std::string label = cui::expand(req["label"], scope);
      if (label.empty()) label = tr(STR_CLOUD_CHOOSE);
      buttons.push_back({label, BtnGate, static_cast<int16_t>(failedGate), true});
    }
  } else {
    const bool plain = frame.data && !frame.data->isJson;
    switch (frame.kind) {
      case Kind::Menu:
        buildMenuRows(frame, rows, cards);
        break;
      case Kind::List:
        if (frame.tabs.empty()) newTabs = buildTabs(frame, tabs, tabParams);
        if (plain)
          buildTextRows(cui::plainText(frame.data->text.c_str()), rows);
        else
          buildListRows(frame, rows);
        break;
      case Kind::Detail:
        if (plain)
          buildTextRows(cui::plainText(frame.data->text.c_str()), rows);
        else
          buildDetailRows(frame, rows);
        break;
      case Kind::Text: {
        std::string body = frame.text.empty() ? cui::expand(frame.def["text"], scope) : frame.text;
        if (body.empty() && plain) body = frame.data->text.c_str();
        if (body.empty() && frame.data && frame.data->isJson)
          buildJsonRows(frame.data->json.as<JsonVariantConst>(), rows);
        else
          buildTextRows(cui::plainText(body), rows);
        break;
      }
      case Kind::Json:
        if (plain) {
          buildTextRows(cui::plainText(frame.data->text.c_str()), rows);
        } else if (frame.data) {
          JsonVariantConst node = frame.root;
          if (node.isNull() && frame.def["path"].is<const char*>())
            node = cui::resolveData(frame.def["path"].as<const char*>(), scope);
          if (node.isNull()) node = frame.data->json.as<JsonVariantConst>();
          buildJsonRows(node, rows);
        }
        break;
      case Kind::Picker:
        if (frame.def.is<JsonObjectConst>() && frame.data) {
          buildOptions(frame, options);
          newOptions = true;
        }
        buildPickerRows(frame, newOptions ? options.as<JsonVariantConst>() : frame.options.as<JsonVariantConst>(),
                        rows);
        break;
      case Kind::Form: {
        int i = 0;
        for (JsonVariantConst field : frame.def["fields"].as<JsonArrayConst>()) {
          if (cui::test(field["if"], scope)) formFields.push_back(static_cast<int16_t>(i));
          ++i;
        }
        description = cui::plainText(cui::expand(frame.def["description"], scope));
        break;
      }
      case Kind::Qr:
        break;
    }
    if (frame.data && frame.data->truncated && !rows.empty()) {
      Row row;
      row.type = RowText;
      row.title = tr(STR_CLOUD_TRUNCATED);
      rows.insert(rows.begin(), std::move(row));
    }
    // 应用信息 (connection status, uninstall) from the first screen: the last
    // menu entry, or a button on other screen kinds.
    if (!frames_.empty() && frames_.front().get() == &frame && frame.kind == Kind::Menu) {
      Row row;
      row.title = tr(STR_CLOUD_APP_INFO);
      row.ref = kInfoRow;
      row.tappable = true;
      rows.push_back(std::move(row));
    }
    if (rows.empty() && frame.kind != Kind::Form && frame.kind != Kind::Qr) {
      if (frame.loading || (frameLoadDef(frame).is<JsonObjectConst>() && !frame.data && !frame.loadFailed))
        note = tr(STR_LOADING);
      else if (frame.loadFailed)
        note = frame.error;
      else
        note = cui::expand(frame.def["empty"], scope);
      if (note.empty()) note = tr(STR_CLOUD_EMPTY);
    }
    buildButtons(frame, rows.size(), buttons);
  }

  RenderLock lock;
  frame.title = std::move(title);
  frame.rows = std::move(rows);
  frame.buttons = std::move(buttons);
  frame.cards = std::move(cards);
  frame.note = std::move(note);
  frame.description = std::move(description);
  frame.formFields = std::move(formFields);
  if (newTabs) {
    frame.tabs = std::move(tabs);
    frame.tabParams = std::move(tabParams);
  }
  if (newOptions) frame.options = std::move(options);
  frame.dirty = false;
}

void CloudAppActivity::buildMenuRows(const Frame& frame, Rows& rows, std::vector<Card>& cards) const {
  const cui::Scope scope = scopeFor(frame);
  int i = -1;
  for (JsonVariantConst item : frame.def["items"].as<JsonArrayConst>()) {
    ++i;
    if (rows.size() >= kMaxRows) break;
    if (!cui::test(item["if"], scope)) continue;
    Row row;
    const std::string label = cui::expand(item["label"], scope);
    const std::string subtitle = cui::expand(item["subtitle"], scope);
    const std::string value = cui::expand(item["value"], scope);
    row.title.assign(label.c_str(), label.size());
    row.subtitle.assign(subtitle.c_str(), subtitle.size());
    row.value = cui::truncateText(value, kInlineValueMax).c_str();
    row.ref = static_cast<int16_t>(i);
    row.tappable = hasAction(item);
    if (!item["checked"].isNull()) {
      row.toggle = true;
      row.checked = cui::test(item["checked"], scope);
    }
    rows.push_back(std::move(row));
  }
  const bool waiting = frameLoadDef(frame).is<JsonObjectConst>() && !frame.data;
  i = -1;
  for (JsonVariantConst summary : frame.def["summary"].as<JsonArrayConst>()) {
    ++i;
    if (cards.size() >= kMaxCards) break;
    if (!cui::test(summary["if"], scope)) continue;
    Card card;
    card.label = cui::expand(summary["label"], scope);
    card.value = waiting ? std::string("...") : cui::expand(summary["value"], scope);
    if (card.value.empty()) card.value = "-";
    card.value = cui::truncateText(card.value, 10);
    card.ref = static_cast<int16_t>(i);
    card.tappable = hasAction(summary);
    cards.push_back(std::move(card));
  }
}

JsonVariantConst CloudAppActivity::listItems(const Frame& frame, const cui::Scope& scope) const {
  return cui::resolveData(frame.def["items"] | "*auto", scope);
}

JsonVariantConst CloudAppActivity::listItemAt(const Frame& frame, const int ref, std::string& key) const {
  cui::Scope scope = scopeFor(frame);
  JsonVariantConst items = listItems(frame, scope);
  JsonVariantConst element;
  if (items.is<JsonArrayConst>()) {
    element = items[static_cast<size_t>(ref)];
  } else if (items.is<JsonObjectConst>()) {
    int i = 0;
    for (JsonPairConst kv : items.as<JsonObjectConst>()) {
      if (i++ != ref) continue;
      element = kv.value();
      key = kv.key().c_str();
      break;
    }
  }
  if (frame.def["lookup"].is<const char*>() && !element.is<JsonObjectConst>() && !element.is<JsonArrayConst>()) {
    scope.item = element;
    scope.index = ref;
    JsonVariantConst found = cui::resolveData(frame.def["lookup"].as<const char*>(), scope);
    if (!found.isNull()) element = found;
  }
  return element;
}

void CloudAppActivity::addItemRow(JsonVariantConst rowDef, const bool hasRowDef, const cui::Scope& scope,
                                  const int16_t ref, const bool tappable, Rows& rows) const {
  std::string title = hasRowDef ? cui::expand(rowDef["title"], scope) : std::string();
  if (title.empty()) title = cui::guessTitle(scope.item);
  std::string subtitle = hasRowDef ? cui::expand(rowDef["subtitle"], scope) : cui::guessSubtitle(scope.item);
  std::string value = hasRowDef ? cui::expand(rowDef["value"], scope) : std::string();
  const std::string badge = hasRowDef ? cui::expand(rowDef["badge"], scope) : std::string();
  if (!badge.empty()) value = value.empty() ? badge : badge + " " + value;
  if (title.empty()) title.swap(subtitle);
  if (title.empty()) title = "#" + std::to_string(ref + 1);
  Row row;
  row.title = cui::truncateText(title, 80).c_str();
  row.subtitle = cui::truncateText(subtitle, 120).c_str();
  row.value = cui::truncateText(value, kInlineValueMax).c_str();
  row.ref = ref;
  row.tappable = tappable;
  if (hasRowDef && !rowDef["checked"].isNull()) {
    row.toggle = true;
    row.checked = cui::test(rowDef["checked"], scope);
  }
  rows.push_back(std::move(row));
}

void CloudAppActivity::buildListRows(const Frame& frame, Rows& rows) const {
  if (!frame.data) return;
  cui::Scope scope = scopeFor(frame);
  const JsonVariantConst items = listItems(frame, scope);
  if (!items.is<JsonArrayConst>() && !items.is<JsonObjectConst>()) {
    // The result does not have the shape ui.json expects: show it as it is.
    buildJsonRows(frame.data->json.as<JsonVariantConst>(), rows);
    return;
  }
  JsonVariantConst rowDef = frame.def["row"];
  const bool hasRowDef = rowDef.is<JsonObjectConst>();
  const bool tappable = hasAction(frame.def["tap"]);
  const char* lookup = frame.def["lookup"] | "";
  auto add = [&](JsonVariantConst element, const int index, const char* key) {
    scope.item = element;
    scope.index = index;
    scope.key = key;
    if (lookup[0] && !element.is<JsonObjectConst>() && !element.is<JsonArrayConst>()) {
      JsonVariantConst found = cui::resolveData(lookup, scope);
      if (!found.isNull()) scope.item = found;
    }
    if (!cui::test(frame.def["filter"], scope)) return;
    addItemRow(rowDef, hasRowDef, scope, static_cast<int16_t>(index), tappable, rows);
  };
  int index = 0;
  if (items.is<JsonArrayConst>()) {
    for (JsonVariantConst element : items.as<JsonArrayConst>()) {
      if (rows.size() >= kMaxRows) break;
      add(element, index++, nullptr);
    }
  } else {
    for (JsonPairConst kv : items.as<JsonObjectConst>()) {
      if (rows.size() >= kMaxRows) break;
      add(kv.value(), index++, kv.key().c_str());
    }
  }
}

void CloudAppActivity::buildDetailRows(const Frame& frame, Rows& rows) const {
  cui::Scope scope = scopeFor(frame);
  // Short values sit beside their label, long ones under it.
  auto field = [&](const std::string& label, std::string value) {
    if (value.find('<') != std::string::npos) value = cui::plainText(value);
    Row row;
    row.title.assign(label.c_str(), label.size());
    const size_t n = codepoints(value);
    if (n <= kInlineValueMax && value.find('\n') == std::string::npos) {
      row.value.assign(value.c_str(), value.size());
    } else {
      row.subtitle.assign(value.c_str(), value.size());
      row.opensText = n > kLongValue;
    }
    rows.push_back(std::move(row));
  };
  auto section = [&](JsonVariantConst sec, const int secIndex, const bool titled) {
    if (!cui::test(sec["if"], scope)) return;
    const std::string heading = titled ? cui::expand(sec["title"], scope) : std::string();
    if (!heading.empty()) {
      Row row;
      row.type = RowHeader;
      row.title.assign(heading.c_str(), heading.size());
      rows.push_back(std::move(row));
    }
    for (JsonVariantConst f : sec["fields"].as<JsonArrayConst>()) {
      if (rows.size() >= kMaxRows) return;
      if (!cui::test(f["if"], scope)) continue;
      std::string value = cui::expand(f["value"], scope);
      if (value.empty()) continue;
      field(cui::expand(f["label"], scope), std::move(value));
    }
    if (sec["items"].is<const char*>()) {
      const JsonVariantConst items = cui::resolveData(sec["items"].as<const char*>(), scope);
      JsonVariantConst rowDef = sec["row"];
      const bool tappable = hasAction(sec["tap"]);
      int i = 0;
      for (JsonVariantConst element : items.as<JsonArrayConst>()) {
        if (rows.size() >= kMaxRows || i >= 999) break;
        cui::Scope itemScope = scope;
        itemScope.item = element;
        itemScope.index = i;
        addItemRow(rowDef, rowDef.is<JsonObjectConst>(), itemScope, static_cast<int16_t>(secIndex * 1000 + i), tappable,
                   rows);
        ++i;
      }
    }
    const std::string text = cui::expand(sec["text"], scope);
    if (!text.empty()) buildTextRows(cui::plainText(text), rows);
  };
  JsonVariantConst sections = frame.def["sections"];
  if (sections.is<JsonArrayConst>()) {
    int i = 0;
    for (JsonVariantConst sec : sections.as<JsonArrayConst>()) section(sec, i++, true);
  } else {
    section(frame.def, 0, false);  // its title is the header's
  }
  // Nothing the screen names is in the result: show the result itself.
  if (rows.empty() && frame.data && frame.data->isJson) buildJsonRows(frame.data->json.as<JsonVariantConst>(), rows);
}

void CloudAppActivity::buildJsonRows(JsonVariantConst node, Rows& rows) const {
  auto countText = [](const size_t n) { return std::to_string(n) + " " + tr(STR_CLOUD_ITEMS); };
  auto scalarRow = [&](const std::string& label, JsonVariantConst v, const int16_t ref) {
    std::string value = v.is<bool>() ? std::string(v.as<bool>() ? tr(STR_YES) : tr(STR_NO)) : cui::scalarText(v);
    if (value.find('<') != std::string::npos) value = cui::plainText(value);
    Row row;
    row.ref = ref;
    const size_t n = codepoints(value);
    if (label.empty()) {
      row.title.assign(value.c_str(), value.size());
      row.opensText = false;
    } else if (n <= kInlineValueMax && value.find('\n') == std::string::npos) {
      row.title.assign(label.c_str(), label.size());
      row.value.assign(value.c_str(), value.size());
    } else {
      row.title.assign(label.c_str(), label.size());
      row.subtitle.assign(value.c_str(), value.size());
      row.opensText = n > kLongValue;
    }
    rows.push_back(std::move(row));
  };
  if (node.is<JsonObjectConst>()) {
    int16_t j = 0;
    for (JsonPairConst kv : node.as<JsonObjectConst>()) {
      if (rows.size() >= kMaxRows) break;
      JsonVariantConst v = kv.value();
      if (v.is<JsonObjectConst>() || v.is<JsonArrayConst>()) {
        Row row;
        row.title = kv.key().c_str();
        const size_t n = v.is<JsonArrayConst>() ? v.as<JsonArrayConst>().size() : v.as<JsonObjectConst>().size();
        row.value =
            (v.is<JsonArrayConst>() ? countText(n) : cui::truncateText(cui::guessTitle(v), kInlineValueMax)).c_str();
        row.tappable = n > 0;
        row.ref = j;
        rows.push_back(std::move(row));
      } else if (!v.isNull()) {
        scalarRow(kv.key().c_str(), v, j);
      }
      ++j;
    }
  } else if (node.is<JsonArrayConst>()) {
    int16_t j = 0;
    for (JsonVariantConst v : node.as<JsonArrayConst>()) {
      if (rows.size() >= kMaxRows) break;
      if (v.is<JsonObjectConst>()) {
        Row row;
        std::string title = cui::guessTitle(v);
        if (title.empty()) title = "#" + std::to_string(j + 1);
        row.title = cui::truncateText(title, 80).c_str();
        row.subtitle = cui::truncateText(cui::guessSubtitle(v), 120).c_str();
        row.tappable = true;
        row.ref = j;
        rows.push_back(std::move(row));
      } else if (v.is<JsonArrayConst>()) {
        Row row;
        row.title = ("#" + std::to_string(j + 1)).c_str();
        row.value = countText(v.as<JsonArrayConst>().size()).c_str();
        row.tappable = true;
        row.ref = j;
        rows.push_back(std::move(row));
      } else {
        scalarRow(std::string(), v, j);
      }
      ++j;
    }
  } else if (!node.isNull()) {
    buildTextRows(cui::plainText(cui::scalarText(node)), rows);
  }
}

void CloudAppActivity::buildOptions(const Frame& frame, JsonDocument& options) const {
  cui::Scope scope = scopeFor(frame);
  JsonArray out = options.to<JsonArray>();
  const JsonVariantConst items = listItems(frame, scope);
  int i = 0;
  auto add = [&](JsonVariantConst element) {
    scope.item = element;
    scope.index = i++;
    std::string label = cui::expand(frame.def["label"], scope);
    if (label.empty()) label = cui::guessTitle(element);
    std::string value = cui::expand(frame.def["value"], scope);
    if (value.empty()) value = element.is<JsonObjectConst>() ? label : cui::scalarText(element);
    JsonObject option = out.add<JsonObject>();
    option["label"] = label;
    option["value"] = value;
  };
  if (items.is<JsonArrayConst>()) {
    for (JsonVariantConst element : items.as<JsonArrayConst>()) {
      if (out.size() >= kMaxRows) break;
      add(element);
    }
  } else if (items.is<JsonObjectConst>()) {
    for (JsonPairConst kv : items.as<JsonObjectConst>()) {
      if (out.size() >= kMaxRows) break;
      add(kv.value());
    }
  }
}

void CloudAppActivity::buildPickerRows(const Frame& frame, JsonVariantConst options, Rows& rows) const {
  std::string current;
  if (frames_.size() >= 2 && frame.pickerField >= 0) {
    const Frame& parent = *frames_[frames_.size() - 2];
    const char* key = parent.def["fields"][static_cast<size_t>(frame.pickerField)]["key"] | "";
    current = parent.input[key] | "";
  }
  int16_t j = 0;
  for (JsonVariantConst option : options.as<JsonArrayConst>()) {
    if (rows.size() >= kMaxRows) break;
    Row row;
    row.title = cui::scalarText(option["label"]).c_str();
    row.toggle = true;
    row.checked = !current.empty() && cui::scalarText(option["value"]) == current;
    row.tappable = true;
    row.ref = j++;
    rows.push_back(std::move(row));
  }
}

void CloudAppActivity::buildTextRows(const std::string& text, Rows& rows) {
  size_t pos = 0;
  while (pos < text.size() && rows.size() < kMaxRows) {
    size_t end = text.find('\n', pos);
    if (end == std::string::npos) end = text.size();
    size_t start = pos;
    pos = end + 1;
    while (start < end && rows.size() < kMaxRows) {
      // Up to kParagraphChunk code points per row, cut on a code point boundary.
      size_t cut = start;
      size_t count = 0;
      while (cut < end && count < kParagraphChunk) {
        ++cut;
        while (cut < end && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) ++cut;
        ++count;
      }
      Row row;
      row.type = RowText;
      row.title.assign(text.data() + start, cut - start);
      rows.push_back(std::move(row));
      start = cut;
    }
  }
}

void CloudAppActivity::buildButtons(const Frame& frame, const size_t rowCount, std::vector<Button>& buttons) const {
  const cui::Scope scope = scopeFor(frame);
  if (frame.kind == Kind::Form) {
    std::string label = cui::expand(frame.def["submitLabel"], scope);
    if (label.empty()) label = tr(STR_CLOUD_SUBMIT);
    buttons.push_back({label, BtnSubmit, -1, true});
  }
  if (frame.loadFailed) buttons.push_back({tr(STR_RETRY), BtnRetry, -1, true});
  JsonVariantConst page = frame.def["page"];
  if (frame.kind == Kind::List && page.is<JsonObjectConst>() && !frame.loadFailed) {
    const int start = page["start"] | 1;
    const int size = page["size"] | 0;
    bool more = rowCount > 0;
    if (!page["more"].isNull())
      more = frame.data && cui::test(page["more"], scope);
    else if (size > 0)
      more = rowCount >= static_cast<size_t>(size);
    if (frame.page > start || more) {
      buttons.push_back({tr(STR_CLOUD_PREV), BtnPrevPage, -1, frame.page > start});
      buttons.push_back({tr(STR_CLOUD_NEXT), BtnNextPage, -1, more && !frame.loading});
    }
  }
  int i = -1;
  for (JsonVariantConst action : frame.def["actions"].as<JsonArrayConst>()) {
    ++i;
    if (buttons.size() >= kMaxButtons) break;
    if (!cui::test(action["if"], scope)) continue;
    std::string label = cui::expand(action["label"], scope);
    if (label.empty()) continue;
    buttons.push_back({label, BtnAction, static_cast<int16_t>(i), true});
  }
  if (frame.kind != Kind::Menu && !frames_.empty() && frames_.front().get() == &frame && buttons.size() < kMaxButtons)
    buttons.push_back({tr(STR_CLOUD_APP_INFO), BtnInfo, -1, true});
  if (buttons.size() > kMaxButtons) buttons.resize(kMaxButtons);
}

bool CloudAppActivity::buildTabs(const Frame& frame, std::vector<std::string>& tabs, JsonDocument& tabParams) const {
  cui::Scope scope = scopeFor(frame);
  JsonArrayConst fixed = frame.def["tabs"].as<JsonArrayConst>();
  if (fixed.size() > 0) {
    for (JsonVariantConst tab : fixed) {
      if (tabs.size() >= kMaxTabs) break;
      tabs.push_back(cui::expand(tab["label"], scope));
    }
    return true;
  }
  JsonVariantConst from = frame.def["tabsFrom"];
  if (!from.is<JsonObjectConst>() || !frame.data || !frame.data->isJson) return false;
  const JsonVariantConst items = cui::resolveData(from["items"] | "", scope);
  if (!items.is<JsonArrayConst>()) return false;
  JsonArray params = tabParams.to<JsonArray>();
  int i = 0;
  for (JsonVariantConst element : items.as<JsonArrayConst>()) {
    if (tabs.size() >= kMaxTabs) break;
    scope.item = element;
    scope.index = i++;
    std::string label = cui::expand(from["label"], scope);
    if (label.empty()) label = cui::guessTitle(element);
    tabs.push_back(cui::truncateText(label, 8));
    JsonVariant p = params.add<JsonVariant>();
    if (!cui::expandValue(from["params"], scope, p) || !p.is<JsonObject>()) p.to<JsonObject>();
  }
  return !tabs.empty();
}

// --- render ----------------------------------------------------------------------------

void CloudAppActivity::render(RenderLock&& lock) {
  const Frame* frame = top();
  const bool qr = phase_ == Phase::Setup || (phase_ == Phase::Ready && frame && frame->kind == Kind::Qr);
  // A QR code needs a clean refresh to scan; everything else stays FAST.
  if (qr && !qrPainted_.exchange(true)) renderer.promoteNextRefresh(HalDisplay::HALF_REFRESH);
  if (!qr) qrPainted_ = false;
  UiListActivity::render(std::move(lock));
}

void CloudAppActivity::drawChrome() {
  UiListActivity::drawChrome();
  bool refreshable = false;
  if (mappedInput.hasTouch()) {
    if (phase_ == Phase::Setup || phase_ == Phase::Failed) {
      refreshable = true;
    } else if (phase_ == Phase::Ready) {
      const Frame* frame = top();
      refreshable = frame && frameLoadDef(*frame).is<JsonObjectConst>();
    }
  }
  if (refreshable)
    WeReadHeaderAction::draw(renderer);
  else
    HeaderActionTapTarget::clear();
}

void CloudAppActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  switch (phase_) {
    case Phase::Connecting: {
      fui::TextStyle style = screen.theme().bodyText;
      style.align = fui::TextAlign::Center;
      screen.centeredText(tr(STR_CLOUD_CONNECTING), style);
      return;
    }
    case Phase::Setup:
    case Phase::Failed:
      buildSetupScreen(screen);
      return;
    case Phase::Ready:
      if (Frame* frame = top()) buildFrameScreen(screen, *frame);
      return;
  }
}

void CloudAppActivity::buildSetupScreen(UiScreen& screen) {
  buildButtonBand(screen, phaseButtons());
  if (!banner_.empty()) buildBanner(screen, banner_);
  if (phase_ == Phase::Setup && !phaseUrl_.empty()) {
    buildQr(screen, phaseMessage_, tr(STR_CLOUD_SCAN_HINT), phaseUrl_);
    return;
  }
  fui::TextStyle style = screen.theme().bodyText;
  style.align = fui::TextAlign::Center;
  style.maxLines = 4;
  const int16_t side = ui::pick(20, 24);
  screen.target().text(screen.body().inset(fui::Insets{0, side, 0, side}), phaseMessage_.c_str(), style);
}

void CloudAppActivity::buildQr(UiScreen& screen, const std::string& message, const std::string& hint,
                               const std::string& url) {
  const auto& theme = screen.theme();
  auto& target = screen.target();
  const int16_t side = ui::pick(20, 24);
  const int16_t width = static_cast<int16_t>(screen.body().width - side * 2);
  if (!message.empty()) {
    fui::TextStyle style = theme.titleText;
    style.align = fui::TextAlign::Center;
    style.maxLines = 2;
    const fui::Size size = fui::measureWrappedText(target, message.c_str(), style, width);
    fui::Rect rect = screen.takeTop(size.height, theme.spaceMd);
    target.text(rect.inset(fui::Insets{0, side, 0, side}), message.c_str(), style);
  }
  if (!hint.empty()) {
    fui::TextStyle style = theme.smallText;
    style.align = fui::TextAlign::Center;
    style.maxLines = 3;
    const fui::Size size = fui::measureWrappedText(target, hint.c_str(), style, width);
    fui::Rect rect = screen.takeTop(size.height, theme.spaceLg);
    target.text(rect.inset(fui::Insets{0, side, 0, side}), hint.c_str(), style);
  }
  if (url.empty()) return;
  const fui::Rect body = screen.body();
  const int size = std::min({static_cast<int>(width), static_cast<int>(body.height), ui::pick(320, 420)});
  if (size < ui::pick(120, 150)) return;
  QrUtils::drawQrCode(renderer, ::Rect{body.x + (body.width - size) / 2, body.y, size, size}, url);
}

void CloudAppActivity::buildButtonBand(UiScreen& screen, const std::vector<Button>& buttons) {
  if (buttons.empty()) return;
  const auto& theme = screen.theme();
  const int16_t height = std::max<int16_t>(
      theme.minTouchSize, static_cast<int16_t>(screen.target().lineHeight(theme.bodyText.font) + theme.spaceMd * 2));
  fui::Rect band = screen.takeBottom(height, theme.spaceMd);
  const int16_t side = ui::pick(16, 20);
  band = band.inset(fui::Insets{0, side, 0, side});
  const int count = static_cast<int>(std::min(buttons.size(), kMaxButtons));
  const int16_t gap = theme.spaceMd;
  const int16_t width = static_cast<int16_t>((band.width - gap * (count - 1)) / count);
  const fui::StyleSet styles = outlinedStyles(theme);
  for (int i = 0; i < count; ++i) {
    fui::ButtonProps props;
    props.label = buttons[static_cast<size_t>(i)].label.c_str();
    props.action = ACTION_BUTTON;
    props.value = static_cast<int16_t>(i);
    props.inputMask = fui::InputTouch;
    props.enabled = buttons[static_cast<size_t>(i)].enabled;
    props.styles = styles;
    props.text = theme.bodyText;
    props.text.align = fui::TextAlign::Center;
    screen.button(props, fui::Rect{static_cast<int16_t>(band.x + i * (width + gap)), band.y, width, band.height});
  }
}

void CloudAppActivity::buildBanner(UiScreen& screen, const std::string& text) {
  const auto& theme = screen.theme();
  auto& target = screen.target();
  const int16_t side = ui::pick(16, 20);
  const int16_t pad = theme.spaceMd;
  fui::TextStyle style = theme.smallText;
  style.align = fui::TextAlign::Center;
  style.maxLines = 2;
  const int16_t width = static_cast<int16_t>(screen.body().width - side * 2 - pad * 2);
  const fui::Size size = fui::measureWrappedText(target, text.c_str(), style, width);
  fui::Rect rect = screen.takeTop(static_cast<int16_t>(size.height + pad * 2), theme.spaceMd);
  rect = rect.inset(fui::Insets{0, side, 0, side});
  target.fill(rect, fui::Paint::solid(fui::Color::White));
  target.stroke(rect, fui::Paint::solid(fui::Color::Black), kStroke, static_cast<uint8_t>(ui::pick(6, 8)));
  target.text(rect.inset(fui::Insets{pad, pad, pad, pad}), text.c_str(), style);
}

void CloudAppActivity::buildTabBar(UiScreen& screen, const Frame& frame) {
  const auto& theme = screen.theme();
  const int count = static_cast<int>(frame.tabs.size());
  const bool windowed = count > kVisibleTabs;
  const int visible = windowed ? kVisibleTabs - 1 : count;
  const int start = windowed ? frame.tabWindow : 0;
  fui::TabItem items[kVisibleTabs + 1];
  uint8_t n = 0;
  for (int i = 0; i < visible && start + i < count; ++i) {
    const int tab = start + i;
    items[n++] = fui::tabItem(tab, tab == frame.tab, true, frame.tabs[static_cast<size_t>(tab)].c_str());
  }
  if (windowed) items[n++] = fui::tabItem(-2, false, true, tr(STR_CLOUD_MORE));
  fui::TabBarProps props;
  props.tabs = items;
  props.count = n;
  props.action = ACTION_TAB;
  props.inputMask = fui::InputTouch;
  props.text = theme.smallText;
  props.divider = true;
  props.minTouchSize = theme.minTouchSize;
  fui::tabBar(screen.frame(), screen.takeTop(theme.minTouchSize, theme.spaceSm), props);
}

void CloudAppActivity::buildCards(UiScreen& screen, const Frame& frame) {
  const auto& theme = screen.theme();
  auto& target = screen.target();
  const int count = static_cast<int>(frame.cards.size());
  const int columns = count == 1 ? 1 : 2;
  const int lines = (count + columns - 1) / columns;
  const int16_t pad = theme.spaceMd;
  const int16_t gap = theme.spaceMd;
  const int16_t cardHeight = static_cast<int16_t>(target.lineHeight(theme.smallText.font) +
                                                  target.lineHeight(theme.titleText.font) + pad * 2 + kStroke);
  const int16_t side = ui::pick(16, 20);
  fui::Rect band = screen.takeTop(static_cast<int16_t>(lines * cardHeight + (lines - 1) * gap), theme.spaceMd);
  band = band.inset(fui::Insets{0, side, 0, side});
  const int16_t width = static_cast<int16_t>((band.width - gap * (columns - 1)) / columns);
  fui::StyleSet styles = fui::defaultPopupStyles();
  for (fui::BoxStyle* box : {&styles.normal, &styles.selected, &styles.focused, &styles.active, &styles.disabled}) {
    box->border = fui::Paint::solid(fui::Color::Black);
    box->borderWidth = kStroke;
    box->radius = static_cast<uint8_t>(ui::pick(6, 8));
  }
  styles.focused.background = fui::Paint::dither(fui::Color::LightGray);
  for (int i = 0; i < count; ++i) {
    const Card& card = frame.cards[static_cast<size_t>(i)];
    fui::MetricCardProps props;
    props.label = card.label.c_str();
    props.value = card.value.c_str();
    props.labelText = theme.smallText;
    props.valueText = theme.titleText;
    props.styles = styles;
    props.padding = fui::Insets{pad, pad, pad, pad};
    props.action = card.tappable ? ACTION_CARD : fui::NO_ACTION;
    props.actionValue = card.ref;
    props.inputMask = fui::InputTouch;
    const int column = i % columns;
    const int line = i / columns;
    fui::metricCard(screen.frame(),
                    fui::Rect{static_cast<int16_t>(band.x + column * (width + gap)),
                              static_cast<int16_t>(band.y + line * (cardHeight + gap)), width, cardHeight},
                    props);
  }
}

std::string CloudAppActivity::fieldValueText(const Frame& frame, JsonVariantConst field) const {
  const char* key = field["key"] | "";
  const char* type = field["type"] | "text";
  const char* value = frame.input[key] | "";
  if (!strcmp(type, "bool")) return cui::Value::ofText(value).truthy() ? tr(STR_YES) : tr(STR_NO);
  if (!value[0]) {
    const std::string placeholder = cui::expand(field["placeholder"], scopeFor(frame));
    if (!placeholder.empty()) return placeholder;
    if (!strcmp(type, "choice")) return tr(STR_CLOUD_CHOOSE);
    if (!strcmp(type, "stepper")) return "-";
    return tr(STR_CLOUD_TAP_TO_EDIT);
  }
  if (field["secret"] | false) return "******";
  if (!strcmp(type, "choice")) {
    for (JsonVariantConst option : field["options"].as<JsonArrayConst>()) {
      const JsonVariantConst v = option.is<JsonObjectConst>() ? option["value"] : option;
      if (cui::scalarText(v) != value) continue;
      const std::string label =
          option.is<JsonObjectConst>() ? cui::expand(option["label"], scopeFor(frame)) : cui::scalarText(option);
      if (!label.empty()) return cui::truncateText(label, kInlineValueMax);
    }
  }
  return cui::truncateText(value, kInlineValueMax);
}

void CloudAppActivity::buildForm(UiScreen& screen, Frame& frame) {
  const auto& theme = screen.theme();
  auto& target = screen.target();
  const int16_t side = ui::pick(16, 20);
  if (!frame.description.empty()) {
    fui::TextStyle style = theme.smallText;
    style.maxLines = 4;
    const int16_t width = static_cast<int16_t>(screen.body().width - side * 2);
    const fui::Size size = fui::measureWrappedText(target, frame.description.c_str(), style, width);
    fui::Rect rect = screen.takeTop(size.height, theme.spaceMd);
    target.text(rect.inset(fui::Insets{0, side, 0, side}), frame.description.c_str(), style);
  }
  const int total = static_cast<int>(frame.formFields.size());
  if (total == 0) {
    formPages_ = 1;
    return;
  }
  const int16_t rowHeight = std::max<int16_t>(
      theme.listTouchMinRowHeight, static_cast<int16_t>(target.lineHeight(theme.bodyText.font) +
                                                        target.lineHeight(theme.smallText.font) + theme.spaceMd * 2));
  const int16_t gap = theme.spaceSm;
  const int16_t pagerHeight = theme.minTouchSize;
  int perPage = std::max(1, (screen.body().height + gap) / (rowHeight + gap));
  int pages = (total + perPage - 1) / perPage;
  if (pages > 1) {
    perPage = std::max(1, (screen.body().height - pagerHeight - theme.spaceSm + gap) / (rowHeight + gap));
    pages = (total + perPage - 1) / perPage;
  }
  formPages_ = pages;
  const int page = std::clamp(frame.formPage, 0, pages - 1);

  if (pages > 1) {
    fui::Rect pager = screen.takeBottom(pagerHeight, theme.spaceSm).inset(fui::Insets{0, side, 0, side});
    const int16_t third = static_cast<int16_t>(pager.width / 3);
    const fui::StyleSet styles = outlinedStyles(theme);
    fui::ButtonProps prev;
    prev.label = tr(STR_CLOUD_PREV);
    prev.action = ACTION_BUTTON;
    prev.value = -1;
    prev.inputMask = fui::InputTouch;
    prev.enabled = page > 0;
    prev.styles = styles;
    prev.text = theme.smallText;
    screen.button(prev, fui::Rect{pager.x, pager.y, third, pager.height});
    fui::ButtonProps next = prev;
    next.label = tr(STR_CLOUD_NEXT);
    next.value = -2;
    next.enabled = page < pages - 1;
    screen.button(next, fui::Rect{static_cast<int16_t>(pager.right() - third), pager.y, third, pager.height});
    const std::string position = std::to_string(page + 1) + " / " + std::to_string(pages);
    fui::TextStyle style = theme.smallText;
    style.align = fui::TextAlign::Center;
    target.text(fui::Rect{static_cast<int16_t>(pager.x + third), pager.y, third, pager.height}, position.c_str(),
                style);
  }

  const cui::Scope scope = scopeFor(frame);
  const uint8_t rule = static_cast<uint8_t>(ui::pick(1, 2));
  for (int i = page * perPage; i < std::min(total, (page + 1) * perPage); ++i) {
    const int16_t index = frame.formFields[static_cast<size_t>(i)];
    JsonVariantConst field = frame.def["fields"][static_cast<size_t>(index)];
    const char* type = field["type"] | "text";
    std::string label = cui::expand(field["label"], scope);
    if (label.empty()) label = field["key"] | "";
    if (field["required"] | false) label += " *";
    const std::string hint = cui::truncateText(cui::expand(field["hint"], scope), 40);
    const std::string value = fieldValueText(frame, field);
    const fui::Rect rect = screen.takeTop(rowHeight, gap);
    if (!strcmp(type, "stepper")) {
      fui::StepperRowProps props;
      props.row.label = label.c_str();
      props.row.subtitle = hint.empty() ? nullptr : hint.c_str();
      props.row.labelText = theme.bodyText;
      props.row.subtitleText = theme.smallText;
      props.row.valueText = theme.bodyText;
      props.row.sidePadding = side;
      props.row.minTouchSize = theme.minTouchSize;
      props.value = value.c_str();
      props.decrement = ACTION_STEP;
      props.increment = ACTION_STEP;
      props.decrementValue = static_cast<int16_t>(index * 2);
      props.incrementValue = static_cast<int16_t>(index * 2 + 1);
      props.buttonStyles = outlinedStyles(theme);
      fui::stepperRow(screen.frame(), rect, props);
    } else {
      fui::SettingRowProps props;
      props.label = label.c_str();
      props.subtitle = hint.empty() ? nullptr : hint.c_str();
      props.value = value.c_str();
      props.action = ACTION_FIELD;
      props.valueId = index;
      props.inputMask = fui::InputTouch;
      props.labelText = theme.bodyText;
      props.subtitleText = theme.smallText;
      props.valueText = theme.bodyText;
      props.sidePadding = side;
      props.minTouchSize = theme.minTouchSize;
      props.drawChevron = strcmp(type, "bool") != 0;
      fui::settingRow(screen.frame(), rect, props);
    }
    target.fill(fui::Rect{static_cast<int16_t>(rect.x + side), static_cast<int16_t>(rect.bottom() + gap / 2),
                          static_cast<int16_t>(rect.width - side * 2), rule},
                fui::Paint::solid(fui::Color::Black));
  }
}

void CloudAppActivity::rowProvider(void* ctx, const uint16_t index, fui::ListItem& item) {
  const auto* frame = static_cast<const Frame*>(ctx);
  if (index >= frame->rows.size()) return;
  const Row& row = frame->rows[index];
  item.label = row.title.c_str();
  item.subtitle = row.subtitle.empty() ? nullptr : row.subtitle.c_str();
  item.value = row.value.empty() ? nullptr : row.value.c_str();
  item.actionValue = static_cast<int16_t>(index);
  item.isHeader = row.type == RowHeader;
  item.toggle = row.toggle;
  item.toggleChecked = row.checked;
}

void CloudAppActivity::buildFrameScreen(UiScreen& screen, Frame& frame) {
  const auto& theme = screen.theme();
  buildButtonBand(screen, frame.buttons);
  if (!banner_.empty())
    buildBanner(screen, banner_);
  else if (frame.loading && !frame.rows.empty())
    buildBanner(screen, tr(STR_LOADING));
  if (!frame.tabs.empty()) buildTabBar(screen, frame);
  if (!frame.cards.empty()) buildCards(screen, frame);
  if (frame.kind == Kind::Form) {
    buildForm(screen, frame);
    return;
  }
  if (frame.kind == Kind::Qr) {
    buildQr(screen, std::string(), tr(STR_CLOUD_OPEN_ON_PHONE), frame.qrUrl);
    return;
  }
  if (frame.rows.empty()) {
    fui::TextStyle style = theme.bodyText;
    style.align = fui::TextAlign::Center;
    style.maxLines = 4;
    const int16_t side = ui::pick(20, 24);
    screen.target().text(screen.body().inset(fui::Insets{0, side, 0, side}),
                         frame.note.empty() ? tr(STR_LOADING) : frame.note.c_str(), style);
    return;
  }
  fui::ListProps props;
  props.rowProvider = &CloudAppActivity::rowProvider;
  props.rowProviderCtx = &frame;
  props.count = static_cast<uint16_t>(frame.rows.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.valueInset = ui::pick(8, 10);
  props.labelText = theme.bodyText;
  props.labelText.maxLines = frame.kind == Kind::Text || frame.kind == Kind::Detail ? 12 : 3;
  props.subtitleText = theme.smallText;
  props.subtitleText.maxLines = frame.kind == Kind::Detail || frame.kind == Kind::Json ? 4 : 2;
  props.valueText = theme.smallText;
  props.headerText = theme.smallText;
  if (frame.kind == Kind::Text || frame.kind == Kind::Detail) {
    // Read-only pages: no selection highlight or tap flash on paragraphs.
    fui::StyleSet styles = theme.listRow.unset() ? fui::defaultListRowStyles() : theme.listRow;
    styles.selected = styles.normal;
    styles.active = styles.normal;
    styles.focused = styles.normal;
    styles.explicitlySet = true;
    props.rowStyles = styles;
  }
  syncListViewport(screen, props);
  screen.list(props);
}

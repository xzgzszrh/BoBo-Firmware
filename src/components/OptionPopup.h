#pragma once
#include <I18n.h>
#include <bobo/input.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "GfxRenderer.h"
#include "MappedInputManager.h"
#include "activities/boboread/BoBoFlatUi.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"

// Modal option picker drawn over the current screen (no clear): a centred
// white card, all four corners round, a 2 px outline (the 2.6
// reader redesign's alert). The title is centred and heavy. Two looks:
//  - list, show(title, options, ...): one row per option, a hairline between
//    rows, a check mark at the current value; the button cursor is an inset
//    black capsule, shown on button boards and once buttons or a touch-down
//    moved it.
//  - message, showMessage() or show() with a headline: the wrapped text
//    centred, then the options as capsules, two side by side, otherwise one
//    per line; the cursor's capsule is solid black.
// Rows and capsules are touch-sized and shrink only when MAX_OPTIONS of them
// would not fit the screen; the card is as wide as its content needs, within
// kMinWidth and the screen less kScreenInset a side.
//
// Touch hit-testing is the SDK's InteractionBuffer: each render registers the
// card (a chrome guard) and every option's row or capsule on the render task,
// and handleInput routes touch snapshots against that table on the loop task,
// gated by the uiReady handshake (same pattern as UiListActivity). render()
// builds into InteractionBuffer's non-published generation
// (beginPublishCycle()) and publishes it only once every rect for the frame is
// in (publish()), so handleInput()'s routePublished()/publishedData() reads on
// the loop task always see a complete table, never one render is
// mid-rebuilding. uiReady closes when show() replaces the popup's data, then
// stays open across ordinary repaints after the first publication so a
// release cannot be dropped during a highlight repaint.
class OptionPopup {
 public:
  void show(StrId titleId, const StrId* optionIds, int optionCount, int currentIndex,
            std::function<void(int)> onSelect) {
    title = I18N.get(titleId);
    headline.clear();
    ownedStrings.resize(optionCount);
    for (int i = 0; i < optionCount; i++) {
      ownedStrings[i] = I18N.get(optionIds[i]);
    }
    activate(currentIndex, std::move(onSelect));
  }

  void show(const char* titleStr, const char* const* options, int optionCount, int currentIndex,
            std::function<void(int)> onSelect) {
    title = titleStr;
    headline.clear();
    ownedStrings.resize(optionCount);
    for (int i = 0; i < optionCount; i++) {
      ownedStrings[i] = options[i];
    }
    activate(currentIndex, std::move(onSelect));
  }

  // As above, plus a subject line inside the dialog (a book or event title).
  // It wraps to several lines under the caption; the dialog grows to fit.
  void show(const char* titleStr, const char* headlineStr, const char* const* options, int optionCount,
            int currentIndex, std::function<void(int)> onSelect) {
    show(titleStr, options, optionCount, currentIndex, std::move(onSelect));
    headline = headlineStr ? headlineStr : "";
  }

  // Message dialog: a wrapped body under the (optional) title, like the
  // Wi-Fi forget-network prompt. Pass an empty title for a message-only look.
  void showMessage(const char* titleStr, const char* messageStr, const char* const* options, int optionCount,
                   int currentIndex, std::function<void(int)> onSelect) {
    show(titleStr, options, optionCount, currentIndex, std::move(onSelect));
    message = messageStr ? messageStr : "";
  }

  void show(StrId titleId, const std::vector<std::string>& options, int currentIndex,
            std::function<void(int)> onSelect) {
    title = I18N.get(titleId);
    headline.clear();
    ownedStrings = options;
    activate(currentIndex, std::move(onSelect));
  }

  bool handleInput(MappedInputManager& input, const std::function<void()>& requestUpdate) {
    if (!active) return false;

    // Match the render cap: only the first MAX_OPTIONS rows exist on screen,
    // so button wrap-around must not select an invisible option.
    const int total = static_cast<int>(ownedStrings.size());
    const int count = total > MAX_OPTIONS ? MAX_OPTIONS : total;
    const freeink::ui::InputSnapshot snap = touchSnapshotFrom(input);
    if (snap.touchPressed || snap.touchReleased || snap.touchHeld) {
      // Interactions are registered on the render task; only route once the
      // first render after show() has populated the table (uiReady handshake).
      if (uiReady) {
        const freeink::ui::ActionEvent event = interactions.routePublished(snap);
        if (event && event.action == ACTION_OPTION) {
          // Tap released on an option: select it, fire, dismiss.
          selectedIndex = event.value;
          active = false;
          if (onSelectCallback) onSelectCallback(selectedIndex);
          haptic_feedback::touchAction();
          requestUpdate();
          return true;
        }
        if (event && event.action == ACTION_CHROME) {
          // Taps on the card outside the options (title, text, padding) keep the popup open.
          return true;
        }
        if (snap.touchReleased && snap.touchX >= 0) {
          // Tap released outside the dialog: dismiss without firing. Swipe-end
          // releases arrive with -1,-1 coords and fall through (no dismiss).
          active = false;
          haptic_feedback::touchAction();
          requestUpdate();
          return true;
        }
        if (snap.touchPressed) {
          // Touch-down on an option moves the highlight (route() latched the
          // hit as the active interaction; read it back, no re-hit-testing).
          const int16_t idx = interactions.activeIndex();
          if (idx >= 0) {
            const freeink::ui::Interaction& hit = interactions.publishedData()[idx];
            if (hit.action == ACTION_OPTION && selectedIndex != hit.value) {
              selectedIndex = hit.value;
              cursorShown = true;
              requestUpdate();
            }
          }
        }
      }
      return true;
    }

    if (input.wasPressed(MappedInputManager::Button::NavPrevious)) {
      selectedIndex = (selectedIndex - 1 + count) % count;
      cursorShown = true;
      requestUpdate();
      return true;
    } else if (input.wasPressed(MappedInputManager::Button::NavNext)) {
      selectedIndex = (selectedIndex + 1) % count;
      cursorShown = true;
      requestUpdate();
      return true;
    } else if (input.wasReleased(MappedInputManager::Button::Confirm)) {
      active = false;
      if (onSelectCallback) onSelectCallback(selectedIndex);
      requestUpdate();
      return true;
    } else if (input.wasReleased(MappedInputManager::Button::Back)) {
      active = false;
      requestUpdate();
      return true;
    }
    return true;
  }

  bool processRender(GfxRenderer& renderer, const MappedInputManager& input) const {
    if (!active) return false;
    const auto popupLabels = input.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, popupLabels.btn1, popupLabels.btn2, popupLabels.btn3, popupLabels.btn4);
    render(renderer);
    renderer.displayBuffer();
    return true;
  }

  void render(const GfxRenderer& renderer) const {
    if (!active) return;
    const Layout l = layout(renderer);
    draw(renderer, l);
    // Builds into the generation handleInput()'s routePublished()/
    // publishedData() aren't currently reading, so the loop task never sees
    // this table mid-rebuild; see InteractionBuffer::beginPublishCycle().
    // Card first, options after: route() scans newest-first, so an option
    // wins inside the card and the card absorbs the rest.
    interactions.beginPublishCycle();
    interactions.clear();
    addHit(::Rect{l.x, l.y, l.w, l.h}, ACTION_CHROME, 0);
    for (int i = 0; i < l.count; ++i) addHit(itemRect(l, i), ACTION_OPTION, i);
    // Atomically make this generation the one handleInput() reads.
    interactions.publish();
    uiReady = true;
  }

  bool isActive() const { return active; }

  // Close without firing the callback (the surface under the popup is going
  // away, e.g. its host screen closes from outside the popup's own input).
  void dismiss() {
    active = false;
    onSelectCallback = nullptr;
  }

 private:
  // The dialog has no scrolling, so options past MAX_OPTIONS are never shown;
  // a fixed cap keeps the interaction table small. +1 slot for the card guard.
  static constexpr int MAX_OPTIONS = 16;
  static constexpr size_t INTERACTION_CAPACITY = MAX_OPTIONS + 1;
  static constexpr freeink::ui::ActionId ACTION_OPTION = 1;
  static constexpr freeink::ui::ActionId ACTION_CHROME = 2;

  // Card geometry in S3 units (Plus x1.4): the 2.6 mockups' Plus pixels / 1.4.
  static constexpr int kScreenInset = ui::px(46);    // screen side -> the widest card
  static constexpr int kScreenMarginY = ui::px(16);  // screen top / bottom -> the tallest card
  static constexpr int kMinWidth = ui::px(280);
  static constexpr int kRadius = ui::px(26);
  static constexpr int kPad = ui::px(20);           // card side -> text, capsules, row labels and checks
  static constexpr int kPadTop = ui::px(28);        // card top -> title
  static constexpr int kPadBottom = ui::px(18);     // last capsule -> card bottom
  static constexpr int kListPadY = ui::px(8);       // list: last row -> card bottom (and top without a title)
  static constexpr int kTitleGap = ui::px(10);      // title -> message
  static constexpr int kTextGap = ui::px(20);       // message -> first capsule
  static constexpr int kListGap = ui::px(12);       // title -> first row
  static constexpr int kButtonGap = ui::px(10);     // between capsules
  static constexpr int kRowH = ui::px(52);          // list row (>= ui::chrome::kTouch)
  static constexpr int kTightPad = ui::px(6);       // shrunk row / capsule: above and below its label
  static constexpr int kCursorInsetX = ui::px(8);   // list row -> its cursor capsule
  static constexpr int kCursorInsetY = ui::px(4);
  static constexpr int kCheckHalf = ui::px(8);      // check mark: half its width
  static constexpr int kCheckGap = ui::px(12);      // label -> check mark
  static constexpr int kCheckStroke = ui::pick(2, 3);
  static constexpr int kTitleLines = 2;
  static constexpr int kTextLines = 6;
  static constexpr int kTitleFont = UI_12_FONT_ID;
  static constexpr int kTextFont = UI_10_FONT_ID;

  struct Layout {
    int x = 0, y = 0, w = 0, h = 0;  // the card
    int count = 0;                   // options on screen
    bool list = true;                // rows; false: capsules
    bool pair = false;               // two capsules side by side
    int titleY = 0, textY = 0;       // top of the first title / message line
    int itemsY = 0, itemH = 0;       // top of the first row or capsule, and its height
    std::vector<std::string> titleLines, textLines;
  };

  // Wraps `s` into `out` (at most maxLines in all); '\n' starts a new line.
  static void wrapLines(const GfxRenderer& r, const int font, const std::string& s, const int width,
                        const int maxLines, std::vector<std::string>& out) {
    size_t start = 0;
    while (start <= s.size() && static_cast<int>(out.size()) < maxLines) {
      const size_t end = std::min(s.find('\n', start), s.size());
      const auto lines = boboread::flat::wrap(r, font, s.substr(start, end - start), width,
                                              maxLines - static_cast<int>(out.size()));
      if (lines.empty() && end < s.size()) out.emplace_back();
      out.insert(out.end(), lines.begin(), lines.end());
      start = end + 1;
    }
  }

  Layout layout(const GfxRenderer& r) const {
    namespace flat = boboread::flat;
    Layout l;
    const int screenW = r.getScreenWidth();
    const int screenH = r.getScreenHeight();
    l.count = std::min(static_cast<int>(ownedStrings.size()), MAX_OPTIONS);
    const std::string& text = message.empty() ? headline : message;
    l.list = text.empty();

    // Width: what the content needs on one line, within kMinWidth and the screen less kScreenInset a side.
    const int maxW = screenW - 2 * kScreenInset;
    int labelW = 0;
    for (int i = 0; i < l.count; ++i) labelW = std::max(labelW, flat::textWidth(r, kTextFont, ownedStrings[i]));
    const int capsuleW = labelW + 4 * ui::chrome::kGrid;  // ui::chrome::pill's side room
    // Two capsules share a line while both labels fit.
    l.pair = !l.list && l.count == 2 && 2 * capsuleW + kButtonGap <= maxW - 2 * kPad;
    int need = std::max(flat::textWidth(r, kTitleFont, title) + 1, flat::textWidth(r, kTextFont, text));
    need = std::max(need, l.list ? labelW + kCheckGap + 2 * kCheckHalf
                                 : (l.pair ? 2 * capsuleW + kButtonGap : capsuleW));
    l.w = std::clamp(need + 2 * kPad, std::min(kMinWidth, maxW), maxW);

    const int innerW = l.w - 2 * kPad;
    if (!title.empty()) wrapLines(r, kTitleFont, title, innerW - 1, kTitleLines, l.titleLines);
    if (!l.list) wrapLines(r, kTextFont, text, innerW, kTextLines, l.textLines);

    // Heights from the card top.
    const int titleH = static_cast<int>(l.titleLines.size()) * r.getLineHeight(kTitleFont);
    const int textH = static_cast<int>(l.textLines.size()) * r.getLineHeight(kTextFont);
    int top = 0;
    int bottom = 0;
    int gaps = 0;
    l.titleY = kPadTop;
    if (l.list) {
      l.itemH = kRowH;
      top = titleH > 0 ? kPadTop + titleH + kListGap : kListPadY;
      bottom = kListPadY;
    } else {
      l.itemH = ui::chrome::kTouch;
      l.textY = kPadTop + titleH + (titleH > 0 && textH > 0 ? kTitleGap : 0);
      top = l.textY + textH + kTextGap;
      bottom = kPadBottom;
      gaps = l.pair ? 0 : (l.count - 1) * kButtonGap;
    }
    const int lines = l.pair ? 1 : l.count;
    // Too many options for the screen: shrink the rows / capsules, never below the label plus kTightPad.
    const int room = screenH - 2 * kScreenMarginY - top - bottom - gaps;
    if (lines > 0 && lines * l.itemH > room) {
      l.itemH = std::max(r.getLineHeight(kTextFont) + 2 * kTightPad, room / lines);
    }
    l.h = top + lines * l.itemH + gaps + bottom;

    l.x = (screenW - l.w) / 2;
    l.y = std::max(0, (screenH - l.h) / 2);
    l.titleY += l.y;
    l.textY += l.y;
    l.itemsY = l.y + top;
    return l;
  }

  // Option i's row or capsule; also its touch target.
  static ::Rect itemRect(const Layout& l, const int i) {
    if (l.list) return ::Rect{l.x, l.itemsY + i * l.itemH, l.w, l.itemH};
    const int innerW = l.w - 2 * kPad;
    if (l.pair) {
      const int half = (innerW - kButtonGap) / 2;
      return ::Rect{l.x + kPad + i * (innerW - half), l.itemsY, half, l.itemH};
    }
    return ::Rect{l.x + kPad, l.itemsY + i * (l.itemH + kButtonGap), innerW, l.itemH};
  }

  void draw(const GfxRenderer& r, const Layout& l) const {
    namespace flat = boboread::flat;
    namespace chrome = ui::chrome;
    r.fillRoundedRect(l.x, l.y, l.w, l.h, kRadius, Color::White);
    r.drawRoundedRect(l.x, l.y, l.w, l.h, chrome::kStroke, kRadius, true);

    int y = l.titleY;
    for (const auto& line : l.titleLines) {
      // Heavy: struck twice, 1 px apart.
      const int x = l.x + (l.w - flat::textWidth(r, kTitleFont, line) - 1) / 2;
      flat::drawText(r, kTitleFont, x, y, line);
      flat::drawText(r, kTitleFont, x + 1, y, line);
      y += r.getLineHeight(kTitleFont);
    }
    y = l.textY;
    for (const auto& line : l.textLines) {
      flat::drawText(r, kTextFont, l.x + (l.w - flat::textWidth(r, kTextFont, line)) / 2, y, line);
      y += r.getLineHeight(kTextFont);
    }

    if (!l.list) {
      for (int i = 0; i < l.count; ++i) {
        chrome::pill(r, itemRect(l, i), kTextFont, ownedStrings[i].c_str(), i == selectedIndex);
      }
      return;
    }
    const int cursor = (cursorShown || !bobo::input::boardHasTouch()) ? selectedIndex : -1;
    const int labelX = l.x + kPad;
    const int ruleW = l.x + l.w - chrome::kStroke - labelX;
    // Hairlines above every row, inset from the left; none next to the cursor.
    if (!l.titleLines.empty() && cursor != 0) chrome::rule(r, labelX, l.itemsY, ruleW);
    for (int i = 0; i < l.count; ++i) {
      const ::Rect row = itemRect(l, i);
      if (i > 0 && cursor != i && cursor != i - 1) chrome::rule(r, labelX, row.y, ruleW);
      const bool on = i == cursor;
      if (on) {
        chrome::fillCapsule(r, ::Rect{row.x + kCursorInsetX, row.y + kCursorInsetY, row.width - 2 * kCursorInsetX,
                                      row.height - 2 * kCursorInsetY});
      }
      const int checkX = row.x + row.width - kPad - kCheckHalf;  // its centre
      const int cy = row.y + row.height / 2;
      const std::string label =
          flat::truncate(r, kTextFont, ownedStrings[i], checkX - kCheckHalf - kCheckGap - labelX);
      flat::drawText(r, kTextFont, labelX, chrome::textTop(r, kTextFont, row.y, row.height), label, !on);
      if (i == currentValue) checkMark(r, checkX, cy, !on);
    }
  }

  // The Books kit's check glyph (boboread::flat::roundButton's Glyph::Check), centred on (cx, cy).
  static void checkMark(const GfxRenderer& r, const int cx, const int cy, const bool black) {
    const int h = kCheckHalf;
    for (int i = 0; i < kCheckStroke + 1; ++i) {
      r.drawLine(cx - h, cy + i - 1, cx - h / 3, cy + h * 2 / 3 + i - 1, black);
      r.drawLine(cx - h / 3, cy + h * 2 / 3 + i - 1, cx + h, cy - h * 2 / 3 + i - 1, black);
    }
  }

  void addHit(const ::Rect& rect, const freeink::ui::ActionId action, const int value) const {
    freeink::ui::Interaction hit;
    hit.rect = freeink::ui::makeRect(rect.x, rect.y, rect.width, rect.height);
    hit.action = action;
    hit.value = static_cast<int16_t>(value);
    hit.inputMask = freeink::ui::InputTouch;
    interactions.addInteraction(hit);
  }

  void activate(int currentIndex, std::function<void(int)> onSelect) {
    const int count = std::min<int>(ownedStrings.size(), MAX_OPTIONS);
    const bool valid = currentIndex >= 0 && currentIndex < count;
    selectedIndex = valid ? currentIndex : 0;
    currentValue = valid ? currentIndex : -1;
    cursorShown = false;
    onSelectCallback = std::move(onSelect);
    message.clear();
    uiReady = false;
    active = count > 0;
  }

  bool active = false;
  std::string title;
  std::string headline;
  std::string message;
  std::vector<std::string> ownedStrings;
  int selectedIndex = 0;
  int currentValue = -1;     // the list's check mark: the index show() was given (-1: out of range, none)
  bool cursorShown = false;  // list: buttons or a touch-down moved the cursor since show()
  std::function<void(int)> onSelectCallback;
  // Written by the render task (frame registration), routed by the loop task;
  // uiReady closes the rebuild window exactly like UiListActivity::uiReady.
  mutable freeink::ui::InteractionBuffer<INTERACTION_CAPACITY> interactions;
  mutable std::atomic<bool> uiReady{false};
};

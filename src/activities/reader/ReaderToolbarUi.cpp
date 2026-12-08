#include "ReaderToolbarUi.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <string>

#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"

namespace fui = freeink::ui;

namespace {
constexpr fui::ActionId ACTION_DISMISS = 1;  // tap on the page above the sheet
constexpr fui::ActionId ACTION_ROW = 6;      // panel list row, value = row index
constexpr fui::ActionId ACTION_LAST = ACTION_ROW;

constexpr int16_t kFrameW = ui::pick(1, 2);  // white sheets: their frame against the page
// The space a sheet keeps under its contents (the bottom bezel, a thumb's rest).
constexpr int16_t kSheetFoot = ui::pick(24, 30);
// Finger-sized panel rows on touch boards (the theme's rows are denser).
constexpr int16_t kTouchRowH = ui::pick(84, 104);
constexpr int16_t kRowToggle = ui::pick(28, 36);
// Bottom sheet height for the panels. ListNav fits whole rows in the remaining
// list area.
constexpr int kPanelHeightPercent = 72;
// Cap the sheet may grow to when rounding the list area up to a whole row.
constexpr int kPanelHeightMaxPercent = 82;
// Landscape has less vertical room; leave a narrow page strip for tap-to-dismiss.
constexpr int kLandscapePanelHeightPercent = 88;
// Furthest a sheet's white grows up past its edge to reach the top of the line
// it would cut (a line of the largest body sizes); beyond it the edge stays.
constexpr int16_t kSheetSnapMax = ui::pick(64, 80);

// The chrome's buttons in their cursor order (Tool values).
constexpr int kChromeTools[] = {ReaderToolbarUi::ToolBack, ReaderToolbarUi::ToolBookmark,
                                ReaderToolbarUi::ToolContents, ReaderToolbarUi::ToolText};
constexpr int kChromeToolCount = static_cast<int>(sizeof(kChromeTools) / sizeof(kChromeTools[0]));

int16_t s16(const int v) { return static_cast<int16_t>(v); }

// No SDK rule at the nominal edge: frame the final, possibly extended sheet.
fui::SheetProps flatSheet(const int16_t topPadding) {
  fui::SheetProps props;
  props.anchor = fui::SheetEdge::Bottom;
  props.dismissAction = ACTION_DISMISS;
  props.radius = 0;
  props.ruleWidth = 0;
  props.grabberWidth = 0;
  props.grabberHeight = 0;
  props.grabberInset = 0;
  props.grabberMargin = topPadding;
  return props;
}

fui::Paint solid(const bool black) { return fui::Paint::solid(black ? fui::Color::Black : fui::Color::White); }

// A sheet is always framed against the page (in the dark style the frame vanishes into it).
void frameSheet(fui::DrawTarget& target, fui::Rect rect) { target.stroke(rect, solid(true), kFrameW); }

// The dark style's sheet: black under white text. Fills the final, possibly
// extended sheet before its contents.
void darkenSheet(fui::DrawTarget& target, fui::Rect rect, const bool dark) {
  if (dark) target.fill(rect, solid(true));
}
}  // namespace

ReaderToolbarUi::ReaderToolbarUi(GfxRenderer& renderer) : UiAppHost(renderer), gfx_(renderer) {}

void ReaderToolbarUi::begin() {
  resetUi();
  pending_ = Routed{};
  nav_.reset();
  measureEdges_ = false;
  sheetTop_ = -1;
  sheetEdge_ = -1;
  chrome_.clear();
  chromeEdges_ = readerchrome::Edges{};
  chromeMode_ = false;
  for (fui::ActionId id = ACTION_DISMISS; id <= ACTION_LAST; ++id) {
    app.on(id, &ReaderToolbarUi::onAction, this);
  }
  app.setScreen(&ReaderToolbarUi::screenFn, this);
}

int ReaderToolbarUi::stepTool(const int tool, const int direction) {
  int slot = 0;
  for (int i = 0; i < kChromeToolCount; ++i) {
    if (kChromeTools[i] == tool) slot = i;
  }
  return kChromeTools[(slot + direction % kChromeToolCount + kChromeToolCount) % kChromeToolCount];
}

int ReaderToolbarUi::chromeFocus(const int tool) {
  for (int i = 0; i < kChromeToolCount; ++i)
    if (kChromeTools[i] == tool) return i;
  return -1;
}

void ReaderToolbarUi::render() {
  // Only the first pass sees the clean page; later ones paint over its sheet.
  measureEdges_ = model_.pageClean && !chromeMode_;
  renderUi();
  measureEdges_ = false;
  // Wrapped rows can fit fewer than the fixed-height estimate; the nav then
  // advances the viewport after layout and asks for a rebuild. Converges (top
  // only moves forward toward the selection); the bound is a backstop.
  for (int pass = 0; pass < 3 && !chromeMode_ && nav_.consumeRebuildNeeded(); ++pass) renderUi();
}

// The panels' bottom sheet (Screen::sheet puts its free edge `height` above
// the safe area's bottom). It cuts no text line: when a line crosses the edge,
// the page is wiped white from that line's top down to the sheet. Measured on
// the clean page only; while the panel repaints over itself the same edge is reused.
fui::Rect ReaderToolbarUi::openSheet(UiScreen& screen, const fui::SheetProps& props, const int16_t height) {
  const int width = gfx_.getScreenWidth();
  const int screenH = gfx_.getScreenHeight();
  const int top = std::min<int>(screenH, screen.frame().safeRect().bottom()) - height;
  if (measureEdges_) {
    measureEdges_ = false;
    sheetTop_ = top;
    sheetEdge_ = top;
    const auto ink = [&](const int y) { return gfx_.rowHasInk(y, 0, width); };
    if (top > 0 && top < screenH && ink(top - 1) && ink(top)) {
      int y = top - 1;  // up to the first row of the line crossing the edge
      while (y > 0 && top - y < kSheetSnapMax && ink(y - 1)) --y;
      if (y > 0 && !ink(y - 1)) sheetEdge_ = y;  // a gap above it; else (a picture, a huge line) leave the edge
    }
  }
  screen.sheet(props, height);
  const int edge = std::max(0, (sheetTop_ == top && sheetEdge_ >= 0) ? sheetEdge_ : top);
  if (edge < top) screen.target().fill(fui::Rect{0, s16(edge), s16(width), s16(top - edge)}, solid(false));
  return {0, s16(edge), s16(width), s16(screenH - edge)};
}

// The Books chrome's targets as the reader's events. Taps commit on release; the
// progress track takes the release point as a position along the book.
ReaderToolbarUi::Routed ReaderToolbarUi::routeChrome(const fui::InputSnapshot& snap) {
  Routed out;
  out.routed = true;
  out.x = snap.touchX;
  out.y = snap.touchY;
  if (!snap.touchReleased && !snap.longPress) return out;
  const int i = chrome_.at(snap.touchX, snap.touchY);
  if (i < 0) return out;
  const readerchrome::Target& t = chrome_.t[i];
  out.hold = snap.longPress;
  using readerchrome::Hit;
  switch (t.hit) {
    case Hit::Page:
      out.event = Event::Dismiss;
      break;
    case Hit::Close:
      out.event = Event::Tool;
      out.value = ToolBack;
      break;
    case Hit::Bookmark:
      out.event = Event::Top;
      out.value = TopBookmark;
      break;
    case Hit::Contents:
      out.event = Event::Tool;
      out.value = ToolContents;
      break;
    case Hit::More:  // Aa: 主题与设置 (its 更多 opens the 更多 card)
      out.event = Event::Tool;
      out.value = ToolText;
      break;
    case Hit::Track:
      out.event = Event::Scrub;
      out.permille = readerchrome::Targets::permille(t.box, snap.touchX);
      break;
    default:
      out.event = Event::Chrome;
      out.value = static_cast<int>(t.hit);
      out.index = t.index;
      out.permille = readerchrome::Targets::permille(t.box, snap.touchX);
      break;
  }
  return out;
}

ReaderToolbarUi::Routed ReaderToolbarUi::route(const MappedInputManager& input) {
  pending_ = Routed{};
  // The reader's own cards take holds (a 自定义 slot opens for editing, a bookmark row opens its menu).
  const auto touch = routeTouch(input, /*withLongPress=*/chromeMode_, /*routeHeld=*/true);
  if (chromeMode_) {
    pending_ = touch.routed ? routeChrome(touch.snap) : Routed{};
    return pending_;
  }
  pending_.routed = touch.routed;
  pending_.x = touch.snap.touchX;
  pending_.y = touch.snap.touchY;
  return pending_;
}

void ReaderToolbarUi::onAction(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<ReaderToolbarUi*>(user);
  Routed& out = self->pending_;
  out.value = event.value;
  out.permille = event.dragPermille;
  if (event.action >= ACTION_DISMISS && event.action <= ACTION_LAST) out.event = static_cast<Event>(event.action);
  // A handled action repaints through the reader's own fast path, not through
  // app.invalidate(): the page underneath is the reader's to draw.
  self->app.clearTapFlash();
}

void ReaderToolbarUi::screenFn(UiScreen& screen, void* user) {
  auto* self = static_cast<ReaderToolbarUi*>(user);
  if (self->chromeMode_) return;  // the reader drew the chrome; an empty table keeps touch routing open
  self->buildPanel(screen);
}

// 目录 and the ⋯ action sheet: a white bottom sheet, its title, and a paged list.
void ReaderToolbarUi::buildPanel(UiScreen& screen) {
  const auto& tokens = screen.theme();
  const fui::Rect safe = screen.frame().safeRect();

  // Tapping the page above the sheet steps back to the chrome.
  const fui::SheetProps sheetProps = flatSheet(tokens.spaceMd);

  // Size the sheet to an exact number of list rows instead of a fixed screen
  // share: chrome = everything in the sheet that is not the list; the row
  // count starts from the target share, grows one row when that still fits
  // the cap, and shrinks to the item count when the list is shorter.
  const int16_t titleH = screen.target().lineHeight(tokens.titleText.font);
  const int16_t rowH = model_.denseRows ? static_cast<int16_t>(UITheme::getInstance().getMetrics().listRowHeight)
                                        : std::max<int16_t>(kTouchRowH, tokens.rowHeight);
  const int16_t rowGap = model_.denseRows ? tokens.listRowGap : std::max(tokens.listRowGap, tokens.listTouchRowGap);
  const int16_t rowStride = static_cast<int16_t>(rowH + rowGap);
  const int16_t grabberBand =
      static_cast<int16_t>(sheetProps.grabberMargin + sheetProps.grabberHeight + sheetProps.grabberInset);
  const int16_t chrome = static_cast<int16_t>(grabberBand + titleH + tokens.spaceMd + tokens.spaceSm + kSheetFoot);
  const bool landscape = safe.width > safe.height;
  const int16_t target =
      static_cast<int16_t>((safe.height * (landscape ? kLandscapePanelHeightPercent : kPanelHeightPercent)) / 100);
  const int16_t cap =
      static_cast<int16_t>((safe.height * (landscape ? kLandscapePanelHeightPercent : kPanelHeightMaxPercent)) / 100);
  int sheetRows = (target - chrome + rowGap) / rowStride;
  if (static_cast<int16_t>(chrome + (sheetRows + 1) * rowStride - rowGap) <= cap) ++sheetRows;
  if (model_.itemCount > 0 && sheetRows > model_.itemCount) sheetRows = model_.itemCount;
  if (sheetRows < 1) sheetRows = 1;
  const auto sheet = openSheet(screen, sheetProps, static_cast<int16_t>(chrome + sheetRows * rowStride - rowGap));
  darkenSheet(screen.target(), sheet, model_.dark);
  const fui::Color fore = model_.dark ? fui::Color::White : fui::Color::Black;

  // Title line: panel name left, page position right when the list spans pages.
  {
    fui::TextStyle titleStyle = tokens.titleText;
    titleStyle.bold = true;
    titleStyle.color = fore;
    const fui::Rect line =
        screen.takeTop(titleH, tokens.spaceMd).inset(fui::Insets{0, tokens.spaceLg, 0, tokens.spaceLg});
    screen.target().text(line, model_.panelTitle, titleStyle);
    pageIndicatorRect_ = line;  // filled in below once the viewport is known
  }

  // The foot under the list (the bezel, a thumb's rest); the list takes what is left.
  screen.takeBottom(kSheetFoot);
  screen.spacer(tokens.spaceSm, fui::LayoutAnchor::Bottom);

  listProps_.count = static_cast<uint16_t>(std::max(0, model_.itemCount));
  listProps_.action = ACTION_ROW;
  listProps_.inputMask = fui::InputTouch;  // physical buttons stay with the reader
  listProps_.rowHeight = rowH;
  listProps_.rowGap = rowGap;
  listProps_.toggleCheckbox = true;
  listProps_.toggleWidth = kRowToggle;
  listProps_.toggleHeight = kRowToggle;
  // The label column starts flush with the panel title; body-size text.
  listProps_.labelText = tokens.titleText;
  listProps_.valueText = tokens.bodyText;
  listProps_.sidePadding = 0;
  listProps_.rowInset = tokens.spaceLg;
  if (model_.dark) {
    fui::StyleSet rows;
    rows.explicitlySet = true;
    rows.normal.foreground = fui::Paint::solid(fui::Color::White);
    rows.selected.background = fui::Paint::solid(fui::Color::White);
    rows.selected.foreground = fui::Paint::solid(fui::Color::Black);
    rows.focused = rows.selected;
    rows.active = rows.selected;
    rows.disabled.foreground = fui::Paint::dither(fui::Color::LightGray);
    listProps_.rowStyles = rows;
    listProps_.markerPaint = solid(false);
    listProps_.headerText = tokens.smallText;
    listProps_.headerText.color = fui::Color::White;
    listProps_.separatorPaint = fui::invertedPaint(tokens.listSeparator);
  } else {
    listProps_.rowStyles = fui::StyleSet{};
    listProps_.markerPaint = solid(true);
    listProps_.headerText = fui::TextStyle{};
    listProps_.separatorPaint = tokens.listSeparator;
  }
  const fui::Rect listRect = screen.body();
  const int count = std::max(0, model_.itemCount);
  // The nav owns selection + viewport. A shown cursor re-follows into view on
  // every build; a hidden one (-1, touch) leaves the viewport where scrolling put it.
  nav_.selected = std::clamp(model_.selectedIndex, -1, count - 1);
  nav_.followOnBuild = nav_.selected >= 0;
  nav_.followPending = false;
  nav_.syncToProps(listRect, listProps_.rowHeight, rowGap, count, listProps_);

  // Materialise only the visible window of rows.
  const int windowCount = std::min({nav_.visibleRows, count - nav_.top, kMaxWindow});
  for (int i = 0; i < windowCount; ++i) {
    const int index = nav_.top + i;
    windowLabels_[i] = model_.rowText ? model_.rowText(index) : std::string();
    windowValues_[i] = model_.rowValue ? model_.rowValue(index) : std::string();
    fui::ListItem item;
    item.label = windowLabels_[i].c_str();
    item.value = windowValues_[i].empty() ? nullptr : windowValues_[i].c_str();
    if (model_.rowCheckbox) model_.rowCheckbox(model_.rowCheckboxContext, index, item);
    item.actionValue = static_cast<int16_t>(index);
    windowItems_[i] = item;
  }
  listProps_.items = windowItems_;
  listProps_.itemsWindowFirst = static_cast<uint16_t>(nav_.top);
  listProps_.itemsWindowCount = static_cast<uint16_t>(std::max(0, windowCount));
  listProps_.valueText = tokens.bodyText;
  listProps_.valueText.bold = true;
  if (count > 0) {
    screen.list(listProps_);
  }

  const int pageRows = nav_.pageRows();
  const int totalPages = pageRows > 0 ? (count + pageRows - 1) / pageRows : 0;
  if (totalPages > 1) {
    char buf[16];
    // The viewport stops at count - pageRows so the last page stays full; a
    // partly-advanced top is already the next page (7 rows, 5 per page: top 2 is page 2/2).
    const int page = std::min(totalPages, (nav_.top + pageRows - 1) / pageRows + 1);
    snprintf(buf, sizeof(buf), "%d/%d", page, totalPages);
    fui::TextStyle pageStyle = tokens.smallText;
    pageStyle.align = fui::TextAlign::Right;
    pageStyle.color = fore;
    screen.target().text(pageIndicatorRect_, buf, pageStyle);
  }
  frameSheet(screen.target(), sheet);
}

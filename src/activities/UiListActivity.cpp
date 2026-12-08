#include "UiListActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <bobo/log.h>
#include <cstdint>

#include <algorithm>
#include <cstring>

#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "components/UiChrome.h"
#include "fontIds.h"

namespace fui = freeink::ui;

namespace {
// Value of a navList row that opens a page: empty, so nothing is drawn, but
// non-null, so the list still reserves the value slot beside the title.
constexpr char kChevronSlot[] = "";
}  // namespace

UiListActivity::UiListActivity(const char* name, GfxRenderer& renderer, MappedInputManager& mappedInput,
                               const bool wantsTouchLongPress)
    : Activity(name, renderer, mappedInput), UiAppHost(renderer), wantsTouchLongPress(wantsTouchLongPress) {}

void UiListActivity::onEnter() {
  Activity::onEnter();
  activeNav().reset();
  resetUi();
  app.on(ACTION_ROW, &UiListActivity::rowActionTrampoline, this);
  app.setScreen(&UiListActivity::screenTrampoline, this);
  requestUpdate();
}

void UiListActivity::screenTrampoline(UiScreen& screen, void* user) {
  static_cast<UiListActivity*>(user)->buildScreen(screen);
}

void UiListActivity::rowActionTrampoline(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<UiListActivity*>(user);
  if (event.value < 0 || event.value >= self->listCount()) return;
  self->onRowAction(event);
}

void UiListActivity::onRowAction(const fui::ActionEvent& event) {
  activeNav().selected = event.value;
  if (event.longPress) {
    onRowLongPress(event.value);
    return;
  }
  activateIndex(event.value);
}

bool UiListActivity::handleButtons() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    onBackButton();
    return true;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    const int selected = activeNav().selected;
    if (selected >= 0 && selected < listCount()) activateIndex(selected);
    return true;
  }
  return false;
}

bool UiListActivity::routeListTouch() {
  // Touch goes through the FreeInkApp: render() registered the row hit rects;
  // route the snapshot and let the action trampoline dispatch.
  const auto route = UiAppHost::routeTouch(mappedInput, wantsTouchLongPress);
  // No pressed-state repaint: the render it triggers would drop a slow tap's
  // release inside the uiReady window (tap-to-activate needed two taps), and
  // it costs a second e-ink refresh per tap.
  if (route.routed && app.invalidated()) requestUpdate();
  return static_cast<bool>(route);  // dispatched to the action handler
}

void UiListActivity::moveSelectionTo(const int index) {
  activeNav().requestSelection(index);
  requestUpdate();
}

void UiListActivity::loop() {
  if (handleCustomInput()) return;
  if (handleButtons()) return;
  if (routeListTouch()) return;

  // Swipes scroll the viewport; the selection stays put (it may scroll
  // off-screen) and button navigation pulls the view back to it.
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
    auto& n = activeNav();
    const int delta = swipe == MappedInputManager::SwipeDir::Up ? n.inputPageRows() : -n.inputPageRows();
    LOG_DBG("LIST", "%s swipe delta=%d count=%d", name.c_str(), delta, listCount());
    n.requestScroll(delta);
    requestUpdate();
    return;
  }

  navigateButtons();
}

void UiListActivity::navigateButtons() {
  buttonNavigator.onNextPress(
      [this] { moveSelectionTo(ButtonNavigator::nextIndex(activeNav().selected, listCount())); });
  buttonNavigator.onPreviousPress(
      [this] { moveSelectionTo(ButtonNavigator::previousIndex(activeNav().selected, listCount())); });
  // Page by the rows the last build actually drew (pageRows), not the
  // fixed-height visibleRows estimate: with wrapped labels the estimate
  // overshoots and rows between pages would never be shown. The measurement
  // can be one build old while a refresh is in flight; the next layout's
  // feedback corrects the viewport.
  buttonNavigator.onNextContinuous([this] {
    const auto& n = activeNav();
    moveSelectionTo(ButtonNavigator::nextPageIndex(n.selected, listCount(), n.inputPageRows()));
  });
  buttonNavigator.onPreviousContinuous([this] {
    const auto& n = activeNav();
    moveSelectionTo(ButtonNavigator::previousPageIndex(n.selected, listCount(), n.inputPageRows()));
  });
}

void UiListActivity::syncListViewport(UiScreen& screen, fui::ListProps& props, const int selectionOffset) {
  applyThemeListToggles(props);
  // Braun pages end on a whole row (no clipped preview of the next one) and
  // swap the SDK's full-height track for a short thumb drawn after the build.
  const bool braun = ui::chrome::braun();
  props.partialTrailingRow = !braun;
  if (braun) {
    props.scrollIndicator = false;
    listRect_ = screen.body();
    listChrome_ = true;
  }
  auto& n = activeNav();
  const int prevTop = n.top;
  const bool trusted = n.trusts(listCount());
  const int drawn = n.drawnRows;

  screen.syncListViewport(n, props, listCount(), selectionOffset);

  // When the selection is already visible in the current viewport (based on
  // the measured drawnRows rather than the unweighted visibleRows estimate),
  // keep selection-follow anchored instead of jumping to top. Explicit swipe
  // scrolling clears followPending and must retain its new viewport.
  if (n.followPending && trusted && drawn > 0) {
    const int sel = props.selectedIndex;
    if (sel >= prevTop && sel < prevTop + drawn) {
      n.top = prevTop;
      props.topIndex = static_cast<uint16_t>(prevTop);
    }
  }
}

void UiListActivity::chevronRowProvider(void* ctx, const uint16_t index, fui::ListItem& item) {
  item = static_cast<UiListActivity*>(ctx)->chevronItems_[index];
  if (item.value && strcmp(item.value, ">") == 0) item.value = kChevronSlot;
}

void UiListActivity::navList(UiScreen& screen, fui::ListProps& props) {
  namespace chrome = ui::chrome;
  if (!chrome::braun() || !props.items || props.rowProvider || props.itemsWindowFirst != 0 ||
      props.itemsWindowCount != 0 || props.count == 0) {
    screen.list(props);
    return;
  }
  // Air above and below the card; the list lays out in what remains.
  screen.takeTop(chrome::kGrid, 0);
  screen.takeBottom(chrome::kGrid, 0);
  const fui::Rect rect = screen.body();
  listRect_ = rect;
  listChrome_ = true;

  // Rows that open a page keep an empty value (it still reserves the value
  // slot, so the title never runs under the chevron).
  chevronItems_ = props.items;
  props.rowProvider = &UiListActivity::chevronRowProvider;
  props.rowProviderCtx = this;

  // Lay the visible rows out the way list() will, to size the card and place
  // the chevrons.
  const int rowInset = std::max<int>(0, props.rowInset);
  const int rowGap = std::max<int>(0, props.rowGap);
  const int sidePad = props.sidePadding < 0 ? 8 : props.sidePadding;
  const int rowX = rect.x + rowInset;
  const int rowW = rect.width - rowInset * 2;
  const int bottom = rect.y + rect.height;
  const int chevronRight = rowX + rowW - sidePad - props.valueInset;
  // A subtitle reaching into the chevron's column moves the chevron up to the
  // title line.
  const int subtitleRoom = rowW - sidePad * 2 - props.valueInset - chrome::kChevronWidth - chrome::kGrid;
  int y = rect.y;
  int rowsBottom = rect.y;
  chevronCount_ = 0;
  for (uint16_t i = std::min<uint16_t>(props.topIndex, props.count - 1); i < props.count && y < bottom; ++i) {
    fui::ListItem item;
    chevronRowProvider(this, i, item);
    if (item.isHeader || (item.sectionHeading && item.sectionHeading[0])) break;
    const auto layout =
        fui::measureListRow(screen.target(), screen.frame().assets(), static_cast<int16_t>(rowW), props, item);
    if (y + layout.height > bottom) break;
    if (item.value == kChevronSlot && chevronCount_ < MAX_CHEVRONS) {
      int centerY = y + layout.height / 2;
      if (item.subtitle &&
          screen.target().measureText(props.subtitleText.font, item.subtitle, props.subtitleText).width >
              subtitleRoom) {
        centerY = y + (layout.height - layout.labelHeight - layout.subtitleHeight) / 2 + layout.labelHeight / 2;
      }
      chevrons_[chevronCount_++] = ChevronMark{static_cast<int16_t>(chevronRight), static_cast<int16_t>(centerY)};
    }
    rowsBottom = y + layout.height;
    y += layout.height + rowGap;
  }
  if (rowsBottom > rect.y) {
    const int pad = chrome::kGrid;
    chrome::card(renderer, Rect{rowX - pad, rect.y - pad / 2, rowW + pad * 2, rowsBottom - rect.y + pad});
  }
  screen.list(props);
}

void UiListActivity::drawListChrome() {
  namespace chrome = ui::chrome;
  if (!listChrome_) return;
  for (int i = 0; i < chevronCount_; ++i) chrome::chevron(renderer, chevrons_[i].rightX, chevrons_[i].centerY);
  // Short rounded thumb on the right margin, only while the list scrolls.
  const auto& n = activeNav();
  const int count = listCount();
  const int shown = n.drawnRows;
  if (count <= 0 || shown <= 0 || (n.top <= 0 && shown >= count)) return;
  const int trackH = listRect_.height;
  const int thumbW = chrome::kHairline * 2;
  const int thumbH = std::min(trackH, std::max(chrome::kTouch / 2, trackH * shown / count));
  const int range = std::max(1, count - shown);
  const int thumbY = listRect_.y + (trackH - thumbH) * std::min(n.top, range) / range;
  const int thumbX = listRect_.x + listRect_.width - chrome::kGrid / 2 - thumbW;
  chrome::fillCapsule(renderer, Rect{thumbX, thumbY, thumbW, thumbH});
}

void UiListActivity::drawChrome() {
  const char* title = headerTitle();
  if (!title) return;
  const auto& metrics = UITheme::getInstance().getMetrics();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.headerHeight}, title);
}

void UiListActivity::drawFooter() {
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void UiListActivity::render(RenderLock&&) {
  const auto build = [this] {
    renderer.clearScreen();
    drawChrome();
    listChrome_ = false;
    chevronCount_ = 0;
    renderUi();
  };
  build();
  // Wrapped labels grow rows, so fewer rows can fit than the fixed-height
  // estimate ListNav plans with. list() reports the real layout back
  // (ListNav::onListRendered); when the selection landed past the drawn rows
  // the nav advanced the viewport and asked for another build. Bounded: top
  // strictly advances toward the selection each pass.
  for (int pass = 0; activeNav().consumeRebuildNeeded() && pass < 2; ++pass) build();
  drawListChrome();
  drawFooter();
  renderer.displayBuffer();
}

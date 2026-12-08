#include "AiAbilitiesActivity.h"

#include <GfxRenderer.h>
#include <HalFrontlight.h>
#include <I18n.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <utility>

#include "apps/AppLauncher.h"
#include "apps/AppRegistry.h"
#include "apps/CloudApps.h"
#include "components/BraunKeys.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"

namespace aiabilities {

std::vector<App> apps() {
  std::vector<App> out;
  const apps::cloud::SnapshotPtr snapshot = apps::cloud::cached();
  for (const apps::AppInfo& info : apps::registry().list()) {
    if (!info.installed() || !info.hasMcp) continue;
    App app;
    app.id = info.id;
    app.name = info.label();
    app.hasIcon = info.hasIcon;
    const apps::cloud::Connection* conn = snapshot ? snapshot->forApp(info.id) : nullptr;
    if (!snapshot) {
      app.known = false;
      app.line = tr(STR_AIAB_UNKNOWN);
    } else if (conn && conn->status == apps::cloud::Status::Ready) {
      app.ready = true;
      app.line = info.description.empty() ? std::string(tr(STR_AIAB_APP_LINE)) : info.description;
    } else {
      app.line = apps::cloud::statusText(conn ? conn->status : apps::cloud::Status::Missing);
    }
    out.push_back(std::move(app));
  }
  std::stable_partition(out.begin(), out.end(), [](const App& a) { return a.ready; });
  return out;
}

std::string summary(const std::vector<App>& apps) {
  if (apps.empty()) return tr(STR_SET4_APPS_NONE);
  const auto ready = std::count_if(apps.begin(), apps.end(), [](const App& a) { return a.ready; });
  if (ready == 0) return tr(STR_AIAB_PENDING);
  char line[32];
  snprintf(line, sizeof(line), tr(STR_SET4_APPS_FMT), static_cast<int>(ready));
  return line;
}

const char* deviceLine() {
  // The device tools adjust the front light only where there is one.
  return Frontlight.present() ? tr(STR_AIAB_DEVICE_LINE) : tr(STR_AIAB_DEVICE_LINE_NO_LIGHT);
}

}  // namespace aiabilities

namespace {

namespace chrome = ui::chrome;

// Sizes on the S3; the Plus is ~1.25x.
constexpr int kTopGap = ui::pick(14, 18);
constexpr int kIntroGap = ui::pick(4, 5);
constexpr int kSectionGap = ui::pick(20, 26);
constexpr int kLabelGap = ui::pick(7, 9);
// Rows: an app key, its name over one line of what it does.
constexpr int kRowH = ui::pick(64, 84);
constexpr int kDisc = ui::pick(48, 64);
constexpr int kInset = ui::pick(16, 20);
constexpr int kDiscGap = ui::pick(12, 15);
constexpr int kLineGap = ui::pick(2, 3);
constexpr int kPillH = ui::pick(32, 40);
constexpr int kStoreGap = ui::pick(28, 35);
constexpr int kStoreH = ui::pick(44, 56);
constexpr int kStoreMinW = ui::pick(216, 270);
constexpr int kDotsH = ui::pick(24, 30);
// Button cursor on the store pill: a ring this far outside it.
constexpr int kRingGap = ui::pick(3, 4);

}  // namespace

void AiAbilitiesActivity::onEnter() {
  Activity::onEnter();
  {
    RenderLock stateLock;
    page_ = 0;
    selected_ = -1;
    load();
    layout();
  }
  requestUpdate();
}

void AiAbilitiesActivity::onExit() {
  ready_.clear();
  pending_.clear();
  pages_.clear();
  Activity::onExit();
}

void AiAbilitiesActivity::load() {
  ready_.clear();
  pending_.clear();
  for (aiabilities::App& app : aiabilities::apps()) {
    Row row;
    if (app.hasIcon) appicon::loadIcon(app.id, kDisc, row.icon);
    const bool ready = app.ready;
    row.app = std::move(app);
    (ready ? ready_ : pending_).push_back(std::move(row));
  }
  Row device;
  device.app.name = tr(STR_AIAB_DEVICE);
  device.app.line = aiabilities::deviceLine();
  device.app.ready = true;
  ready_.push_back(std::move(device));
  if (selected_ >= targetCount()) selected_ = targetCount() - 1;
}

int AiAbilitiesActivity::contentTop() const {
  const auto& m = UITheme::getInstance().getMetrics();
  return m.topPadding + m.headerHeight;
}

int AiAbilitiesActivity::contentBottom() const {
  const auto& m = UITheme::getInstance().getMetrics();
  return renderer.getScreenHeight() - m.buttonHintsHeight - kDotsH;
}

int AiAbilitiesActivity::blockHeight(const Block::Kind kind) const {
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  switch (kind) {
    case Block::Kind::Intro:
      return renderer.getLineHeight(UI_10_FONT_ID) + kIntroGap + smallH;
    case Block::Kind::ReadyLabel:
    case Block::Kind::PendingLabel:
      return smallH + kLabelGap;
    case Block::Kind::ReadyRow:
    case Block::Kind::PendingRow:
      return kRowH;
    case Block::Kind::Store:
      return kStoreH;
  }
  return 0;
}

// The intro, 已接通 and its rows, 待接通 and its rows, the store pill, split
// into pages; a label keeps its first row with it.
void AiAbilitiesActivity::layout() {
  using Kind = Block::Kind;
  std::vector<Block> blocks;
  blocks.reserve(ready_.size() + pending_.size() + 4);
  blocks.push_back({Kind::Intro, 0, 0});
  blocks.push_back({Kind::ReadyLabel, 0, 0});
  for (size_t i = 0; i < ready_.size(); ++i) blocks.push_back({Kind::ReadyRow, static_cast<int>(i), 0});
  if (!pending_.empty()) {
    blocks.push_back({Kind::PendingLabel, 0, 0});
    for (size_t i = 0; i < pending_.size(); ++i) blocks.push_back({Kind::PendingRow, static_cast<int>(i), 0});
  }
  blocks.push_back({Kind::Store, 0, 0});

  // Air above a block, none at the top of a page.
  const auto air = [](const Kind kind) {
    if (kind == Kind::ReadyLabel || kind == Kind::PendingLabel) return kSectionGap;
    return kind == Kind::Store ? kStoreGap : 0;
  };
  pages_.clear();
  const int top = contentTop() + kTopGap;
  const int bottom = contentBottom();
  std::vector<Block> page;
  int y = top;
  for (size_t i = 0; i < blocks.size(); ++i) {
    Block b = blocks[i];
    const bool label = b.kind == Kind::ReadyLabel || b.kind == Kind::PendingLabel;
    const int need = air(b.kind) + blockHeight(b.kind) + (label ? blockHeight(blocks[i + 1].kind) : 0);
    if (!page.empty() && y + need > bottom) {
      pages_.push_back(std::move(page));
      page.clear();
      y = top;
    }
    if (!page.empty()) y += air(b.kind);
    b.y = y;
    y += blockHeight(b.kind);
    page.push_back(b);
  }
  if (!page.empty()) pages_.push_back(std::move(page));
  page_ = std::clamp(page_, 0, std::max(0, static_cast<int>(pages_.size()) - 1));
}

int AiAbilitiesActivity::pageOfTarget(const int target) const {
  const bool store = target >= static_cast<int>(pending_.size());
  for (size_t p = 0; p < pages_.size(); ++p)
    for (const Block& b : pages_[p])
      if ((store && b.kind == Block::Kind::Store) || (!store && b.kind == Block::Kind::PendingRow && b.index == target))
        return static_cast<int>(p);
  return page_;
}

int AiAbilitiesActivity::targetAt(const int x, const int y) const {
  if (page_ >= static_cast<int>(pages_.size())) return -1;
  const int w = renderer.getScreenWidth();
  for (const Block& b : pages_[page_]) {
    if (b.kind == Block::Kind::PendingRow && y >= b.y && y < b.y + kRowH) return b.index;
    if (b.kind == Block::Kind::Store) {
      // The pill, a little taller than drawn so it is a full touch target.
      const int pad = std::max(0, (chrome::kTouch - kStoreH) / 2) + kRingGap;
      if (y >= b.y - pad && y < b.y + kStoreH + pad && x >= 0 && x < w) return targetCount() - 1;
    }
  }
  return -1;
}

void AiAbilitiesActivity::activate(const int target) {
  if (target < 0 || target >= targetCount()) return;
  selected_ = target;
  open(target < static_cast<int>(pending_.size()) ? pending_[target].app.id : std::string("store"));
}

// The app's own page: a cloud app shows what to set up and refreshes the
// connection list, which this page then reads again.
void AiAbilitiesActivity::open(const std::string& appId) {
  const apps::AppInfo* app = apps::registry().find(appId);
  if (!app) return;
  auto page = apps::makeAppActivity(*app, renderer, mappedInput);
  if (!page) return;
  startActivityForResult(std::move(page), [this](const ActivityResult&) {
    RenderLock stateLock;  // result handlers run unlocked; render() reads the rows
    apps::registry().invalidate();  // the store may have installed or removed apps
    load();
    layout();
  });
}

void AiAbilitiesActivity::showPage(const int page) {
  if (page < 0 || page >= static_cast<int>(pages_.size()) || page == page_) return;
  page_ = page;
  requestUpdate();
}

void AiAbilitiesActivity::loop() {
  RenderLock stateLock;  // render() reads the rows and pages
  int x = 0, y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    activate(targetAt(x, y));
    return;
  }
  switch (mappedInput.wasSwipe()) {
    case MappedInputManager::SwipeDir::Up:
    case MappedInputManager::SwipeDir::Left:
      showPage(page_ + 1);
      return;
    case MappedInputManager::SwipeDir::Down:
    case MappedInputManager::SwipeDir::Right:
      showPage(page_ - 1);
      return;
    default:
      break;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activate(selected_);
    return;
  }
  navigator_.onNext([this] {
    selected_ = selected_ < 0 ? 0 : (selected_ + 1) % targetCount();
    page_ = pageOfTarget(selected_);
    requestUpdate();
  });
  navigator_.onPrevious([this] {
    selected_ = selected_ <= 0 ? targetCount() - 1 : selected_ - 1;
    page_ = pageOfTarget(selected_);
    requestUpdate();
  });
}

// An app key, the name over one line, and for a pending app the pill that
// opens it (black under the button cursor).
void AiAbilitiesActivity::drawRow(const Row& row, const int y, const bool pending, const bool focused) const {
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  const int right = renderer.getScreenWidth() - side;
  const int cx = side + kInset + kDisc / 2;
  const int cy = y + kRowH / 2;
  if (row.app.id.empty()) {
    ui::keys::Face gear;
    gear.glyph = ui::keys::Glyph::System;
    ui::keys::roundKey(renderer, cx, cy, kDisc, gear, false);
  } else {
    appicon::drawDisc(renderer, row.app.name.c_str(), nullptr, row.icon.bits.empty() ? nullptr : &row.icon, cx, cy,
                      kDisc, false);
  }

  const int textX = side + kInset + kDisc + kDiscGap;
  int textRight = right - kInset;
  if (pending) {
    const char* label = row.app.known ? tr(STR_AIAB_FIX) : tr(STR_OPEN);
    const int pillW = chrome::pillWidth(renderer, SMALL_FONT_ID, label);
    const Rect pill{textRight - pillW, cy - kPillH / 2, pillW, kPillH};
    chrome::pill(renderer, pill, SMALL_FONT_ID, label, focused);
    textRight = pill.x - chrome::kGrid;
  }
  const int bodyH = renderer.getLineHeight(UI_10_FONT_ID);
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int nameY = y + (kRowH - (bodyH + kLineGap + smallH)) / 2;
  const int textW = std::max(0, textRight - textX);
  renderer.drawText(UI_10_FONT_ID, textX, nameY,
                    renderer.truncatedText(UI_10_FONT_ID, row.app.name.c_str(), textW).c_str());
  renderer.drawText(SMALL_FONT_ID, textX, nameY + bodyH + kLineGap,
                    renderer.truncatedText(SMALL_FONT_ID, row.app.line.c_str(), textW).c_str());
}

void AiAbilitiesActivity::render(RenderLock&&) {
  using Kind = Block::Kind;
  renderer.clearScreen();
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_AI_ABILITIES));
  const int side = m.contentSidePadding;
  const int column = w - 2 * side;
  const int cursor = mappedInput.hasTouch() ? -1 : selected_;

  if (page_ < static_cast<int>(pages_.size())) {
    const std::vector<Block>& blocks = pages_[page_];
    for (size_t i = 0; i < blocks.size(); ++i) {
      const Block& b = blocks[i];
      switch (b.kind) {
        case Kind::Intro: {
          const int bodyH = renderer.getLineHeight(UI_10_FONT_ID);
          renderer.drawText(UI_10_FONT_ID, side, b.y,
                            renderer.truncatedText(UI_10_FONT_ID, tr(STR_AIAB_INTRO), column).c_str());
          renderer.drawText(SMALL_FONT_ID, side, b.y + bodyH + kIntroGap,
                            renderer.truncatedText(SMALL_FONT_ID, tr(STR_AIAB_HINT), column).c_str());
          break;
        }
        case Kind::ReadyLabel:
        case Kind::PendingLabel: {
          // The label, and how many rows it has at the right.
          const bool ready = b.kind == Kind::ReadyLabel;
          chrome::sectionLabel(renderer, side, b.y, ready ? tr(STR_AIAB_CONNECTED) : tr(STR_AIAB_PENDING));
          char count[12];
          snprintf(count, sizeof(count), "%d", static_cast<int>(ready ? ready_.size() : pending_.size()));
          renderer.drawText(SMALL_FONT_ID, side + column - renderer.getTextWidth(SMALL_FONT_ID, count), b.y, count);
          break;
        }
        case Kind::ReadyRow:
        case Kind::PendingRow: {
          // A run of rows sits on one hairline card, inset rules between them.
          if (i == 0 || blocks[i - 1].kind != b.kind) {
            size_t end = i;
            while (end < blocks.size() && blocks[end].kind == b.kind) ++end;
            chrome::card(renderer, Rect{side, b.y, column, static_cast<int>(end - i) * kRowH});
          } else {
            chrome::rule(renderer, side + kInset, b.y, column - kInset * 2);
          }
          const bool pending = b.kind == Kind::PendingRow;
          const std::vector<Row>& rows = pending ? pending_ : ready_;
          if (b.index < static_cast<int>(rows.size())) drawRow(rows[b.index], b.y, pending, pending && cursor == b.index);
          break;
        }
        case Kind::Store: {
          const char* label = tr(STR_AIAB_STORE);
          const int pillW = std::min(column, std::max(kStoreMinW, chrome::pillWidth(renderer, UI_10_FONT_ID, label)));
          const Rect pill{(w - pillW) / 2, b.y, pillW, kStoreH};
          chrome::pill(renderer, pill, UI_10_FONT_ID, label, true);
          if (cursor == targetCount() - 1)
            chrome::strokeCapsule(renderer,
                                  Rect{pill.x - kRingGap - chrome::kStroke, pill.y - kRingGap - chrome::kStroke,
                                       pill.width + 2 * (kRingGap + chrome::kStroke),
                                       pill.height + 2 * (kRingGap + chrome::kStroke)});
          break;
        }
      }
    }
  }
  chrome::pageDots(renderer, Rect{0, contentBottom(), w, kDotsH}, static_cast<int>(pages_.size()), page_);
  renderer.displayBuffer();
}

#include "WeatherActivity.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <Utf8.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "activities/settings/BoBoAccountActivity.h"
#include "activities/weread/WeReadHeaderAction.h"
#include "components/HeaderBackTapTarget.h"
#include "components/OptionPopup.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "components/WeatherIconUi.h"
#include "fontIds.h"
#include "network/BoBoCloud.h"
#include "util/QrUtils.h"
#include "util/TimeUtils.h"
#include <bobo/time.h>
namespace chrome = ui::chrome;
using weather::Status;

namespace {

#ifdef DIGITS_DATE_FONT_ID
constexpr int kNumeralFont = DIGITS_DATE_FONT_ID;
constexpr int kNumeralDigitH = ui::pick(37, 46);
#else
constexpr int kNumeralFont = UI_12_FONT_ID;
constexpr int kNumeralDigitH = ui::pick(17, 21);
#endif

constexpr int kGap = ui::pick(8, 10);
constexpr int kSection = ui::pick(10, 14);
constexpr int kBigIcon = ui::pick(104, 136);
constexpr int kHourIcon = ui::pick(24, 30);
constexpr int kDayIcon = ui::pick(26, 32);
constexpr int kDegree = ui::pick(11, 14);
constexpr int kDegreeStroke = ui::pick(2, 3);
constexpr int kWeekdayW = ui::pick(52, 66);
constexpr int kDayRowMin = ui::pick(34, 44);
constexpr int kDayRowMax = ui::pick(44, 72);
constexpr int kManageRowMin = ui::pick(50, 62);
constexpr int kManageRowMax = ui::pick(64, 80);
constexpr int kPresetCols = ui::pick(3, 4);
constexpr int kPresetH = ui::pick(44, 54);
constexpr int kQr = ui::pick(120, 160);
constexpr int kPillH = ui::pick(40, 50);
constexpr int kRingGap = ui::pick(3, 4);
constexpr uint32_t kStaleSeconds = 20 * 60;
constexpr uint32_t kRefreshEveryMs = 30 * 60 * 1000;
constexpr uint32_t kBannerMs = 3000;

int lineH(const GfxRenderer& r, const int font) { return r.getLineHeight(font); }

bool contains(const Rect& r, const int x, const int y) {
  return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

// Greedy UTF-8 wrap into at most two lines; the second is truncated.
void wrapTwo(const GfxRenderer& r, const int font, const char* text, const int maxW, std::string& first,
             std::string& second) {
  first.clear();
  second.clear();
  if (!text || !*text) return;
  if (r.getTextWidth(font, text) <= maxW) {
    first = text;
    return;
  }
  size_t cut = 0;
  for (size_t i = 0; text[i];) {
    size_t len = 1;
    const auto lead = static_cast<uint8_t>(text[i]);
    if (lead >= 0xF0)
      len = 4;
    else if (lead >= 0xE0)
      len = 3;
    else if (lead >= 0xC0)
      len = 2;
    const std::string candidate(text, i + len);
    if (r.getTextWidth(font, candidate.c_str()) > maxW) break;
    cut = i + len;
    i += len;
  }
  if (cut == 0) cut = strlen(text);
  first.assign(text, cut);
  second = r.truncatedText(font, text + cut, maxW);
}

}  // namespace

WeatherActivity::WeatherActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("Weather", renderer, mappedInput) {}

WeatherActivity::~WeatherActivity() = default;

void WeatherActivity::onEnter() {
  Activity::onEnter();
  targets_.reserve(48);
  popup_ = makeUniqueNoThrow<OptionPopup>();
  screen_ = Screen::City;
  seenGen_ = weather::generation();
  status_ = weather::status();
  reload();
  // The default city first.
  cityId_.clear();
  for (int i = 0; i < cityCount(); ++i)
    if (cityAt(i)["default"] | false) {
      city_ = i;
      cityId_ = cityAt(i)["id"] | "";
    }
  followCity();
  const uint32_t now = TimeUtils::getCurrentValidTimestamp();
  const uint32_t updated = hasData_ ? weather::updatedAt(doc_.as<JsonVariantConst>()) : 0;
  const bool stale = !hasData_ || !now || !updated || now < updated || now - updated > kStaleSeconds;
  lastRefreshMs_ = bobo::time::millis();
  bound_ = bobocloud::status().bound;
  if (bound_ && stale && !weather::busy()) startRefresh(false);
  requestUpdate();
}

void WeatherActivity::onExit() {
  if (popup_) popup_->dismiss();
  popup_.reset();
  HeaderActionTapTarget::clear();
  targets_.clear();
  targets_.shrink_to_fit();
  doc_.clear();
  placesDoc_.clear();
  hasPlaces_ = false;
  Activity::onExit();
}

// --- data ---------------------------------------------------------------------

void WeatherActivity::reload() {
  hasData_ = weather::load(doc_);
  followCity();
}

void WeatherActivity::followCity() {
  const int count = cityCount();
  if (count == 0) {
    city_ = 0;
    return;
  }
  for (int i = 0; i < count; ++i)
    if (!cityId_.empty() && cityId_ == (cityAt(i)["id"] | "")) {
      city_ = i;
      return;
    }
  city_ = std::clamp(city_, 0, count - 1);
  cityId_ = cityAt(city_)["id"] | "";
}

int WeatherActivity::cityCount() const {
  return hasData_ ? static_cast<int>(doc_["cities"].size()) : 0;
}

JsonObjectConst WeatherActivity::cityAt(const int index) const {
  return doc_["cities"][index].as<JsonObjectConst>();
}

bool WeatherActivity::hasCityNamed(const char* name) const {
  for (int i = 0; i < cityCount(); ++i)
    if (strcmp(cityAt(i)["name"] | "", name) == 0) return true;
  return false;
}

bool WeatherActivity::notBound() const {
  return status_ == Status::NotBound || (!bound_ && status_ != Status::Ok);
}

void WeatherActivity::startRefresh(const bool userInitiated) {
  lastRefreshMs_ = bobo::time::millis();
  if (!weather::refresh(userInitiated) && userInitiated && weather::busy()) setBanner(tr(STR_WX_BUSY));
}

bool WeatherActivity::beginChange(const char* addedName) {
  if (weather::busy()) {
    setBanner(tr(STR_WX_BUSY));
    return false;
  }
  changePending_ = true;
  addedName_ = addedName ? addedName : "";
  return true;
}

void WeatherActivity::setBanner(std::string text) {
  banner_ = std::move(text);
  bannerUntil_ = bobo::time::millis() + kBannerMs;
  requestUpdate();
}

void WeatherActivity::onWeatherChanged() {
  status_ = weather::status();
  bound_ = bobocloud::status().bound;
  if (screen_ == Screen::Places) reloadPlaces();
  if (status_ == Status::Loading) {
    requestUpdate();
    return;
  }
  if (status_ == Status::Ok) reload();
  refused_ = status_ == Status::Failed && !weather::message().empty();
  if (changePending_) {
    char text[96];
    if (status_ == Status::Ok && !addedName_.empty())
      snprintf(text, sizeof(text), tr(STR_WX_ADDED_FMT), addedName_.c_str());
    else if (status_ == Status::Ok)
      snprintf(text, sizeof(text), "%s", tr(STR_WX_SAVED));
    else if (const std::string message = weather::message(); !message.empty())
      utf8CopyTruncated(text, sizeof(text), message.c_str());
    else
      snprintf(text, sizeof(text), "%s",
               status_ == Status::Offline    ? tr(STR_WX_OFFLINE)
               : status_ == Status::NotBound ? tr(STR_PLANNER_NOT_BOUND)
                                             : tr(STR_WX_FAILED));
    changePending_ = false;
    addedName_.clear();
    setBanner(text);
  }
  requestUpdate();
}

// --- input --------------------------------------------------------------------

void WeatherActivity::loop() {
  if (const uint32_t gen = weather::generation(); gen != seenGen_) {
    seenGen_ = gen;
    onWeatherChanged();
  }
  if (!banner_.empty() && static_cast<int32_t>(bobo::time::millis() - bannerUntil_) >= 0) {
    banner_.clear();
    requestUpdate();
  }
  if (screen_ == Screen::City && hasData_ && bound_ && !weather::busy() && bobo::time::millis() - lastRefreshMs_ > kRefreshEveryMs)
    startRefresh(false);
  // 我的地址: fetched when the screen opens, or once the request that was running ends.
  if (screen_ == Screen::Places && placesWanted_ && !weather::busy()) {
    placesWanted_ = false;
    if (!weather::fetchPlaces() && weather::busy()) placesWanted_ = true;  // lost the race: the next pass
    reloadPlaces();
    requestUpdate();
  }

  if (pendingRemove_ >= 0) {
    const int index = pendingRemove_;
    pendingRemove_ = -1;
    confirmRemove(index);
    return;
  }
  if (popup_ && popup_->isActive()) {
    popup_->handleInput(mappedInput, [this] { requestUpdate(); });
    return;
  }

  using Button = MappedInputManager::Button;
  using Swipe = MappedInputManager::SwipeDir;
  if (mappedInput.wasReleased(Button::Back) || mappedInput.wasBackGesture()) {
    goBack();
    return;
  }

  int x = 0, y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    if (screen_ == Screen::City && HeaderActionTapTarget::contains(x, y)) {
      haptic_feedback::touchAction();
      startRefresh(true);
      return;
    }
    for (auto it = targets_.rbegin(); it != targets_.rend(); ++it) {
      if (!contains(it->rect, x, y)) continue;
      haptic_feedback::touchAction();
      const Target target = *it;
      act(target);
      break;
    }
    return;
  }
  const Swipe swipe = mappedInput.wasSwipe();
  if (swipe == Swipe::Left || swipe == Swipe::Right) {
    const int dir = swipe == Swipe::Left ? 1 : -1;
    if (screen_ == Screen::City) {
      stepCity(dir);
    } else if (screen_ == Screen::Add && addPages_ > 1) {
      addPage_ = (addPage_ + dir + addPages_) % addPages_;
      selected_ = 0;
      requestUpdate();
    } else if (screen_ == Screen::Places && placesPages_ > 1) {
      placesPage_ = (placesPage_ + dir + placesPages_) % placesPages_;
      selected_ = 0;
      requestUpdate();
    }
    return;
  }

  const bool prev = mappedInput.wasReleased(Button::Up) || mappedInput.wasReleased(Button::Left);
  const bool next = !prev && (mappedInput.wasReleased(Button::Down) || mappedInput.wasReleased(Button::Right));
  const bool confirm = !prev && !next && mappedInput.wasReleased(Button::Confirm);
  // The city pages: the keys change the city, Confirm opens the menu.
  if (screen_ == Screen::City && hasData_ && !notBound() && cityCount() > 0) {
    if (prev || next) stepCity(prev ? -1 : 1);
    if (confirm) openCityMenu();
    return;
  }
  if (prev || next) stepSelection(prev ? -1 : 1);
  if (confirm && !targets_.empty()) {
    const Target target = targets_[std::clamp(selected_, 0, static_cast<int>(targets_.size()) - 1)];
    act(target);
  }
}

void WeatherActivity::goBack() {
  switch (screen_) {
    case Screen::Places:
      screen_ = Screen::Add;
      qrShown_ = false;
      break;
    case Screen::Add:
      screen_ = Screen::Manage;
      break;
    case Screen::Manage:
      screen_ = Screen::City;
      break;
    case Screen::City:
      finish();
      return;
  }
  selected_ = 0;
  requestUpdate();
}

void WeatherActivity::stepCity(const int dir) {
  const int count = cityCount();
  if (count < 2) return;
  city_ = (city_ + dir + count) % count;
  cityId_ = cityAt(city_)["id"] | "";
  requestUpdate();
}

// Button boards: moves the cursor over the targets, the Add grid turning its pages at the ends.
void WeatherActivity::stepSelection(const int dir) {
  const int count = static_cast<int>(targets_.size());
  if (count == 0) return;
  const int next = selected_ + dir;
  if (screen_ == Screen::Places && placesPages_ > 1 && (next < 0 || next >= count)) {
    placesPage_ = (placesPage_ + dir + placesPages_) % placesPages_;
    selected_ = dir > 0 ? 0 : INT32_MAX;  // clamped to the last target by the next render
  } else if (screen_ == Screen::Add && addPages_ > 1 && (next < 0 || next >= count)) {
    addPage_ = (addPage_ + dir + addPages_) % addPages_;
    selected_ = dir > 0 ? 0 : INT32_MAX;  // clamped to the last target by the next render
  } else {
    selected_ = (next + count) % count;
  }
  requestUpdate();
}

void WeatherActivity::act(const Target& target) {
  switch (target.action) {
    case Action::Manage:
      screen_ = Screen::Manage;
      selected_ = 0;
      break;
    case Action::SignIn: {
      auto account = makeUniqueNoThrow<BoBoAccountActivity>(renderer, mappedInput);
      if (!account) return;
      startActivityForResult(std::move(account), [this](const ActivityResult&) {
        status_ = Status::Idle;
        bound_ = bobocloud::status().bound;
        startRefresh(true);
      });
      return;
    }
    case Action::Retry:
      startRefresh(true);
      break;
    case Action::OpenAdd:
      if (cityCount() >= weather::kMaxCities) {
        setBanner(tr(STR_WX_FULL));
        return;
      }
      screen_ = Screen::Add;
      selected_ = 0;
      qrShown_ = false;
      break;
    case Action::City:
      openManageMenu(target.index);
      return;
    case Action::Preset:
      addPreset(target.index);
      return;
    case Action::OpenPlaces:
      openPlaces();
      break;
    case Action::Place:
      addPlace(target.index);
      return;
    case Action::PlacesRetry:
      placesWanted_ = true;
      break;
    case Action::None:
      return;
  }
  requestUpdate();
}

void WeatherActivity::openCityMenu() {
  if (!popup_) return;
  menuCity_ = city_;
  menuCityId_ = cityAt(city_)["id"] | "";
  menuCount_ = 0;
  menu_[menuCount_++] = MenuItem::Refresh;
  menu_[menuCount_++] = MenuItem::Manage;
  const char* labels[] = {tr(STR_CLOUD_REFRESH), tr(STR_WX_MANAGE)};
  popup_->show(cityAt(city_)["name"] | tr(STR_WX_APP_NAME), labels, menuCount_, 0, [this](const int i) { runMenu(i); });
  requestUpdate();
}

void WeatherActivity::openManageMenu(const int index) {
  if (!popup_ || index < 0 || index >= cityCount()) return;
  JsonObjectConst city = cityAt(index);
  menuCity_ = index;
  menuCityId_ = city["id"] | "";
  menuCount_ = 0;
  const char* labels[4];
  if (!(city["default"] | false)) {
    menu_[menuCount_] = MenuItem::MakeDefault;
    labels[menuCount_++] = tr(STR_WX_SET_DEFAULT);
  }
  if (index > 0) {
    menu_[menuCount_] = MenuItem::MoveUp;
    labels[menuCount_++] = tr(STR_WX_MOVE_UP);
  }
  if (index < cityCount() - 1) {
    menu_[menuCount_] = MenuItem::MoveDown;
    labels[menuCount_++] = tr(STR_WX_MOVE_DOWN);
  }
  menu_[menuCount_] = MenuItem::Remove;
  labels[menuCount_++] = tr(STR_WX_REMOVE);
  popup_->show(city["name"] | "", labels, menuCount_, 0, [this](const int i) { runMenu(i); });
  requestUpdate();
}

// A menu choice. Runs inside the popup's callback, so a follow-up popup waits for the next loop pass.
void WeatherActivity::runMenu(const int index) {
  if (index < 0 || index >= menuCount_) return;
  // The row now holding the menu's city (gone: the city menu entries still work, the rest do nothing).
  int row = -1;
  for (int i = 0; i < cityCount(); ++i)
    if (menuCityId_ == (cityAt(i)["id"] | "")) row = i;
  const std::string& id = menuCityId_;
  if (row < 0 && menu_[index] != MenuItem::Refresh && menu_[index] != MenuItem::Manage) return;
  menuCity_ = row;
  switch (menu_[index]) {
    case MenuItem::Refresh:
      startRefresh(true);
      break;
    case MenuItem::Manage:
      screen_ = Screen::Manage;
      selected_ = 0;
      break;
    case MenuItem::MakeDefault:
      if (beginChange(nullptr) && !weather::setDefault(id.c_str())) changePending_ = false;
      break;
    case MenuItem::MoveUp:
    case MenuItem::MoveDown: {
      const bool up = menu_[index] == MenuItem::MoveUp;
      if (!beginChange(nullptr)) break;
      if (weather::moveCity(id.c_str(), up ? -1 : 1))
        selected_ = std::max(0, menuCity_ + (up ? -1 : 1));  // the cursor follows the city
      else
        changePending_ = false;
      break;
    }
    case MenuItem::Remove:
      pendingRemove_ = menuCity_;
      break;
  }
  requestUpdate();
}

void WeatherActivity::confirmRemove(const int index) {
  if (!popup_ || index < 0 || index >= cityCount()) return;
  const char* name = cityAt(index)["name"] | "";
  char title[96];
  snprintf(title, sizeof(title), tr(STR_WX_REMOVE_ASK_FMT), name);
  const char* labels[] = {tr(STR_WX_REMOVE), tr(STR_CANCEL)};
  const std::string id = cityAt(index)["id"] | "";
  popup_->show(title, labels, 2, 1, [this, id](const int choice) {
    if (choice != 0) return;
    if (beginChange(nullptr) && !weather::removeCity(id.c_str())) changePending_ = false;
    selected_ = 0;
  });
  requestUpdate();
}

void WeatherActivity::addPreset(const int index) {
  size_t count = 0;
  const weather::Preset* presets = weather::presets(count);
  if (index < 0 || static_cast<size_t>(index) >= count) return;
  const weather::Preset& city = presets[index];
  if (hasCityNamed(city.name)) {
    setBanner(tr(STR_WX_ALREADY));
    return;
  }
  if (cityCount() >= weather::kMaxCities) {
    setBanner(tr(STR_WX_FULL));
    return;
  }
  if (beginChange(city.name) && !weather::addCity(city)) changePending_ = false;
  requestUpdate();
}

void WeatherActivity::openPlaces() {
  screen_ = Screen::Places;
  selected_ = 0;
  placesPage_ = 0;
  reloadPlaces();
  placesWanted_ = true;  // loop() starts the fetch (after a running request, if any)
}

void WeatherActivity::reloadPlaces() {
  placesStatus_ = weather::placesStatus();
  hasPlaces_ = weather::places(placesDoc_);
}

int WeatherActivity::placeCount() const {
  return hasPlaces_ ? static_cast<int>(placesDoc_["places"].size()) : 0;
}

JsonObjectConst WeatherActivity::placeAt(const int index) const {
  return placesDoc_["places"][index].as<JsonObjectConst>();
}

// A saved place becomes a city under its label (家, 公司…), with its city as the region.
void WeatherActivity::addPlace(const int index) {
  if (index < 0 || index >= placeCount()) return;
  JsonObjectConst place = placeAt(index);
  const char* label = place["label"] | "";
  if (!label[0]) return;
  if (hasCityNamed(label)) {
    setBanner(tr(STR_WX_ALREADY));
    return;
  }
  if (cityCount() >= weather::kMaxCities) {
    setBanner(tr(STR_WX_FULL));
    return;
  }
  if (beginChange(label) && !weather::addCity(label, place["city"] | "", place["lat"] | 0.0, place["lng"] | 0.0))
    changePending_ = false;
  requestUpdate();
}

// --- drawing ------------------------------------------------------------------

void WeatherActivity::addTarget(const Rect& rect, const Action action, const int index) {
  Target t;
  t.rect = rect;
  t.action = action;
  t.index = index;
  targets_.push_back(t);
}

int WeatherActivity::contentTop() const {
  const auto& m = UITheme::getInstance().getMetrics();
  return m.topPadding + m.headerHeight;
}

int WeatherActivity::contentBottom() const {
  const auto& m = UITheme::getInstance().getMetrics();
  return renderer.getScreenHeight() - (mappedInput.hasTouch() ? kGap * 2 : m.buttonHintsHeight + kGap);
}

void WeatherActivity::drawCentered(const int fontId, const int cx, const int y, const char* text, const bool black) {
  renderer.drawText(fontId, cx - renderer.getTextWidth(fontId, text) / 2, y, text, black);
}

int WeatherActivity::pillRow(const int y, const char* const* labels, const bool* solid, const Action* actions,
                             const int count) {
  const int w = renderer.getScreenWidth();
  int widths[2] = {};
  int total = 0;
  for (int i = 0; i < count; ++i) {
    widths[i] = std::max(chrome::kTouch * 2, chrome::pillWidth(renderer, UI_10_FONT_ID, labels[i]));
    total += widths[i] + (i ? kGap * 2 : 0);
  }
  int x = (w - total) / 2;
  for (int i = 0; i < count; ++i) {
    const Rect pill{x, y, widths[i], kPillH};
    chrome::pill(renderer, pill, UI_10_FONT_ID, labels[i], solid[i]);
    addTarget(Rect{pill.x - kGap, pill.y - kGap, pill.width + kGap * 2, pill.height + kGap * 2}, actions[i]);
    x += widths[i] + kGap * 2;
  }
  return y + kPillH;
}

void WeatherActivity::updatedText(char* out, const size_t size) const {
  out[0] = '\0';
  const uint32_t at = weather::updatedAt(doc_.as<JsonVariantConst>());
  std::tm t{};
  if (!at || !TimeUtils::getLocalDateTime(at, t)) return;
  std::tm today{};
  const uint32_t now = TimeUtils::getCurrentValidTimestamp();
  const bool sameDay = now && TimeUtils::getLocalDateTime(now, today) && today.tm_year == t.tm_year &&
                       today.tm_yday == t.tm_yday;
  char clock[24];
  if (sameDay)
    snprintf(clock, sizeof(clock), "%02d:%02d", t.tm_hour, t.tm_min);
  else
    snprintf(clock, sizeof(clock), "%d/%d %02d:%02d", t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min);
  snprintf(out, size, tr(STR_WX_UPDATED_FMT), clock);
}

// A centred message: an icon, a title, up to two lines of text and one or two pills.
void WeatherActivity::drawMessage(const char* title, const char* body, const char* primary, const Action primaryAction,
                                  const char* secondary, const Action secondaryAction) {
  const int w = renderer.getScreenWidth();
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  const int top = contentTop(), bottom = contentBottom();
  std::string first, second;
  wrapTwo(renderer, UI_10_FONT_ID, body, w - side * 2, first, second);
  const int lines = (first.empty() ? 0 : 1) + (second.empty() ? 0 : 1);
  const int blockH = kBigIcon + kSection + lineH(renderer, UI_12_FONT_ID) + kGap +
                     lines * lineH(renderer, UI_10_FONT_ID) + (primary ? kSection * 2 + kPillH : 0);
  int y = top + std::max(kSection, (bottom - top - blockH) / 3);
  ui::weathericon::draw(renderer, weather::Icon::Partly, (w - kBigIcon) / 2, y, kBigIcon);
  y += kBigIcon + kSection;
  drawCentered(UI_12_FONT_ID, w / 2, y, title);
  y += lineH(renderer, UI_12_FONT_ID) + kGap;
  if (!first.empty()) {
    drawCentered(UI_10_FONT_ID, w / 2, y, first.c_str());
    y += lineH(renderer, UI_10_FONT_ID);
  }
  if (!second.empty()) {
    drawCentered(UI_10_FONT_ID, w / 2, y, second.c_str());
    y += lineH(renderer, UI_10_FONT_ID);
  }
  if (!primary) return;
  y += kSection * 2;
  const char* labels[] = {primary, secondary};
  const bool solid[] = {true, false};
  const Action actions[] = {primaryAction, secondaryAction};
  pillRow(y, labels, solid, actions, secondary ? 2 : 1);
}

void WeatherActivity::drawStatusLine(JsonObjectConst city, const int y) {
  const int w = renderer.getScreenWidth();
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  char updated[64];
  updatedText(updated, sizeof(updated));
  char line[160];
  if (weather::busy()) {
    snprintf(line, sizeof(line), "%s", tr(STR_WX_UPDATING));
  } else {
    const char* lead = status_ == Status::Offline                ? tr(STR_WX_STATUS_OFFLINE)
                       : status_ == Status::Failed && !refused_ ? tr(STR_WX_STATUS_FAILED)
                                                                 : (city["admin"] | "");
    if (lead[0] && updated[0])
      snprintf(line, sizeof(line), "%s · %s", lead, updated);
    else
      snprintf(line, sizeof(line), "%s", lead[0] ? lead : updated);
  }
  const auto text = renderer.truncatedText(SMALL_FONT_ID, line, w - side * 2);
  renderer.drawText(SMALL_FONT_ID, side, y, text.c_str());
}

// Icon, temperature with a drawn degree ring, the condition and feels-like / humidity / wind.
int WeatherActivity::drawCurrent(JsonObjectConst city, const int y) {
  const int w = renderer.getScreenWidth();
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  JsonObjectConst now = city["now"];
  ui::weathericon::draw(renderer, weather::iconFromKey(now["icon"] | ""), side, y, kBigIcon);
  const int x = side + kBigIcon + kGap * 2;
  const int maxW = w - side - x;
  char num[12];
  snprintf(num, sizeof(num), "%d", now["temp"] | 0);
  const int base = y + kGap / 2 + kNumeralDigitH;
  renderer.drawText(kNumeralFont, x, base - renderer.getFontAscenderSize(kNumeralFont), num);
  const int numW = renderer.getTextWidth(kNumeralFont, num);
  chrome::strokeCircle(renderer, x + numW + kDegreeStroke * 2, base - kNumeralDigitH, kDegree, kDegreeStroke);
  int ty = base + kGap;
  const auto cond = renderer.truncatedText(UI_12_FONT_ID, now["text"] | "", maxW);
  renderer.drawText(UI_12_FONT_ID, x, ty, cond.c_str());
  ty += lineH(renderer, UI_12_FONT_ID) + kGap / 2;
  char feels[32], humidity[32], facts[80], wind[64];
  snprintf(feels, sizeof(feels), tr(STR_WX_FEELS_FMT), now["feels"] | 0);
  snprintf(humidity, sizeof(humidity), tr(STR_WX_HUMIDITY_FMT), now["humidity"] | 0);
  snprintf(facts, sizeof(facts), "%s · %s", feels, humidity);
  if ((now["wind"] | 0) > 0)
    snprintf(wind, sizeof(wind), tr(STR_WX_WIND_FMT), now["windDir"] | "", now["wind"] | 0);
  else
    snprintf(wind, sizeof(wind), "%s", now["windDir"] | "");
  renderer.drawText(SMALL_FONT_ID, x, ty, renderer.truncatedText(SMALL_FONT_ID, facts, maxW).c_str());
  ty += lineH(renderer, SMALL_FONT_ID);
  renderer.drawText(SMALL_FONT_ID, x, ty, renderer.truncatedText(SMALL_FONT_ID, wind, maxW).c_str());
  ty += lineH(renderer, SMALL_FONT_ID);
  return std::max(y + kBigIcon, ty);
}

// 最高 / 最低 · 降水 · 紫外线 · 日出 · 日落: a caption over each value.
int WeatherActivity::drawStats(JsonObjectConst city, const int y) {
  const int w = renderer.getScreenWidth();
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  JsonObjectConst today = city["today"];
  char hiLo[24], rain[16], uv[16];
  snprintf(hiLo, sizeof(hiLo), "%d° / %d°", today["max"] | 0, today["min"] | 0);
  snprintf(rain, sizeof(rain), "%d%%", today["pop"] | 0);
  snprintf(uv, sizeof(uv), "%d", today["uv"] | 0);
  const char* labels[] = {tr(STR_WX_HIGH_LOW), tr(STR_WX_RAIN), tr(STR_WX_UV), tr(STR_WX_SUNRISE), tr(STR_WX_SUNSET)};
  const char* values[] = {hiLo, rain, uv, today["sunrise"] | "-", today["sunset"] | "-"};
  // The first column is wider: it holds two temperatures.
  const int cw = w - side * 2;
  const int firstW = cw * 3 / 10;
  const int restW = (cw - firstW) / 4;
  int x = side;
  for (int i = 0; i < 5; ++i) {
    const int colW = i == 0 ? firstW : restW;
    renderer.drawText(SMALL_FONT_ID, x, y, renderer.truncatedText(SMALL_FONT_ID, labels[i], colW - kGap).c_str());
    renderer.drawText(UI_10_FONT_ID, x, y + lineH(renderer, SMALL_FONT_ID),
                      renderer.truncatedText(UI_10_FONT_ID, values[i], colW - kGap).c_str());
    x += colW;
  }
  return y + lineH(renderer, SMALL_FONT_ID) + lineH(renderer, UI_10_FONT_ID);
}

// The next 12 hours: the hour, an icon, the temperature and the chance of rain when there is one.
int WeatherActivity::drawHours(JsonObjectConst city, const int y) {
  const int w = renderer.getScreenWidth();
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  JsonArrayConst hours = city["hourly"].as<JsonArrayConst>();
  const int count = std::min<int>(weather::kHours, static_cast<int>(hours.size()));
  if (count == 0) return y;
  bool anyRain = false;
  for (JsonObjectConst h : hours) anyRain |= (h["pop"] | 0) > 0;
  const int colW = (w - side * 2) / weather::kHours;
  const int small = lineH(renderer, SMALL_FONT_ID);
  for (int i = 0; i < count; ++i) {
    JsonObjectConst h = hours[i];
    const int cx = side + colW * i + colW / 2;
    char label[16], temp[12];
    if (i == 0)
      snprintf(label, sizeof(label), "%s", tr(STR_WX_NOW));
    else
      snprintf(label, sizeof(label), tr(STR_WX_HOUR_FMT), h["h"] | 0);
    drawCentered(SMALL_FONT_ID, cx, y, renderer.truncatedText(SMALL_FONT_ID, label, colW).c_str());
    ui::weathericon::draw(renderer, weather::iconFromKey(h["icon"] | ""), cx - kHourIcon / 2, y + small + kGap / 2,
                          kHourIcon);
    snprintf(temp, sizeof(temp), "%d°", h["temp"] | 0);
    drawCentered(SMALL_FONT_ID, cx, y + small + kGap + kHourIcon, temp);
    if (anyRain && (h["pop"] | 0) > 0) {
      char pop[12];
      snprintf(pop, sizeof(pop), "%d%%", h["pop"] | 0);
      drawCentered(SMALL_FONT_ID, cx, y + small * 2 + kGap + kHourIcon, pop);
    }
  }
  return y + small * (anyRain ? 3 : 2) + kGap + kHourIcon;
}

// 7 days: 周X, icon, condition, chance of rain, min ~ max. Rows shrink to fit, and drop when they cannot.
void WeatherActivity::drawDays(JsonObjectConst city, const int y, const int bottom) {
  const int w = renderer.getScreenWidth();
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  JsonArrayConst days = city["daily"].as<JsonArrayConst>();
  int count = std::min<int>(weather::kDays, static_cast<int>(days.size()));
  if (count == 0) return;
  const int avail = bottom - y;
  const int rowH = std::clamp(avail / count, kDayRowMin, kDayRowMax);
  count = std::min(count, avail / rowH);
  const int tempW = renderer.getTextWidth(UI_10_FONT_ID, "-88° ~ -88°");
  const int popW = renderer.getTextWidth(SMALL_FONT_ID, "100%");
  const int iconX = side + kWeekdayW;
  const int textX = iconX + kDayIcon + kGap;
  const int popRight = w - side - tempW - kGap;
  const int body = lineH(renderer, UI_10_FONT_ID);
  for (int i = 0; i < count; ++i) {
    JsonObjectConst d = days[i];
    const int top = y + rowH * i;
    const int ty = top + (rowH - body) / 2;
    renderer.drawText(UI_10_FONT_ID, side, ty, renderer.truncatedText(UI_10_FONT_ID, d["wd"] | "", kWeekdayW).c_str());
    ui::weathericon::draw(renderer, weather::iconFromKey(d["icon"] | ""), iconX, top + (rowH - kDayIcon) / 2,
                          kDayIcon);
    const auto text = renderer.truncatedText(UI_10_FONT_ID, d["text"] | "", popRight - popW - kGap - textX);
    renderer.drawText(UI_10_FONT_ID, textX, ty, text.c_str());
    if ((d["pop"] | 0) > 0) {
      char pop[12];
      snprintf(pop, sizeof(pop), "%d%%", d["pop"] | 0);
      renderer.drawText(SMALL_FONT_ID, popRight - renderer.getTextWidth(SMALL_FONT_ID, pop),
                        top + (rowH - lineH(renderer, SMALL_FONT_ID)) / 2, pop);
    }
    char range[32];
    snprintf(range, sizeof(range), "%d° ~ %d°", d["min"] | 0, d["max"] | 0);
    renderer.drawText(UI_10_FONT_ID, w - side - renderer.getTextWidth(UI_10_FONT_ID, range), ty, range);
    if (i + 1 < count) chrome::rule(renderer, side, top + rowH - chrome::kHairline, w - side * 2);
  }
}

void WeatherActivity::drawCity(JsonObjectConst city, int y, const int bottom) {
  const int w = renderer.getScreenWidth();
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  if (city["now"].isNull()) {
    drawCentered(UI_10_FONT_ID, w / 2, y + (bottom - y) / 3, tr(STR_WX_NO_DATA));
    return;
  }
  y = drawCurrent(city, y) + kSection;
  chrome::rule(renderer, side, y, w - side * 2);
  y = drawStats(city, y + kSection) + kSection;
  chrome::rule(renderer, side, y, w - side * 2);
  y = drawHours(city, y + kSection) + kSection;
  chrome::rule(renderer, side, y, w - side * 2);
  drawDays(city, y + chrome::kHairline, bottom);
}

void WeatherActivity::drawCityScreen() {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int side = m.contentSidePadding;
  const bool cities = hasData_ && cityCount() > 0 && !notBound();
  const char* title = cities ? (cityAt(city_)["name"] | tr(STR_WX_APP_NAME)) : tr(STR_WX_APP_NAME);
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, title, nullptr, true);
  if (!notBound()) WeReadHeaderAction::draw(renderer);

  if (notBound()) {
    drawMessage(tr(STR_PLANNER_NOT_BOUND), tr(STR_WX_SIGN_IN_HINT), tr(STR_CLOUD_SIGN_IN), Action::SignIn,
                tr(STR_RETRY), Action::Retry);
    return;
  }
  if (!hasData_) {
    if (status_ == Status::Offline || status_ == Status::Failed)
      drawMessage(status_ == Status::Offline ? tr(STR_WX_OFFLINE) : tr(STR_WX_FAILED), nullptr, tr(STR_RETRY),
                  Action::Retry, nullptr, Action::None);
    else
      drawMessage(tr(STR_WX_LOADING), nullptr, nullptr, Action::None, nullptr, Action::None);
    return;
  }
  if (cityCount() == 0) {
    drawMessage(tr(STR_WX_NO_CITIES), tr(STR_WX_NO_CITIES_HINT), tr(STR_WX_ADD), Action::OpenAdd, nullptr,
                Action::None);
    return;
  }

  JsonObjectConst city = cityAt(city_);
  int y = contentTop() + kGap / 2;
  drawStatusLine(city, y);
  y += lineH(renderer, SMALL_FONT_ID) + kGap;
  // Bottom band: page dots, and 管理城市 on touch boards (button boards reach it through the menu).
  const int band = chrome::kTouch;
  const int bandY = contentBottom() - band;
  drawCity(city, y, bandY - kGap);
  chrome::pageDots(renderer, Rect{0, bandY, w, band}, cityCount(), city_);
  if (mappedInput.hasTouch()) {
    const char* label = tr(STR_WX_MANAGE);
    const int pw = chrome::pillWidth(renderer, SMALL_FONT_ID, label);
    const int ph = band * 3 / 4;
    const Rect pill{w - side - pw, bandY + (band - ph) / 2, pw, ph};
    chrome::pill(renderer, pill, SMALL_FONT_ID, label, false, chrome::kHairline);
    addTarget(Rect{pill.x - kGap, bandY, pill.width + kGap * 2, band}, Action::Manage);
  }
}

void WeatherActivity::drawManage() {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int side = m.contentSidePadding;
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_WX_MANAGE), nullptr, true);
  const int count = cityCount();
  int y = contentTop() + kGap / 2;
  char line[64];
  snprintf(line, sizeof(line), tr(STR_WX_COUNT_FMT), count, weather::kMaxCities);
  renderer.drawText(SMALL_FONT_ID, side, y, line);
  y += lineH(renderer, SMALL_FONT_ID);
  if (count > 0) {
    renderer.drawText(SMALL_FONT_ID, side, y,
                      renderer.truncatedText(SMALL_FONT_ID, tr(STR_WX_MANAGE_HINT), w - side * 2).c_str());
    y += lineH(renderer, SMALL_FONT_ID);
  }
  y += kGap;
  const int addBlock = kSection * 2 + kPillH;
  const int rowH = count ? std::clamp((contentBottom() - y - addBlock) / count, kManageRowMin, kManageRowMax) : 0;
  const int name = lineH(renderer, UI_12_FONT_ID), small = lineH(renderer, SMALL_FONT_ID);
  for (int i = 0; i < count; ++i) {
    JsonObjectConst city = cityAt(i);
    const int top = y + rowH * i;
    const int textTop = top + (rowH - name - small) / 2;
    int right = w - side - chrome::kChevronWidth - kGap;
    if (city["default"] | false) {
      const char* label = tr(STR_WX_DEFAULT);
      const int cw = chrome::chipWidth(renderer, SMALL_FONT_ID, label);
      const int ch = small + kGap / 2;
      chrome::chip(renderer, Rect{right - cw, top + (rowH - ch) / 2, cw, ch}, SMALL_FONT_ID, label, true);
      right -= cw + kGap;
    }
    renderer.drawText(UI_12_FONT_ID, side, textTop,
                      renderer.truncatedText(UI_12_FONT_ID, city["name"] | "", right - side).c_str());
    char sub[96];
    if (city["now"].is<JsonObjectConst>())
      snprintf(sub, sizeof(sub), "%s%s%d° %s", city["admin"] | "", (city["admin"] | "")[0] ? " · " : "",
               city["now"]["temp"] | 0, city["now"]["text"] | "");
    else
      snprintf(sub, sizeof(sub), "%s", city["admin"] | "");
    renderer.drawText(SMALL_FONT_ID, side, textTop + name, renderer.truncatedText(SMALL_FONT_ID, sub, right - side).c_str());
    chrome::chevron(renderer, w - side, top + rowH / 2);
    chrome::rule(renderer, side, top + rowH - chrome::kHairline, w - side * 2);
    addTarget(Rect{side, top, w - side * 2, rowH}, Action::City, i);
  }
  y += rowH * count + kSection * 2;
  const char* label = tr(STR_WX_ADD);
  const bool full = count >= weather::kMaxCities;
  const int pw = std::max(chrome::kTouch * 3, chrome::pillWidth(renderer, UI_10_FONT_ID, label));
  const Rect pill{(w - pw) / 2, y, pw, kPillH};
  chrome::pill(renderer, pill, UI_10_FONT_ID, label, !full);
  addTarget(Rect{pill.x - kGap, pill.y - kGap, pill.width + kGap * 2, pill.height + kGap * 2}, Action::OpenAdd);
}

void WeatherActivity::drawAdd() {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int side = m.contentSidePadding;
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_WX_ADD), nullptr, true);
  int y = contentTop() + kGap / 2;
  renderer.drawText(SMALL_FONT_ID, side, y,
                    renderer.truncatedText(SMALL_FONT_ID, tr(STR_WX_ADD_HINT), w - side * 2).c_str());
  y += lineH(renderer, SMALL_FONT_ID) + kGap;
  // 从我的地址添加: any saved place (home, work…) without a keyboard.
  {
    const Rect pill{side, y, w - side * 2, kPresetH};
    chrome::pill(renderer, pill, UI_10_FONT_ID, tr(STR_PLACES_FROM), false);
    addTarget(pill, Action::OpenPlaces);
    y += kPresetH + kGap * 2;
  }

  // The QR block at the bottom, page dots above it, the grid in between.
  const std::string url = weather::webUrl();
  const int qrTop = contentBottom() - (url.empty() ? 0 : kQr);
  const int dotsH = chrome::kDot * 3;
  const int gridBottom = qrTop - kSection * 2 - dotsH;
  size_t total = 0;
  const weather::Preset* presets = weather::presets(total);
  const int rows = std::max(1, (gridBottom - y + kGap) / (kPresetH + kGap));
  const int perPage = rows * kPresetCols;
  addPages_ = std::max(1, (static_cast<int>(total) + perPage - 1) / perPage);
  addPage_ = std::clamp(addPage_, 0, addPages_ - 1);
  const int cellW = (w - side * 2 - kGap * (kPresetCols - 1)) / kPresetCols;
  const int first = addPage_ * perPage;
  const int last = std::min(static_cast<int>(total), first + perPage);
  for (int i = first; i < last; ++i) {
    const int k = i - first;
    const Rect pill{side + (k % kPresetCols) * (cellW + kGap), y + (k / kPresetCols) * (kPresetH + kGap), cellW,
                    kPresetH};
    // Black: already in the list.
    chrome::pill(renderer, pill, UI_10_FONT_ID, presets[i].name, hasCityNamed(presets[i].name), chrome::kHairline);
    addTarget(pill, Action::Preset, i);
  }
  chrome::pageDots(renderer, Rect{0, gridBottom + kSection, w, dotsH}, addPages_, addPage_);

  if (url.empty()) return;
  chrome::rule(renderer, side, qrTop - kSection, w - side * 2);
  bannerBottom_ = qrTop - kSection - kGap;  // keep the QR code readable under a banner
  QrUtils::drawQrCode(renderer, Rect{side, qrTop, kQr, kQr}, url);
  const int tx = side + kQr + kGap * 2;
  const int tw = w - side - tx;
  const int body = lineH(renderer, UI_10_FONT_ID);
  const int textY = qrTop + (kQr - body - lineH(renderer, SMALL_FONT_ID)) / 2;
  renderer.drawText(UI_10_FONT_ID, tx, textY, renderer.truncatedText(UI_10_FONT_ID, tr(STR_WX_WEB), tw).c_str());
  const char* shown = url.c_str();
  if (const char* scheme = strstr(shown, "://")) shown = scheme + 3;
  renderer.drawText(SMALL_FONT_ID, tx, textY + body, renderer.truncatedText(SMALL_FONT_ID, shown, tw).c_str());
}

void WeatherActivity::drawPlaces() {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int side = m.contentSidePadding;
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_PLACES_TITLE), nullptr, true);
  const int count = placeCount();
  const bool loading = placesWanted_ || placesStatus_ == Status::Loading || placesStatus_ == Status::Idle;
  if (count == 0) {
    if (loading)
      drawMessage(tr(STR_LOADING), nullptr, nullptr, Action::None, nullptr, Action::None);
    else if (placesStatus_ == Status::NotBound)
      drawMessage(tr(STR_PLANNER_NOT_BOUND), tr(STR_WX_SIGN_IN_HINT), tr(STR_CLOUD_SIGN_IN), Action::SignIn, tr(STR_RETRY),
                  Action::PlacesRetry);
    else if (placesStatus_ == Status::Offline || placesStatus_ == Status::Failed)
      drawMessage(placesStatus_ == Status::Offline ? tr(STR_WX_OFFLINE) : tr(STR_CLOUD_ERR_FAILED), nullptr, tr(STR_RETRY),
                  Action::PlacesRetry, nullptr, Action::None);
    else
      drawMessage(tr(STR_PLACES_TITLE), tr(STR_PLACES_EMPTY), tr(STR_CLOUD_REFRESH), Action::PlacesRetry, nullptr,
                  Action::None);
    return;
  }

  int y = contentTop() + kGap / 2;
  // A status line while the list on screen may be stale (this boot's last good one).
  const char* note = loading                                ? tr(STR_LOADING)
                     : placesStatus_ == Status::Offline ? tr(STR_WX_OFFLINE)
                     : placesStatus_ == Status::Failed  ? tr(STR_CLOUD_ERR_FAILED)
                                                        : "";
  if (note[0]) renderer.drawText(SMALL_FONT_ID, side, y, renderer.truncatedText(SMALL_FONT_ID, note, w - side * 2).c_str());
  y += lineH(renderer, SMALL_FONT_ID) + kGap;
  const int dotsH = chrome::kDot * 3;
  const int bottom = contentBottom() - dotsH - kGap;
  const int name = lineH(renderer, UI_12_FONT_ID), small = lineH(renderer, SMALL_FONT_ID);
  const int rowH = std::max(kManageRowMin, name + small + kGap);
  const int perPage = std::max(1, (bottom - y) / rowH);
  placesPages_ = std::max(1, (count + perPage - 1) / perPage);
  placesPage_ = std::clamp(placesPage_, 0, placesPages_ - 1);
  const int first = placesPage_ * perPage;
  const int last = std::min(count, first + perPage);
  for (int i = first; i < last; ++i) {
    JsonObjectConst place = placeAt(i);
    const int top = y + rowH * (i - first);
    const int textTop = top + (rowH - name - small) / 2;
    int right = w - side;
    const char* label = place["label"] | "";
    if (hasCityNamed(label)) {  // black chip: already a city
      const char* added = tr(STR_PLACES_ADDED);
      const int cw = chrome::chipWidth(renderer, SMALL_FONT_ID, added);
      const int ch = small + kGap / 2;
      chrome::chip(renderer, Rect{right - cw, top + (rowH - ch) / 2, cw, ch}, SMALL_FONT_ID, added, true);
      right -= cw + kGap;
    }
    renderer.drawText(UI_12_FONT_ID, side, textTop, renderer.truncatedText(UI_12_FONT_ID, label, right - side).c_str());
    const char* city = place["city"] | "";
    const char* address = place["address"] | "";
    std::string sub = city;
    if (city[0] && address[0]) sub += " · ";
    sub += address;
    renderer.drawText(SMALL_FONT_ID, side, textTop + name,
                      renderer.truncatedText(SMALL_FONT_ID, sub.c_str(), right - side).c_str());
    chrome::rule(renderer, side, top + rowH - chrome::kHairline, w - side * 2);
    addTarget(Rect{side, top, w - side * 2, rowH}, Action::Place, i);
  }
  if (placesPages_ > 1)
    chrome::pageDots(renderer, Rect{0, contentBottom() - dotsH, w, dotsH}, placesPages_, placesPage_);
}

void WeatherActivity::drawBanner() {
  if (banner_.empty()) return;
  const int w = renderer.getScreenWidth();
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  const auto text = renderer.truncatedText(UI_10_FONT_ID, banner_.c_str(), w - side * 2 - kGap * 4);
  const int pw = chrome::pillWidth(renderer, UI_10_FONT_ID, text.c_str());
  const int bottom = bannerBottom_ > 0 ? bannerBottom_ : contentBottom() - chrome::kTouch - kGap;
  chrome::pill(renderer, Rect{(w - pw) / 2, bottom - kPillH, pw, kPillH}, UI_10_FONT_ID, text.c_str(), true);
}

void WeatherActivity::render(RenderLock&&) {
  targets_.clear();
  bannerBottom_ = 0;
  HeaderActionTapTarget::clear();
  renderer.clearScreen();
  switch (screen_) {
    case Screen::City:
      drawCityScreen();
      break;
    case Screen::Manage:
      drawManage();
      break;
    case Screen::Add:
      drawAdd();
      break;
    case Screen::Places:
      drawPlaces();
      break;
  }
  drawBanner();

  HalDisplay::RefreshMode mode = HalDisplay::FAST_REFRESH;
  if (screen_ == Screen::Add && !qrShown_ && !weather::webUrl().empty()) {
    mode = HalDisplay::HALF_REFRESH;
    qrShown_ = true;
  }
  if (popup_ && popup_->isActive()) {
    popup_->processRender(renderer, mappedInput);
    return;
  }
  if (!mappedInput.hasTouch()) {
    const bool cityKeys = screen_ == Screen::City && hasData_ && !notBound() && cityCount() > 0;
    if (!cityKeys && !targets_.empty()) {
      selected_ = std::clamp(selected_, 0, static_cast<int>(targets_.size()) - 1);
      const Rect& r = targets_[selected_].rect;
      renderer.drawRoundedRect(r.x - kRingGap, r.y - kRingGap, r.width + kRingGap * 2, r.height + kRingGap * 2,
                               chrome::kStroke, chrome::kSmallRadius, true);
    }
    const auto labels = cityKeys
                            ? mappedInput.mapLabels(tr(STR_BACK), tr(STR_WX_MENU), tr(STR_WX_PREV), tr(STR_WX_NEXT))
                            : mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  renderer.displayBuffer(mode);
}

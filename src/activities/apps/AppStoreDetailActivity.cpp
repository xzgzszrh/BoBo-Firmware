#include "AppStoreDetailActivity.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <I18n.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "network/CloudLinks.h"
#include "HapticFeedback.h"
#include "AppUninstallActivity.h"
#include "apps/AppGrants.h"
#include "apps/AppKind.h"
#include "apps/AppLauncher.h"
#include "apps/AppRegistry.h"
#include "components/AppIconUi.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "util/QrUtils.h"

namespace chrome = ui::chrome;

namespace {
constexpr int kTopGap = ui::pick(14, 18);
constexpr int kHeroDisc = ui::pick(96, 120);
constexpr int kHeroGap = ui::pick(16, 20);
constexpr int kTextGap = ui::pick(16, 20);
constexpr int kButtonW = ui::pick(168, 210);
constexpr int kUninstallW = ui::pick(112, 140);
constexpr int kButtonGap = ui::pick(12, 15);
constexpr int kStatsPad = ui::pick(10, 12);
constexpr int kSectionTop = ui::pick(18, 22);
constexpr int kSectionBottom = ui::pick(8, 10);
constexpr int kLineGap = ui::pick(4, 5);
constexpr int kParagraphGap = ui::pick(8, 10);
constexpr int kBulletIndent = ui::pick(20, 24);
constexpr int kBulletDot = ui::pick(6, 7);
constexpr int kQr = ui::pick(176, 220);
constexpr int kInfoPad = ui::pick(9, 11);
constexpr int kDotsH = ui::pick(24, 30);
constexpr int kRingGap = ui::pick(4, 5);
constexpr int kTapSlack = ui::pick(6, 8);
// Longest line kept for measuring: a full line of CJK text is ~30 characters.
constexpr size_t kLineBuf = 256;

bool contains(const ::Rect& r, const int x, const int y, const int slack) {
  return r.width > 0 && x >= r.x - slack && x < r.x + r.width + slack && y >= r.y - slack &&
         y < r.y + r.height + slack;
}

bool wordChar(const char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '\'' || c == '-';
}
}  // namespace

AppStoreDetailActivity::AppStoreDetailActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                               AppStoreSession& session, std::string id, const bool builtin,
                                               const bool mine)
    : Activity("AppStoreDetail", renderer, mappedInput),
      session_(session),
      id_(std::move(id)),
      builtin_(builtin),
      mine_(mine && !builtin) {}

void AppStoreDetailActivity::onEnter() {
  Activity::onEnter();
  {
    RenderLock stateLock;
    const int index = catalogIndex();
    if (index >= 0) session_.showIcons(&index, 1);
    layout();
  }
  requestUpdate();
}

void AppStoreDetailActivity::onExit() {
  blocks_.clear();
  blocks_.shrink_to_fit();
  info_.clear();
  pageStart_.assign(1, 0);
  Activity::onExit();
}

int AppStoreDetailActivity::catalogIndex() const {
  if (builtin_) return -1;
  return mine_ ? session_.findMine(id_.c_str()) : session_.find(id_.c_str());
}

bool AppStoreDetailActivity::installed() const {
  const apps::AppInfo* info = apps::registry().find(id_);
  return info && info->installed();
}

// --- layout -------------------------------------------------------------------------

int AppStoreDetailActivity::contentTop() const {
  const auto& m = UITheme::getInstance().getMetrics();
  return m.topPadding + m.headerHeight + kTopGap;
}

int AppStoreDetailActivity::contentBottom() const {
  const auto& m = UITheme::getInstance().getMetrics();
  return renderer.getScreenHeight() - kDotsH - (mappedInput.hasTouch() ? 0 : m.buttonHintsHeight);
}

void AppStoreDetailActivity::addSection(const char* label) {
  Block block;
  block.kind = Block::Kind::Section;
  block.text = label;
  block.height = static_cast<int16_t>(kSectionTop + renderer.getLineHeight(SMALL_FONT_ID) + kSectionBottom);
  blocks_.push_back(block);
}

void AppStoreDetailActivity::addLine(const char* line, const size_t len, const Block::Kind kind, const bool first) {
  Block block;
  block.kind = kind;
  block.text = line;
  block.len = static_cast<uint16_t>(std::min(len, kLineBuf - 1));
  block.first = first;
  block.height = static_cast<int16_t>(renderer.getLineHeight(UI_10_FONT_ID) + kLineGap);
  blocks_.push_back(block);
}

// Wraps text into lines of the content width: every '\n' starts a paragraph
// (a bullet item for Bullet), CJK breaks anywhere, Latin words at spaces.
void AppStoreDetailActivity::addText(const char* text, const Block::Kind kind) {
  if (!text || !*text) return;
  const auto& m = UITheme::getInstance().getMetrics();
  const int width =
      renderer.getScreenWidth() - m.contentSidePadding * 2 - (kind == Block::Kind::Bullet ? kBulletIndent : 0);
  char buf[kLineBuf];
  const char* p = text;
  bool firstParagraph = true;
  while (*p) {
    const char* stop = strchr(p, '\n');
    const size_t n = stop ? static_cast<size_t>(stop - p) : strlen(p);
    if (n == 0 || std::all_of(p, p + n, [](const char c) { return c == ' ' || c == '\r'; })) {
      if (kind == Block::Kind::Text && !firstParagraph) {
        Block gap;
        gap.kind = Block::Kind::Gap;
        gap.height = static_cast<int16_t>(kParagraphGap);
        blocks_.push_back(gap);
      }
    } else {
      size_t start = 0;
      bool first = true;
      while (start < n) {
        size_t fit = start;
        size_t lastSpace = 0;
        while (fit < n) {
          size_t next = fit + 1;
          while (next < n && (static_cast<uint8_t>(p[next]) & 0xC0) == 0x80) ++next;
          const size_t len = next - start;
          if (len >= sizeof(buf)) break;
          memcpy(buf, p + start, len);
          buf[len] = '\0';
          if (fit > start && renderer.getTextWidth(UI_10_FONT_ID, buf) > width) break;
          if (p[fit] == ' ') lastSpace = fit;
          fit = next;
        }
        size_t end = fit;
        // Mid-word in Latin text: go back to the last space on the line.
        if (fit < n && wordChar(p[fit]) && wordChar(p[fit - 1]) && lastSpace > start) end = lastSpace;
        size_t len = end - start;
        while (len > 0 && (p[start + len - 1] == ' ' || p[start + len - 1] == '\r')) --len;
        addLine(p + start, len, kind, first);
        first = false;
        start = end;
        while (start < n && p[start] == ' ') ++start;
      }
      firstParagraph = false;
    }
    p = stop ? stop + 1 : p + n;
  }
}

void AppStoreDetailActivity::addInfo(const char* label, std::string value) {
  if (value.empty()) return;
  info_.emplace_back(label, std::move(value));
  Block block;
  block.kind = Block::Kind::Info;
  block.index = static_cast<int16_t>(info_.size() - 1);
  block.height = static_cast<int16_t>(renderer.getLineHeight(UI_10_FONT_ID) + kInfoPad * 2);
  blocks_.push_back(block);
}

void AppStoreDetailActivity::layout() {
  blocks_.clear();
  blocks_.reserve(96);
  info_.clear();
  info_.reserve(12);
  for (auto& stat : stats_) stat = {nullptr, std::string()};
  primaryRect_ = ::Rect{};
  uninstallRect_ = ::Rect{};
  qrUrl_.clear();

  const auto& m = UITheme::getInstance().getMetrics();
  const int side = m.contentSidePadding;
  const int index = catalogIndex();
  const apps::AppInfo* info = apps::registry().find(id_);
  const apps::StoreApp* app = index >= 0 ? &session_.catalog()[index] : nullptr;
  title_ = app ? app->label() : info ? info->label() : id_;

  // Hero: icon, name and meta, the buttons, then the strip.
  const int stripH = renderer.getLineHeight(UI_10_FONT_ID) + renderer.getLineHeight(SMALL_FONT_ID) + kStatsPad * 3;
  Block hero;
  hero.kind = Block::Kind::Hero;
  hero.height = static_cast<int16_t>(kHeroDisc + kHeroGap + chrome::kTouch + kHeroGap + stripH);
  blocks_.push_back(hero);
  const int buttonsY = contentTop() + kHeroDisc + kHeroGap;
  primaryRect_ = ::Rect{side, buttonsY, kButtonW, chrome::kTouch};
  if (app && installed()) uninstallRect_ = ::Rect{side + kButtonW + kButtonGap, buttonsY, kUninstallW, chrome::kTouch};
  if (!app && !(builtin_ && info)) primaryRect_ = ::Rect{};  // left the catalog: nothing to get

  if (app) {
    const char* review = app->mine ? apps::mineStatusLabel(app->status) : nullptr;
    stats_[0] = {tr(STR_APP_VERSION), app->version.c_str()};
    stats_[1] = {tr(STR_STORE3_INFO_SIZE), apps::sizeText(app->size)};
    if (review)
      stats_[2] = {tr(STR_MINE_STATUS), review};
    else if (!app->updated.empty())
      stats_[2] = {tr(STR_STORE3_INFO_UPDATED), app->updated.c_str()};
    else
      stats_[2] = {tr(STR_STORE3_INFO_CATEGORY), apps::categoryLabel(app->category.c_str(), app->categoryLabel.c_str())};

    addSection(tr(STR_STORE3_SEC_ABOUT));
    const size_t before = blocks_.size();
    addText(!app->description.empty() ? app->description.c_str() : app->summary.c_str(), Block::Kind::Text);
    if (!app->details.empty()) {
      if (blocks_.size() > before) {
        Block gap;
        gap.kind = Block::Kind::Gap;
        gap.height = static_cast<int16_t>(kParagraphGap);
        blocks_.push_back(gap);
      }
      addText(app->details.c_str(), Block::Kind::Text);
    }
    if (blocks_.size() == before) addText(tr(STR_STORE3_NO_DESC), Block::Kind::Text);

    if (!app->features.empty()) {
      addSection(tr(STR_STORE3_SEC_FEATURES));
      addText(app->features.c_str(), Block::Kind::Bullet);
    }
    if (!app->permissions.empty() || app->needsSetup) {
      addSection(tr(STR_STORE3_SEC_NEEDS));
      // API 8: permission names read as what they allow (apps::perms::label); free text as written.
      std::string needs;
      const char* text = app->permissions.c_str();
      while (*text) {
        const char* end = strchr(text, '\n');
        const std::string line(text, end ? static_cast<size_t>(end - text) : strlen(text));
        const apps::perms::Info* known = apps::perms::find(line.c_str());
        if (!needs.empty()) needs += '\n';
        needs += known ? I18N.get(apps::perms::label(known->bit)) : line;
        if (!end) break;
        text = end + 1;
      }
      addText(needs.c_str(), Block::Kind::Bullet);
      if (app->needsSetup) {
        addText(tr(STR_STORE3_NEEDS_SETUP), Block::Kind::Bullet);
        qrUrl_ = cloudlinks::endpoint(std::string("/connections?app=") + app->id.c_str());
        if (!qrUrl_.empty()) {
          Block qr;
          qr.kind = Block::Kind::Qr;
          qr.height = static_cast<int16_t>(kQr + kParagraphGap * 2);
          blocks_.push_back(qr);
          addText(tr(STR_STORE3_SETUP_HINT), Block::Kind::Text);
        }
      }
    }
    if (!app->changelog.empty()) {
      addSection(tr(STR_STORE3_SEC_CHANGELOG));
      addText(app->changelog.c_str(), Block::Kind::Text);
    }

    addSection(tr(STR_STORE3_SEC_INFO));
    addInfo(tr(STR_APP_VERSION), app->version.c_str());
    addInfo(tr(STR_LUA_KIND), app->light ? tr(STR_LUA_KIND_LIGHT) : tr(STR_LUA_KIND_NATIVE));
    if (review) addInfo(tr(STR_MINE_STATUS), review);
    if (info && info->installed() && info->version != app->version.c_str())
      addInfo(tr(STR_STORE3_INFO_INSTALLED), info->version);
    // Where the installed copy came from, when it is not this store's.
    if (info && info->installed() && (info->mineInstall || info->localInstall))
      addInfo(tr(STR_APP_SOURCE), info->mineInstall ? tr(STR_APP_SOURCE_MINE) : tr(STR_APP_SOURCE_LOCAL));
    addInfo(tr(STR_STORE3_INFO_SIZE), apps::sizeText(app->size));
    addInfo(tr(STR_STORE3_INFO_DEVELOPER), app->developer.c_str());
    addInfo(tr(STR_STORE3_INFO_CATEGORY), apps::categoryLabel(app->category.c_str(), app->categoryLabel.c_str()));
    addInfo(tr(STR_STORE3_INFO_UPDATED), app->updated.c_str());
    char text[64];
    if (app->downloads > 0) {
      snprintf(text, sizeof(text), tr(STR_STORE3_DOWNLOADS_FMT), static_cast<unsigned>(app->downloads));
      addInfo(tr(STR_STORE3_INFO_DOWNLOADS), text);
    }
    if (app->ratingCount > 0) {
      char avg[16];
      snprintf(avg, sizeof(avg), "%u.%u", app->ratingTenths / 10u, app->ratingTenths % 10u);
      snprintf(text, sizeof(text), tr(STR_STORE3_RATING_FMT), avg, static_cast<int>(app->ratingCount));
      addInfo(tr(STR_STORE3_INFO_RATING), text);
    }
    if (app->minFirmwareBuild > 0) {
      snprintf(text, sizeof(text), tr(STR_STORE3_BUILD_FMT), static_cast<int>(app->minFirmwareBuild));
      addInfo(tr(STR_STORE3_INFO_MIN_FW), text);
    }
    if (app->api > 0) addInfo(tr(STR_STORE3_INFO_API), std::to_string(app->api));
    addInfo(tr(STR_STORE3_INFO_ID), app->id.c_str());
  } else if (info) {
    const apps::BuiltinAbout about = apps::builtinAbout(info->id);
    char version[48];
    snprintf(version, sizeof(version), tr(STR_STORE3_BUILTIN_VERSION_FMT), BOBO_FIRMWARE_VERSION);
    const char* category = *about.category ? apps::categoryLabel(about.category) : tr(STR_STORE3_SYSTEM_APPS);
    stats_[0] = {tr(STR_APP_VERSION), BOBO_FIRMWARE_VERSION};
    stats_[1] = {tr(STR_STORE3_INFO_CATEGORY), category};
    stats_[2] = {tr(STR_STORE3_INFO_DEVELOPER), tr(STR_STORE3_DEVELOPER_BOBO)};

    addSection(tr(STR_STORE3_SEC_ABOUT));
    const char* description = *about.description ? about.description : info->description.c_str();
    addText(*description ? description : tr(STR_STORE3_NO_DESC), Block::Kind::Text);
    if (about.featureCount > 0) {
      addSection(tr(STR_STORE3_SEC_FEATURES));
      for (int i = 0; i < about.featureCount; ++i) addText(about.features[i], Block::Kind::Bullet);
    }
    addSection(tr(STR_STORE3_SEC_INFO));
    addInfo(tr(STR_APP_VERSION), version);
    addInfo(tr(STR_STORE3_INFO_DEVELOPER), tr(STR_STORE3_DEVELOPER_BOBO));
    addInfo(tr(STR_STORE3_INFO_CATEGORY), category);
    addInfo(tr(STR_STORE3_INFO_ID), info->id);
  }
  if (uninstallRect_.width == 0) focus_ = Focus::Primary;
  paginate();
}

void AppStoreDetailActivity::paginate() {
  pageStart_.assign(1, 0);
  const int band = contentBottom() - contentTop();
  int y = 0;
  for (size_t i = 0; i < blocks_.size(); ++i) {
    Block& block = blocks_[i];
    const bool heading = block.kind == Block::Kind::Section;
    const int need = block.height + (heading && i + 1 < blocks_.size() ? blocks_[i + 1].height : 0);
    if (y > 0 && y + need > band) {
      pageStart_.push_back(static_cast<int>(i));
      y = 0;
      if (block.kind == Block::Kind::Gap) {  // no blank line at the top of a page
        block.y = 0;
        block.height = 0;
        continue;
      }
    }
    block.y = static_cast<int16_t>(y);
    y += block.height;
  }
  page_ = std::clamp(page_, 0, static_cast<int>(pageStart_.size()) - 1);
}

int AppStoreDetailActivity::pageEnd() const {
  return page_ + 1 < static_cast<int>(pageStart_.size()) ? pageStart_[page_ + 1] : static_cast<int>(blocks_.size());
}

void AppStoreDetailActivity::showPage(const int page) {
  const int next = std::clamp(page, 0, static_cast<int>(pageStart_.size()) - 1);
  if (next == page_) return;
  page_ = next;
  qrPainted_ = false;
  requestUpdate();
}

// --- actions ------------------------------------------------------------------------

std::string AppStoreDetailActivity::primaryLabel() const {
  const int index = catalogIndex();
  if (index >= 0) return session_.actionLabel(index);
  return tr(STR_STORE3_OPEN);
}

bool AppStoreDetailActivity::primarySolid() const {
  const int index = catalogIndex();
  if (index < 0) return true;
  const auto action = session_.action(index);
  return action != AppStoreSession::Action::Downloading && action != AppStoreSession::Action::Waiting;
}

void AppStoreDetailActivity::primaryAction() {
  const int index = catalogIndex();
  if (index < 0) {
    if (builtin_) launch();
    return;
  }
  switch (session_.action(index)) {
    case AppStoreSession::Action::Get:
    case AppStoreSession::Action::Update:
      session_.install(index);
      requestUpdate();
      break;
    case AppStoreSession::Action::Open:
      launch();
      break;
    default:
      break;  // already on its way
  }
}

void AppStoreDetailActivity::launch() {
  const apps::AppInfo* info = apps::registry().find(id_);
  if (!info || info->builtin == apps::Builtin::Store) return;
  auto screen = apps::makeAppActivity(*info, renderer, mappedInput);
  if (!screen) return;  // 传输 replaced the whole stack, or out of memory
  startActivityForResult(std::move(screen), [this](const ActivityResult&) {
    RenderLock stateLock;  // result handlers run unlocked; render() reads blocks_ and the registry
    apps::registry().invalidate();
    apps::registry().list();
    layout();
    requestUpdate();
  });
}

void AppStoreDetailActivity::confirmUninstall() {
  auto confirm = makeUniqueNoThrow<AppUninstallActivity>(renderer, mappedInput, id_, title_.c_str());
  if (!confirm) return;
  startActivityForResult(std::move(confirm), [this](const ActivityResult&) {
    RenderLock stateLock;
    apps::registry().list();
    layout();
    requestUpdate();
  });
}

void AppStoreDetailActivity::loop() {
  RenderLock stateLock;  // render() reads blocks_, the catalog and the registry
  if (session_.poll()) {
    layout();
    requestUpdate();
  }
  using Button = MappedInputManager::Button;
  if (mappedInput.wasReleased(Button::Back)) {
    finish();
    return;
  }
  const int pages = static_cast<int>(pageStart_.size());
  int x = 0, y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    if (page_ != 0) return;
    if (contains(primaryRect_, x, y, kTapSlack)) {
      haptic_feedback::touchAction();
      primaryAction();
    } else if (contains(uninstallRect_, x, y, kTapSlack)) {
      haptic_feedback::touchAction();
      confirmUninstall();
    }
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
  if (mappedInput.wasReleased(Button::Down)) {
    showPage(page_ + 1);
    return;
  }
  if (mappedInput.wasReleased(Button::Up)) {
    showPage(page_ - 1);
    return;
  }
  if (mappedInput.hasTouch()) return;
  // Button boards: Left/Right pick a button, Confirm presses it (on the first page).
  if ((mappedInput.wasReleased(Button::Left) || mappedInput.wasReleased(Button::Right)) && uninstallRect_.width > 0) {
    focus_ = focus_ == Focus::Primary ? Focus::Uninstall : Focus::Primary;
    if (page_ != 0) showPage(0);
    requestUpdate();
    return;
  }
  if (mappedInput.wasReleased(Button::Confirm)) {
    if (page_ != 0 && pages > 1) {
      showPage(0);
    } else if (focus_ == Focus::Uninstall && uninstallRect_.width > 0) {
      confirmUninstall();
    } else if (primaryRect_.width > 0) {
      primaryAction();
    }
  }
}

// --- render -------------------------------------------------------------------------

void AppStoreDetailActivity::drawHero(const int top) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int side = m.contentSidePadding;
  const int index = catalogIndex();
  const apps::AppInfo* info = apps::registry().find(id_);
  const apps::StoreApp* app = index >= 0 ? &session_.catalog()[index] : nullptr;

  // Icon and the three lines beside it.
  const int cy = top + kHeroDisc / 2;
  const freeink::Icon* glyph = !app && info ? appicon::builtinGlyph(info->builtin) : nullptr;
  appicon::drawDisc(renderer, title_.c_str(), glyph, app ? session_.icon(index) : nullptr, side + kHeroDisc / 2, cy,
                    kHeroDisc, false);
  const int textX = side + kHeroDisc + kTextGap;
  const int textW = w - side - textX;
  std::string developer;
  std::string meta;
  if (app) {
    developer = app->developer.c_str();
    const char* review = app->mine ? apps::mineStatusLabel(app->status) : nullptr;
    meta = review ? review : apps::categoryLabel(app->category.c_str(), app->categoryLabel.c_str());
    meta += " · v";
    meta += app->version.c_str();
  } else if (info) {
    const apps::BuiltinAbout about = apps::builtinAbout(info->id);
    developer = tr(STR_STORE3_DEVELOPER_BOBO);
    meta = tr(STR_STORE3_SYSTEM_APPS);
    if (*about.category) {
      meta += " · ";
      meta += apps::categoryLabel(about.category);
    }
  }
  const int titleH = renderer.getLineHeight(UI_12_FONT_ID);
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int gap = ui::pick(4, 5);
  const int blockH = titleH + (developer.empty() ? 0 : gap + smallH) + gap + smallH;
  int y = cy - blockH / 2;
  // 轻应用 / 应用 right after the name; built-ins (系统应用) have none.
  const bool builtin = !app && info && info->builtin != apps::Builtin::None;
  const char* kind = app || info ? apps::appKindLabel(apps::appKind(builtin, app ? app->light : info->light())) : nullptr;
  const int tagPad = chrome::kGrid;
  const int tagGap = ui::pick(6, 8);
  const int tagW = kind ? renderer.getTextWidth(SMALL_FONT_ID, kind) + tagPad * 2 : 0;
  const auto name = renderer.truncatedText(UI_12_FONT_ID, title_.c_str(), std::max(0, textW - (tagW ? tagW + tagGap : 0)));
  renderer.drawText(UI_12_FONT_ID, textX, y, name.c_str());
  if (tagW) {
    const int tagH = std::min(titleH, smallH + ui::pick(2, 4));
    chrome::pill(renderer,
                 ::Rect{textX + renderer.getTextWidth(UI_12_FONT_ID, name.c_str()) + tagGap, y + (titleH - tagH) / 2,
                        tagW, tagH},
                 SMALL_FONT_ID, kind, false, chrome::kHairline);
  }
  y += titleH + gap;
  if (!developer.empty()) {
    renderer.drawText(SMALL_FONT_ID, textX, y, renderer.truncatedText(SMALL_FONT_ID, developer.c_str(), textW).c_str());
    y += smallH + gap;
  }
  renderer.drawText(SMALL_FONT_ID, textX, y, renderer.truncatedText(SMALL_FONT_ID, meta.c_str(), textW).c_str());

  // Buttons.
  const bool cursor = !mappedInput.hasTouch();
  if (primaryRect_.width > 0) {
    const std::string label = primaryLabel();
    chrome::pill(renderer, primaryRect_, UI_10_FONT_ID, label.c_str(), primarySolid());
    if (cursor && focus_ == Focus::Primary)
      chrome::strokeCapsule(renderer,
                            ::Rect{primaryRect_.x - kRingGap, primaryRect_.y - kRingGap,
                                   primaryRect_.width + kRingGap * 2, primaryRect_.height + kRingGap * 2},
                            chrome::kStroke);
  }
  if (uninstallRect_.width > 0) {
    chrome::pill(renderer, uninstallRect_, UI_10_FONT_ID, tr(STR_STORE3_UNINSTALL), false);
    if (cursor && focus_ == Focus::Uninstall)
      chrome::strokeCapsule(renderer,
                            ::Rect{uninstallRect_.x - kRingGap, uninstallRect_.y - kRingGap,
                                   uninstallRect_.width + kRingGap * 2, uninstallRect_.height + kRingGap * 2},
                            chrome::kStroke);
  }
  if (app) {
    if (const char* failure = session_.failure(index)) {
      const int fx = uninstallRect_.width > 0 ? uninstallRect_.x + uninstallRect_.width + kButtonGap
                                              : primaryRect_.x + primaryRect_.width + kButtonGap;
      const auto text = renderer.truncatedText(SMALL_FONT_ID, failure, w - side - fx);
      renderer.drawText(SMALL_FONT_ID, fx, chrome::textTop(renderer, SMALL_FONT_ID, primaryRect_.y, chrome::kTouch),
                        text.c_str());
    }
  }

  // The strip: three columns between hairlines.
  const int stripY = top + kHeroDisc + kHeroGap + chrome::kTouch + kHeroGap;
  const int valueH = renderer.getLineHeight(UI_10_FONT_ID);
  const int stripH = valueH + smallH + kStatsPad * 3;
  const int colW = (w - side * 2) / kStats;
  chrome::rule(renderer, side, stripY, w - side * 2);
  chrome::rule(renderer, side, stripY + stripH - chrome::kHairline, w - side * 2);
  for (int i = 0; i < kStats; ++i) {
    if (!stats_[i].first) continue;
    const int cx = side + colW * i + colW / 2;
    const auto value = renderer.truncatedText(UI_10_FONT_ID, stats_[i].second.c_str(), colW - chrome::kGrid);
    renderer.drawText(UI_10_FONT_ID, cx - renderer.getTextWidth(UI_10_FONT_ID, value.c_str()) / 2,
                      stripY + kStatsPad, value.c_str());
    const auto label = renderer.truncatedText(SMALL_FONT_ID, stats_[i].first, colW - chrome::kGrid);
    renderer.drawText(SMALL_FONT_ID, cx - renderer.getTextWidth(SMALL_FONT_ID, label.c_str()) / 2,
                      stripY + kStatsPad * 2 + valueH, label.c_str());
    if (i > 0) renderer.fillRect(side + colW * i, stripY + kStatsPad, chrome::kHairline, stripH - kStatsPad * 2, true);
  }
}

void AppStoreDetailActivity::drawBlock(const Block& block, const int top) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int side = m.contentSidePadding;
  char line[kLineBuf];
  switch (block.kind) {
    case Block::Kind::Hero:
      drawHero(top);
      return;
    case Block::Kind::Section: {
      const int ly = top + kSectionTop;
      chrome::sectionLabel(renderer, side, ly, block.text);
      const int ruleX = side + chrome::sectionLabelWidth(renderer, block.text) + chrome::kGrid;
      chrome::rule(renderer, ruleX, ly + renderer.getLineHeight(SMALL_FONT_ID) / 2, w - side - ruleX);
      return;
    }
    case Block::Kind::Text:
    case Block::Kind::Bullet: {
      memcpy(line, block.text, block.len);
      line[block.len] = '\0';
      int x = side;
      if (block.kind == Block::Kind::Bullet) {
        if (block.first) {
          const int lineH = renderer.getLineHeight(UI_10_FONT_ID);
          chrome::fillCircle(renderer, side + (kBulletIndent - kBulletDot) / 2 - kBulletDot / 2,
                             top + lineH / 2 - kBulletDot / 2, kBulletDot);
        }
        x += kBulletIndent;
      }
      renderer.drawText(UI_10_FONT_ID, x, top, line);
      return;
    }
    case Block::Kind::Info: {
      if (block.index < 0 || block.index >= static_cast<int>(info_.size())) return;
      const auto& [label, value] = info_[block.index];
      const int valueH = renderer.getLineHeight(UI_10_FONT_ID);
      renderer.drawText(SMALL_FONT_ID, side, chrome::textTop(renderer, SMALL_FONT_ID, top, block.height), label);
      const int labelW = renderer.getTextWidth(SMALL_FONT_ID, label);
      const auto fitted =
          renderer.truncatedText(UI_10_FONT_ID, value.c_str(), w - side * 2 - labelW - chrome::kGrid * 2);
      const int vw = renderer.getTextWidth(UI_10_FONT_ID, fitted.c_str());
      renderer.drawText(UI_10_FONT_ID, w - side - vw, top + (block.height - valueH) / 2, fitted.c_str());
      chrome::rule(renderer, side, top + block.height - chrome::kHairline, w - side * 2);
      return;
    }
    case Block::Kind::Qr:
      if (!qrUrl_.empty())
        QrUtils::drawQrCode(renderer, ::Rect{(w - kQr) / 2, top + kParagraphGap, kQr, kQr}, qrUrl_);
      return;
    case Block::Kind::Gap:
      return;
  }
}

void AppStoreDetailActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  GUI.drawHeader(renderer, ::Rect{0, m.topPadding, w, m.headerHeight}, title_.c_str(), nullptr, true);
  const int top = contentTop();
  const int end = pageEnd();
  bool qr = false;
  for (int i = pageStart_[page_]; i < end; ++i) {
    drawBlock(blocks_[i], top + blocks_[i].y);
    qr = qr || blocks_[i].kind == Block::Kind::Qr;
  }
  chrome::pageDots(renderer, ::Rect{0, contentBottom(), w, kDotsH}, static_cast<int>(pageStart_.size()), page_);
  if (!mappedInput.hasTouch()) {
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  // A QR code needs a clean refresh to scan; everything else stays FAST.
  if (qr && !qrPainted_) {
    renderer.promoteNextRefresh(HalDisplay::HALF_REFRESH);
    qrPainted_ = true;
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

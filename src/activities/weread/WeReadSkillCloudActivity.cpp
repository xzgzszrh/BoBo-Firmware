#include "WeReadSkillCloudActivity.h"

#include <ArduinoJson.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <bobo/net_wifi.h>
#include <bobo/os.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>

#include "CrossPointSettings.h"
#include <bobo/net.h>
#include "WeReadSkillClient.h"
#include "activities/ActivityManager.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/settings/BoBoAccountActivity.h"
#include "components/HeaderBackTapTarget.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "network/BoBoCloud.h"
#include "util/PsramJson.h"
#include "util/QrUtils.h"
#include <bobo/time.h>
using SkillClient = WeReadSkill::Client;  // not "Client": Arduino has a global class of that name

// One cloud request: the cloud status, after moving the old key when `move`.
// The page and the worker each hold a reference, so leaving the screen while a
// request runs lets it finish on its own.
struct WeReadSkillCloudJob {
  bool move = false;
  std::string key;  // the old key being moved; wiped as soon as it is sent
  std::atomic<bool> done{false};
  int moveStatus = 0;      // POST /key: HTTP status, -1 offline
  std::string moveResult;  // saved / unchanged / kept, or the error code
  SkillClient::CloudStatus status;
  ~WeReadSkillCloudJob() { std::fill(key.begin(), key.end(), '\0'); }
};

namespace {
constexpr uint32_t kWorkerStack = 12 * 1024;  // TLS, like the cloud app worker
constexpr uint32_t kRetryMs = 10 * 60 * 1000;  // the cloud takes 6 moves an hour per account
// BoBo Cloud answered but did not take the key: the next background try waits
// 6 hours after a server error (503 while the store lacks 微信读书 Skill), 1 hour
// after anything else (429: six moves an hour), across restarts (every lock is
// one on battery). The page's 重试 does not wait.
constexpr uint32_t kRefusedHoldS = 6 * 3600, kBusyHoldS = 3600;
constexpr time_t kValidEpoch = 1704067200;  // 2024-01-01: the clock is set
constexpr int kSide = ui::pick(28, 36);

// One request at a time, from the page or from tick().
std::weak_ptr<WeReadSkillCloudJob> current;
std::shared_ptr<WeReadSkillCloudJob> background;
uint32_t lastMove = 0, retrySpacing = kRetryMs;

void runJob(void* arg) {
  auto* holder = static_cast<std::shared_ptr<WeReadSkillCloudJob>*>(arg);
  std::shared_ptr<WeReadSkillCloudJob> job = std::move(*holder);
  delete holder;
  // BoBo Cloud brings the radio up for the request when it is down (up to 15 s);
  // -1 means it could not, and the status is not asked for then.
  if (job->move) {
    std::string body;
    {
      JsonDocument request;
      request["apiKey"] = job->key;
      serializeJson(request, body);
    }
    std::fill(job->key.begin(), job->key.end(), '\0');
    JsonDocument reply(psramJson());
    job->moveStatus = bobocloud::wereadRequest("POST", "/key", body, reply);
    std::fill(body.begin(), body.end(), '\0');
    job->moveResult = job->moveStatus == 200 ? (reply["status"] | "") : (reply["error"] | "");
    LOG_INF("WRSKILL", "key move: status=%d %s", job->moveStatus, job->moveResult.c_str());
  }
  if (job->moveStatus >= 0)
    SkillClient::getInstance().fetchCloudStatus(job->status);
  else
    job->status.http = -1;
  job->done.store(true);
  job.reset();
  bobo::os::task_exit();
}

std::shared_ptr<WeReadSkillCloudJob> launch(const bool move) {
  if (auto running = current.lock()) return running;
  auto job = std::make_shared<WeReadSkillCloudJob>();
  job->move = move && SETTINGS.wereadLegacyKey[0];
  if (job->move) {
    job->key = SETTINGS.wereadLegacyKey;
    lastMove = bobo::time::millis();
  }
  auto* holder = new (std::nothrow) std::shared_ptr<WeReadSkillCloudJob>(job);
  if (!holder || !bobo::os::spawn({"wr_skill_cloud", kWorkerStack, 1, bobo::os::Core::Background}, runJob, holder)) {
    delete holder;
    LOG_ERR("WRSKILL", "cannot start the cloud request");
    return nullptr;
  }
  current = job;
  return job;
}

// The old key leaves the device: wiped in RAM and the settings saved, last.
void forgetKey() {
  if (!SETTINGS.wereadLegacyKey[0]) return;
  memset(SETTINGS.wereadLegacyKey, 0, sizeof(SETTINGS.wereadLegacyKey));
  SETTINGS.wereadKeyMove = 0;
  SETTINGS.wereadKeyRetryAt = 0;
  if (SETTINGS.saveToFile())
    LOG_INF("WRSKILL", "the old Skill key was removed from the device");
  else
    LOG_ERR("WRSKILL", "old Skill key wiped in RAM, settings save failed");
}

enum class Outcome : uint8_t { Moved, Kept, Invalid, NotBound, Offline, Refused };
// The cloud's answer to a move. Saved, unchanged, kept (the cloud already had a
// key) and a key WeRead did not accept all end it: the device copy goes. Else
// the key stays for the next try (a refusal holds the background tries back).
Outcome settle(const WeReadSkillCloudJob& job) {
  if (job.moveStatus == 200) {
    forgetKey();
    SkillClient::getInstance().noteCloudState(SkillClient::CloudState::Ready);
    return job.moveResult == "kept" ? Outcome::Kept : Outcome::Moved;
  }
  if (job.moveStatus == 400 && job.moveResult == "invalid_key") {
    forgetKey();
    return Outcome::Invalid;
  }
  if (job.moveStatus == 403) return Outcome::NotBound;
  if (job.moveStatus < 0) {
    retrySpacing = kRetryMs;
    return Outcome::Offline;
  }
  const uint32_t hold = job.moveStatus >= 500 ? kRefusedHoldS : kBusyHoldS;
  retrySpacing = hold * 1000;
  const time_t now = time(nullptr);
  if (now >= kValidEpoch) {
    SETTINGS.wereadKeyRetryAt = static_cast<uint32_t>(now) + hold;
    SETTINGS.saveToFile();
  }
  LOG_INF("WRSKILL", "BoBo Cloud did not take the key (HTTP %d %s): next background try in %u min",
          job.moveStatus, job.moveResult.c_str(), static_cast<unsigned>(hold / 60));
  return Outcome::Refused;
}
}  // namespace

WeReadSkillCloudActivity::WeReadSkillCloudActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, Mode mode)
    : Activity("WeReadSkillCloud", renderer, mappedInput), mode_(mode) {}

void WeReadSkillCloudActivity::tick(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  if (background && background->done.load()) {
    if (background->move)
      LOG_INF("WRSKILL", "background key move finished: outcome=%u", static_cast<unsigned>(settle(*background)));
    background.reset();
  }
  if (!SETTINGS.wereadLegacyKey[0]) return;
  static uint32_t lastPoll = 0;
  const uint32_t now = bobo::time::millis();
  if (now - lastPoll < 2000) return;
  lastPoll = now;
  if (!SETTINGS.wereadKeyMove) {
    if (!activityManager.canShowSystemPrompt()) return;
    if (auto page = makeUniqueNoThrow<WeReadSkillCloudActivity>(renderer, mappedInput, Mode::Move)) {
      LOG_INF("WRSKILL", "an old Skill key waits on the device: asking to move or delete it");
      activityManager.pushActivity(std::move(page));
    }
    return;
  }
  // A chosen move is retried only while the radio is up for something else (a
  // network window, the WeRead pages): it never brings the radio up on its own.
  const time_t wall = time(nullptr);
  const bool held = wall >= kValidEpoch && static_cast<uint32_t>(wall) < SETTINGS.wereadKeyRetryAt;
  if (background || !current.expired() || !bobocloud::status().bound || !bobo::net::online() || held ||
      (lastMove && now - lastMove < retrySpacing))
    return;
  LOG_INF("WRSKILL", "retrying the key move in the background");
  background = launch(true);
}

void WeReadSkillCloudActivity::onEnter() {
  Activity::onEnter();
  if (mode_ == Mode::Move && SETTINGS.wereadLegacyKey[0]) {
    if (SETTINGS.wereadKeyMove)
      chooseMove();  // chosen earlier and not done yet: try it now
    else
      state_ = State::Ask;
  } else if (!bobocloud::status().bound) {
    state_ = State::NotBound;
  } else {
    startJob(false);  // its request brings the radio up when it is down
  }
  requestUpdate();
}

void WeReadSkillCloudActivity::onExit() {
  job_.reset();
  Activity::onExit();
}

bool WeReadSkillCloudActivity::preventAutoSleep() { return job_ != nullptr; }

void WeReadSkillCloudActivity::startJob(const bool move) {
  if (job_) return;
  job_ = launch(move);
  if (!job_) {
    state_ = State::Failed;
    return;
  }
  state_ = job_->move ? State::Moving : State::Checking;
  selected_ = 0;
}

// 迁移到云端: the user's go-ahead is kept, so a move that cannot finish now
// is retried by tick() once the device is bound and online.
void WeReadSkillCloudActivity::chooseMove() {
  if (!SETTINGS.wereadKeyMove) {
    SETTINGS.wereadKeyMove = 1;
    SETTINGS.saveToFile();
  }
  if (!bobocloud::status().bound)
    state_ = State::NotBound;
  else
    startJob(true);
  selected_ = 0;
}

void WeReadSkillCloudActivity::finishJob() {
  auto job = std::move(job_);
  const auto& s = job->status;
  if (s.http == 200) {
    setupUrl_ = s.setupUrl;
    keyHint_ = s.keyHint;
  }
  if (job->move) {
    switch (settle(*job)) {
      case Outcome::Moved:
        state_ = State::Moved;
        break;
      case Outcome::Kept:
        state_ = State::Kept;
        break;
      case Outcome::Invalid:
        state_ = State::Invalid;
        break;
      case Outcome::NotBound:
        state_ = State::NotBound;
        break;
      case Outcome::Offline:
        state_ = State::Offline;
        break;
      case Outcome::Refused:
        state_ = State::Refused;
        break;
    }
  } else if (s.http == 200) {
    state_ = s.configured ? State::Ready : State::Missing;
  } else if (s.http == 403) {
    state_ = State::NotBound;
  } else if (s.http < 0 && !bobo::net::online()) {
    state_ = State::Offline;
  } else {
    state_ = State::Failed;
  }
  selected_ = 0;
  requestUpdate();
}

bool WeReadSkillCloudActivity::canLeave() const {
  return mode_ == Mode::Manage || (state_ != State::Ask && state_ != State::Moving);
}

int WeReadSkillCloudActivity::optionCount() const {
  switch (state_) {
    case State::Checking:
    case State::Moving:
      return 0;
    case State::Ask:
    case State::NotBound:
    case State::Failed:
    case State::Refused:
    case State::Missing:
      return 2;
    case State::Offline:
      return 3;
    default:
      return 1;
  }
}

WeReadSkillCloudActivity::Option WeReadSkillCloudActivity::optionAt(const int index) const {
  switch (state_) {
    case State::Ask:
      return index == 0 ? Option::Move : Option::Delete;
    case State::NotBound:
      return index == 0 ? Option::SignIn : Option::Done;
    case State::Offline:
      return index == 0 ? Option::Retry : index == 1 ? Option::Wifi : Option::Done;
    case State::Failed:
    case State::Refused:
      return index == 0 ? Option::Retry : Option::Done;
    case State::Missing:
      return index == 0 ? Option::Refresh : Option::Done;
    default:
      return Option::Done;
  }
}

const char* WeReadSkillCloudActivity::optionLabel(const Option option) const {
  switch (option) {
    case Option::Move:
      return tr(STR_AIMCP_MIGRATE);
    case Option::Delete:
      return tr(STR_WRK_DELETE_KEY);
    case Option::SignIn:
      return tr(STR_CLOUD_SIGN_IN);
    case Option::Wifi:
      return tr(STR_WIFI_NETWORKS);
    case Option::Retry:
      return tr(STR_AIMCP_RETRY);
    case Option::Refresh:
      return tr(STR_AIMCP_REFRESH);
    case Option::Done:
      return optionCount() == 1 || mode_ == Mode::Move ? tr(STR_AIMCP_DONE) : tr(STR_BACK);
  }
  return "";
}

void WeReadSkillCloudActivity::activate(const Option option) {
  const bool move = mode_ == Mode::Move && SETTINGS.wereadLegacyKey[0];
  switch (option) {
    case Option::Move:
      chooseMove();
      requestUpdate();
      break;
    case Option::Delete:
      forgetKey();
      state_ = State::Deleted;
      selected_ = 0;
      requestUpdate();
      break;
    case Option::Retry:
    case Option::Refresh:
      if (move)
        chooseMove();
      else
        startJob(false);
      requestUpdate();
      break;
    case Option::SignIn:
      if (auto page = makeUniqueNoThrow<BoBoAccountActivity>(renderer, mappedInput))
        startActivityForResult(std::move(page), [this, move](const ActivityResult&) {
          if (bobocloud::status().bound) startJob(move);
          requestUpdate();
        });
      break;
    case Option::Wifi:
      if (auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput, false))
        startActivityForResult(std::move(wifi), [this, move](const ActivityResult& result) {
          if (!result.isCancelled && bobo::net::online()) startJob(move);
          requestUpdate();
        });
      break;
    case Option::Done:
      finish();
      break;
  }
}

bool WeReadSkillCloudActivity::showsQr() const {
  if (setupUrl_.empty()) return false;
  return state_ == State::Missing || state_ == State::Invalid || (state_ == State::Ready && mode_ == Mode::Manage);
}

void WeReadSkillCloudActivity::loop() {
  if (job_ && job_->done.load()) {
    finishJob();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (canLeave()) finish();
    return;
  }
  const int count = optionCount();
  int x = 0, y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    if (HeaderBackTapTarget::contains(x, y)) {
      if (canLeave()) finish();
      return;
    }
    if (count && y >= menuTop_ && y < menuTop_ + count * rowHeight_ && x >= kSide / 2 &&
        x < renderer.getScreenWidth() - kSide / 2) {
      selected_ = (y - menuTop_) / rowHeight_;
      activate(optionAt(selected_));
      return;
    }
  }
  if (!count) return;
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activate(optionAt(std::clamp(selected_, 0, count - 1)));
    return;
  }
  buttonNavigator_.onNext([&] {
    selected_ = (selected_ + 1) % count;
    requestUpdate();
  });
  buttonNavigator_.onPrevious([&] {
    selected_ = (selected_ + count - 1) % count;
    requestUpdate();
  });
}

void WeReadSkillCloudActivity::render(RenderLock&&) {
  const int w = renderer.getScreenWidth(), h = renderer.getScreenHeight();
  const auto& m = UITheme::getInstance().getMetrics();
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_AIMCP_SKILL_TITLE), nullptr, canLeave());
  const int textWidth = w - kSide * 2;
  const int bottom = h - m.buttonHintsHeight - ui::pick(16, 20);
  int y = m.topPadding + m.headerHeight + ui::pick(20, 26);

  const bool move = mode_ == Mode::Move;
  const char* headline = "";
  const char* body = "";
  char line[256];
  switch (state_) {
    case State::Ask:
      headline = tr(STR_WRK_MOVE_TITLE);
      body = tr(STR_WRK_MOVE_BODY);
      break;
    case State::Checking:
      headline = tr(STR_AIMCP_CHECKING);
      break;
    case State::Moving:
      headline = tr(STR_AIMCP_MIGRATING);
      break;
    case State::NotBound:
      headline = tr(STR_PLANNER_NOT_BOUND);
      body = move ? tr(STR_WRK_MOVE_LATER) : tr(STR_AIMCP_NOT_BOUND_BODY);
      break;
    case State::Offline:
      headline = tr(STR_AIMCP_OFFLINE);
      body = move ? tr(STR_WRK_MOVE_LATER) : tr(STR_AIMCP_MOVED_BODY);
      break;
    case State::Failed:
      headline = tr(STR_AIMCP_FAILED);
      if (move) body = tr(STR_WRK_MOVE_LATER);
      break;
    case State::Refused:
      headline = tr(STR_WRK_CLOUD_NOT_READY);
      body = tr(STR_WRK_CLOUD_LATER);
      break;
    case State::Missing:
      headline = tr(STR_AIMCP_MOVED_TITLE);
      body = tr(STR_AIMCP_MOVED_BODY);
      break;
    case State::Ready:
      if (!keyHint_.empty()) {
        snprintf(line, sizeof(line), tr(STR_AIMCP_READY_FMT), keyHint_.c_str());
        headline = line;
      } else {
        headline = tr(STR_AIMCP_READY);
      }
      body = tr(STR_AIMCP_MOVED_BODY);
      break;
    case State::Moved:
      headline = tr(STR_AIMCP_MIGRATED);
      break;
    case State::Kept:
      headline = tr(STR_AIMCP_KEPT);
      break;
    case State::Invalid:
      headline = tr(STR_AIMCP_INVALID_KEY);
      break;
    case State::Deleted:
      headline = tr(STR_WRK_KEY_DELETED);
      break;
  }
  for (const auto& text : renderer.wrappedText(UI_12_FONT_ID, headline, textWidth, 3, EpdFontFamily::BOLD)) {
    renderer.drawText(UI_12_FONT_ID, kSide, y, text.c_str(), true, EpdFontFamily::BOLD);
    y += renderer.getLineHeight(UI_12_FONT_ID) + ui::pick(4, 6);
  }
  y += ui::pick(8, 10);
  if (*body) {
    for (const auto& text : renderer.wrappedText(UI_10_FONT_ID, body, textWidth, 7)) {
      renderer.drawText(UI_10_FONT_ID, kSide, y, text.c_str());
      y += renderer.getLineHeight(UI_10_FONT_ID) + ui::pick(4, 6);
    }
  }

  const int count = optionCount();
  rowHeight_ = ui::px(64);
  menuTop_ = bottom - count * rowHeight_;
  const bool qr = showsQr();
  if (qr) {
    const int caption = renderer.getLineHeight(SMALL_FONT_ID) + ui::pick(10, 12);
    const int size = std::min({ui::pick(220, 276), textWidth, menuTop_ - y - caption - ui::pick(12, 16)});
    if (size >= ui::px(120)) {
      QrUtils::drawQrCode(renderer, Rect{(w - size) / 2, y + ui::pick(6, 8), size, size}, setupUrl_);
      renderer.drawCenteredText(SMALL_FONT_ID, y + ui::pick(6, 8) + size + ui::pick(8, 10),
                                state_ == State::Ready ? tr(STR_AIMCP_MANAGE_HINT) : tr(STR_AIMCP_SCAN_HINT));
    }
  }
  for (int i = 0; i < count; ++i) {
    const int top = menuTop_ + i * rowHeight_;
    renderer.drawLine(kSide, top, w - kSide, top, ui::pick(1, 2), true);
    if (!mappedInput.hasTouch() && selected_ == i)
      renderer.fillRect(kSide - ui::pick(10, 12), top + ui::pick(14, 17), ui::pick(3, 4), rowHeight_ - ui::pick(28, 34));
    renderer.drawText(UI_12_FONT_ID, kSide, top + (rowHeight_ - renderer.getLineHeight(UI_12_FONT_ID)) / 2,
                      optionLabel(optionAt(i)), true, i == 0 ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
    renderer.drawText(UI_10_FONT_ID, w - kSide - ui::px(14), top + (rowHeight_ - renderer.getLineHeight(UI_10_FONT_ID)) / 2,
                      ">");
  }
  const auto labels = mappedInput.mapLabels(canLeave() ? tr(STR_BACK) : "", count ? tr(STR_SELECT) : "",
                                            count ? tr(STR_DIR_UP) : "", count ? tr(STR_DIR_DOWN) : "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  const bool halfRefresh = qr && !qrPainted_;
  qrPainted_ = qr;
  renderer.displayBuffer(halfRefresh ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
}

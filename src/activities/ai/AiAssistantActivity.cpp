#include "AiAssistantActivity.h"
#include <bobo/time.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <I18n.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include <bobo/input.h>

#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "activities/ai/AiTapRoute.h"
#include "activities/ai/HabitConsentActivity.h"
#include "activities/network/WifiSelectionActivity.h"
#include "agent/AgentContext.h"
#include "ai/VoiceAssistant.h"
#include "ai/VoiceAudio.h"
#include "components/PlannerUi.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "planner/Agenda.h"
#include "planner/PlannerTable.h"
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#if __has_include("pet/PetArt.h") && __has_include("pet/PetStore.h")
#include "network/BoBoCloud.h"
#include "pet/PetArt.h"
#include "pet/PetEvolution.h"
#include "pet/PetFace.h"
#include "pet/PetHome.h"
#include "pet/PetSprites.h"
#if BOBO_PET_HOME
#include "pet/PetStore.h"  // the cloud-confirmed level/form, the affection hop
#endif
#define BOBO_CHAT_PET 1
#endif

// The AI conversation overlay (numbers from the design
// mockup): a floating dialog card that
// holds only the dialog (provider + mic state, the user's words right, the AI's reply
// left, the end hint), and the pet floating over the page in the lower area. The page
// underneath is kept as it was (a PSRAM copy of the framebuffer restored every frame).

namespace {

using voice::Phase;
namespace chrome = ui::chrome;

// E-ink fast refreshes take ~0.5 s; streaming transcript deltas arrive faster.
constexpr uint32_t kMinRenderGapMs = 700;
// The overlay closes itself this long after a session ends without an error.
constexpr uint32_t kCloseAfterEndMs = 1500;
// One side-key press changes the speaker volume by this many percent.
constexpr int kVolumeStep = 10;
// Pet animation (AI-OVERLAY.md): one frame per refresh, blink every 5-8 s while idle,
// nothing after 30 s without interaction.
constexpr uint32_t kAnimFrameMs = 700;
constexpr uint32_t kBlinkMinMs = 5000;
constexpr uint32_t kBlinkJitterMs = 3000;
constexpr uint32_t kIdleStopMs = 30000;

// Lines per paragraph before wrapLines() ellipsizes; far more than the card shows.
constexpr int kWrapLines = 64;

// Wraps text to `maxWidth`, paragraph by paragraph (blank ones are dropped).
std::vector<std::string> wrap(const GfxRenderer& r, const int fontId, const char* text, const int maxWidth) {
  std::vector<std::string> lines;
  for (const char* p = text; *p;) {
    const char* end = strchr(p, '\n');
    if (!end) end = p + strlen(p);
    std::string para(p, end);
    if (!para.empty() && para.back() == '\r') para.pop_back();
    if (para.find_first_not_of(' ') != std::string::npos) {
      auto part = plannerui::wrapLines(r, fontId, para, maxWidth, kWrapLines);
      lines.insert(lines.end(), std::make_move_iterator(part.begin()), std::make_move_iterator(part.end()));
    }
    p = *end ? end + 1 : end;
  }
  return lines;
}

// Keeps the last `maxLines` lines; a cut-off head is marked with an ellipsis.
void keepTail(const GfxRenderer& r, const int fontId, std::vector<std::string>& lines, const size_t maxLines,
              const int maxWidth) {
  if (lines.size() <= maxLines || maxLines == 0) return;
  lines.erase(lines.begin(), lines.end() - static_cast<long>(maxLines));
  const std::string first = std::move(lines.front());
  size_t cut = 0;
  std::string marked = "…" + first;
  while (cut < first.size() && r.getTextWidth(fontId, marked.c_str()) > maxWidth) {
    do {
      ++cut;
    } while (cut < first.size() && (static_cast<unsigned char>(first[cut]) & 0xC0) == 0x80);
    marked = "…" + first.substr(cut);
  }
  lines.front() = std::move(marked);
}

// Keeps the first `maxLines` lines; the last kept one ends in an ellipsis (AI-OVERLAY.md).
void keepHead(const GfxRenderer& r, const int fontId, std::vector<std::string>& lines, const size_t maxLines,
              const int maxWidth) {
  if (lines.size() <= maxLines || maxLines == 0) return;
  lines.resize(maxLines);
  lines.back() = r.truncatedText(fontId, (lines.back() + "…").c_str(), maxWidth);
}

// The provider name of the card's top line.
const char* providerName(voice::Route route) {
  switch (route) {
    case voice::Route::Xiaozhi:
      return tr(STR_AI_ROUTE_XIAOZHI);
    case voice::Route::Cloud:
      return tr(STR_GUIDE_AI_BOBO);
    default:
      return tr(STR_AI_ROUTE_NONE);
  }
}

// A tap on a pill, with a little slop: the small ones are narrower than a fingertip.
bool hit(const Rect& rect, const int x, const int y) {
  const int slop = ui::px(8);
  return rect.width > 0 && x >= rect.x - slop && x < rect.x + rect.width + slop && y >= rect.y - slop &&
         y < rect.y + rect.height + slop;
}

#if defined(BOBO_CHAT_PET)
// A square 1-bit mask (1 = ink), drawn in `ink`.
void drawMask(const GfxRenderer& r, const uint8_t* bits, int size, int x, int y, bool ink) {
  const int stride = (size + 7) / 8;
  for (int row = 0; row < size; ++row)
    for (int col = 0; col < size; ++col)
      if (bits[row * stride + col / 8] & (0x80 >> (col % 8))) r.fillRect(x + col, y + row, 1, 1, ink);
}
#endif

}  // namespace

void AiAssistantActivity::onEnter() {
  Activity::onEnter();
  renderedRevision_ = UINT32_MAX;
  // A2: the first BoBo chat opened by the AI key (2.6, PET-APP-PLAN.md; before: from
  // the pet page) asks once whether BoBo may use the reading habits; the question
  // opens from loop() (no push from onEnter). Only for
  // BoBo - a Xiaozhi chat never carries BoBo's reading habits or memory
  // (agent::shouldAskHabits checks the route as well).
  askPending_ = (entry_ == Entry::Key || entry_ == Entry::Pet) &&
                static_cast<voice::Route>(SETTINGS.aiVoiceRoute) == voice::Route::Cloud && agent::shouldAskHabits();
  if (askPending_) return;
  startSession();
}

void AiAssistantActivity::startSession() {
  closing_ = false;
  endedAt_ = 0;
#if defined(BOBO_CHAT_PET)
  petAccount_ = bobocloud::ownerEpoch();
  pet::showEmotion("neutral");
  petFace_ = static_cast<uint8_t>(pet::Face::Neutral);
#if BOBO_PET_HOME
  pet::Snapshot known{};
  const bool knownPet = pet::lastSnapshot(petAccount_, known);
  petLevel_ = knownPet ? known.level : 0;
  petForm_ = knownPet ? known.form : 0;
  petRevision_ = pet::ledgerRevision();
#endif  // 2.6: always the base 团子 (level 0, form 0), pet/PetHome.h
  petAnim_ = PetAnim::None;
  lastActivityAt_ = bobo::time::millis();
  nextBlinkAt_ = lastActivityAt_ + kBlinkMinMs;
#endif
  // Disabled/invalid routes report a local error without preparing the radio.
  // Never blocks: a session still tearing down is restarted when it is done.
  voice::assistant().start(static_cast<voice::Route>(SETTINGS.aiVoiceRoute));
  requestUpdate();
}

void AiAssistantActivity::onVoiceKey() {
  // An overlay that was closing, its pop dropped for this key, opens again instead.
  if (closing_) {
    startSession();
    return;
  }
  // While the AI thinks or talks the key cuts it off and the microphone listens
  // again, like a tap on the screen. Otherwise it ends the chat (再按 AI 键结束).
  if (interruptReply()) return;
  // The frame on screen was still in a reply (it ended meanwhile): a press meant
  // for the reply does not end the chat.
  if (liveShown_.exchange(false)) {
    requestUpdate();
    return;
  }
  close();
}

bool AiAssistantActivity::replyLive() const {
  auto& assistant = voice::assistant();
  voice::Snapshot s;
  assistant.snapshot(s);
  return assistant.running() && (s.phase == Phase::Thinking || s.phase == Phase::Speaking);
}

bool AiAssistantActivity::interruptReply() {
  // With 说话打断 off this is the only way in: the microphone is off while a reply plays.
  if (!replyLive()) return false;
  voice::assistant().interrupt();
  requestUpdate();
  return true;
}

void AiAssistantActivity::onExit() {
  takeContextAck();
  voice::assistant().stop();
  if (volumeChanged_) SETTINGS.saveToFile();
  volumeChanged_ = false;
  // AI-OVERLAY.md: closing gives the whole page back with one cleaning refresh. The
  // caller holds the render lock (ActivityManager::exitActivity).
  if (underlay_ && underlaySize_ == renderer.getBufferSize() && renderer.getFrameBuffer()) {
    memcpy(renderer.getFrameBuffer(), underlay_.get(), underlaySize_);
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
  }
  underlay_.reset();
  underlaySize_ = 0;
  Activity::onExit();
}

bool AiAssistantActivity::preventAutoSleep() { return voice::assistant().running(); }

bool AiAssistantActivity::handleHomeGesture() {
  close();
  return true;
}

void AiAssistantActivity::close() {
  if (closing_) return;
  closing_ = true;
  voice::assistant().stop();
  finish();
}

void AiAssistantActivity::adjustVolume(const int step) {
  voice::setSpeakerVolume(voice::voiceAudio().volume() + step);
  volumeChanged_ = true;
#if defined(BOBO_CHAT_PET)
  lastActivityAt_ = bobo::time::millis();
#endif
  requestUpdate();
}

void AiAssistantActivity::openWifi() {
  auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput, false);
  if (!wifi) return;
  // The list covers the page under the overlay: the overlay closes when the list
  // returns (that page redraws), and the AI key starts the next chat.
  startActivityForResult(std::move(wifi), [this](const ActivityResult&) { close(); });
}

void AiAssistantActivity::askHabits() {
  // The overlay floats over the page the chat was opened on, not over the question:
  // keep that page now, before the question draws into the framebuffer (the first
  // restoreUnderlay() takes the copy).
  {
    RenderLock lock;
    restoreUnderlay();
  }
  auto ask = makeUniqueNoThrow<HabitConsentActivity>(renderer, mappedInput);
  if (!ask) {
    startSession();
    return;
  }
  startActivityForResult(std::move(ask), [this](const ActivityResult& result) {
    const auto* choice = std::get_if<MenuResult>(&result.data);
    // Answered either way, or dismissed: asked once, never on its own again.
    agent::answerHabits(!result.isCancelled && choice && choice->action == 1);
    if (result.isCancelled) {
      close();  // Back from the question leaves the chat too
      return;
    }
    renderedRevision_ = UINT32_MAX;
    startSession();
  });
}

void AiAssistantActivity::takeContextAck() {
  agent::Ack ack;
  if (voice::assistant().takeContextAck(ack)) agent::applyAck(ack);
}

void AiAssistantActivity::loop() {
  if (askPending_) {
    askPending_ = false;
    askHabits();
    return;
  }
  takeContextAck();
  if (closing_) return;
  auto& assistant = voice::assistant();
#if defined(BOBO_CHAT_PET)
  // The assistant's emotions and completed turns reach the pet through the
  // system pump (pet/PetBridge.cpp, every main-loop pass, whatever page is in
  // front); this overlay draws the shared face, the cloud-confirmed level/form
  // (BOBO_PET_HOME; 2.6: the base 团子) and the pet's own small animation.
  const uint32_t now = bobo::time::millis();
  const auto current = bobocloud::ownerEpoch();
  if (current != petAccount_) {
    petAccount_ = current;
    pet::showEmotion("neutral");
  }
  const auto face = static_cast<uint8_t>(pet::currentFace());
  const bool faceChanged = petFace_.exchange(face) != face;
#if BOBO_PET_HOME
  pet::Snapshot known{};
  const bool knownPet = pet::lastSnapshot(current, known);
  const uint8_t level = knownPet ? known.level : 0;
  const uint8_t form = knownPet ? known.form : 0;
  const bool levelChanged = petLevel_.exchange(level) != level;
  bool petChanged = faceChanged || levelChanged || petForm_.exchange(form) != form;
#else
  bool petChanged = faceChanged;
#endif
  if (assistant.revision() != activityRevision_) {
    activityRevision_ = assistant.revision();
    lastActivityAt_ = now;
  }
  voice::Snapshot phase;
  assistant.snapshot(phase);
  const bool idlePhase = phase.phase == Phase::Listening || phase.phase == Phase::Idle ||
                         phase.phase == Phase::Connecting || phase.phase == Phase::Error;
  const auto anim = petAnim_.load();
#if BOBO_PET_HOME
  const uint32_t revision = pet::ledgerRevision();
  const bool gained = revision != petRevision_;
  petRevision_ = revision;
#else
  constexpr bool gained = false;  // 2.6: no affection, so no hop (pet/PetHome.h)
#endif
  if (gained) {  // affection gained (an AI turn's reward): squash, then jump
    petAnim_ = PetAnim::Squash;
    animAt_ = now;
    lastActivityAt_ = now;
    petChanged = true;
  } else if (anim == PetAnim::Squash && now - animAt_ >= kAnimFrameMs) {
    petAnim_ = PetAnim::Jump;
    animAt_ = now;
    petChanged = true;
  } else if ((anim == PetAnim::Jump || anim == PetAnim::Blink) && now - animAt_ >= kAnimFrameMs) {
    petAnim_ = PetAnim::None;
    nextBlinkAt_ = now + kBlinkMinMs + (now * 7919u) % kBlinkJitterMs;
    petChanged = true;
  } else if (anim == PetAnim::None && idlePhase && face == static_cast<uint8_t>(pet::Face::Neutral) &&
             now - lastActivityAt_ < kIdleStopMs && static_cast<int32_t>(now - nextBlinkAt_) >= 0) {
    petAnim_ = PetAnim::Blink;
    animAt_ = now;
    petChanged = true;
  }
  if (petChanged) requestUpdate();  // includes the expression expiring
#endif
  // The side keys are the volume rocker (vol+ = Up, vol- = Down).
  if (voice::VoiceAudio::hasSpeaker()) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Up)) adjustVolume(kVolumeStep);
    if (mappedInput.wasPressed(MappedInputManager::Button::Down)) adjustVolume(-kVolumeStep);
  }
  // Confirm never reaches here on touch boards (ActivityManager turns it into
  // onVoiceKey()); without touch the overlay is only opened from settings.
  if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
    mappedInput.swallowRelease(MappedInputManager::Button::Confirm);
    onVoiceKey();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) || mappedInput.wasBackGesture()) {
    close();
    return;
  }
  int tx = 0;
  int ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty)) {
    Targets at;
    {
      RenderLock lock;
      at = targets_;
    }
    const Rect& card = at.sheet;
    aitap::Tap tap;
    tap.replyLive = replyLive();
    tap.liveShown = liveShown_.load();
    tap.inCard = ty >= card.y && ty < card.y + card.height && tx >= card.x && tx < card.x + card.width;
    tap.onUndo = hit(at.undo, tx, ty);
    tap.onPrimary = hit(at.primary, tx, ty);
    tap.onDismiss = hit(at.dismiss, tx, ty);
    switch (aitap::route(tap)) {
      case aitap::Action::Interrupt:
        if (interruptReply()) haptic_feedback::touchAction();
        return;
      case aitap::Action::Swallow:
        liveShown_ = false;
        requestUpdate();
        return;
      case aitap::Action::Close:
        close();
        return;
      case aitap::Action::Undo:
        // 撤销: the planner table drops the row now, the cloud with the next sync.
        if (voice::assistant().undoCard(at.card)) {
          planner::act(at.card, "drop");
          requestUpdate();
        }
        break;
      case aitap::Action::Primary:
        if (at.wifi) {
          openWifi();
          return;
        }
        startSession();
        break;
      case aitap::Action::None:
        break;
    }
  }

  if (!assistant.running()) {
    voice::Snapshot s;
    assistant.snapshot(s);
    if (s.phase == Phase::Idle) {
      if (!endedAt_) endedAt_ = bobo::time::millis();
      if (bobo::time::millis() - endedAt_ > kCloseAfterEndMs) {
        close();
        return;
      }
    }
  }
  const uint32_t sinceRender = bobo::time::millis() - lastRenderAt_;
  if (assistant.revision() != renderedRevision_ && sinceRender >= kMinRenderGapMs) requestUpdate();
}

void AiAssistantActivity::restoreUnderlay() {
  uint8_t* fb = renderer.getFrameBuffer();
  const size_t size = renderer.getBufferSize();
  if (!fb || !size) return;
  if (!underlay_ || underlaySize_ != size) {
    // The first frame: what is on screen now is the page the overlay floats over.
    underlay_ = HalMemory::allocatePsram(size);
    underlaySize_ = underlay_ ? size : 0;
    if (underlay_) memcpy(underlay_.get(), fb, size);
    return;
  }
  memcpy(fb, underlay_.get(), size);
}

void AiAssistantActivity::render(RenderLock&&) {
  if (askPending_) return;  // A2: the one-time question comes first
  voice::Snapshot s;
  voice::assistant().snapshot(s);
  renderedRevision_ = s.revision;
  lastRenderAt_ = bobo::time::millis();
  targets_ = Targets();
  restoreUnderlay();

  const auto& r = renderer;
  const int W = r.getScreenWidth();
  const int H = r.getScreenHeight();
  // The card (AI-OVERLAY.md): inset 16/20 under the status strip, 2 px outline, radius 16/20.
  const int inset = ui::pick(16, 20);
  const int cy = ui::pick(10, 12) + ui::pick(20, 26) + ui::pick(8, 10);
  const int cw = W - 2 * inset;
  const int pad = ui::pick(18, 24);
  const int x0 = inset + pad;
  const int x1 = inset + cw - pad;
  const int tw = x1 - x0;
  const int smallH = r.getLineHeight(SMALL_FONT_ID);
  const int titleH = r.getLineHeight(UI_12_FONT_ID);
  const bool listening = s.phase == Phase::Listening;
  liveShown_ = s.phase == Phase::Thinking || s.phase == Phase::Speaking;

  // The user's words: right-aligned, at most 80% wide; title size with … while still talking.
  const int userFont = listening ? UI_12_FONT_ID : SMALL_FONT_ID;
  const int userH = listening ? titleH : smallH;
  std::vector<std::string> user;
  if (s.user[0]) {
    std::string text = s.user;
    if (listening) text += "…";
    user = wrap(r, userFont, text.c_str(), tw * 4 / 5);
    keepTail(r, userFont, user, 2, tw * 4 / 5);
  }
  // The AI's side: the reply (title size), or what the session is doing / went wrong.
  std::string ai;
  bool aiSmall = false;
  const char* sub = nullptr;
  if (s.phase == Phase::Error) {
    ai = s.offline ? tr(STR_AI_OFFLINE_TITLE) : s.error[0] ? s.error : voice::phaseLabel(Phase::Error);
    if (s.offline) sub = tr(STR_AI_OFFLINE_HINT);
  } else if (s.toolBusy) {
    char line[96];
    snprintf(line, sizeof(line), tr(STR_AI_TOOL_CALLING_FMT), s.tool[0] ? s.tool : tr(STR_AI_TOOL_GENERIC));
    ai = line;
  } else if (s.reply[0]) {
    ai = s.reply;
  } else if (s.phase == Phase::Connecting) {
    ai = tr(STR_AI_CONNECTING_VOICE);
    aiSmall = true;
  } else if (listening && !s.user[0]) {
    ai = tr(STR_AI_LISTEN_TITLE);
  }
  // A2: what the BoBo gateway said this chat uses (本次引用), one small line under the dialog.
  const char* used = s.usedReading && s.usedMemory ? tr(STR_AI_CONTEXT_BOTH)
                     : s.usedReading                ? tr(STR_AI_CONTEXT_READING)
                     : s.usedMemory                 ? tr(STR_AI_CONTEXT_MEMORY)
                                                    : nullptr;
  if (used && sub) used = nullptr;  // an error's hint takes that line
  if (used) sub = used;
  const int aiFont = aiSmall ? SMALL_FONT_ID : UI_12_FONT_ID;
  const int aiLineH = aiSmall ? smallH : titleH + ui::pick(4, 6);
  std::vector<std::string> aiLines = ai.empty() ? std::vector<std::string>() : wrap(r, aiFont, ai.c_str(), tw);
  // One extra row: the error's two pills, or the to-do the answer created or changed.
  const int pillH = ui::pick(40, 46);
  const bool pills = s.phase == Phase::Error;
  const bool cardRow = !pills && s.cardId[0];
  const int rowH = pills ? pillH : cardRow ? ui::pick(30, 34) : 0;
  const int rowGap = rowH ? ui::pick(10, 14) : 0;

  // Height: what the content needs, 20%..42% of the screen.
  const int headTop = ui::pick(12, 14), headGap = ui::pick(12, 16), aiGap = ui::pick(10, 14);
  const int footGap = ui::pick(10, 14), footBottom = ui::pick(12, 14);
  const int need = headTop + smallH + headGap + static_cast<int>(user.size()) * userH +
                   (aiLines.empty() ? 0 : aiGap + static_cast<int>(aiLines.size()) * aiLineH) + (sub ? smallH : 0) +
                   rowGap + rowH + footGap + smallH + footBottom;
  const int ch = std::max(H * 20 / 100, std::min(H * 42 / 100, need));
  const int radius = ui::pick(16, 20);
  const int line = 2;
  r.fillRoundedRect(inset, cy, cw, ch, radius, Color::Black);
  r.fillRoundedRect(inset + line, cy + line, cw - 2 * line, ch - 2 * line, radius - line, Color::White);
  targets_.sheet = Rect{inset, cy, cw, ch};

  // Top line: the provider (small) and the microphone, filled while it records.
  const int hy = cy + headTop;
  r.drawText(SMALL_FONT_ID, x0, hy, providerName(s.route));
#if defined(BOBO_CHAT_PET)
  const int ipx = ui::pick(20, 24);
  const uint8_t* mic = ipx == 24 ? pet::sprites::kMic24 : pet::sprites::kMic20;
  if (listening) {
    const int d = ipx + ui::pick(10, 12);
    const int dy = hy + (smallH - d) / 2;
    r.fillRoundedRect(x1 - d, dy, d, d, d / 2, Color::Black);
    drawMask(r, mic, ipx, x1 - d + (d - ipx) / 2, dy + (d - ipx) / 2, false);
  } else {
    drawMask(r, mic, ipx, x1 - ipx, hy + (smallH - ipx) / 2, true);
  }
#endif
  // Bottom line: the hint, centred. A reply in progress: a tap cuts it off (every board).
  // Otherwise the AI key ends the chat; boards without one end it with the edge swipe.
  const char* hint = liveShown_.load()             ? tr(STR_AI_SHEET_HINT_TAP)
                     : bobo::input::caps().aiKey ? tr(STR_AI_SHEET_HINT)
                                                 : tr(STR_AI_SHEET_HINT_NO_KEY);
  const int fy = cy + ch - footBottom - smallH;
  r.drawText(SMALL_FONT_ID, inset + (cw - r.getTextWidth(SMALL_FONT_ID, hint)) / 2, fy, hint);
  const int rowY = fy - footGap - rowH;
  const int limit = rowY - rowGap;

  // The dialog.
  int y = hy + smallH + headGap;
  for (const auto& l : user) {
    if (y + userH > limit) break;
    r.drawText(userFont, x1 - r.getTextWidth(userFont, l.c_str()), y, l.c_str());
    y += userH;
  }
  if (!aiLines.empty()) {
    y += aiGap;
    const int room = (limit - (sub ? smallH : 0) - y) / aiLineH;
    if (room > 0) {
      keepHead(r, aiFont, aiLines, static_cast<size_t>(room), tw);
      for (const auto& l : aiLines) {
        r.drawText(aiFont, x0, y, l.c_str());
        y += aiLineH;
      }
    }
    if (sub && y + smallH <= limit) {
      r.drawText(SMALL_FONT_ID, x0, y, sub);
      y += smallH;
    }
  }
  if (pills) {
    // 连接 Wi-Fi (重试 for any other error) and 关闭.
    const int gap = ui::px(12);
    const int pw = std::min(ui::px(144), (tw - gap) / 2);
    const int cx = inset + cw / 2;
    targets_.primary = Rect{cx - gap / 2 - pw, rowY, pw, pillH};
    targets_.dismiss = Rect{cx + gap / 2, rowY, pw, pillH};
    targets_.wifi = s.offline;
    chrome::pill(r, targets_.primary, UI_10_FONT_ID, s.offline ? tr(STR_AI_CONNECT_WIFI) : tr(STR_RETRY), true);
    chrome::pill(r, targets_.dismiss, UI_10_FONT_ID, tr(STR_AI_CLOSE), false);
  } else if (cardRow) {
    // What the AI changed, with a way back; once taken back, a quiet line.
    char meta[160];
    if (s.cardUndone) {
      snprintf(meta, sizeof(meta), "%s", tr(STR_AI_UNDONE));
    } else if (s.cardTitle[0]) {
      snprintf(meta, sizeof(meta), s.cardNew ? tr(STR_AI_CARD_ADDED_FMT) : tr(STR_AI_CARD_CHANGED_FMT), s.cardTitle);
    } else {
      snprintf(meta, sizeof(meta), "%s", s.cardNew ? tr(STR_AI_CARD_ADDED) : tr(STR_AI_CARD_CHANGED));
    }
    int textW = tw;
    if (s.cardNew && !s.cardUndone) {
      const char* undo = tr(STR_NOW_UNDO);
      const int pw = std::max(ui::px(68), chrome::pillWidth(r, SMALL_FONT_ID, undo));
      const Rect pill{x1 - pw, rowY, pw, rowH};
      chrome::pill(r, pill, SMALL_FONT_ID, undo, false);
      targets_.undo = pill;
      snprintf(targets_.card, sizeof(targets_.card), "%s", s.cardId);
      textW = pill.x - ui::px(12) - x0;
    }
    plannerui::line(r, SMALL_FONT_ID, x0, chrome::textTop(r, SMALL_FONT_ID, rowY, rowH), textW, meta);
  }

#if defined(BOBO_CHAT_PET)
  // The pet floats over the page in the lower area, no background (only its outline's
  // inside is opaque), x7 / x5, centred, feet at the screen bottom - 76 / 56.
  {
    const pet::PetArt& art = pet::activeArt();
    const int scale = ui::pick(5, 7);
    const int edge = art.nativeSize() * scale;
    pet::Pose pose;
    pose.face = static_cast<pet::Face>(petFace_.load());
    pose.level = petLevel_.load();
    pose.form = pet::evolution::kForms[petForm_.load()].id;
    const auto anim = petAnim_.load();
    if (anim == PetAnim::Squash || anim == PetAnim::Jump) {
      pose.action = pet::Action::Hop;
      pose.frame = anim == PetAnim::Jump ? 1 : 0;
    } else if (anim == PetAnim::Blink) {
      pose.action = pet::Action::Blink;
    } else if (listening) {
      pose.action = pet::Action::Listen;  // looking at the user
    } else if (s.phase == Phase::Thinking) {
      pose.action = pet::Action::Think;
    } else if (s.phase == Phase::Speaking) {
      // The reply's emotion while it lasts (3 s), otherwise talking.
      pose.action = pose.face != pet::Face::Neutral ? pet::Action::Idle : pet::Action::Talk;
    }
    art.draw(renderer, pose, {(W - edge) / 2, H - ui::pick(56, 76) - edge, edge, edge});
  }
#endif

  // Card text and the pet's frame change only their own pixels: the fast refresh
  // drives just those (the page underneath is restored bit for bit).
  r.displayBuffer(HalDisplay::FAST_REFRESH);
}

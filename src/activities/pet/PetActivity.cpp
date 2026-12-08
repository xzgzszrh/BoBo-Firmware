#include "PetActivity.h"

#include "pet/PetHome.h"
// The pet page (团子的家): kept for the 团子 app, not built while BOBO_PET_HOME is 0 (2.6).
#if BOBO_PET_HOME

#include <I18n.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>

#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "activities/ai/AiAssistantActivity.h"
#include "activities/ai/AiSettingsActivity.h"
#include "components/UiDensity.h"
#include "components/themes/BaseTheme.h"
#include "fontIds.h"
#include "network/BoBoCloud.h"
#include "pet/PetArt.h"
#include "pet/PetEvolution.h"
#include "pet/PetStore.h"

namespace {
constexpr int kTarget = ui::pick(56, 72);
constexpr int kGutter = ui::pick(16, 20);
constexpr int kGap = ui::pick(8, 10);

struct Layout {
  Rect back;
  int cx, cy, scale;
  int infoX, levelY, bondY, noteY, toolsY;

  Rect tool(int index) const {
    return Rect(infoX - kTarget / 2 + (index - 1) * (kTarget + kGutter), toolsY, kTarget, kTarget);
  }
  // Where the active art (pet::activeArt(), PetArt.h) is drawn and where a tap pats it.
  pet::ArtRect art() const {
    const int n = pet::activeArt().nativeSize();
    return {cx - n / 2 * scale, cy - n / 2 * scale, n * scale, n * scale};
  }
  Rect head() const {
    const auto a = pet::activeArt().patArea(art());
    return Rect(a.x, a.y, a.w, a.h);
  }
};

bool contains(const Rect& r, int x, int y) {
  return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

Layout layout(const GfxRenderer& r) {
  int top, right, bottom, left;
  r.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  left += kGutter;
  right = r.getScreenWidth() - right - kGutter;
  top += kGutter;
  bottom = r.getScreenHeight() - bottom - kGutter;
  const int w = right - left;
  const bool wide = w > bottom - top;
  const int bodyTop = top + kTarget + kGap;
  const int h = bottom - bodyTop;
  const int levelH = r.getLineHeight(UI_12_FONT_ID), bondH = r.getLineHeight(UI_10_FONT_ID);
  const int infoH = levelH + bondH + r.getLineHeight(SMALL_FONT_ID) + kTarget + 5 * kGap;
  Layout l;
  l.back = Rect(left, top, kTarget, kTarget);
  const int artW = wide ? w * 9 / 20 : w;
  const int artH = wide ? h : h - infoH - kGutter;
  const int native = pet::activeArt().nativeSize();
  l.scale = std::max(0, std::min({ui::pick(6, 8), artW / native, artH / native}));
  const int edge = native * l.scale;
  l.cx = left + artW / 2;
  l.infoX = wide ? left + (artW + w) / 2 : l.cx;
  if (wide) {
    l.cy = bodyTop + h / 2;
    l.levelY = bodyTop + (h - infoH) / 2;
  } else {
    const int artTop = bodyTop + (artH - edge) / 2;
    l.cy = artTop + edge / 2;
    l.levelY = artTop + edge + kGutter;
  }
  l.bondY = l.levelY + levelH + kGap;
  l.noteY = l.bondY + bondH + 2 * kGap;
  l.toolsY = l.noteY + r.getLineHeight(SMALL_FONT_ID) + 2 * kGap;
  return l;
}

// 12-cell ink masks: heart, face, microphone and Back. Re-colour the ink on
// the selected tile instead of enclosing the toolbar or modifying the mask.
constexpr uint16_t kIcons[][12] = {
    {0x000, 0x318, 0x7bc, 0xccc, 0xc0c, 0xc0c, 0x618, 0x330, 0x1e0, 0x0c0, 0x000, 0x000},
    {0x1f8, 0x30c, 0x606, 0x402, 0xc93, 0x891, 0x801, 0x999, 0x46a, 0x606, 0x30c, 0x1f8},
    {0x0f0, 0x198, 0x198, 0x198, 0x198, 0x59a, 0x4f2, 0x606, 0x30c, 0x1f8, 0x060, 0x1f8},
    {0x000, 0x020, 0x060, 0x0c0, 0x180, 0x300, 0x300, 0x180, 0x0c0, 0x060, 0x020, 0x000},
};
void icon(GfxRenderer& r, const Rect& target, int index, bool focused) {
  constexpr int px = ui::pick(2, 3);
  const int x = target.x + (target.width - 12 * px) / 2, y = target.y + (target.height - 12 * px) / 2;
  if (focused) r.fillRect(target.x, target.y, target.width, target.height);
  for (int row = 0; row < 12; ++row) {
    for (int col = 0; col < 12;) {
      const int start = col;
      while (col < 12 && (kIcons[index][row] & (0x800 >> col))) ++col;
      if (col > start) r.fillRect(x + start * px, y + row * px, (col - start) * px, px, !focused);
      ++col;
    }
  }
}

void centered(GfxRenderer& r, int font, int cx, int y, const char* text,
              EpdFontFamily::Style style = EpdFontFamily::REGULAR) {
  r.drawText(font, cx - r.getTextWidth(font, text, style) / 2, y, text, true, style);
}
}  // namespace

PetActivity::PetActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("Pet", renderer, mappedInput) {}

void PetActivity::onEnter() {
  Activity::onEnter();
  RenderLock lock;
  generation = bobocloud::ownerEpoch();
  readStore(false);
  revision = pet::ledgerRevision();
  view.face = pet::currentFace();
  reload = false;
  requestUpdate();
}

void PetActivity::readStore(bool pat) {
  pet::Snapshot saved{};
  const auto result = pat ? pet::care(saved) : pet::refresh(saved);
  view.hasStats = result != pet::Result::StorageError;
  view.level = view.hasStats ? saved.level : 0;
  view.affection = view.hasStats ? saved.affection : 0;
  // The level and form are the cloud's; the local points only make it eligible.
  view.pending = view.hasStats && saved.pendingLevelUp;
  view.form = view.hasStats ? saved.form : 0;
  switch (result) {
    case pet::Result::Ok:
      view.notice = pat ? Notice::Saved : Notice::Hint;
      if (pat) pet::showFace(pet::Face::Love);
      break;
    case pet::Result::Already:
      view.notice = Notice::Already;
      break;
    case pet::Result::ClockUnavailable:
      view.notice = Notice::Clock;
      break;
    case pet::Result::StorageError:
      view.notice = Notice::CardError;
      break;
  }
}

bool PetActivity::openVoice() {
  std::unique_ptr<Activity> child;
  if (SETTINGS.aiVoiceRoute != 0)  // Entry::Pet: A2's one-time reading-habit question may come first
    child = makeUniqueNoThrow<AiAssistantActivity>(renderer, mappedInput, AiAssistantActivity::Entry::Pet);
  else
    child = makeUniqueNoThrow<AiSettingsActivity>(renderer, mappedInput);
  if (!child) {
    LOG_ERR("PET", "OOM opening voice page");
    view.notice = Notice::OpenFailed;
    return false;
  }
  // AI-OVERLAY.md: the conversation's pet floats over this page. The frame the overlay
  // keeps underneath is an empty page: no second pet, and no title,
  // level, affection or today line showing round the floating pet's squash/jump frames.
  // loop() runs under the render lock (buffered input dispatch), so clearing here is safe;
  // the overlay's first refresh shows it. Returning re-renders the whole page.
  if (SETTINGS.aiVoiceRoute != 0) renderer.clearScreen();
  // Returning from voice/settings can mean a new reward or a different owner.
  startActivityForResult(std::move(child), [this](const ActivityResult&) {
    RenderLock lock;
    reload = true;
  });
  return true;
}

void PetActivity::loop() {
  // dispatchBufferedInput holds RenderLock around this batch, including replay.
  using Button = MappedInputManager::Button;
  if (mappedInput.wasReleased(Button::Back)) {
    finish();
    return;
  }
  // The owner epoch moves on a real account switch only, not on every
  // check-in, so this no longer re-reads the card and repaints each heartbeat.
  // A ledger write by someone else (the AI-turn pump) re-reads once.
  const uint32_t owner = bobocloud::ownerEpoch();
  if (reload || generation != owner || revision != pet::ledgerRevision()) {
    if (generation != owner) {
      preview = pet::Face::Neutral;
      pet::showFace(pet::Face::Neutral);
    }
    LOG_INF("PET", "page reload (%s)", generation != owner ? "owner" : reload ? "return" : "ledger");
    generation = owner;  // Capture before I/O; a switch during refresh invalidates this frame.
    revision = pet::ledgerRevision();
    readStore(false);
    revision = pet::ledgerRevision();
    reload = false;
    view.face = pet::currentFace();
    requestUpdate();
    return;  // Do not apply an action from the previous screen to this owner.
  }
  const auto before = view;
  Tool action = ToolCount;
  int x, y;
  if (mappedInput.wasScreenTapped(x, y)) {
    const auto l = layout(renderer);
    if (contains(l.back, x, y)) {
      haptic_feedback::touchAction();
      finish();
      return;
    }
    if (contains(l.head(), x, y)) action = Pat;
    for (int i = 0; i < ToolCount; ++i) {
      if (contains(l.tool(i), x, y)) action = static_cast<Tool>(i);
    }
    if (action != ToolCount) haptic_feedback::touchAction();
  } else if (mappedInput.wasReleased(Button::Confirm)) {
    action = view.focus;
  } else {
    const bool flipped = mappedInput.isNavDirectionSwapped();
    // Test physical roles explicitly: buffered Left/Right replay separately from Up/Down.
    if (mappedInput.wasPressed(Button::Right) || mappedInput.wasPressed(Button::Down))
      view.focus = static_cast<Tool>((view.focus + (flipped ? ToolCount - 1 : 1)) % ToolCount);
    else if (mappedInput.wasPressed(Button::Left) || mappedInput.wasPressed(Button::Up))
      view.focus = static_cast<Tool>((view.focus + (flipped ? 1 : ToolCount - 1)) % ToolCount);
  }
  if (action != ToolCount) view.focus = action;
  if (action == Pat) {
    readStore(true);
    revision = pet::ledgerRevision();  // our own write needs no second read
  } else if (action == Preview) {
    preview = preview == pet::Face::Love ? pet::Face::Happy : static_cast<pet::Face>(static_cast<int>(preview) + 1);
    pet::showFace(preview);
  } else if (action == Voice && openVoice()) {
    return;
  }
  view.face = pet::currentFace();
  if (view != before) requestUpdate();
}

const char* PetActivity::noticeText() const {
  switch (view.notice) {
    case Notice::Saved: return tr(STR_PET_SAVED);
    case Notice::Already: return tr(STR_PET_ALREADY);
    case Notice::Clock: return tr(STR_PET_CLOCK);
    case Notice::CardError: return tr(STR_PET_STORAGE);
    case Notice::OpenFailed: return tr(STR_PET_OPEN_FAILED);
    default: return tr(STR_PET_PAT_HINT);
  }
}

void PetActivity::render(RenderLock&&) {
  if (reload || generation != bobocloud::ownerEpoch()) return;  // The main loop will publish a fresh snapshot.
  drawPage();
  renderer.displayBuffer();
}

void PetActivity::drawPage() {
  const auto l = layout(renderer);
  renderer.clearScreen();
  icon(renderer, l.back, ToolCount, false);
  renderer.drawText(UI_12_FONT_ID, l.back.x + l.back.width + kGap,
                    l.back.y + (kTarget - renderer.getLineHeight(UI_12_FONT_ID)) / 2, tr(STR_PET_TITLE), true,
                    EpdFontFamily::BOLD);
  if (l.scale > 0) {
    pet::Pose pose;
    pose.face = view.face;
    pose.level = view.level;
    pose.form = pet::evolution::kForms[view.form].id;
    // The same sprites as the conversation overlay; a fresh pat
    // shows the Love face for its 3 s.
    pet::activeArt().draw(renderer, pose, l.art());
  }
  if (view.hasStats) {
    char line[64];
    // Past a threshold the pet waits for the cloud to decide its level-up and form.
    snprintf(line, sizeof(line), view.pending ? tr(STR_PET_LEVEL_PENDING_FMT) : tr(STR_PET_LEVEL_FMT),
             static_cast<unsigned>(view.level));
    centered(renderer, UI_12_FONT_ID, l.infoX, l.levelY, line, EpdFontFamily::BOLD);
    snprintf(line, sizeof(line), tr(STR_PET_AFFECTION_FMT), static_cast<unsigned long>(view.affection));
    centered(renderer, UI_10_FONT_ID, l.infoX, l.bondY, line);
  }
  centered(renderer, SMALL_FONT_ID, l.infoX, l.noteY, noticeText());
  for (int i = 0; i < ToolCount; ++i) icon(renderer, l.tool(i), i, i == view.focus);
}

#endif  // BOBO_PET_HOME

#include "BoBoDetailUi.h"

#include <algorithm>
#include <string>

#include "components/icons/boboReadDetailIcons.h"
#include "components/icons/headerIcons.h"
#include "components/icons/readerMenuIcons.h"
#include "fontIds.h"

namespace boboread {
namespace {
using Page = BoBoDetailUi::Page;
using Hits = BoBoDetailUi::Hits;
using flat::Box;
using flat::kMargin;

// detail-r3 (the round-3 design mockup), (S3, Plus).
constexpr int kBarTopGap = ui::pick(6, 8);  // status strip -> top bar
constexpr int kBarH = ui::pick(48, 56);
constexpr int kHeroTopGap = ui::pick(12, 16);
constexpr int kCoverW = ui::pick(152, 245);
constexpr int kCoverH = ui::pick(228, 367);
constexpr int kColGap = ui::pick(24, 30);
constexpr int kAuthorGap = ui::pick(8, 10);
constexpr int kMetaTopGap = ui::pick(16, 20);
constexpr int kMetaSpacing = ui::pick(4, 6);
constexpr int kProgressTopGap = ui::pick(24, 30);
constexpr int kProgressBarGap = ui::pick(8, 10);
constexpr int kButtonTopGap = ui::pick(24, 30);
constexpr int kButtonH = ui::pick(52, 64);
constexpr int kIconsTopGap = ui::pick(20, 24);
constexpr int kDescTopGap = ui::pick(24, 30);
constexpr int kDescLeading = ui::pick(4, 6);
constexpr int kDescBottom = ui::pick(20, 24);
constexpr int kSpine = ui::pick(4, 5);
constexpr int kPad = ui::pick(10, 12);
constexpr int kFocusGap = ui::pick(4, 6);

void focusBar(const GfxRenderer& r, const int x, const int y, const int w) {
  r.fillRect(x, y, w, flat::kTabUnderlineH, true);
}
}  // namespace

BoBoDetailUi::Hits BoBoDetailUi::draw(const GfxRenderer& r, const Page& p) {
  Hits hits{};
  const int W = r.getScreenWidth();
  const int H = r.getScreenHeight();
  const int contentW = W - 2 * kMargin;

  // Top bar: the arrow's leftmost ink on the left margin, the dots' rightmost on the right one.
  const int barY = flat::kStripBottom + kBarTopGap;
  const int slotY = barY + (kBarH - flat::kSlot) / 2;
  hits.back = flat::opticalSlot(icon_header_back_40, kMargin, slotY, flat::kSlot, flat::kSlot, true);
  hits.more = flat::opticalSlot(icon_rmenu_more, W - kMargin, slotY, flat::kSlot, flat::kSlot, false);
  const Box backIcon = flat::iconInSlot(r, icon_header_back_40, hits.back);
  const Box moreIcon = flat::iconInSlot(r, icon_rmenu_more, hits.more);
  if (p.focus == FocusBack) focusBar(r, backIcon.x, backIcon.bottom() + kFocusGap, backIcon.w);
  if (p.focus == FocusMore) focusBar(r, moreIcon.x, moreIcon.bottom() + kFocusGap, moreIcon.w);

  if (p.missing) {
    const int y = barY + kBarH + ui::pick(120, 150);
    const std::string line = p.missing;
    flat::drawText(r, UI_10_FONT_ID, (W - flat::textWidth(r, UI_10_FONT_ID, line)) / 2, y, line);
    return hits;
  }

  // Hero: cover, then title (<= 3 lines), author and the meta lines beside it.
  const int heroY = barY + kBarH + kHeroTopGap;
  const Box cover{kMargin, heroY, kCoverW, kCoverH};
  flat::shadow(r, cover);
  const std::string title = p.title ? p.title : "";
  if (!(p.paintCover && p.paintCover(p.user, cover)))
    flat::placeholder(r, cover, title, p.author ? p.author : "", kSpine, kPad, UI_10_FONT_ID, 3);
  const int tx = kMargin + kCoverW + kColGap;
  const int tw = W - kMargin - tx;
  const int titleH = r.getLineHeight(UI_12_FONT_ID);
  const int bodyH = r.getLineHeight(UI_10_FONT_ID);
  const int smallH = r.getLineHeight(SMALL_FONT_ID);
  int y = heroY;
  for (const auto& line : flat::wrap(r, UI_12_FONT_ID, title, tw, 3)) {
    flat::drawText(r, UI_12_FONT_ID, tx, y, line);
    y += titleH;
  }
  y += kAuthorGap;
  if (p.author && *p.author) flat::drawText(r, UI_10_FONT_ID, tx, y, flat::truncate(r, UI_10_FONT_ID, p.author, tw));
  y += bodyH + kMetaTopGap;
  for (const char* meta : p.meta) {
    if (!meta || !*meta) continue;
    if (y + smallH > heroY + kCoverH) break;
    flat::drawText(r, SMALL_FONT_ID, tx, y, flat::truncate(r, SMALL_FONT_ID, meta, tw));
    y += smallH + kMetaSpacing;
  }

  // Progress line and the full-width bar.
  const int progressY = heroY + kCoverH + kProgressTopGap;
  if (p.progress && *p.progress)
    flat::drawText(r, SMALL_FONT_ID, kMargin, progressY, flat::truncate(r, SMALL_FONT_ID, p.progress, contentW));
  const int fillY = progressY + smallH + kProgressBarGap;
  flat::progressBar(r, kMargin, fillY, contentW, p.permille);
  const int barBottom = std::max(fillY + flat::kFillH, fillY + (flat::kFillH - flat::kTrackH) / 2 + flat::kTrackH);

  // 继续阅读: a black stadium, no outline.
  hits.read = Box{kMargin, barBottom + kButtonTopGap, contentW, kButtonH};
  flat::flatButton(r, hits.read, UI_10_FONT_ID, p.button ? p.button : "");
  if (p.focus == FocusRead) focusBar(r, hits.read.x + hits.read.h / 2, hits.read.bottom() + kFocusGap,
                                     hits.read.w - hits.read.h);

  // 目录 / 笔记 / 加入书架 / 删除: same-size glyphs in four equal slots.
  const freeink::Icon* icons[kActions] = {&icon_r3_contents, &icon_r3_notes, &icon_r3_shelf_add, &icon_r3_trash};
  const int iconsY = hits.read.bottom() + kIconsTopGap;
  for (int i = 0; i < kActions; ++i) {
    const int sx = kMargin + contentW * i / kActions;
    const int ex = kMargin + contentW * (i + 1) / kActions;
    hits.actions[i] = Box{sx, iconsY, ex - sx, flat::kSlot};
    const Box cell = flat::iconInSlot(r, *icons[i], hits.actions[i]);
    if (p.focus == FocusFirstAction + i) focusBar(r, cell.x, cell.bottom() + kFocusGap, cell.w);
  }

  // Description: body text with extra leading, the last line that fits ellipsized.
  if (p.description && *p.description) {
    const int descY = iconsY + flat::kSlot + kDescTopGap;
    const int pitch = bodyH + kDescLeading;
    const int limit = H - kDescBottom;
    const int lines = limit - descY - bodyH < 0 ? 0 : (limit - descY - bodyH) / pitch + 1;
    int ly = descY;
    for (const auto& line : flat::wrap(r, UI_10_FONT_ID, p.description, contentW, lines)) {
      flat::drawText(r, UI_10_FONT_ID, kMargin, ly, line);
      ly += pitch;
    }
  }
  return hits;
}
}  // namespace boboread

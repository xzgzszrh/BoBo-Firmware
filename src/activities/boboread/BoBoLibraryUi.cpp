#include "BoBoLibraryUi.h"

#include <algorithm>
#include <string>

#include "BoBoReadUi.h"
#include "fontIds.h"

namespace boboread {
namespace {
using Page = BoBoLibraryUi::Page;
using Hits = BoBoLibraryUi::Hits;
using Layout = layout::Library;
using flat::Box;
namespace kit = layout::kit;

constexpr int kAuthorGap = ui::pick(3, 4);
// Scaled-down no-art thumbnail: a 3 px spine, 3 px padding, small title only.
constexpr int kThumbSpine = 3;
constexpr int kThumbPad = 3;
constexpr int kCoverSpine = ui::pick(4, 5);
constexpr int kCoverPad = ui::pick(8, 10);
constexpr int kFocusPad = ui::pick(4, 5);
constexpr int kCaptionGap = ui::px(10);  // the caption line's box: SMALL + this

int pagerBand(const GfxRenderer& r) { return r.getLineHeight(SMALL_FONT_ID) + 2 * ui::px(6); }

int captionH(const GfxRenderer& r) { return r.getLineHeight(SMALL_FONT_ID) + kCaptionGap; }

layout::Grid grid(const GfxRenderer& r, const int tabTop) {
  const int top = layout::contentTop(flat::kStripBottom);
  // Three to a row on every screen: the larger screen gets larger covers, not more of them.
  return layout::libraryGrid(r.getScreenWidth(), top, tabTop - kit::kClearance - pagerBand(r), captionH(r), 3,
                             ui::pick(2, 3));
}

void focusRing(const GfxRenderer& r, const Box& b) {
  r.drawRoundedRect(b.x - kFocusPad, b.y - kFocusPad, b.w + 2 * kFocusPad, b.h + 2 * kFocusPad, ui::pick(2, 3),
                    ui::px(8), true);
}
}  // namespace

layout::Library BoBoLibraryUi::geometry(const GfxRenderer& r, const bool covers, const int tabTop) {
  Layout L;
  const int W = r.getScreenWidth();
  const int bottom = tabTop - kit::kClearance - pagerBand(r);
  if (covers) {
    const auto g = grid(r, tabTop);
    L.columns = g.columns;
    L.colGap = g.colGap;
    L.thumbW = g.coverW;
    L.thumbH = g.coverH;
    L.pitch = g.pitch();
    L.listY = g.top;
    L.perPage = std::min(g.perPage(), kMaxItems);
    L.indicatorY = g.bottom() + std::max(0, (tabTop - kit::kClearance - g.bottom() - r.getLineHeight(SMALL_FONT_ID)) / 2);
    return L;
  }
  L.columns = 1;
  L.listY = layout::contentTop(flat::kStripBottom) + ui::px(2);
  L.thumbW = layout::kThumbW;
  L.thumbH = layout::kThumbH;
  L.pitch = L.thumbH + layout::kListRowGap;
  L.textX = kit::kMargin + L.thumbW + layout::kThumbTextGap;
  const int rows = std::max(1, (bottom - L.listY + layout::kListRowGap) / L.pitch);
  L.perPage = std::min(rows, kMaxItems);
  const int last = L.listY + (rows - 1) * L.pitch + L.thumbH + kit::kShadow;
  L.indicatorY = last + std::max(0, (tabTop - kit::kClearance - last - r.getLineHeight(SMALL_FONT_ID)) / 2);
  (void)W;
  return L;
}

BoBoLibraryUi::Hits BoBoLibraryUi::draw(const GfxRenderer& r, const Page& p) {
  Hits hits{};
  const int W = r.getScreenWidth();
  const int contentW = W - 2 * kit::kMargin;
  const int bodyH = r.getLineHeight(UI_10_FONT_ID);
  const int smallH = r.getLineHeight(SMALL_FONT_ID);

  // Title row: 书库 + "14 本 · 在读", then 排序 and "…".
  const auto row = layout::titleRow(W, flat::kStripBottom);
  flat::largeTitle(r, p.titleFont, row, p.heading ? p.heading : "", p.count ? p.count : "", row.buttonsLeft(2));
  hits.sort = row.slot[1];
  hits.more = row.slot[0];
  flat::roundButton(r, hits.sort, p.focus == kFocusSort ? flat::Round::Solid : flat::Round::Ring, nullptr,
                    flat::Glyph::Sort);
  flat::roundButton(r, hits.more, p.focus == kFocusMore ? flat::Round::Solid : flat::Round::Ring, nullptr,
                    flat::Glyph::More);

  if (p.message) {
    int y = layout::contentTop(flat::kStripBottom) + ui::px(110);
    for (const auto& line : flat::wrap(r, UI_10_FONT_ID, p.message, contentW, 2)) {
      flat::drawText(r, UI_10_FONT_ID, (W - flat::textWidth(r, UI_10_FONT_ID, line)) / 2, y, line);
      y += bodyH;
    }
    if (p.messageHint) {
      y += ui::px(8);
      for (const auto& line : flat::wrap(r, SMALL_FONT_ID, p.messageHint, contentW, 3)) {
        flat::drawText(r, SMALL_FONT_ID, (W - flat::textWidth(r, SMALL_FONT_ID, line)) / 2, y, line);
        y += smallH;
      }
    }
    return hits;
  }

  const Layout L = geometry(r, p.grid, p.tabTop);
  const int count = std::min({p.items, L.perPage, kMaxItems});
  if (p.grid) {
    const auto g = grid(r, p.tabTop);
    for (int i = 0; i < count; ++i) {
      const Row& item = p.rows[i];
      const Box c = g.cover(i);
      flat::shadow(r, c);
      if (!(p.paintCover && p.paintCover(p.user, c, i)))
        flat::placeholder(r, c, item.title ? item.title : "", item.author ? item.author : "", kCoverSpine, kCoverPad,
                          UI_10_FONT_ID, 3);
      hits.items[i] = c;
      // C10: the caption under the cover: 新, or "35%" / 未读 / 读完, and "…" at the right.
      const Box cap = g.caption(i);
      const int ty = cap.y + (cap.h - smallH) / 2;
      if (item.isNew && p.newLabel)
        flat::newBadge(r, cap.x, cap.y + (cap.h - smallH - 2) / 2, p.newLabel);
      else if (item.caption)
        flat::drawText(r, SMALL_FONT_ID, cap.x, ty, flat::truncate(r, SMALL_FONT_ID, item.caption, cap.w - kit::kSlot / 2));
      const int dotsX = cap.right() - ui::px(12);
      flat::moreDots(r, dotsX, cap.y + cap.h / 2);
      // The "…" target reaches up into the cover's corner and down into the row gap.
      hits.itemMore[i] = Box{cap.right() - kit::kSlot + ui::px(4), cap.y - ui::px(8), kit::kSlot, cap.h + ui::px(16)};
      if (p.focus == i) focusRing(r, Box{c.x, c.y, c.w, c.h + kit::kShadow + cap.h});
    }
  } else {
    const int textW = W - kit::kMargin - L.textX - kit::kSlot;
    for (int i = 0; i < count; ++i) {
      const Row& item = p.rows[i];
      const std::string title = item.title ? item.title : "";
      const int y = L.listY + i * L.pitch;
      const Box thumb{kit::kMargin, y, L.thumbW, L.thumbH};
      flat::shadow(r, thumb);
      if (!(p.paintCover && p.paintCover(p.user, thumb, i)))
        flat::placeholder(r, thumb, title, "", kThumbSpine, kThumbPad, SMALL_FONT_ID, 3);
      int ty = y;
      if (item.isNew && p.newLabel) {
        const Box badge = flat::newBadge(r, L.textX, y, p.newLabel);
        flat::drawText(r, UI_10_FONT_ID, badge.right() + ui::px(6), y,
                       flat::truncate(r, UI_10_FONT_ID, title, textW - badge.w - ui::px(6)));
      } else {
        flat::drawText(r, UI_10_FONT_ID, L.textX, ty, flat::truncate(r, UI_10_FONT_ID, title, textW));
      }
      ty += bodyH + kAuthorGap;
      if (item.author && *item.author)
        flat::drawText(r, SMALL_FONT_ID, L.textX, ty, flat::truncate(r, SMALL_FONT_ID, item.author, textW));
      if (item.status && *item.status)
        flat::drawText(r, SMALL_FONT_ID, L.textX, y + L.thumbH - smallH,
                       flat::truncate(r, SMALL_FONT_ID, item.status, textW));
      const Box more{W - kit::kMargin - kit::kSlot, y + (L.thumbH - kit::kSlot) / 2, kit::kSlot, kit::kSlot};
      flat::moreDots(r, more.cx() + ui::px(8), more.cy());
      hits.items[i] = Box{kit::kMargin, y, contentW, L.thumbH + kit::kShadow};
      hits.itemMore[i] = more;
      if (p.focus == i) focusRing(r, Box{kit::kMargin, y, contentW, L.thumbH + kit::kShadow});
    }
  }

  // "‹ 1 / 3 ›" centred under the page; a tap on its left half pages back, on its right half on.
  if (p.pageLabel && *p.pageLabel) {
    const int w = flat::textWidth(r, SMALL_FONT_ID, p.pageLabel);
    const int x = (W - w) / 2;
    flat::drawText(r, SMALL_FONT_ID, x, L.indicatorY, p.pageLabel);
    const int half = ui::px(5), gap = ui::px(22);
    const int cy = L.indicatorY + smallH / 2;
    if (p.hasPrev) drawChevron(r, x - gap, cy, half, Chevron::Left, true, 2);
    if (p.hasNext) drawChevron(r, x + w + gap, cy, half, Chevron::Right, true, 2);
    hits.pager = Box{kit::kMargin, L.indicatorY - ui::px(10), contentW, smallH + 2 * ui::px(10)};
  }
  return hits;
}
}  // namespace boboread

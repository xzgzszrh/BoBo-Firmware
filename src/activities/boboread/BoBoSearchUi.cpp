#include "BoBoSearchUi.h"

#include <Icon.h>

#include <algorithm>
#include <string>

#include "BoBoReadUi.h"
#include "components/BraunKeys.h"
#include "fontIds.h"

namespace boboread {
namespace {
using Page = BoBoSearchUi::Page;
using Hits = BoBoSearchUi::Hits;
using flat::Box;
namespace kit = layout::kit;

constexpr int kFieldH = ui::px(48);
constexpr int kFoundGap = ui::px(14);  // field -> "找到" / 浏览
constexpr int kListGap = ui::px(10);   // "找到" -> the first row
constexpr int kRowH = ui::px(56);      // 浏览's rows
constexpr int kIconCol = ui::px(40);   // their icon column
constexpr int kAuthorGap = ui::pick(3, 4);
constexpr int kThumbSpine = 3;
constexpr int kThumbPad = 3;

Box field(const GfxRenderer& r) {
  return Box{kit::kMargin, layout::contentTop(flat::kStripBottom), r.getScreenWidth() - 2 * kit::kMargin, kFieldH};
}

void focusRing(const GfxRenderer& r, const Box& b) {
  r.drawRoundedRect(b.x - ui::pick(4, 5), b.y, b.w + 2 * ui::pick(4, 5), b.h, ui::pick(2, 3), ui::px(8), true);
}
}  // namespace

layout::Library BoBoSearchUi::geometry(const GfxRenderer& r, const int tabTop) {
  layout::Library L;
  const int smallH = r.getLineHeight(SMALL_FONT_ID);
  L.headerY = field(r).bottom() + kFoundGap;  // the "找到" line
  L.listY = L.headerY + smallH + kListGap;
  L.thumbW = layout::kThumbW;
  L.thumbH = layout::kThumbH;
  L.pitch = L.thumbH + layout::kListRowGap;
  L.textX = kit::kMargin + L.thumbW + layout::kThumbTextGap;
  const int bottom = tabTop - kit::kClearance - smallH - ui::px(6);
  const int rows = std::max(1, (bottom - L.listY + layout::kListRowGap) / L.pitch);
  L.perPage = std::min(rows, kMaxItems);
  L.indicatorY = bottom + ui::px(4);
  return L;
}

BoBoSearchUi::Hits BoBoSearchUi::draw(const GfxRenderer& r, const Page& p) {
  Hits hits{};
  const int W = r.getScreenWidth();
  const int contentW = W - 2 * kit::kMargin;
  const auto row = layout::titleRow(W, flat::kStripBottom);
  flat::largeTitle(r, p.titleFont, row, p.title ? p.title : "", "", row.row.right());

  hits.field = field(r);
  const bool hasQuery = p.query && *p.query;
  flat::searchField(r, hits.field, hasQuery ? p.query : (p.hint ? p.hint : ""), p.focus == 0);

  const int bodyH = r.getLineHeight(UI_10_FONT_ID);
  const int smallH = r.getLineHeight(SMALL_FONT_ID);
  if (!hasQuery) {
    // 浏览: a heading, then the rows in one card with inset separators.
    int y = hits.field.bottom() + kFoundGap + ui::px(6);
    const std::string heading = p.browseHeading ? p.browseHeading : "";
    flat::drawText(r, UI_12_FONT_ID, kit::kMargin, y, heading);
    flat::drawText(r, UI_12_FONT_ID, kit::kMargin + 1, y, heading);
    y += r.getLineHeight(UI_12_FONT_ID) + kit::kHeadGap;
    const int n = std::min(p.rowCount, kRows);
    if (n <= 0) return hits;
    const Box card{kit::kMargin, y, contentW, n * kRowH};
    flat::card(r, card);
    const int pad = kit::kCardPad + ui::px(4);
    for (int i = 0; i < n; ++i) {
      const Row& item = p.rows[i];
      const Box b{card.x, card.y + i * kRowH, card.w, kRowH};
      hits.rows[i] = b;
      if (item.icon)
        ui::keys::drawBits(r, item.icon->bits, item.icon->w, item.icon->h, b.x + pad + (kIconCol - item.icon->w) / 2,
                           b.y + (kRowH - item.icon->h) / 2, true);
      const int tx = b.x + pad + kIconCol + ui::px(8);
      const int chevronX = b.right() - pad - ui::px(4);
      drawChevron(r, chevronX, b.cy(), ui::px(6), Chevron::Right, true, 2);
      int right = chevronX - ui::px(16);
      if (item.value && *item.value) {
        const std::string v = flat::truncate(r, SMALL_FONT_ID, item.value, contentW / 3);
        const int vw = flat::textWidth(r, SMALL_FONT_ID, v);
        flat::drawText(r, SMALL_FONT_ID, right - vw, b.y + (kRowH - smallH) / 2, v);
        right -= vw + ui::px(10);
      }
      flat::drawText(r, UI_10_FONT_ID, tx, b.y + (kRowH - bodyH) / 2,
                     flat::truncate(r, UI_10_FONT_ID, item.label ? item.label : "", right - tx));
      if (i + 1 < n) r.fillRect(tx, b.bottom() - 1, b.right() - pad - tx, 1, true);
      if (p.focus == 1 + i)
        r.drawRoundedRect(b.x + ui::pick(3, 4), b.y + ui::pick(3, 4), b.w - 2 * ui::pick(3, 4),
                          b.h - 2 * ui::pick(3, 4), ui::pick(2, 3), ui::px(8), true);
    }
    return hits;
  }

  const layout::Library L = geometry(r, p.tabTop);
  if (p.found && *p.found) flat::drawText(r, SMALL_FONT_ID, kit::kMargin, L.headerY, p.found);
  if (p.message) {
    int y = L.listY + ui::px(60);
    for (const auto& line : flat::wrap(r, UI_10_FONT_ID, p.message, contentW, 2)) {
      flat::drawText(r, UI_10_FONT_ID, (W - flat::textWidth(r, UI_10_FONT_ID, line)) / 2, y, line);
      y += bodyH;
    }
    return hits;
  }
  const int count = std::min({p.itemCount, L.perPage, kMaxItems});
  const int textW = W - kit::kMargin - L.textX;
  for (int i = 0; i < count; ++i) {
    const Item& item = p.items[i];
    const std::string title = item.title ? item.title : "";
    const int y = L.listY + i * L.pitch;
    const Box thumb{kit::kMargin, y, L.thumbW, L.thumbH};
    flat::shadow(r, thumb);
    if (!(p.paintCover && p.paintCover(p.user, thumb, i)))
      flat::placeholder(r, thumb, title, "", kThumbSpine, kThumbPad, SMALL_FONT_ID, 3);
    flat::drawText(r, UI_10_FONT_ID, L.textX, y, flat::truncate(r, UI_10_FONT_ID, title, textW));
    if (item.author && *item.author)
      flat::drawText(r, SMALL_FONT_ID, L.textX, y + bodyH + kAuthorGap,
                     flat::truncate(r, SMALL_FONT_ID, item.author, textW));
    if (item.status && *item.status)
      flat::drawText(r, SMALL_FONT_ID, L.textX, y + L.thumbH - smallH,
                     flat::truncate(r, SMALL_FONT_ID, item.status, textW));
    hits.items[i] = Box{kit::kMargin, y, contentW, L.thumbH + flat::kShadow};
    if (p.focus == 1 + i) focusRing(r, Box{kit::kMargin, y - ui::pick(4, 5), contentW, L.thumbH + 2 * ui::pick(4, 5)});
  }
  if (p.pageLabel && *p.pageLabel) {
    const int w = flat::textWidth(r, SMALL_FONT_ID, p.pageLabel);
    flat::drawText(r, SMALL_FONT_ID, (W - w) / 2, L.indicatorY, p.pageLabel);
    hits.pager = Box{kit::kMargin, L.indicatorY - ui::px(8), contentW, smallH + 2 * ui::px(8)};
  }
  return hits;
}
}  // namespace boboread

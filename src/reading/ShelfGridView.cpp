#include "ShelfGridView.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>

#include "components/CoverService.h"
#include "components/UiDensity.h"
#include "fontIds.h"

namespace reading {
namespace {
// Every visible cover owns a cover-cache slot.
static_assert(ui::CoverService::kPortraitColumns * ui::CoverService::kPortraitRows <= HomeCoverCache::MAX_COVERS);
static_assert(ui::CoverService::kLandscapeColumns * ui::CoverService::kLandscapeRows <= HomeCoverCache::MAX_COVERS);

constexpr int kTagH = ui::pick(22, 28);
constexpr int kCheck = ui::pick(24, 30);
}  // namespace

bool ShelfSource::progressLabel(const ShelfItem& item, char* out, const size_t size) const {
  if (item.progressPerMille == 0 || (item.flags & kShelfFolder)) return false;
  const int percent = static_cast<int>(std::max<uint32_t>(1, std::min<uint32_t>(1000, item.progressPerMille) / 10));
  snprintf(out, size, (item.flags & kShelfCloudProgress) ? tr(STR_READ3_PROGRESS_CLOUD_FMT)
                                                          : tr(STR_READ3_PROGRESS_LOCAL_FMT),
           percent);
  return true;
}

// CrossPoint's default cover (BaseTheme::drawCoverPlaceholder), like every
// screen that shows a book without cover art.
void ShelfSource::drawPlaceholder(const GfxRenderer& renderer, const ShelfItem&, const Rect& bounds) const {
  BaseTheme::drawCoverPlaceholder(renderer, bounds);
}

void ShelfGridCache::ensure(GfxRenderer& renderer) {
  if (covers) return;
  covers = makeUniqueNoThrow<HomeCoverCache>(renderer);
  if (covers) covers->begin();
  coverPage = -1;
}

void ShelfGridCache::release() {
  covers.reset();
  content.release();
  coverPage = -1;
}

int ShelfGridView::pageCount() const { return std::max(1, (count() + perPage() - 1) / perPage()); }

// The decoded covers stay: each slot is matched by its cover's path when drawn, so a
// reloaded list (every visit to the app rebuilds it) redraws its first page from them
// instead of decoding every thumbnail again.
void ShelfGridView::reset() {
  page_ = selected_ = 0;
  preparedPage_ = -1;
}

void ShelfGridView::setPage(const int page) {
  page_ = std::clamp(page, 0, pageCount() - 1);
  if (selected_ / perPage() != page_) selected_ = page_ * perPage();
}

void ShelfGridView::setSelected(const int index) {
  if (count() == 0) {
    selected_ = page_ = 0;
    return;
  }
  selected_ = std::clamp(index, 0, count() - 1);
  page_ = selected_ / perPage();
}

bool ShelfGridView::turnPage(const int delta) {
  const int page = std::clamp(page_ + delta, 0, pageCount() - 1);
  if (page == page_) return false;
  page_ = page;
  selected_ = page_ * perPage();
  return true;
}

void ShelfGridView::step(const int delta) {
  const int total = count();
  if (total <= 0) return;
  selected_ = ((selected_ + delta) % total + total) % total;
  page_ = selected_ / perPage();
}

int ShelfGridView::itemAt(const int x, const int y) const {
  return ui::shelfIndexFromPoint(layout_, page_ * perPage(), count(), x, y);
}

bool ShelfGridView::prepare(const bool force) {
  if (!source_ || (!force && preparedPage_ == page_)) return false;
  preparedPage_ = page_;
  if (cache_.covers && cache_.coverPage != page_) cache_.covers->invalidate();
  cache_.coverPage = page_;
  const size_t first = static_cast<size_t>(page_) * perPage();
  const size_t last = std::min(source_->count(), first + perPage());
  const bool changed = first < last && source_->prepare(first, last);
  if (changed) cache_.content.invalidate();
  return changed;
}

const char* ShelfGridView::titleAt(const void* context, const uint32_t slot) {
  const auto* self = static_cast<const ShelfGridView*>(context);
  if (!self->source_) return nullptr;
  const size_t index = static_cast<size_t>(self->page_) * self->perPage() + slot;
  const ShelfItem* item = index < self->source_->count() ? self->source_->item(index) : nullptr;
  return item ? item->title.c_str() : nullptr;
}

// 已下载 (inked), 下载中 n% (inked), 等待下载 / 缓存中 / 下载失败 (outlined).
void ShelfGridView::drawTag(const Rect& cover, const ShelfTag& tag) const {
  const int pad = ui::pick(5, 6);
  const int w = std::min(cover.width, renderer_.getTextWidth(SMALL_FONT_ID, tag.label) + pad * 2);
  const int x = cover.x + cover.width - w;
  renderer_.fillRect(x, cover.y, w, kTagH, tag.solid);
  if (!tag.solid) renderer_.drawRect(x, cover.y, w, kTagH, true);
  renderer_.drawText(SMALL_FONT_ID, x + pad, cover.y + (kTagH - renderer_.getLineHeight(SMALL_FONT_ID)) / 2, tag.label,
                     !tag.solid);
}

// The book's progress at its cover's bottom-left corner, on white.
void ShelfGridView::drawProgress(const Rect& cover, const char* label) const {
  const int pad = ui::pick(4, 5);
  const int lh = renderer_.getLineHeight(SMALL_FONT_ID);
  const int h = lh + ui::pick(2, 4);
  const int w = std::min(cover.width, renderer_.getTextWidth(SMALL_FONT_ID, label) + pad * 2);
  const int y = cover.y + cover.height - h;
  renderer_.fillRect(cover.x, y, w, h, false);
  renderer_.drawRect(cover.x, y, w, h, true);
  renderer_.drawText(SMALL_FONT_ID, cover.x + pad, y + (h - lh) / 2, label, true);
}

// 选择's tick at a cover's bottom-right corner: a ring, inked with a white
// check once chosen.
void ShelfGridView::drawCheck(const Rect& cover, const bool on) const {
  const int inset = ui::pick(6, 8);
  const int x = cover.x + cover.width - kCheck - inset;
  const int y = cover.y + cover.height - kCheck - inset;
  renderer_.fillRoundedRect(x, y, kCheck, kCheck, kCheck / 2, on ? Color::Black : Color::White);
  renderer_.drawRoundedRect(x, y, kCheck, kCheck, ui::pick(2, 2), kCheck / 2, true);
  if (!on) return;
  const int s = kCheck / 4;
  const int cx = x + kCheck / 2, cy = y + kCheck / 2;
  renderer_.drawLine(cx - s - 1, cy, cx - 1, cy + s, 3, false);
  renderer_.drawLine(cx - 1, cy + s, cx + s + 1, cy - s, 3, false);
}

void ShelfGridView::draw(const bool cursor, const std::vector<std::string>* checked, const char* emptyText) const {
  if (!source_) return;
  const int per = perPage();
  const size_t total = source_->count();
  if (cache_.covers) cache_.covers->prepare();
  renderer_.prewarmFallbackText(UI_10_FONT_ID, &ShelfGridView::titleAt, this, per, EpdFontFamily::REGULAR);
  char label[48];
  for (int i = 0; i < per; ++i) {
    const size_t index = static_cast<size_t>(page_) * per + i;
    if (index >= total) break;
    const ShelfItem* item = source_->item(index);
    if (!item) continue;
    const Rect cover = ui::shelfItemGeometry(layout_, i).cover;
    if (!item->coverBmpPath.empty() && cache_.covers) {
      cache_.covers->paint({static_cast<int16_t>(cover.x), static_cast<int16_t>(cover.y),
                            static_cast<int16_t>(cover.width), static_cast<int16_t>(cover.height)},
                           i, item->coverBmpPath, false);
    } else {
      source_->drawPlaceholder(renderer_, *item, cover);
    }
    ShelfTag tag;
    if (source_->tag(*item, tag)) drawTag(cover, tag);
    if (source_->progressLabel(*item, label, sizeof(label))) drawProgress(cover, label);
    if (checked) drawCheck(cover, std::find(checked->begin(), checked->end(), item->id) != checked->end());
    if (cursor && static_cast<int>(index) == selected_)
      renderer_.drawRect(cover.x - ui::pick(3, 4), cover.y - ui::pick(3, 4), cover.width + ui::pick(6, 8),
                         cover.height + ui::pick(6, 8), ui::pick(1, 2), true);
    const auto art =
        cache_.covers && !item->coverBmpPath.empty() ? cache_.covers->artworkRect(i) : freeink::ui::Rect{};
    const int titleX = art.width > 0 ? art.x : cover.x;
    const int titleWidth = art.width > 0 ? art.width : cover.width;
    renderer_.drawText(UI_10_FONT_ID, titleX, cover.y + cover.height + layout_.titleGap,
                       renderer_.truncatedText(UI_10_FONT_ID, item->title.c_str(), titleWidth).c_str());
  }
  if (total == 0 && emptyText)
    renderer_.drawCenteredText(UI_10_FONT_ID, layout_.top + ui::pick(120, 150), emptyText);
}

}  // namespace reading

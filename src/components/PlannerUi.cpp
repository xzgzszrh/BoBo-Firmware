#include "PlannerUi.h"

#include <Bitmap.h>
#include <bobo/storage.h>
#include <Utf8.h>

#include <algorithm>
#include <cmath>

#include "activities/weread/WeReadCoverUi.h"
#include "components/UiChrome.h"
#include "fontIds.h"

namespace plannerui {

namespace chrome = ui::chrome;
using planner::Glyph;
using planner::GlyphState;

void glyph(const GfxRenderer& renderer, const Glyph kind, const GlyphState state, const int cx, const int cy,
           const int d, const bool black) {
  const Color ink = black ? Color::Black : Color::White;
  const bool done = state == GlyphState::Done;
  const int x = cx - d / 2, y = cy - d / 2;
  switch (kind) {
    case Glyph::Event: {
      // An appointment occupies time: a solid vertical bar, never checked.
      const int w = std::max(3, d * 7 / 20);
      renderer.fillRoundedRect(cx - w / 2, y, w, d, w / 2, ink);
      return;
    }
    case Glyph::Human:
      if (done)
        renderer.fillRoundedRect(x, y, d, d, d / 2, ink);
      else
        renderer.drawRoundedRect(x, y, d, d, chrome::kStroke, d / 2, black);
      break;
    case Glyph::Ai: {
      const int s = d - 2;
      const int radius = std::max(2, (d + 3) / 7);
      if (done)
        renderer.fillRoundedRect(cx - s / 2, cy - s / 2, s, s, radius, ink);
      else
        renderer.drawRoundedRect(cx - s / 2, cy - s / 2, s, s, chrome::kStroke, radius, black);
      break;
    }
    case Glyph::Mixed: {
      // A diamond a little taller than the circle (half diagonal 0.61 d) so the
      // three shapes read as the same size; the stroke is the inner diamond
      // cut out of the outer one.
      const int r = d * 61 / 100;
      int xs[4] = {cx, cx + r, cx, cx - r};
      int ys[4] = {cy - r, cy, cy + r, cy};
      renderer.fillPolygon(xs, ys, 4, black);
      if (!done) {
        const int in = r - 3;
        int ixs[4] = {cx, cx + in, cx, cx - in};
        int iys[4] = {cy - in, cy, cy + in, cy};
        renderer.fillPolygon(ixs, iys, 4, !black);
      }
      break;
    }
  }
  if (done) {
    // Tick: short arm down-right, long arm up-right.
    const int w = std::max(2, d / 8);
    const int ax = cx - d * 26 / 100, ay = cy + d / 100;
    const int bx = cx - d * 7 / 100, by = cy + d * 20 / 100;
    const int ex = cx + d * 27 / 100, ey = cy - d * 20 / 100;
    renderer.drawLine(ax, ay, bx, by, w, !black);
    renderer.drawLine(bx, by, ex, ey, w, !black);
  } else if (state == GlyphState::Doing) {
    // In progress: a centre dot, its parity matching d so it sits centred.
    int dot = std::max(4, d / 3);
    if ((d - dot) % 2) ++dot;
    chrome::fillCircle(renderer, cx - dot / 2, cy - dot / 2, dot, black);
  }
}

void lamp(const GfxRenderer& renderer, const int rightX, const int cy, const bool black) {
  chrome::fillCircle(renderer, rightX - kLampD, cy - kLampD / 2, kLampD, black);
}

int agendaRowHeight(const GfxRenderer& renderer) {
  return std::max(chrome::kTouch,
                  renderer.getLineHeight(UI_10_FONT_ID) + renderer.getLineHeight(SMALL_FONT_ID) + agenda::kGap * 2);
}

AgendaHit agendaRow(const GfxRenderer& renderer, const AgendaLine& line, const int x, const int y, const int width) {
  using namespace agenda;
  AgendaHit hit;
  const int rowH = agendaRowHeight(renderer);
  const int bodyH = renderer.getLineHeight(UI_10_FONT_ID);
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ty = y + (rowH - bodyH - smallH) / 2;
  const int midY = ty + bodyH / 2;
  // Time column: small, on the title's baseline. Rows without a time keep the column. It is
  // measured: "00:00" must fit in the face in use (ZhongYaSong's figures are wider than Noto's).
  const int timeW = std::max(kTimeW, renderer.getTextWidth(SMALL_FONT_ID, "00:00") + kGap);
  const int textInset = timeW + kGlyphD + kGlyphGap;
  if (line.time && line.time[0]) {
    const int baseline = renderer.getFontAscenderSize(UI_10_FONT_ID) - renderer.getFontAscenderSize(SMALL_FONT_ID);
    plannerui::line(renderer, SMALL_FONT_ID, x, ty + baseline, timeW - kGap / 2, line.time);
  }
  glyph(renderer, line.glyph, line.state, x + timeW + kGlyphD / 2, midY, kGlyphD);

  const int tx = x + textInset;
  int right = x + width;
  if (line.important) {
    lamp(renderer, right, midY);
    right -= kLampW;
  }
  bool pills = false;
  for (int i = 1; i >= 0; --i) {
    const char* label = line.pills[i];
    if (!label || !label[0]) continue;
    const int pw = renderer.getTextWidth(SMALL_FONT_ID, label) + kPillPad * 2;
    right -= pw;
    const Rect pill{right, y + (rowH - kPillH) / 2, pw, kPillH};
    chrome::pill(renderer, pill, SMALL_FONT_ID, label, i == 0);
    hit.pills[i] = Rect{pill.x - kPillGap / 2, y, pill.width + kPillGap, rowH};
    hit.pillCount = std::max(hit.pillCount, i + 1);
    right -= kPillGap;
    pills = true;
  }
  if (pills) right -= kGap;

  const int textW = std::max(0, right - tx);
  if (line.title && line.title[0] && textW > 0) {
    const auto title = renderer.truncatedText(UI_10_FONT_ID, line.title, textW);
    renderer.drawText(UI_10_FONT_ID, tx, ty, title.c_str());
    if (line.state == GlyphState::Done)
      renderer.fillRect(tx, midY, std::min(textW, renderer.getTextWidth(UI_10_FONT_ID, title.c_str())), 2, true);
  }
  if (line.meta && line.meta[0]) plannerui::line(renderer, SMALL_FONT_ID, tx, ty + bodyH, textW, line.meta);

  if (line.selected) {
    const int inset = kGap;
    renderer.drawRoundedRect(x - inset, y + 1, width + inset * 2, rowH - 2, chrome::kStroke, chrome::kSmallRadius,
                             true);
  }
  hit.row = Rect{x, y, width, rowH};
  hit.glyph = Rect{x - kGap, y, textInset - kGlyphGap / 2 + kGap, rowH};
  return hit;
}

std::string metaOf(const planner::Row& row) {
  if (!row.meta.empty()) return row.meta;
  std::string meta = row.when;
  if (!row.step.empty() && !row.done()) meta += (meta.empty() ? "" : " · ") + row.step;
  return meta;
}

AgendaLine lineOf(const planner::Row& row, const std::string& meta) {
  AgendaLine line;
  line.time = row.time.c_str();
  line.title = row.title.c_str();
  line.meta = meta.c_str();
  line.glyph = planner::glyphOf(row);
  line.state = planner::stateOf(row);
  line.important = row.important && !row.done();
  return line;
}

void capsuleGlyph(const GfxRenderer& renderer, const int x, const int cy, const int w, const int h) {
  renderer.drawRoundedRect(x, cy - h / 2, w, h, chrome::kStroke, h / 2, true);
  renderer.fillRect(x + w / 2, cy - h / 2 + chrome::kStroke, chrome::kHairline, h - chrome::kStroke * 2, true);
}

void caret(const GfxRenderer& renderer, const int cx, const int cy, const int half) {
  renderer.drawLine(cx - half, cy - half / 2, cx, cy + half / 2, chrome::kStroke, true);
  renderer.drawLine(cx, cy + half / 2, cx + half, cy - half / 2, chrome::kStroke, true);
}

int stars(const GfxRenderer& renderer, const int x, const int centerY, const int filled, const int size) {
  const int gap = size / 4;
  const float outer = size / 2.0f;
  const float inner = outer * 0.45f;
  for (int i = 0; i < 5; ++i) {
    const float cx = x + i * (size + gap) + outer;
    const float cy = centerY + outer * 0.08f;
    int xs[10], ys[10];
    for (int p = 0; p < 10; ++p) {
      const float r = p % 2 ? inner : outer;
      const float a = -1.5707963f + p * 0.6283185f;
      xs[p] = static_cast<int>(std::lround(cx + r * std::cos(a)));
      ys[p] = static_cast<int>(std::lround(cy + r * std::sin(a)));
    }
    if (i < filled) {
      renderer.fillPolygon(xs, ys, 10, true);
    } else {
      for (int p = 0; p < 10; ++p) renderer.drawLine(xs[p], ys[p], xs[(p + 1) % 10], ys[(p + 1) % 10], true);
    }
  }
  return size * 5 + gap * 4;
}

void checkCircle(const GfxRenderer& renderer, const int x, const int y, const int d, const bool checked) {
  namespace chrome = ui::chrome;
  if (!checked) {
    chrome::strokeCircle(renderer, x, y, d, chrome::kStroke);
    return;
  }
  chrome::fillCircle(renderer, x, y, d);
  // Tick: short arm down-right, long arm up-right, a few px thick.
  const int ax = x + d * 27 / 100, ay = y + d * 52 / 100;
  const int bx = x + d * 44 / 100, by = y + d * 68 / 100;
  const int cx = x + d * 74 / 100, cy = y + d * 34 / 100;
  const int width = std::max(2, d / 8);
  renderer.drawLine(ax, ay, bx, by, width, false);
  renderer.drawLine(bx, by, cx, cy, width, false);
}

namespace {
// Kinsoku: closing punctuation never starts a line, opening punctuation never ends one.
bool noLineStart(const std::string& unit) {
  static constexpr const char* kClosing[] = {"，", "。", "、", "；", "：", "？", "！", "）", "」", "』", "》", "〉",
                                             "”",  "’",  "…",  ",",  ".",  ";",  ":",  "?",  "!",  ")",  "%",  "·"};
  for (const char* c : kClosing)
    if (unit == c) return true;
  return false;
}
bool noLineEnd(const std::string& unit) {
  static constexpr const char* kOpening[] = {"（", "「", "『", "《", "〈", "“", "‘", "("};
  for (const char* c : kOpening)
    if (unit == c) return true;
  return false;
}
}  // namespace

std::vector<std::string> wrapLines(const GfxRenderer& renderer, const int fontId, const std::string& text,
                                   const int width, const int maxLines, const EpdFontFamily::Style style) {
  std::vector<std::string> lines;
  if (text.empty() || width <= 0 || maxLines <= 0) return lines;
  // Break units: one CJK character, a run of other non-space characters, or a space.
  std::vector<std::string> units;
  std::string word;
  const auto* p = reinterpret_cast<const unsigned char*>(text.c_str());
  while (*p) {
    const auto* start = p;
    const uint32_t cp = utf8NextCodepoint(&p);
    if (!cp) break;
    const std::string ch(reinterpret_cast<const char*>(start), p - start);
    if (cp == ' ' || utf8IsCjkBreakable(cp)) {
      if (!word.empty()) units.push_back(std::move(word));
      word.clear();
      units.push_back(ch);
    } else {
      word += ch;
    }
  }
  if (!word.empty()) units.push_back(std::move(word));
  for (size_t i = 0; i < units.size(); ++i) {
    if (i > 0 && noLineStart(units[i])) {
      units[i - 1] += units[i];
      units.erase(units.begin() + i--);
    } else if (i + 1 < units.size() && noLineEnd(units[i])) {
      units[i] += units[i + 1];
      units.erase(units.begin() + i + 1);
    }
  }
  auto fits = [&](const std::string& s) { return renderer.getTextWidth(fontId, s.c_str(), style) <= width; };
  std::string line;
  size_t i = 0;
  while (i < units.size()) {
    if (static_cast<int>(lines.size()) == maxLines - 1) {
      // The last line takes the rest, ellipsized.
      for (; i < units.size(); ++i) line += units[i];
      lines.push_back(renderer.truncatedText(fontId, line.c_str(), width, style));
      return lines;
    }
    if (fits(line + units[i])) {
      line += units[i++];
      continue;
    }
    if (line.empty()) {
      // A unit wider than the line (a long Latin word): split it by characters.
      const std::string& unit = units[i];
      size_t cut = 0;
      while (cut < unit.size()) {
        size_t next = cut + 1;
        while (next < unit.size() && (static_cast<unsigned char>(unit[next]) & 0xC0) == 0x80) ++next;
        if (cut > 0 && !fits(unit.substr(0, next))) break;
        cut = next;
      }
      lines.push_back(unit.substr(0, cut));
      units[i] = unit.substr(cut);
      if (units[i].empty()) ++i;
      continue;
    }
    while (!line.empty() && line.back() == ' ') line.pop_back();
    lines.push_back(std::move(line));
    line.clear();
    while (i < units.size() && units[i] == " ") ++i;
  }
  if (!line.empty()) lines.push_back(std::move(line));
  return lines;
}

int wrapped(const GfxRenderer& renderer, const int fontId, const int x, const int y, const int width,
            const std::string& text, const int maxLines, const EpdFontFamily::Style style, const bool black) {
  if (text.empty() || width <= 0 || maxLines <= 0) return 0;
  const auto lines = wrapLines(renderer, fontId, text, width, maxLines, style);
  const int lineH = renderer.getLineHeight(fontId);
  int cy = y;
  for (const auto& l : lines) {
    renderer.drawText(fontId, x, cy, l.c_str(), black, style);
    cy += lineH;
  }
  return cy - y;
}

void line(const GfxRenderer& renderer, const int fontId, const int x, const int y, const int width,
          const std::string& text, const EpdFontFamily::Style style, const bool black) {
  if (text.empty() || width <= 0) return;
  renderer.drawText(fontId, x, y, renderer.truncatedText(fontId, text.c_str(), width, style).c_str(), black, style);
}

bool bitmapFit(const GfxRenderer& renderer, const std::string& path, const Rect& rect) {
  bobo::storage::File file;
  if (path.empty() || !bobo::storage::exists(path.c_str()) || !bobo::storage::openFileForRead("PLANUI", path, file)) return false;
  Bitmap bitmap(file);
  if (bitmap.parseHeaders() != BmpReaderError::Ok || bitmap.getWidth() <= 0 || bitmap.getHeight() <= 0) return false;
  const float scale = std::min(
      {1.0f, static_cast<float>(rect.width) / bitmap.getWidth(), static_cast<float>(rect.height) / bitmap.getHeight()});
  const int w = std::max(1, static_cast<int>(bitmap.getWidth() * scale));
  const int h = std::max(1, static_cast<int>(bitmap.getHeight() * scale));
  return renderer.drawBitmap(bitmap, rect.x + (rect.width - w) / 2, rect.y + (rect.height - h) / 2, rect.width,
                             rect.height);
}

bool cover(const GfxRenderer& renderer, const std::string& bookDir, const std::string& fallbackBmp,
           const std::string& title, const Rect& rect) {
  if (!bookDir.empty() && bitmapFit(renderer, WeReadCoverUi::largeCoverPath(bookDir, rect.width, rect.height), rect))
    return true;
  const bool drawn = (!bookDir.empty() && WeReadCoverUi::drawCachedCover(renderer, bookDir, rect)) ||
                     bitmapFit(renderer, fallbackBmp, rect);
  if (!drawn) WeReadCoverUi::drawCoverPlaceholderCard(renderer, title, rect);
  return false;
}

}  // namespace plannerui

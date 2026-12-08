#include "BoBoFlatUi.h"

#include <Icon.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "BoBoReadUi.h"
#include "components/BraunKeys.h"
#include "components/UiChrome.h"
#include "components/icons/search24.h"
#include "components/icons/search32.h"
#include "fontIds.h"

namespace boboread::flat {
namespace {

// Python's floor division (the mockup's layout arithmetic), for negative numerators.
int floorDiv(const int a, const int b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0)) ? 1 : 0); }

// Code-point start offsets of `s` plus a final s.size().
std::vector<size_t> codePoints(const std::string& s) {
  std::vector<size_t> starts;
  starts.reserve(s.size() + 1);
  for (size_t i = 0; i < s.size(); ++i)
    if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) starts.push_back(i);
  starts.push_back(s.size());
  return starts;
}

uint32_t decodeAt(const std::string& s, const size_t at) {
  const auto* p = reinterpret_cast<const unsigned char*>(s.data()) + at;
  const size_t left = s.size() - at;
  if (p[0] < 0x80 || left < 2) return p[0];
  if ((p[0] & 0xE0) == 0xC0) return ((p[0] & 0x1F) << 6) | (p[1] & 0x3F);
  if ((p[0] & 0xF0) == 0xE0 && left >= 3) return ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
  if (left >= 4) return ((p[0] & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F);
  return p[0];
}

bool isSpace(const uint32_t cp) { return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == 0x3000; }
bool isWordChar(const uint32_t cp) {
  return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9');
}
bool isCjk(const uint32_t cp) {
  return (cp >= 0x3400 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0x20000 && cp <= 0x2FFFF);
}
// Never at a line start / end (the mockup's simple kinsoku).
bool noStart(const uint32_t cp) {
  static constexpr uint32_t kSet[] = {0xFF0C, 0x3002, 0x3001, 0xFF1A, 0xFF1B, 0xFF01, 0xFF1F, 0xFF09, 0x300B, 0x300D,
                                      0x300F, 0x3011, 0x3009, 0x2026, 0x00B7, ',',    '.',    ':',    ';',    '!',
                                      '?',    ')',    '%'};
  return std::find(std::begin(kSet), std::end(kSet), cp) != std::end(kSet);
}
bool noEnd(const uint32_t cp) {
  static constexpr uint32_t kSet[] = {0xFF08, 0x300A, 0x300C, 0x300E, 0x3010, 0x3008, '('};
  return std::find(std::begin(kSet), std::end(kSet), cp) != std::end(kSet);
}

std::string rstrip(std::string s) {
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == '\r')) s.pop_back();
  // U+3000 (E3 80 80)
  while (s.size() >= 3 && s.compare(s.size() - 3, 3, "\xE3\x80\x80") == 0) s.resize(s.size() - 3);
  return s;
}

std::string strip(std::string s) {
  s = rstrip(std::move(s));
  size_t i = 0;
  while (i < s.size()) {
    if (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r') {
      ++i;
    } else if (s.compare(i, 3, "\xE3\x80\x80") == 0) {
      i += 3;
    } else {
      break;
    }
  }
  return s.substr(i);
}

struct Wrapper {
  const GfxRenderer& r;
  int font;
  const std::string& s;
  std::vector<size_t> cp;  // code point starts + end
  std::string sub(const int a, const int b) const { return s.substr(cp[a], cp[b] - cp[a]); }
  uint32_t at(const int i) const { return decodeAt(s, cp[i]); }
  int count() const { return static_cast<int>(cp.size()) - 1; }
  int width(const std::string& t) const { return textWidth(r, font, t); }

  // [start, end) code point spans: Latin words / numbers whole, whitespace runs, any other char alone.
  std::vector<std::pair<int, int>> tokens() const {
    std::vector<std::pair<int, int>> out;
    const int n = count();
    int i = 0;
    while (i < n) {
      const uint32_t c = at(i);
      int j = i + 1;
      if (isWordChar(c)) {
        while (j < n) {
          if (isWordChar(at(j))) {
            ++j;
          } else if (j + 1 < n && (at(j) == '.' || at(j) == '_' || at(j) == '\'' || at(j) == '-') &&
                     isWordChar(at(j + 1))) {
            j += 2;
          } else {
            break;
          }
        }
      } else if (isSpace(c)) {
        while (j < n && isSpace(at(j))) ++j;
      }
      out.emplace_back(i, j);
      i = j;
    }
    return out;
  }

  std::vector<std::string> run(const int maxWidth, const int maxLines) const {
    auto toks = tokens();
    std::vector<std::pair<int, int>> spans;
    int start = -1, end = -1, inLine = 0;
    size_t i = 0;
    while (i < toks.size()) {
      // One line past the limit decides the ellipsis; the rest of a long text is never measured.
      if (static_cast<int>(spans.size()) > maxLines) break;
      const int ts = toks[i].first, te = toks[i].second;
      if (start < 0) {
        if (isSpace(at(ts))) {
          ++i;
          continue;
        }
        start = end = ts;
        inLine = 0;
      }
      if (width(rstrip(sub(start, te))) <= maxWidth) {
        end = te;
        ++inLine;
        ++i;
        continue;
      }
      if (inLine == 0) {  // one token wider than the line: split it by character
        int cut = ts + 1;
        while (cut < te && width(sub(start, cut + 1)) <= maxWidth) ++cut;
        spans.emplace_back(start, cut);
        toks[i].first = cut;
        start = -1;
        continue;
      }
      const int prevS = toks[i - 1].first;
      if (inLine > 1 && (noStart(at(ts)) || noEnd(at(prevS)))) {
        --i;
        end = prevS;
      }
      spans.emplace_back(start, end);
      start = -1;
    }
    if (start >= 0) spans.emplace_back(start, end);
    std::vector<std::string> lines;
    if (static_cast<int>(spans.size()) > maxLines) {
      for (int k = 0; k < maxLines - 1; ++k) lines.push_back(rstrip(sub(spans[k].first, spans[k].second)));
      // The overflowing line and a few characters past it: truncation keeps the widest prefix that fits
      // with "…", which never reaches further, and measuring a whole description would take seconds.
      const std::string last = strip(sub(spans[maxLines - 1].first, std::min(count(), spans[maxLines - 1].second + 8)));
      lines.push_back(truncate(r, font, last, maxWidth));
      return lines;
    }
    for (const auto& sp : spans) lines.push_back(rstrip(sub(sp.first, sp.second)));
    return lines;
  }
};

bool endsWithEllipsis(const std::string& s) { return s.size() >= 3 && s.compare(s.size() - 3, 3, "\xE2\x80\xA6") == 0; }
}  // namespace

int textWidth(const GfxRenderer& r, const int font, const std::string& s) {
  return s.empty() ? 0 : r.getTextWidth(font, s.c_str());
}

void drawText(const GfxRenderer& r, const int font, const int x, const int y, const std::string& s, const bool black) {
  if (!s.empty()) r.drawText(font, x, y, s.c_str(), black);
}

std::string truncate(const GfxRenderer& r, const int font, const std::string& s, const int width) {
  if (s.empty() || width <= 0) return {};
  return r.truncatedText(font, s.c_str(), width);
}

std::vector<std::string> wrap(const GfxRenderer& r, const int font, const std::string& s, const int width,
                              const int maxLines, const bool balance) {
  if (s.empty() || width <= 0 || maxLines <= 0) return {};
  const Wrapper w{r, font, s, codePoints(s)};
  auto lines = w.run(width, maxLines);
  if (!balance || lines.size() < 2 || static_cast<int>(lines.size()) > maxLines || endsWithEllipsis(lines.back()))
    return lines;
  // The last line holds a single CJK character: move one more down (move1).
  const auto lastCp = codePoints(lines.back());
  if (lastCp.size() != 2 || !isCjk(decodeAt(lines.back(), 0))) return lines;
  const std::string& prev = lines[lines.size() - 2];
  const auto prevCp = codePoints(prev);
  const int n = static_cast<int>(prevCp.size()) - 1;
  int k = 1;
  while (k < n && noStart(decodeAt(prev, prevCp[n - k]))) ++k;
  if (n - k < 2) return lines;
  const std::string keep = prev.substr(0, prevCp[n - k]);
  const std::string moved = prev.substr(prevCp[n - k]);
  if (noEnd(decodeAt(keep, codePoints(keep)[n - k - 1])) || textWidth(r, font, moved + lines.back()) > width)
    return lines;
  lines.back() = moved + lines.back();
  lines[lines.size() - 2] = keep;
  return lines;
}

// Only the two strips that show beside the cover: 1-bit cover art draws its
// black pixels alone (white is left as it is), so an offset rect under the
// whole cover would turn the art solid black.
void shadow(const GfxRenderer& r, const Box& c) {
  r.fillRect(c.right(), c.y + kShadow, kShadow, c.h, true);
  r.fillRect(c.x + kShadow, c.bottom(), c.w, kShadow, true);
}

void placeholder(const GfxRenderer& r, const Box& c, const std::string& title, const std::string& author,
                 const int spine, const int pad, const int titleFont, const int titleLines) {
  r.fillRect(c.x, c.y, c.w, c.h, false);
  r.fillRect(c.x, c.y, spine, c.h, true);
  const int tx = c.x + spine + pad;
  const int tw = c.w - spine - 2 * pad;
  if (tw <= 0) return;
  const int lh = r.getLineHeight(titleFont);
  int y = c.y + pad;
  for (const auto& line : wrap(r, titleFont, title, tw, titleLines, true)) {
    drawText(r, titleFont, tx, y, line);
    y += lh;
  }
  if (!author.empty()) {
    const int font = SMALL_FONT_ID;
    drawText(r, font, tx, c.y + c.h - pad - r.getLineHeight(font), truncate(r, font, author, tw));
  }
}

void progressBar(const GfxRenderer& r, const int x, const int fillY, const int w, const int permille,
                 const int trackH, const int fillH) {
  if (w <= 0) return;
  const int trackY = fillY - floorDiv(trackH - fillH, 2);
  const int fillW = (w * std::clamp(permille, 0, 1000) + 500) / 1000;
  r.fillRect(x, trackY, w, trackH, true);
  if (fillW > 0) r.fillRect(x, fillY, fillW, fillH, true);
}

void flatButton(const GfxRenderer& r, const Box& b, const int font, const std::string& label, const bool inverted) {
  r.fillRoundedRect(b.x, b.y, b.w, b.h, b.h / 2, inverted ? Color::White : Color::Black);
  const int tw = textWidth(r, font, label);
  drawText(r, font, b.x + (b.w - tw) / 2, b.y + (b.h - r.getLineHeight(font)) / 2, label, inverted);
}

Box iconInSlot(const GfxRenderer& r, const freeink::Icon& icon, const Box& slot, const bool black) {
  const Box cell{slot.x + (slot.w - icon.w) / 2, slot.y + (slot.h - icon.h) / 2, icon.w, icon.h};
  ui::keys::drawBits(r, icon.bits, icon.w, icon.h, cell.x, cell.y, black);
  return cell;
}

void iconInkColumns(const freeink::Icon& icon, int& left, int& right) {
  left = icon.w;
  right = 0;
  const int rowBytes = (icon.w + 7) / 8;
  for (int row = 0; row < icon.h; ++row) {
    const uint8_t* line = icon.bits + row * rowBytes;
    for (int col = 0; col < icon.w; ++col) {
      if ((line[col >> 3] >> (7 - (col & 7))) & 1) continue;  // bit 1 = paper
      left = std::min(left, col);
      right = std::max(right, col + 1);
    }
  }
  if (right == 0) left = 0;
}

Box opticalSlot(const freeink::Icon& icon, const int edgeX, const int y, const int w, const int h,
                const bool alignLeft) {
  int left = 0, right = 0;
  iconInkColumns(icon, left, right);
  const int off = (w - icon.w) / 2;
  const int ix = alignLeft ? edgeX - left : edgeX - right;
  return Box{ix - off, y, w, h};
}

Box tabSlot(const int index, const int count, const int x, const int width, const int bottom, const int height) {
  // Slot edges at x + round(i * width / count).
  const auto edge = [&](const int i) { return (2 * i * width + count) / (2 * count); };
  return Box{x + edge(index), bottom - height, edge(index + 1) - edge(index), height};
}

void tabBar(const GfxRenderer& r, const freeink::Icon* const* icons, const int count, const int selected, const int x,
            const int width, const int bottom, const int height) {
  for (int i = 0; i < count; ++i) {
    if (!icons[i]) continue;
    const freeink::Icon& icon = *icons[i];
    const Box slot = tabSlot(i, count, x, width, bottom, height);
    const int ix = slot.x + floorDiv(slot.w - icon.w, 2);
    const int iy = slot.y + floorDiv(height - icon.h, 2);
    ui::keys::drawBits(r, icon.bits, icon.w, icon.h, ix, iy, true);
    if (i == selected) r.fillRect(ix, iy + icon.h + kTabUnderlineGap, icon.w, kTabUnderlineH, true);
  }
}

// === Books kit ======================================================================
namespace chrome = ui::chrome;

namespace {
// Heavy text: struck twice, one pixel apart (the UI faces have one weight).
void heavyText(const GfxRenderer& r, const int font, const int x, const int y, const std::string& s,
               const bool black = true) {
  drawText(r, font, x, y, s, black);
  drawText(r, font, x + 1, y, s, black);
}

void centredText(const GfxRenderer& r, const int font, const Box& b, const std::string& s, const bool black,
                 const bool heavy = false) {
  const std::string t = truncate(r, font, s, b.w);
  const int x = b.x + (b.w - textWidth(r, font, t)) / 2;
  const int y = b.y + (b.h - r.getLineHeight(font)) / 2;
  if (heavy)
    heavyText(r, font, x, y, t, black);
  else
    drawText(r, font, x, y, t, black);
}

Box disc(const Box& slot, const int d) { return Box{slot.x + (slot.w - d) / 2, slot.y + (slot.h - d) / 2, d, d}; }

// search24.h holds the 24 px Lucide bits alone (same layout: rows MSB first, 1 = paper).
const freeink::Icon kSearch24{24, 24, 12, Search24IconBits};
}  // namespace

const freeink::Icon& searchIcon() { return ui::kLargeScreen ? icon_search_32 : kSearch24; }

void largeTitle(const GfxRenderer& r, const int font, const layout::TitleRow& row, const std::string& title,
                const std::string& aside, const int right) {
  const int lh = r.getLineHeight(font);
  const int x = row.row.x;
  const int y = row.row.y + (row.row.h - lh) / 2;
  const std::string t = truncate(r, font, title, std::max(0, right - x - 1));
  heavyText(r, font, x, y, t);
  if (aside.empty()) return;
  const int ax = x + textWidth(r, font, t) + 1 + ui::px(10);
  if (ax >= right) return;
  const int ay = y + r.getFontAscenderSize(font) - r.getFontAscenderSize(SMALL_FONT_ID);
  drawText(r, SMALL_FONT_ID, ax, ay, truncate(r, SMALL_FONT_ID, aside, right - ax));
}

void moreDots(const GfxRenderer& r, const int cx, const int cy, const bool black) {
  const int d = ui::pick(5, 7);
  const int pitch = d + ui::pick(4, 5);
  for (int i = -1; i <= 1; ++i) chrome::fillCircle(r, cx + i * pitch - d / 2, cy - d / 2, d, black);
}

void roundButton(const GfxRenderer& r, const Box& slot, const Round style, const freeink::Icon* icon,
                 const Glyph glyph) {
  const Box d = disc(slot, kit::kDisc);
  const bool solid = style == Round::Solid;
  chrome::fillCircle(r, d.x, d.y, d.w, solid);
  if (!solid) chrome::strokeCircle(r, d.x, d.y, d.w, kit::kRingStroke, true);
  const bool ink = !solid;
  if (icon) iconInSlot(r, *icon, d, ink);
  const int cx = d.cx(), cy = d.cy();
  const int stroke = ui::pick(2, 3);
  switch (glyph) {
    case Glyph::More:
      moreDots(r, cx, cy, ink);
      break;
    case Glyph::Back:
      drawChevron(r, cx - 1, cy, ui::px(8), Chevron::Left, ink, stroke);
      break;
    case Glyph::Close: {
      const int h = ui::px(8);
      for (int i = 0; i < stroke; ++i) {
        r.drawLine(cx - h + i, cy - h, cx + h + i, cy + h, ink);
        r.drawLine(cx + h + i, cy - h, cx - h + i, cy + h, ink);
      }
      break;
    }
    case Glyph::Sort: {  // three lines, each shorter (line.3.horizontal.decrease)
      const int w = ui::px(18), gap = ui::px(6);
      for (int i = 0; i < 3; ++i) {
        const int lw = w - i * ui::px(5);
        r.fillRect(cx - lw / 2, cy - gap + i * gap - stroke / 2, lw, stroke, ink);
      }
      break;
    }
    case Glyph::List: {  // 目录: three dots, three lines
      const int w = ui::px(16), gap = ui::px(6), dot = ui::pick(3, 4);
      const int x0 = cx - (w + dot + ui::px(4)) / 2;
      for (int i = 0; i < 3; ++i) {
        const int y = cy - gap + i * gap;
        r.fillRect(x0, y - dot / 2, dot, dot, ink);
        r.fillRect(x0 + dot + ui::px(4), y - stroke / 2, w, stroke, ink);
      }
      break;
    }
    case Glyph::Bookmark:
    case Glyph::BookmarkOn: {  // a ribbon with a notch; filled when the page has one
      const int w = ui::px(14), h = ui::px(18), notch = ui::px(5);
      const int x0 = cx - w / 2, y0 = cy - h / 2, x1 = x0 + w - 1, y1 = y0 + h - 1;
      if (glyph == Glyph::BookmarkOn) {
        const int xs[] = {x0, x1, x1, cx, x0};
        const int ys[] = {y0, y0, y1, y1 - notch, y1};
        r.fillPolygon(xs, ys, 5, ink);
        break;
      }
      r.fillRect(x0, y0, w, stroke, ink);
      r.fillRect(x0, y0, stroke, h, ink);
      r.fillRect(x1 - stroke + 1, y0, stroke, h, ink);
      for (int i = 0; i < stroke; ++i) {
        r.drawLine(x0 + i, y1, cx, y1 - notch - (stroke - 1) + i, ink);
        r.drawLine(x1 - i, y1, cx, y1 - notch - (stroke - 1) + i, ink);
      }
      break;
    }
    case Glyph::Check: {  // ✓
      const int h = ui::px(8);
      for (int i = 0; i < stroke + 1; ++i) {
        r.drawLine(cx - h, cy + i - 1, cx - h / 3, cy + h * 2 / 3 + i - 1, ink);
        r.drawLine(cx - h / 3, cy + h * 2 / 3 + i - 1, cx + h, cy - h * 2 / 3 + i - 1, ink);
      }
      break;
    }
    case Glyph::None:
      break;
  }
}

int headingChevron(const GfxRenderer& r, const int font, const int x, const int y, const std::string& text) {
  heavyText(r, font, x, y, text);
  const int tw = textWidth(r, font, text) + 1;
  const int half = ui::px(6);
  const int cx = x + tw + ui::px(10) + half / 2;
  const int cy = y + r.getLineHeight(font) / 2;
  drawChevron(r, cx, cy, half, Chevron::Right, true, ui::pick(2, 3));
  return cx + half - x;
}

void card(const GfxRenderer& r, const Box& b, const bool focused) {
  if (b.w <= 0 || b.h <= 0) return;
  const int rad = kit::kCardRadius;
  r.fillRoundedRect(b.x + kit::kShadow, b.y + kit::kShadow, b.w, b.h, rad, Color::Black);
  r.fillRoundedRect(b.x, b.y, b.w, b.h, rad, Color::White);
  r.drawRoundedRect(b.x, b.y, b.w, b.h, focused ? kit::kCardStroke + ui::pick(2, 3) : kit::kCardStroke, rad, true);
}

void pill(const GfxRenderer& r, const Box& b, const std::string& line1, const std::string& line2, const bool focused) {
  chrome::fillCapsule(r, toRect(b), true);
  if (focused) {  // a white ring inside: the button cursor on a black button
    const int in = ui::pick(3, 4);
    chrome::strokeCapsule(r, Rect{b.x + in, b.y + in, b.w - 2 * in, b.h - 2 * in}, ui::pick(2, 3), false);
  }
  const int pad = b.h / 2;
  const int h1 = r.getLineHeight(UI_10_FONT_ID);
  const int h2 = line2.empty() ? 0 : r.getLineHeight(SMALL_FONT_ID);
  const int y = b.y + (b.h - h1 - h2) / 2;
  centredText(r, UI_10_FONT_ID, Box{b.x + pad, y, b.w - 2 * pad, h1}, line1, false, true);
  if (h2) centredText(r, SMALL_FONT_ID, Box{b.x + pad, y + h1, b.w - 2 * pad, h2}, line2, false);
}

void floatingTabBar(const GfxRenderer& r, const layout::TabBar& bar, const freeink::Icon* const* icons,
                    const char* const* labels, const int selected) {
  const Rect outer = toRect(bar.bar);
  chrome::fillCapsule(r, outer, false);
  chrome::strokeCapsule(r, outer, kit::kTabStroke, true);
  const int smallH = r.getLineHeight(SMALL_FONT_ID);
  for (int i = 0; i < bar.count; ++i) {
    const Box slot = bar.slot(i);
    const bool on = i == selected;
    if (on) chrome::fillCapsule(r, toRect(bar.inner(i)), true);
    const freeink::Icon* icon = icons ? icons[i] : nullptr;
    const int iconH = icon ? icon->h : 0;
    const int top = slot.y + (slot.h - iconH - kit::kTabIconGap - smallH) / 2;
    if (icon) ui::keys::drawBits(r, icon->bits, icon->w, icon->h, slot.x + (slot.w - icon->w) / 2, top, !on);
    const std::string label = labels && labels[i] ? labels[i] : "";
    const int lw = textWidth(r, SMALL_FONT_ID, label);
    const int lx = slot.x + (slot.w - lw) / 2;
    const int ly = top + iconH + kit::kTabIconGap;
    if (on)
      heavyText(r, SMALL_FONT_ID, lx, ly, label, false);
    else
      drawText(r, SMALL_FONT_ID, lx, ly, label, true);
  }
}

void pageDots(const GfxRenderer& r, const int x, const int cy, const int count, const int active) {
  if (count <= 1) return;
  const int d = kit::kVDot, pitch = d + kit::kVDotGap;
  const int y0 = cy - ((count - 1) * pitch + d) / 2;
  for (int i = 0; i < count; ++i) {
    if (i == active)
      chrome::fillCircle(r, x, y0 + i * pitch, d, true);
    else
      chrome::strokeCircle(r, x, y0 + i * pitch, d, 1, true);
  }
}

void ring(const GfxRenderer& r, const gauge::Ring& spec) {
  const gauge::Raster raster(spec);
  const int x0 = std::max(0, raster.left()), x1 = std::min(r.getScreenWidth(), raster.right());
  const int y0 = std::max(0, raster.top()), y1 = std::min(r.getScreenHeight(), raster.bottom());
  for (int y = y0; y < y1; ++y) {
    raster.row(y, x0, x1, [&](const int x, const int len, const gauge::Ink ink) {
      if (ink == gauge::Ink::Fill) {
        r.fillRect(x, y, len, 1, true);
        return;
      }
      r.fillRect(x, y, len, 1, false);  // the track is paper with a dot lattice
      for (int k = x; k < x + len; ++k)
        if (gauge::trackDot(k, y)) r.drawPixel(k, y, true);
    });
  }
}

void weekDot(const GfxRenderer& r, const Box& slot, const int diameter, const std::string& label,
             const goal::Dot state) {
  const Box d = disc(slot, diameter);
  switch (state) {
    case goal::Dot::Met:
      chrome::fillCircle(r, d.x, d.y, d.w, true);
      centredText(r, SMALL_FONT_ID, d, label, false, true);
      return;
    case goal::Dot::Open:
      chrome::strokeCircle(r, d.x, d.y, d.w, ui::pick(2, 3), true);
      centredText(r, SMALL_FONT_ID, d, label, true, true);
      return;
    case goal::Dot::Missed:
      chrome::strokeCircle(r, d.x, d.y, d.w, 1, true);
      centredText(r, SMALL_FONT_ID, d, label, true);
      return;
    case goal::Dot::Future:
      centredText(r, SMALL_FONT_ID, d, label, true);
      return;
  }
}

Box newBadge(const GfxRenderer& r, const int x, const int y, const std::string& label) {
  const int h = r.getLineHeight(SMALL_FONT_ID) + ui::pick(2, 2);
  const int w = textWidth(r, SMALL_FONT_ID, label) + 2 * ui::px(8);
  const Box b{x, y, w, h};
  chrome::fillCapsule(r, toRect(b), true);
  centredText(r, SMALL_FONT_ID, b, label, false, true);
  return b;
}

void searchField(const GfxRenderer& r, const Box& b, const std::string& text, const bool focused) {
  chrome::fillCapsule(r, toRect(b), false);
  chrome::strokeCapsule(r, toRect(b), focused ? ui::pick(3, 4) : kit::kRingStroke, true);
  const freeink::Icon& icon = searchIcon();
  const int ix = b.x + b.h / 2 - ui::pick(4, 6);
  ui::keys::drawBits(r, icon.bits, icon.w, icon.h, ix, b.y + (b.h - icon.h) / 2, true);
  const int tx = ix + icon.w + ui::px(8);
  const int lh = r.getLineHeight(UI_10_FONT_ID);
  drawText(r, UI_10_FONT_ID, tx, b.y + (b.h - lh) / 2, truncate(r, UI_10_FONT_ID, text, b.right() - b.h / 2 - tx));
}

void emptySlot(const GfxRenderer& r, const Box& b, const int digitsFont, const int n) {
  r.drawRoundedRect(b.x, b.y, b.w, b.h, kit::kCardStroke, ui::px(8), true);
  char digits[8];
  snprintf(digits, sizeof(digits), "%d", n);
  centredText(r, digitsFont, b, digits, true);
}

}  // namespace boboread::flat

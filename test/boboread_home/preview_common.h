// Shared bits of the BoBo阅读 host previews (preview.py): the status strip, fake
// cover art and sample books. Host renders only, not device screenshots.
#pragma once

#include <cstdio>
#include <string>

#include "HostRenderer.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "fontIds.h"

namespace preview {

inline const char* const kTitles[] = {"羊毛战记",   "雅思阅读背题集", "三体：地球往事", "百年孤独", "活着",
                                      "人类简史",   "局外人",         "额尔古纳河右岸", "长安的荔枝", "平凡的世界",
                                      "我与地坛",   "围城",           "红楼梦",         "置身事内"};
inline const char* const kAuthors[] = {"[美]休·豪伊", "ZYZ Reading", "刘慈欣", "加西亚·马尔克斯", "余华",
                                       "尤瓦尔·赫拉利", "加缪",      "迟子建", "马伯庸",          "路遥",
                                       "史铁生",        "钱锺书",    "曹雪芹", "兰小欢"};
constexpr int kBooks = 14;

// The device's status strip: the clock left, the battery right (the host theme's double).
inline void status(const GfxRenderer& r) {
  GUI.drawHeader(r, Rect{0, UITheme::getInstance().getMetrics().topPadding, r.getScreenWidth(), ui::pick(30, 38)},
                 nullptr, nullptr, false);
}

// Fake art for every other book: a black cover with the title in white (real covers are pictures).
inline bool art(const GfxRenderer& r, int x, int y, int w, int h, int book) {
  if (book % 2 == 0) return false;
  r.fillRect(x, y, w, h, true);
  r.drawRect(x + w / 12, y + w / 12, w - w / 6, h - w / 6, false);
  const std::string t = r.truncatedText(SMALL_FONT_ID, kTitles[book % kBooks], w - w / 4);
  const int tw = r.getTextWidth(SMALL_FONT_ID, t.c_str());
  r.drawText(SMALL_FONT_ID, x + (w - tw) / 2, y + h / 4, t.c_str(), false);
  return true;
}

inline std::string out(const char* dir, const char* board, const char* page) {
  return std::string(dir) + "/" + board + "-" + page + ".png";
}

}  // namespace preview

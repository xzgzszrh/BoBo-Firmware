// preview.py --before: BoBo阅读's 首页 and 书库 as HEAD draws them (home-r3 / library-r3,
// the four-icon tab bar), from the HEAD copies of the page code.
#include "activities/boboread/BoBoHomeUi.h"
#include "activities/boboread/BoBoLibraryUi.h"
#include "components/icons/listIcons.h"
#include "preview_common.h"

namespace {
using boboread::BoBoHomeUi;
using boboread::BoBoLibraryUi;
namespace flat = boboread::flat;

bool paint(void* user, const flat::Box& b, const int slot) {
  return preview::art(*static_cast<GfxRenderer*>(user), b.x, b.y, b.w, b.h, slot);
}

int tabTop(const GfxRenderer& r) { return r.getScreenHeight() - flat::kTabInset - flat::kTabH; }

void tabs(const GfxRenderer& r, const int selected) {
  const freeink::Icon* icons[] = {&icon_home_40, &icon_library_40, &icon_folder_40, &icon_settings_40};
  flat::tabBar(r, icons, 4, selected, flat::kMargin, r.getScreenWidth() - 2 * flat::kMargin,
               r.getScreenHeight() - flat::kTabInset, flat::kTabH);
}

void home(const char* dir, const char* board) {
  HostPanel panel;
  GfxRenderer& r = panel.renderer;
  preview::status(r);
  BoBoHomeUi::Page page{boboread::home::Targets(false, true, 6)};
  page.title = preview::kTitles[0];
  page.author = preview::kAuthors[0];
  page.chapter = "第三章 下行";
  page.today = "今日 16 分钟 · 剩余约 3 小时";
  page.permille = 350;
  for (int i = 0; i < 6; ++i) {
    page.recentTitles[i] = preview::kTitles[i + 1];
    page.recentAuthors[i] = preview::kAuthors[i + 1];
  }
  page.user = &r;
  page.paintCover = paint;
  page.tabTop = tabTop(r);
  BoBoHomeUi::draw(r, page);
  tabs(r, 0);
  panel.writePng(preview::out(dir, board, "home"));
}

void library(const char* dir, const char* board, const bool grid) {
  HostPanel panel;
  GfxRenderer& r = panel.renderer;
  preview::status(r);
  BoBoLibraryUi::Page page;
  page.heading = "书库";
  page.count = "14 本";
  const char* chips[] = {"全部", "在读", "读完", "漫画"};
  for (int i = 0; i < 4; ++i) page.chips[i] = chips[i];
  page.grid = grid;
  page.tabTop = tabTop(r);
  page.user = &r;
  page.paintCover = paint;
  const char* status[] = {"35% · 今天", "已读完 · 11月3日", "未读", "12% · 3 天前", "未读", "80% · 11月20日"};
  const int per = BoBoLibraryUi::geometry(r, grid, page.tabTop).perPage;
  for (int i = 0; i < per && i < preview::kBooks; ++i)
    page.rows[i] = {preview::kTitles[i], preview::kAuthors[i], status[i % 6]};
  page.items = per;
  page.pageLabel = "1 / 3";
  BoBoLibraryUi::draw(r, page);
  tabs(r, 1);
  panel.writePng(preview::out(dir, board, grid ? "library-covers" : "library-list"));
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  home(argv[1], argv[2]);
  library(argv[1], argv[2], true);
  library(argv[1], argv[2], false);
  return 0;
}

// preview.py: BoBo阅读's 2.5.5 pages (主页's screens, 搜索) and the reader's
// Books chrome, with the production page code and sample books. Host renders,
// not device screenshots.
#include <algorithm>
#include <cmath>
#include <string>

#include "activities/boboread/BoBoHomeUi.h"
#include "activities/boboread/BoBoLibraryUi.h"
#include "activities/boboread/BoBoSearchUi.h"
#include "activities/reader/ReaderChromeUi.h"
#include "components/Frost.h"
#include "components/icons/listIcons.h"
#include "preview_common.h"

namespace {
using boboread::BoBoHomeUi;
using boboread::BoBoSearchUi;
namespace flat = boboread::flat;
namespace layout = boboread::layout;
namespace goal = boboread::goal;
using boboread::home::Target;

// The host has no 17 / 23 pt TrueType title face: the largest bitmap UI face stands in.
constexpr int kTitleFont = UI_12_FONT_ID;

int tabTop(const GfxRenderer& r) { return r.getScreenHeight() - layout::kit::kTabInset - layout::kit::kTabH; }

void tabs(const GfxRenderer& r, const int selected) {
  const freeink::Icon* icons[] = {&icon_home_30, &icon_library_30, &flat::searchIcon()};
  const char* labels[] = {"主页", "书库", "搜索"};
  flat::floatingTabBar(r, layout::tabBar(r.getScreenWidth(), r.getScreenHeight() - layout::kit::kTabInset, 3),
                       icons, labels, selected);
}

bool paint(void* user, const flat::Box& b, const int slot) {
  return preview::art(*static_cast<GfxRenderer*>(user), b.x, b.y, b.w, b.h, slot);
}

void homePage(BoBoHomeUi::Page& p, GfxRenderer& r, const bool signedIn) {
  static const char* kDays[7] = {"一", "二", "三", "四", "五", "六", "日"};
  static const char* kStatus[6] = {"35%", "已读完", "12%", "未读", "80%", "已读完"};
  p.titleFont = kTitleFont;
  p.title = "主页";
  p.todayPermille = signedIn ? 600 : 0;
  p.todayMinutes = signedIn ? "6" : nullptr;
  p.continueHeading = "继续阅读";
  p.hero = {preview::kTitles[0], preview::kAuthors[0], "35% · 剩余约 3 小时"};
  p.chapter = "第三章 下行";
  p.noCurrent = "还没有在读的书";
  p.openShelf = "去书库";
  p.recentHeading = "之前读过";
  p.recentCount = 6;
  for (int i = 0; i < 6; ++i) p.recent[i] = {preview::kTitles[i + 1], preview::kAuthors[i + 1], kStatus[i]};
  p.goalHeading = "阅读目标";
  p.goalDesc = "每天读一会儿，看着数据一点点增长，读完更多的书。";
  p.goalState = signedIn ? BoBoHomeUi::GoalState::Counting : BoBoHomeUi::GoalState::SignedOut;
  p.goalToday = "今日阅读进度";
  p.goalClock = "0:06";
  p.goalLine = "（目标 10 分钟）";
  p.goalPermille = 600;
  p.signedOut = "登录 BoBo 账号后开始记录";
  p.signIn = "去登录";
  p.pill1 = "继续阅读";
  p.pill2 = preview::kTitles[0];
  p.showWeek = signedIn;
  const goal::Dot dots[7] = {goal::Dot::Met, goal::Dot::Met, goal::Dot::Missed, goal::Dot::Open,
                             goal::Dot::Future, goal::Dot::Future, goal::Dot::Future};
  for (int i = 0; i < 7; ++i) {
    p.weekLabels[i] = kDays[i];
    p.week[i] = dots[i];
  }
  p.streak1 = "开启连续阅读新记录";
  p.streak2 = "你的记录是 4 天。";
  p.yearHeading = "今年读过的图书";
  p.yearCount = 2;
  p.year[0] = {preview::kTitles[5], nullptr, nullptr};
  p.year[1] = {preview::kTitles[6], nullptr, nullptr};
  p.yearLine = "今年读完 2 本 · 目标 3 本";
  p.weekLine = "本周 2 小时 15 分 · 累计 32 小时";
  p.statsLine = "查看阅读统计";
  p.user = &r;
  p.paintCover = paint;
  p.tabTop = tabTop(r);
}

void home(const char* dir, const char* board, const int screen, const bool signedIn, const char* name) {
  HostPanel panel;
  GfxRenderer& r = panel.renderer;
  preview::status(r);
  BoBoHomeUi::Page page;
  homePage(page, r, signedIn);
  page.screen = screen;
  const auto hits = BoBoHomeUi::draw(r, page);
  std::printf("%s %s: %d screen(s), %d targets\n", board, name, hits.screens, hits.count);
  tabs(r, 0);
  panel.writePng(preview::out(dir, board, name));
}

void search(const char* dir, const char* board, const bool results) {
  HostPanel panel;
  GfxRenderer& r = panel.renderer;
  preview::status(r);
  BoBoSearchUi::Page page;
  page.titleFont = kTitleFont;
  page.title = "搜索";
  page.query = results ? "战" : "";
  page.hint = "书名、作者或文件名";
  page.browseHeading = "浏览";
  page.rows[0] = {&icon_folder_30, "浏览 TF 卡", nullptr};
  page.rows[1] = {&icon_wifi_30, "WLAN 传输", nullptr};
  page.rows[2] = {&icon_usb_30, "USB 数据线", nullptr};
  page.rows[3] = {&icon_refresh_cw_30, "重新扫描书库", nullptr};
  page.rowCount = 4;
  page.found = "找到 3 本";
  page.items[0] = {"羊毛战记", "[美]休·豪伊", "35% · 今天"};
  page.items[1] = {"羊毛战记 2：星移", "[美]休·豪伊", "未读"};
  page.items[2] = {"羊毛战记 3：沙尘", "[美]休·豪伊", "未读"};
  page.itemCount = 3;
  page.user = &r;
  page.paintCover = paint;
  page.tabTop = tabTop(r);
  BoBoSearchUi::draw(r, page);
  tabs(r, 2);
  panel.writePng(preview::out(dir, board, results ? "search-results" : "search"));
}
void library(const char* dir, const char* board, const bool grid) {
  using boboread::BoBoLibraryUi;
  HostPanel panel;
  GfxRenderer& r = panel.renderer;
  preview::status(r);
  BoBoLibraryUi::Page page;
  page.titleFont = kTitleFont;
  page.heading = "书库";
  page.count = "14 本";
  page.newLabel = "新";
  page.grid = grid;
  page.tabTop = tabTop(r);
  page.user = &r;
  page.paintCover = paint;
  static const char* kStatus[6] = {"35% · 今天", "已读完 · 11月3日", "未读", "12% · 3 天前", "未读", "80% · 11月20日"};
  static const char* kCaption[6] = {"35%", "读完", "未读", "12%", "未读", "80%"};
  const int per = BoBoLibraryUi::geometry(r, grid, page.tabTop).perPage;
  for (int i = 0; i < per && i < preview::kBooks; ++i) {
    auto& row = page.rows[i];
    row.title = preview::kTitles[i];
    row.author = preview::kAuthors[i];
    row.status = kStatus[i % 6];
    row.caption = kCaption[i % 6];
    row.isNew = i == 2 || i == 4;
  }
  page.items = per;
  page.pageLabel = "1 / 3";
  page.hasNext = true;
  BoBoLibraryUi::draw(r, page);
  tabs(r, 1);
  panel.writePng(preview::out(dir, board, grid ? "library-covers" : "library-list"));
}

// A reader page: wrapped body paragraphs (first-line indent, a half-line between paragraphs) and the
// reader's status line. Filler prose, not a book.
void readerPage(const GfxRenderer& r) {
  static const char* kParagraphs[] = {
      "清晨的雾还没有散开，小镇的街道上只有零星几个行人。面包店的门已经开了，暖黄的灯光从窗户里透出来，落在湿漉漉的石板路上。",
      "她在门口停了一会儿，把围巾往上拉了拉，然后推门走了进去。店里很安静，只有烤箱偶尔发出轻微的响声。",
      "“今天想要点什么？”老板从柜台后面抬起头来问。",
      "她想了想，说要两个刚出炉的小圆面包，再加一杯热牛奶。老板点点头，转身去拿纸袋。窗外的雾慢慢变淡，远处的山渐渐露出了轮廓。",
      "这是她来到这里的第三个星期。最初的那几天，她几乎每天都会迷路，后来才慢慢记住了每一条小路的名字。",
      "回去的路上，太阳已经升得很高，街边的小摊也一个接一个地摆了出来。"};
  int top = 0, right = 0, bottom = 0, left = 0;
  r.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  const int font = UI_12_FONT_ID;
  const int margin = ui::px(20);
  const int x0 = left + margin, width = r.getScreenWidth() - left - right - 2 * margin;
  const int lineH = r.getLineHeight(font) * 3 / 2;
  const int indent = 2 * r.getTextWidth(font, "字");
  const int foot = r.getScreenHeight() - bottom - ui::px(28);
  int y = top + ui::px(16);
  for (const char* p : kParagraphs) {
    const char* s = p;
    bool first = true;
    while (*s && y + lineH <= foot) {
      const int avail = width - (first ? indent : 0);
      std::string line;
      const char* q = s;
      while (*q) {
        int n = 1;
        const auto c = static_cast<unsigned char>(*q);
        if (c >= 0xF0) n = 4;
        else if (c >= 0xE0) n = 3;
        else if (c >= 0xC0) n = 2;
        const std::string next = line + std::string(q, n);
        if (!line.empty() && r.getTextWidth(font, next.c_str()) > avail) break;
        line = next;
        q += n;
      }
      r.drawText(font, x0 + (first ? indent : 0), y, line.c_str());
      y += lineH;
      s = q;
      first = false;
    }
    y += lineH / 3;
  }
  r.drawText(SMALL_FONT_ID, x0, foot + ui::px(6), "第三章 雾");
  const char* page = "19 / 42";
  r.drawText(SMALL_FONT_ID, x0 + width - r.getTextWidth(SMALL_FONT_ID, page), foot + ui::px(6), page);
}

// The reader's Books chrome and cards (ReaderChromeUi) over that page; 目录 / 更多 over the frosted page
// (ui::frost, the production code).
void frost(GfxRenderer& r) { ui::frost::frostScreen(r); }

void chromeScene(const char* dir, const char* board) {
  HostPanel panel;
  GfxRenderer& r = panel.renderer;
  readerPage(r);
  readerchrome::ChromeModel m;
  m.title = preview::kTitles[0];
  m.chapter = "第三章 雾";
  m.pageLabel = "19 / 42 · 45%";
  m.permille = 452;
  m.measure = true;
  readerchrome::Edges edges;
  readerchrome::Targets targets;
  readerchrome::drawChrome(r, m, edges, targets);
  std::printf("%s reader chrome: bands 0-%d / %d-%d, %d targets\n", board, edges.top, edges.bottom,
              r.getScreenHeight(), targets.count);
  panel.writePng(preview::out(dir, board, "reader-chrome"));
}

void themeScene(const char* dir, const char* board, const int theme, const char* name,
                const readerchrome::Hit pressed = readerchrome::Hit::None) {
  HostPanel panel;
  GfxRenderer& r = panel.renderer;
  readerPage(r);
  readerchrome::ThemeModel m;
  m.title = "主题与设置";
  m.aside = theme == 1 ? "前光 30%" : "本章还剩 23 页";
  static const char* kNames[6] = {"原始", "安静", "粗体", "睡前", "自定义二", "自定义三"};
  for (int i = 0; i < 6; ++i) m.names[i] = kNames[i];
  m.badgeLight[1] = m.badgeLight[3] = true;
  m.badgeNight[3] = true;
  m.weight[2] = 1;
  m.empty[5] = true;
  m.emptyHint = "长按设置";
  m.editedMark = "已改";
  m.theme = theme;
  m.edited = theme == 0;
  m.light = true;
  m.lightOn = true;
  m.brightness = theme == 1 ? 30 : 60;
  m.custom = "自定义";
  m.more = "更多";
  m.measure = true;
  m.pressed = pressed;
  readerchrome::Edges edges;
  readerchrome::Targets targets;
  readerchrome::drawThemeSheet(r, m, edges, targets);
  std::printf("%s theme sheet: top %d, %d targets\n", board, edges.sheet, targets.count);
  panel.writePng(preview::out(dir, board, name));
}

void customScene(const char* dir, const char* board, const int tab, const bool slot, const char* name) {
  using readerchrome::CustomRow;
  using readerchrome::RowKind;
  HostPanel panel;
  GfxRenderer& r = panel.renderer;
  readerPage(r);
  static readerchrome::CustomModel m;
  m = readerchrome::CustomModel{};
  m.slot = slot;
  m.title = slot ? "睡前" : "自定义";
  m.subtitle = slot ? "自定义一 · 点名字改名" : "基于「原始」· 已修改 · ";
  m.restore = slot ? nullptr : "还原";
  m.action = slot ? "完成" : "存为…";
  static const char* kTabs[4] = {"文字", "排版", "灯光", "翻页"};
  for (int i = 0; i < 4; ++i) m.tabs[i] = kTabs[i];
  m.tab = tab;
  auto row = [](RowKind k, const char* label, const char* value) {
    CustomRow c;
    c.kind = k;
    c.label = label;
    c.value = value;
    return c;
  };
  int n = 0;
  if (tab == 0) {
    m.rows[n++] = row(RowKind::Open, "字体", "BoBo 宋体");
    m.rows[n++] = row(RowKind::Stepper, "字号", "18");
    m.rows[n++] = row(RowKind::Toggle, "粗体文本", nullptr);
    m.rows[n] = row(RowKind::Toggle, "使用出版方字体", "本书没有内嵌字体");
    m.rows[n++].on = true;
    m.rows[n++] = row(RowKind::Toggle, "文字下划线", nullptr);
  } else if (tab == 1) {
    m.rows[n++] = row(RowKind::Stepper, "行距", "1.3×");
    m.rows[n++] = row(RowKind::Stepper, "字距", "0");
    m.rows[n++] = row(RowKind::Stepper, "段距", "½ 行");
    m.rows[n++] = row(RowKind::Stepper, "首行缩进", "2 字");
    m.rows[n++] = row(RowKind::Stepper, "页边距", "18");
    m.rows[n] = row(RowKind::Toggle, "两端对齐", nullptr);
    m.rows[n++].on = true;
  } else if (tab == 2) {
    if (slot) {
      CustomRow light = row(RowKind::Segmented, "前光", nullptr);
      light.segments[0] = "不改变";
      light.segments[1] = "开";
      light.segments[2] = "关";
      light.segmentCount = 3;
      light.segment = 1;
      m.rows[n++] = light;
    } else {
      m.rows[n] = row(RowKind::Toggle, "前光", nullptr);
      m.rows[n++].on = true;
    }
    m.rows[n] = row(RowKind::Track, "亮度", slot ? "20%" : "40%");
    m.rows[n++].permille = slot ? 200 : 400;
    CustomRow warm = row(RowKind::Track, "色温", slot ? "85%" : "70%");
    warm.permille = slot ? 850 : 700;
    warm.left = "冷";
    warm.right = "暖";
    m.rows[n++] = warm;
    if (slot) {
      CustomRow night = row(RowKind::Segmented, "夜间模式", nullptr);
      night.segments[0] = "不改变";
      night.segments[1] = "开";
      night.segments[2] = "关";
      night.segmentCount = 3;
      night.segment = 2;
      m.rows[n++] = night;
      m.note = "选「不改变」，切到这个主题时不动它；换到不管灯光的主题时，灯光回到之前的样子。";
    } else {
      m.rows[n++] = row(RowKind::Toggle, "夜间模式", nullptr);
      m.note = "亮度和色温随拖随变；夜间模式切换时整屏刷新一次。";
    }
  } else {
    CustomRow anim = row(RowKind::Segmented, "翻页动画", nullptr);
    anim.segments[0] = "涟漪";
    anim.segments[1] = "关";
    anim.segmentCount = 2;
    m.rows[n++] = anim;
    m.rows[n++] = row(RowKind::Toggle, "快速翻页", nullptr);
    m.rows[n++] = row(RowKind::Stepper, "刷新频率", "每 15 页");
    m.rows[n++] = row(RowKind::Open, "下一页手势", "点击和滑动");
    CustomRow foot = row(RowKind::Segmented, "页脚", nullptr);
    foot.segments[0] = "显示";
    foot.segments[1] = "隐藏";
    foot.segmentCount = 2;
    m.rows[n++] = foot;
    m.rows[n++] = row(RowKind::Toggle, "摇一摇翻页", nullptr);
  }
  m.rowCount = n;
  if (tab == 1) {
    m.focusHit = readerchrome::Hit::RowPlus;
    m.focusIndex = 0;
  }
  readerchrome::Edges edges;
  readerchrome::Targets targets;
  readerchrome::drawCustomSheet(r, m, edges, targets);
  std::printf("%s custom sheet tab %d%s: %d rows, %d targets\n", board, tab, slot ? " (slot)" : "", n, targets.count);
  panel.writePng(preview::out(dir, board, name));
}

readerchrome::TocModel& tocModel(const int tab, const bool editing) {
  static readerchrome::TocModel m;
  m = readerchrome::TocModel{};
  m.title = "呐喊";
  m.subtitle = "故乡 · 本章 3/18 页 · 全书 33%";
  m.tabs[0] = "章节";
  m.tabs[1] = "书签 4";
  m.tabs[2] = "笔记";
  m.tabCount = 3;
  m.tab = tab;
  m.percent = "33%";
  m.permille = 330;
  m.jump = "跳转";
  if (tab == 0) {
    m.kind = readerchrome::TocKind::Chapters;
    static const char* kTitles[] = {"自序", "狂人日记", "孔乙己", "药", "明天", "一件小事", "头发的故事", "风波",
                                    "故乡", "阿Q正传", "第一章 序", "第二章 优胜记略", "第三章 续优胜记略",
                                    "第四章 恋爱的悲剧", "第五章 生计问题", "第六章 从中兴到末路"};
    static const char* kPct[] = {"0%", "3%", "9%", "12%", "18%", "22%", "23%", "27%",
                                 "32%", "40%", "40%", "44%", "47%", "50%", "54%", "57%"};
    for (int i = 0; i < 16; ++i) {
      m.rows[i].title = kTitles[i];
      m.rows[i].value = kPct[i];
      m.rows[i].level = i >= 10 ? 1 : 0;
      m.rows[i].current = i == 8;
    }
    m.rowCount = 16;
    m.pages = 3;
    m.page = 0;
    m.morePages = true;
  } else {
    m.kind = readerchrome::TocKind::Bookmarks;
    m.rightAction = editing ? "完成" : "编辑";
    m.editing = editing;
    if (editing) {
      m.leftAction = "全选";
      m.deleteLabel = "删除 2 个书签";
    } else {
      m.addLabel = "为当前页添加书签";
      m.addValue = "33%";
      m.hint = "长按书签：跳转、重命名、删除";
    }
    static const char* kT[] = {"孔乙己是站着喝酒而穿长衫的唯一的人。", "希望与路", "我们先前——比你阔的多啦！你算是什么东西！",
                               "真的，一直到现在，我实在再没有吃到那夜似的好豆，"};
    static const char* kS[] = {"孔乙己", "故乡", "阿Q正传 · 第二章", "社戏"};
    static const char* kP[] = {"9%", "39%", "45%", "92%"};
    for (int i = 0; i < 4; ++i) {
      m.rows[i].title = kT[i];
      m.rows[i].sub = kS[i];
      m.rows[i].value = kP[i];
      m.rows[i].selected = editing && (i == 0 || i == 2);
    }
    m.rowCount = 4;
  }
  return m;
}

void tocScene(const char* dir, const char* board, const int tab, const bool editing, const int layer,
              const char* name) {
  HostPanel panel;
  GfxRenderer& r = panel.renderer;
  readerPage(r);
  frost(r);
  readerchrome::Targets targets;
  const int shown = readerchrome::drawTocCard(r, tocModel(tab, editing), targets);
  std::printf("%s toc tab %d: %d rows shown, %d targets\n", board, tab, shown, targets.count);
  if (layer == 1) {
    frost(r);
    readerchrome::MenuModel menu;
    menu.row = readerchrome::tocRowBox(1);
    menu.title = "希望与路";
    menu.sub = "故乡";
    menu.value = "39%";
    menu.items[0] = "跳到这里";
    menu.items[1] = "重命名";
    menu.items[2] = "删除";
    menu.itemCount = 3;
    menu.danger = 2;
    readerchrome::drawMenuCard(r, menu, targets);
  } else if (layer == 2) {
    frost(r);
    readerchrome::JumpModel jump;
    jump.title = "跳转到";
    jump.percent = 52;
    jump.currentPermille = 330;
    jump.currentLabel = "现在 33%";
    jump.lands = "阿Q正传 · 第四章 恋爱的悲剧";
    jump.clear = "清空";
    jump.cancel = "取消";
    jump.go = "跳转";
    jump.focusHit = readerchrome::Hit::JumpKey;
    jump.focusIndex = 5;
    readerchrome::drawJumpCard(r, jump, targets);
  } else if (layer == 3) {
    frost(r);
    readerchrome::AlertModel alert;
    alert.title = "删除 2 个书签？";
    alert.message = "删除后不能恢复。";
    alert.buttons[0] = "取消";
    alert.buttons[1] = "删除";
    readerchrome::drawAlertCard(r, alert, targets);
  }
  panel.writePng(preview::out(dir, board, name));
}

void moreScene(const char* dir, const char* board) {
  using readerchrome::MoreIcon;
  using readerchrome::RowKind;
  HostPanel panel;
  GfxRenderer& r = panel.renderer;
  readerPage(r);
  frost(r);
  static readerchrome::MoreModel m;
  m = readerchrome::MoreModel{};
  m.title = "更多";
  m.tiles[0] = {"旋转屏幕", MoreIcon::Rotate, false};
  m.tiles[1] = {"自动翻页", MoreIcon::AutoTurn, false};
  m.tiles[2] = {"截屏", MoreIcon::Screenshot, false};
  m.tiles[3] = {"二维码", MoreIcon::Qr, false};
  m.tileCount = 4;
  auto row = [](const char* label, RowKind k, bool on, uint8_t group, MoreIcon icon, const char* value, bool strong) {
    readerchrome::MoreRow x;
    x.label = label;
    x.kind = k;
    x.on = on;
    x.group = group;
    x.icon = icon;
    x.value = value;
    x.strong = strong;
    return x;
  };
  int n = 0;
  m.rows[n++] = row("夜间模式", RowKind::Toggle, false, 1, MoreIcon::None, nullptr, false);
  m.rows[n++] = row("前光", RowKind::Toggle, true, 1, MoreIcon::None, nullptr, false);
  m.rows[n++] = row("摇一摇翻页", RowKind::Toggle, false, 1, MoreIcon::None, nullptr, false);
  m.rows[n++] = row("同步进度", RowKind::Open, false, 2, MoreIcon::None, "KOReader", false);
  m.rows[n++] = row("阅读设置", RowKind::Open, false, 2, MoreIcon::None, nullptr, false);
  m.rows[n++] = row("回到主页", RowKind::Stepper, false, 3, MoreIcon::Home, nullptr, false);
  m.rows[n++] = row("删除图书缓存", RowKind::Stepper, false, 3, MoreIcon::Trash, nullptr, true);
  m.rowCount = n;
  readerchrome::Targets targets;
  readerchrome::drawMoreCard(r, m, targets);
  std::printf("%s more card: %d targets\n", board, targets.count);
  panel.writePng(preview::out(dir, board, "reader-more"));
}

// --- The comic reader (ComicReaderActivity): the same chrome and cards over a comic page -----------------
// A stand-in page, fitted and centred as the reader fits one (7:10, the number in the room under it): four
// panels in ordered-dither grays -- a gray page as the device paints it under a card, the backdrop it
// frosts -- and balloons.
void shade(const GfxRenderer& r, const int x, const int y, const int w, const int h, const int ink0, const int ink1) {
  static constexpr int kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  for (int j = 0; j < h; ++j) {
    const int ink = ink0 + (ink1 - ink0) * j / std::max(1, h - 1);
    for (int i = 0; i < w; ++i)
      if (kBayer[(y + j) & 3][(x + i) & 3] < ink) r.drawPixel(x + i, y + j, true);
  }
}

void ellipse(const GfxRenderer& r, const int cx, const int cy, const int rw, const int rh, const bool black) {
  for (int j = -rh; j <= rh; ++j) {
    const int half = static_cast<int>(rw * std::sqrt(1.0 - static_cast<double>(j) * j / (static_cast<double>(rh) * rh)));
    r.fillRect(cx - half, cy + j, 2 * half + 1, 1, black);
  }
}

void balloon(const GfxRenderer& r, const int cx, const int cy, const char* text) {
  const int tw = r.getTextWidth(SMALL_FONT_ID, text), lh = r.getLineHeight(SMALL_FONT_ID);
  const int rw = tw * 6 / 10 + ui::px(14), rh = lh + ui::px(4);
  ellipse(r, cx, cy, rw + 2, rh + 2, true);
  ellipse(r, cx, cy, rw, rh, false);
  r.drawText(SMALL_FONT_ID, cx - tw / 2, cy - lh / 2, text);
}

void comicPage(const GfxRenderer& r) {
  int top = 0, right = 0, bottom = 0, left = 0;
  r.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  const int bw = r.getScreenWidth() - left - right, bh = r.getScreenHeight() - top - bottom;
  int pw = bw, ph = bw * 10 / 7;
  if (ph > bh) {
    ph = bh;
    pw = ph * 7 / 10;
  }
  const int x0 = left + (bw - pw) / 2, y0 = top + (bh - ph) / 2;
  const int m = ui::px(12), g = ui::px(8), line = ui::pick(2, 3);
  const auto frame = [&](const int x, const int y, const int w, const int h) { r.drawRect(x, y, w, h, line, true); };
  // A: the town under the morning sky.
  const int ax = x0 + m, ay = y0 + m, aw = pw - 2 * m, ah = ph * 30 / 100;
  shade(r, ax, ay, aw, ah, 2, 8);
  const int hx[] = {ax, ax, ax + aw / 5, ax + aw * 2 / 5, ax + aw * 3 / 5, ax + aw * 4 / 5, ax + aw, ax + aw};
  const int hy[] = {ay + ah, ay + ah * 3 / 4, ay + ah * 55 / 100, ay + ah * 7 / 10, ay + ah * 45 / 100, ay + ah * 65 / 100,
                    ay + ah * 6 / 10, ay + ah};
  r.fillPolygon(hx, hy, 8, true);
  frame(ax, ay, aw, ah);
  // B, C: two panels side by side.
  const int by = ay + ah + g, bh2 = ph * 30 / 100, bw2 = (aw - g) * 55 / 100, cw = aw - g - bw2;
  shade(r, ax, by, bw2, bh2, 5, 5);
  balloon(r, ax + bw2 / 2, by + bh2 / 3, "今天想要点什么？");
  frame(ax, by, bw2, bh2);
  const int cx = ax + bw2 + g;
  shade(r, cx, by, cw, bh2, 11, 11);
  r.fillRect(cx + cw / 4, by + bh2 / 2, cw / 2, bh2 / 3, false);
  balloon(r, cx + cw / 2, by + bh2 / 4, "好的。");
  frame(cx, by, cw, bh2);
  // D: the street, a gradient down to the paper.
  const int dy = by + bh2 + g, dh = y0 + ph - m - dy;
  shade(r, ax, dy, aw, dh, 12, 3);
  balloon(r, ax + aw * 2 / 3, dy + dh / 3, "两个小圆面包，再加一杯热牛奶。");
  frame(ax, dy, aw, dh);
}

void comicScene(const char* dir, const char* board, const int card, const char* name) {
  using readerchrome::Hit;
  HostPanel panel;
  GfxRenderer& r = panel.renderer;
  comicPage(r);
  readerchrome::Targets targets;
  constexpr int kPages = 214, kAt = 11;  // 12 / 214
  const int permille = kAt * 1000 / (kPages - 1);
  if (card == 0) {
    readerchrome::ChromeModel m;
    m.comic = true;
    m.title = "小镇的面包店 01";
    m.chapter = "12 / 214";
    m.pageLabel = "6%";
    m.permille = permille;
    m.measure = true;
    readerchrome::Edges edges;
    readerchrome::drawChrome(r, m, edges, targets);
    std::printf("%s comic chrome: bands 0-%d / %d-%d, %d targets\n", board, edges.top, edges.bottom,
                r.getScreenHeight(), targets.count);
  } else if (card == 1) {
    frost(r);
    readerchrome::JumpModel jump;
    jump.title = "跳转到";
    jump.pages = kPages;
    jump.page = 120;
    jump.currentPermille = permille;
    jump.currentLabel = "现在 第 12 页";
    jump.lands = "共 214 页";
    jump.clear = "清空";
    jump.cancel = "取消";
    jump.go = "跳转";
    readerchrome::drawJumpCard(r, jump, targets);
    std::printf("%s comic jump card: %d targets\n", board, targets.count);
  } else {
    frost(r);
    static readerchrome::MoreModel m;
    m = readerchrome::MoreModel{};
    m.title = "更多";
    const auto row = [](const char* label, const readerchrome::RowKind kind, const bool on, const uint8_t group) {
      readerchrome::MoreRow x;
      x.label = label;
      x.kind = kind;
      x.on = on;
      x.group = group;
      return x;
    };
    m.rows[m.rowCount++] = row("灰阶显示", readerchrome::RowKind::Toggle, true, 0);
    m.rows[m.rowCount++] = row("旋转 90°", readerchrome::RowKind::Toggle, false, 0);
    m.rows[m.rowCount++] = row("从右往左翻页（日漫）", readerchrome::RowKind::Toggle, true, 0);
    m.rows[m.rowCount++] = row("回到第一页", readerchrome::RowKind::Stepper, false, 1);
    if (card == 3) {  // a button board's cursor
      m.focusHit = Hit::MoreRow;
      m.focusIndex = 2;
    }
    readerchrome::drawMoreCard(r, m, targets);
    std::printf("%s comic more card: %d targets\n", board, targets.count);
  }
  panel.writePng(preview::out(dir, board, name));
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  chromeScene(argv[1], argv[2]);
  themeScene(argv[1], argv[2], 0, "reader-theme");
  themeScene(argv[1], argv[2], 1, "reader-theme-quiet");
  themeScene(argv[1], argv[2], 0, "reader-theme-pressed-larger", readerchrome::Hit::Larger);
  themeScene(argv[1], argv[2], 0, "reader-theme-pressed-smaller", readerchrome::Hit::Smaller);
  customScene(argv[1], argv[2], 0, false, "reader-custom-text");
  customScene(argv[1], argv[2], 1, false, "reader-custom-layout");
  customScene(argv[1], argv[2], 2, false, "reader-custom-light");
  customScene(argv[1], argv[2], 3, false, "reader-custom-turn");
  customScene(argv[1], argv[2], 2, true, "reader-slot-light");
  tocScene(argv[1], argv[2], 0, false, 0, "reader-toc");
  tocScene(argv[1], argv[2], 1, false, 0, "reader-toc-marks");
  tocScene(argv[1], argv[2], 1, false, 1, "reader-toc-menu");
  tocScene(argv[1], argv[2], 1, true, 0, "reader-toc-edit");
  tocScene(argv[1], argv[2], 1, true, 3, "reader-toc-alert");
  tocScene(argv[1], argv[2], 0, false, 2, "reader-jump");
  moreScene(argv[1], argv[2]);
  comicScene(argv[1], argv[2], 0, "comic-chrome");
  comicScene(argv[1], argv[2], 1, "comic-jump");
  comicScene(argv[1], argv[2], 2, "comic-more");
  comicScene(argv[1], argv[2], 3, "comic-more-cursor");
  library(argv[1], argv[2], true);
  library(argv[1], argv[2], false);
  home(argv[1], argv[2], 0, true, "home-1");
  home(argv[1], argv[2], 1, true, "home-2");
  home(argv[1], argv[2], 0, false, "home-signed-out");
  search(argv[1], argv[2], false);
  search(argv[1], argv[2], true);
  return 0;
}

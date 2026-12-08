// Host previews of the six-key home page (TodayHomeUi::drawButtonHome). The
// board geometry comes from the command line (-DFREEINK_DEVICE_JIANSHU_Y1=1 or
// -DFREEINK_DEVICE_E39P1=1, set by run_tests.py); one PNG per state.
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

#include "HostRenderer.h"
#include "apps/AppRegistry.h"
#include "apps/RecentApps.h"
#include "components/AppIconUi.h"
#include "components/TodayHomeUi.h"
#include "pomodoro/Pomodoro.h"
#include "util/TimeUtils.h"

#include <bobo/time.h>

namespace {

// 2026-10-27 15:20 UTC+8, the same moment the Today/事项 host tests use.
constexpr uint32_t kNow = 1793059200u + 8 * 3600 + 15 * 3600 + 20 * 60;

std::vector<HomeBook> shelf() {
  HomeBook book;
  book.title = "月亮与六便士";
  book.author = "毛姆";
  book.progress = 37;
  book.path = "/books/moon.epub";
  return {book};
}

}  // namespace

// ---- host doubles for the app services the page reads -------------------------
uint32_t TimeUtils::getCurrentValidTimestamp() { return kNow; }
bool TimeUtils::getLocalDateTime(const uint32_t epochSeconds, std::tm& out) {
  const time_t t = static_cast<time_t>(epochSeconds) + 8 * 3600;
  return gmtime_r(&t, &out) != nullptr;
}
unsigned long bobo::time::millis() { return 0; }
pomodoro::Snapshot pomodoro::snapshot() { return {}; }
namespace apps {
Registry& registry() {
  static Registry registry;
  return registry;
}
const AppInfo* Registry::find(const std::string&) { return nullptr; }
namespace recent {
bool at(size_t, char (&out)[49]) {
  out[0] = '\0';
  return false;
}
}  // namespace recent
}  // namespace apps
namespace appicon {
bool loadIcon(const std::string&, int, Bitmap&) { return false; }
int drawKey(const GfxRenderer&, const apps::AppInfo&, const Bitmap*, int, int, int, int, bool) { return 0; }
}  // namespace appicon

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  const std::string dir = argv[1];
  struct Case {
    const char* name;
    bool books;
    bool sleeping;
  };
  const Case cases[] = {{"empty", false, false}, {"reading", true, false}, {"sleeping", true, true}};
  for (const auto& c : cases) {
    HostPanel panel;
    TodayHomeUi ui(panel.renderer);
    if (c.books) ui.setBooks(shelf());
    ui.setPlan(TodayHomeUi::Plan::Ready);
    ui.setPendingUploads(0);
    ui.setFocusChoice(0);
    ui.draw(c.sleeping);
    const std::string path = dir + "/" + c.name + ".png";
    panel.writePng(path);
    std::printf("wrote %s\n", path.c_str());
  }
  return 0;
}

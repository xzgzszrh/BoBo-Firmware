// Host test for storepaging::step (AppStoreActivity's horizontal paging).
// Build and run from the repository root: sh test/store_paging/run.sh
#include "activities/apps/StorePaging.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

int failures = 0;

void expect(const bool ok, const char* what, const int line) {
  if (!ok) {
    std::printf("FAIL line %d: %s\n", line, what);
    ++failures;
  }
}
#define EXPECT(cond) expect((cond), #cond, __LINE__)

using storepaging::Target;

// The store as the activity drives it: per-tab page counts, the current tab and page.
struct Store {
  std::vector<int> pages;  // page count of each tab
  int tab = 0;
  int page = 0;
  void step(const int direction) {
    const Target t = storepaging::step(tab, page, pages[tab], static_cast<int>(pages.size()), direction);
    if (t.kind == Target::Kind::Page) {
      page = t.value;
    } else if (t.kind == Target::Kind::Tab) {
      tab = t.value;
      page = t.toLastPage ? pages[tab] - 1 : 0;  // selectTab() opens page 0; a backward step then shows the last
    }
  }
};

}  // namespace

int main() {
  // A multi-page tab pages first: three pages, then the next tab.
  {
    Store s{{3, 1, 2, 1, 1}};
    s.step(1);
    EXPECT(s.tab == 0 && s.page == 1);
    s.step(1);
    EXPECT(s.tab == 0 && s.page == 2);
    s.step(1);  // past the last page: the next tab, on its first page
    EXPECT(s.tab == 1 && s.page == 0);
  }
  // Back from the first page of a tab: the previous tab's LAST page.
  {
    Store s{{3, 1, 2, 1, 1}, 2, 0};
    s.step(-1);
    EXPECT(s.tab == 1 && s.page == 0);  // single-page tab
    s.step(-1);
    EXPECT(s.tab == 0 && s.page == 2);  // three-page tab, entered at its end
    s.step(-1);
    EXPECT(s.tab == 0 && s.page == 1);
  }
  // A single-page tab steps straight to its neighbours.
  {
    Store s{{1, 1, 1, 1, 1}, 2, 0};
    s.step(1);
    EXPECT(s.tab == 3 && s.page == 0);
    s.step(-1);
    EXPECT(s.tab == 2 && s.page == 0);
  }
  // Both ends wrap like the tab strip (精选 <-> 导入), never stalling.
  {
    Store s{{2, 1, 1, 1, 3}, 0, 0};
    s.step(-1);
    EXPECT(s.tab == 4 && s.page == 2);
    s.step(1);
    EXPECT(s.tab == 0 && s.page == 0);
    Store e{{2, 1, 1, 1, 3}, 4, 2};
    e.step(1);
    EXPECT(e.tab == 0 && e.page == 0);
  }
  // Forward then back retraces every page of every tab.
  {
    Store s{{3, 1, 2, 1, 4}};
    std::vector<std::pair<int, int>> trail;
    for (int i = 0; i < 11; ++i) {
      trail.emplace_back(s.tab, s.page);
      s.step(1);
    }
    EXPECT(s.tab == 0 && s.page == 0);  // 3+1+2+1+4 = 11 pages, back at the start
    for (int i = 10; i >= 0; --i) {
      s.step(-1);
      EXPECT(s.tab == trail[i].first && s.page == trail[i].second);
    }
  }
  // Degenerate input: no direction, a single tab.
  {
    EXPECT(storepaging::step(0, 0, 3, 5, 0).kind == Target::Kind::None);
    EXPECT(storepaging::step(0, 0, 1, 1, 1).kind == Target::Kind::None);
    EXPECT(storepaging::step(0, 0, 2, 1, 1).kind == Target::Kind::Page);
    static_assert(storepaging::step(1, 0, 1, 5, -1).toLastPage, "constexpr");
  }
  if (failures) {
    std::printf("store_paging: %d failure(s)\n", failures);
    return EXIT_FAILURE;
  }
  std::printf("store_paging: PASS\n");
  return EXIT_SUCCESS;
}

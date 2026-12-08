// Host test for 超省电模式's network gate and its question (power/SaverPermit.h, used by
// NetworkStartup and PowerSaverPromptActivity). The Gate below mirrors NetworkStartup's calls:
// initWifi / bobo::net::request (a user's), WifiLease::connect (user or background), the Wi-Fi
// picker opening, the main loop's takeSaverQuestion, halt / radioOffNow and a setting change.
// From the repository root: sh test/power_saver_prompt/run.sh
#include "power/SaverPermit.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace {

int failures = 0;
void expect(const bool ok, const char* what, const int line) {
  if (!ok) {
    std::printf("FAIL line %d: %s\n", line, what);
    ++failures;
  }
}
#define EXPECT(cond) expect((cond), #cond, __LINE__)

enum class Result { Connected, Unavailable };

struct Gate {
  bool saverOn = false;
  saver::Permit permit;
  bool blocks() const { return permit.refuses(saverOn); }
  Result request() {  // NetworkStartup::initWifi = bobo::net::request
    if (blocks()) {
      permit.refused(true);
      return Result::Unavailable;
    }
    return Result::Connected;
  }
  Result lease(const bool user) {  // WifiLease::connect (user_ || onUiTask())
    if (blocks()) {
      permit.refused(user);
      return Result::Unavailable;
    }
    return Result::Connected;
  }
  bool backgroundAllowed() const { return !saverOn; }  // stays strict: 临时允许 is for the user's pages
  void picker() {                                      // NetworkStartup::noteSaverRefusal
    if (blocks()) permit.refused(true);
  }
  bool question(const uint32_t now) { return saverOn && permit.takeQuestion(now); }
};

}  // namespace

int main() {
  // Off: nothing is refused, nothing asked.
  {
    Gate g;
    EXPECT(g.request() == Result::Connected && g.lease(false) == Result::Connected && !g.question(0));
  }
  // On: the store (a user lease) is refused and asks once; background work is refused silently.
  {
    Gate g;
    g.saverOn = true;
    EXPECT(g.lease(false) == Result::Unavailable && !g.question(10));  // cloud sync on a worker
    EXPECT(!g.backgroundAllowed());
    EXPECT(g.lease(true) == Result::Unavailable);  // 应用商店 / OTA / 胶囊 / WeRead pages
    EXPECT(g.question(20) && !g.question(21));     // one prompt per refusal
    // 临时允许: the next request joins, the page's held lease too; background stays off.
    g.permit.allow();
    EXPECT(g.request() == Result::Connected && g.lease(true) == Result::Connected && !g.question(30));
    EXPECT(!g.backgroundAllowed());
    // The device locks or sleeps (halt / radioOffNow): power saving again, and it asks again.
    g.permit.expire();
    EXPECT(g.request() == Result::Unavailable && g.question(40));
  }
  // 取消: a page retrying on a timer does not ask again within a minute; afterwards it may.
  {
    Gate g;
    g.saverOn = true;
    EXPECT(g.request() == Result::Unavailable && g.question(1000));
    g.permit.dismissed(1000);
    for (uint32_t t = 1000; t < 1000 + saver::kQuietMs; t += 5000) {
      EXPECT(g.request() == Result::Unavailable);
      EXPECT(!g.question(t));
    }
    EXPECT(g.request() == Result::Unavailable && g.question(1000 + saver::kQuietMs));
    // A lock ends the quiet time too.
    g.permit.dismissed(2000 + saver::kQuietMs);
    g.permit.expire();
    EXPECT(g.request() == Result::Unavailable && g.question(2001 + saver::kQuietMs));
    // millis() wraps.
    g.permit.dismissed(UINT32_MAX - 100);
    EXPECT(g.request() == Result::Unavailable && !g.question(UINT32_MAX - 50));
    EXPECT(g.request() == Result::Unavailable && !g.question(100));
    EXPECT(g.request() == Result::Unavailable && g.question(saver::kQuietMs));
  }
  // The Wi-Fi picker opening asks (its join would end with the picker otherwise), unless allowed.
  {
    Gate g;
    g.saverOn = true;
    g.picker();
    EXPECT(g.question(5));
    g.permit.allow();
    g.picker();
    EXPECT(!g.question(6));
  }
  // 去设置 → the saver turned off: everything joins, no question; on again: a fresh start.
  {
    Gate g;
    g.saverOn = true;
    EXPECT(g.request() == Result::Unavailable);
    g.saverOn = false;
    g.permit.expire();  // PowerSaver.cpp: saverSettingChanged
    EXPECT(!g.question(7) && g.request() == Result::Connected && g.backgroundAllowed());
    g.saverOn = true;
    EXPECT(g.request() == Result::Unavailable && g.question(8));
  }
  if (failures) {
    std::printf("power_saver_prompt: %d failure(s)\n", failures);
    return EXIT_FAILURE;
  }
  std::printf("power_saver_prompt: PASS\n");
  return EXIT_SUCCESS;
}

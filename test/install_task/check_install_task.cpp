// Host checks of src/apps/InstallTask.cpp (the check-in's install_app task): parsing, the checks
// behind each failure reason, the retry policy and the task queue. Built by run_tests.py.
#include <ArduinoJson.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "apps/InstallTask.h"

using namespace apps::installtask;

namespace {

int failures = 0;

void expect(const bool ok, const char* what, const int line) {
  if (ok) return;
  std::fprintf(stderr, "FAIL line %d: %s\n", line, what);
  ++failures;
}
#define EXPECT(cond) expect((cond), #cond, __LINE__)

bool parseText(const char* json, InstallTask& out) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) {
    std::fprintf(stderr, "bad test JSON: %s\n", json);
    std::exit(2);
  }
  return parse(doc.as<JsonVariantConst>(), out);
}

constexpr const char* kUuid = "3F2504E0-4F89-11D3-9A0C-0305E82C3301";

void parsing() {
  InstallTask t;
  EXPECT(parseText(R"({"id":"task-1","type":"install_app","createdAt":"2026-11-25T10:00:00Z",
                       "payload":{"appId":"3F2504E0-4F89-11D3-9A0C-0305E82C3301","version":"1.2.0"}})",
                   t));
  EXPECT(t.taskId == "task-1");
  EXPECT(t.appId == "3f2504e0-4f89-11d3-9a0c-0305e82c3301");  // a UUID is lowercased
  EXPECT(t.version == "1.2.0");
  EXPECT(t.name.empty());

  // Extra fields: name kept (cleaned), slug and unknown keys ignored.
  EXPECT(parseText(R"({"id":"t2","type":"install_app","payload":{"appId":"my_app-2","version":"0.1",
                       "name":"番茄\n钟","slug":"tomato","extra":{"a":1}},"more":true})",
                   t));
  EXPECT(t.appId == "my_app-2");  // a non-UUID id keeps its case
  EXPECT(t.name == "番茄 钟");
  EXPECT(t.version == "0.1");
  EXPECT(t.slug == "tomato" && t.storeId() == "tomato");  // the catalog / card id is the slug

  // The cloud's payload (docs/API.md: {appId, slug, version, mine, name, changelog}).
  EXPECT(parseText(R"({"id":"8d0c1b9e-1f2a-4b3c-9d4e-5f6a7b8c9d0e","type":"install_app","payload":{
                       "appId":"3f2504e0-4f89-11d3-9a0c-0305e82c3301","slug":"coin-flip","version":"1.0.1",
                       "mine":true,"name":"抛硬币","changelog":"第 2 版"}})",
                   t));
  EXPECT(t.storeId() == "coin-flip" && t.mine && t.name == "抛硬币" && t.changelog == "第 2 版");
  // Older tasks without a slug: the appId is the key.
  EXPECT(parseText(R"({"id":"t2b","type":"install_app","payload":{"appId":"abc"}})", t));
  EXPECT(t.slug.empty() && t.storeId() == "abc" && !t.mine);
  // A slug that is no store id is refused (it would name a folder on the card).
  EXPECT(!parseText(R"({"id":"t2c","type":"install_app","payload":{"appId":"abc","slug":"../x"}})", t));
  EXPECT(!parseText(R"({"id":"t2c","type":"install_app","payload":{"appId":"abc","slug":"Coin"}})", t));
  EXPECT(validSlug("coin-flip") && validSlug("com.bobo.coin_2") && !validSlug("a") && !validSlug("a..b"));

  // Version is optional.
  EXPECT(parseText(R"({"id":"t3","type":"install_app","payload":{"appId":"abc"}})", t));
  EXPECT(t.version.empty());
  EXPECT(parseText(R"({"id":"t3","type":"install_app","payload":{"appId":"abc","version":null}})", t));
  EXPECT(t.version.empty());

  EXPECT(parseText(
      R"({"id":"t3","type":"install_app","payload":{"appId":"abc","version":"1.2.3.4.5.6.7.8.9.10.11.12.13.14"}})", t));
  EXPECT(t.version.size() == 32);  // the longest version kept

  // Missing or bad id / appId, wrong type, malformed version.
  EXPECT(!parseText(R"({"type":"install_app","payload":{"appId":"abc"}})", t));
  EXPECT(!parseText(R"({"id":"","type":"install_app","payload":{"appId":"abc"}})", t));
  EXPECT(!parseText(R"({"id":"t/../x","type":"install_app","payload":{"appId":"abc"}})", t));
  EXPECT(!parseText(R"({"id":"t4","type":"install_app","payload":{}})", t));
  EXPECT(!parseText(R"({"id":"t4","type":"install_app"})", t));
  EXPECT(!parseText(R"({"id":"t4","type":"install_app","payload":{"appId":""}})", t));
  EXPECT(!parseText(R"({"id":"t4","type":"install_app","payload":{"appId":"a/b"}})", t));
  EXPECT(!parseText(R"({"id":"t4","type":"install_app","payload":{"appId":"a.b"}})", t));
  EXPECT(!parseText(R"({"id":"t4","type":"install_app","payload":{"appId":42}})", t));
  EXPECT(!parseText(R"({"id":"t5","type":"ota_check","payload":{"appId":"abc"}})", t));
  EXPECT(!parseText(R"({"id":"t5","payload":{"appId":"abc"}})", t));
  EXPECT(!parseText(R"({"id":"t6","type":"install_app","payload":{"appId":"abc","version":12}})", t));
  EXPECT(!parseText(R"({"id":"t6","type":"install_app","payload":{"appId":"abc","version":"1.0 beta"}})", t));
  EXPECT(!parseText(
      R"({"id":"t6","type":"install_app","payload":{"appId":"abc","version":"1.2.3.4.5.6.7.8.9.10.11.12.13.145"}})", t));  // 33 bytes
  EXPECT(t.taskId.empty() && t.appId.empty());  // a refused task leaves nothing behind

  // 64 characters is the longest id.
  const std::string id64(64, 'a');
  const std::string task64 = R"({"id":"t7","type":"install_app","payload":{"appId":")" + id64 + R"("}})";
  EXPECT(parseText(task64.c_str(), t));
  const std::string task65 = R"({"id":"t7","type":"install_app","payload":{"appId":")" + id64 + R"(a"}})";
  EXPECT(!parseText(task65.c_str(), t));
}

void ids() {
  EXPECT(isUuid(kUuid));
  EXPECT(isUuid("3f2504e0-4f89-11d3-9a0c-0305e82c3301"));
  EXPECT(!isUuid("3f2504e0-4f89-11d3-9a0c-0305e82c330"));     // short
  EXPECT(!isUuid("3f2504e0-4f89-11d3-9a0c-0305e82c33012"));   // long
  EXPECT(!isUuid("3f2504e0_4f89-11d3-9a0c-0305e82c3301"));    // separator
  EXPECT(!isUuid("3g2504e0-4f89-11d3-9a0c-0305e82c3301"));    // not hex
  EXPECT(!isUuid(nullptr));
  EXPECT(validTaskId("abc_DEF-123"));
  EXPECT(!validTaskId("abc def"));
  EXPECT(!validTaskId("abc%2F"));
  EXPECT(!validTaskId(""));
  EXPECT(!validTaskId(nullptr));
}

void failureReasons() {
  constexpr int kApi = 7;
  constexpr int kBuild = 211;
  Candidate c;
  EXPECT(check(c, kApi, kBuild, kUnknownFree) == Failure::NotFound);
  c.found = true;
  c.api = 7;
  c.minFirmwareBuild = 200;
  c.size = 40 * 1024;
  EXPECT(check(c, kApi, kBuild, kUnknownFree) == Failure::None);
  c.versionOrder = 1;  // the catalog is newer than asked: installable
  EXPECT(check(c, kApi, kBuild, kUnknownFree) == Failure::None);
  c.versionOrder = -1;
  EXPECT(check(c, kApi, kBuild, kUnknownFree) == Failure::VersionMissing);
  c.versionOrder = 0;
  c.minFirmwareBuild = 212;
  EXPECT(check(c, kApi, kBuild, kUnknownFree) == Failure::FirmwareTooOld);
  c.api = 8;
  EXPECT(check(c, kApi, kBuild, kUnknownFree) == Failure::FirmwareTooOld);  // the build is checked first
  c.minFirmwareBuild = 211;
  EXPECT(check(c, kApi, kBuild, kUnknownFree) == Failure::ApiTooNew);
  EXPECT(check(c, 0, 0, kUnknownFree) == Failure::None);  // no limits given
  c.api = 7;
  EXPECT(check(c, kApi, kBuild, c.size + kSpareBytes) == Failure::None);
  EXPECT(check(c, kApi, kBuild, c.size + kSpareBytes - 1) == Failure::NoSpace);
  EXPECT(check(c, kApi, kBuild, 0) == Failure::NoSpace);

  // Permanent reasons are reported at once; catalog lag and the network are retried.
  for (const Failure f : {Failure::NotFound, Failure::FirmwareTooOld, Failure::ApiTooNew, Failure::NoSpace,
                          Failure::NoAccount})
    EXPECT(!transient(f));
  for (const Failure f : {Failure::VersionMissing, Failure::Download, Failure::NoWifi}) EXPECT(transient(f));
  EXPECT(retryDelayMs(1) == 60u * 1000 && retryDelayMs(2) == 300u * 1000 && retryDelayMs(3) == 900u * 1000);
  EXPECT(retryDelayMs(9) == 900u * 1000);

  EXPECT(std::strlen(failureText(Failure::None)) == 0);
  for (const Failure f : {Failure::NotFound, Failure::VersionMissing, Failure::FirmwareTooOld, Failure::ApiTooNew,
                          Failure::NoSpace, Failure::Download, Failure::NoAccount, Failure::NoWifi}) {
    const size_t len = std::strlen(failureText(f));
    EXPECT(len > 0 && len <= kMaxResultBytes);
  }
  EXPECT(std::string(failureText(Failure::FirmwareTooOld)).find("固件") != std::string::npos);
  EXPECT(std::string(failureText(Failure::NotFound)).find("我的应用") != std::string::npos);
}

void results() {
  EXPECT(doneText(Done::Installed, "番茄钟", "1.2.0", "1.2.0") == "已安装 番茄钟 1.2.0");
  EXPECT(doneText(Done::Installed, "番茄钟", "1.3.0", "1.2.0") == "已安装 番茄钟 1.3.0（比要求的 1.2.0 新）");
  EXPECT(doneText(Done::Already, "番茄钟", "1.2.0", "1.2.0") == "已经装好了 番茄钟 1.2.0");
  EXPECT(doneText(Done::Installed, "x", "", "") == "已安装 x");

  // 300 bytes at most, never half a character: 101 three-byte characters cut to 100.
  std::string long_;
  for (int i = 0; i < 101; ++i) long_ += "装";
  const std::string clipped = clipResult(long_);
  EXPECT(clipped.size() == 300);
  EXPECT(clipped == long_.substr(0, 300));
  EXPECT(clipResult("a" + long_).size() == 298);  // 1 + 99 x 3: the 100th character does not fit
  EXPECT(clipResult("ok") == "ok");
  EXPECT(doneText(Done::Installed, long_, "1.0", "").size() <= kMaxResultBytes);
}

InstallTask task(const char* id, const char* app = "abc") {
  InstallTask t;
  t.taskId = id;
  t.appId = app;
  return t;
}

void queue() {
  Queue q;
  EXPECT(q.offer(task("a")) == Queue::Offer::Queued);
  EXPECT(q.offer(task("a")) == Queue::Offer::Known);  // sent again by the next check-in
  EXPECT(q.offer(task("b")) == Queue::Offer::Queued);
  EXPECT(q.offer(task("c")) == Queue::Offer::Queued);
  EXPECT(q.offer(task("d")) == Queue::Offer::Queued);
  EXPECT(q.offer(task("e")) == Queue::Offer::Full);
  EXPECT(q.size() == Queue::kMaxEntries);
  EXPECT(q.next(1000) && q.next(1000)->task.taskId == "a");

  // Transient failures: retried with backoff, then decided as failed.
  uint32_t now = 1000;
  EXPECT(q.installEnded("a", Failure::Download, "", now) == Queue::Outcome::Retry);
  EXPECT(q.find("a")->dueMs == now + retryDelayMs(1));
  EXPECT(q.next(now)->task.taskId == "b");  // "a" waits
  EXPECT(q.installEnded("a", Failure::NoWifi, "", now) == Queue::Outcome::Retry);
  EXPECT(q.installEnded("a", Failure::Download, "", now) == Queue::Outcome::Retry);
  EXPECT(q.installEnded("a", Failure::Download, "", now) == Queue::Outcome::Failed);
  EXPECT(q.find("a")->decided && !q.find("a")->ok && q.find("a")->dueMs == 0);
  EXPECT(q.find("a")->result == failureText(Failure::Download));
  EXPECT(q.installEnded("a", Failure::None, "x", now) == Queue::Outcome::Gone);  // already decided

  // A permanent failure is decided at once.
  EXPECT(q.installEnded("b", Failure::ApiTooNew, "", now) == Queue::Outcome::Failed);
  EXPECT(q.find("b")->failure == Failure::ApiTooNew);
  // Success keeps its result text.
  EXPECT(q.installEnded("c", Failure::None, "已安装 x 1.0", now) == Queue::Outcome::Done);
  EXPECT(q.find("c")->ok && q.find("c")->result == "已安装 x 1.0");

  // A report that did not go through is due again later; one that did forgets the task, and the
  // cloud sending it once more (a check-in that crossed the report) is recognised.
  q.reportEnded("a", false, now);
  EXPECT(q.find("a")->dueMs == now + kReportRetryMs);
  q.reportEnded("a", true, now);
  EXPECT(!q.find("a"));
  EXPECT(q.offer(task("a")) == Queue::Offer::Known);
  EXPECT(q.offer(task("e")) == Queue::Offer::Queued);  // room again

  // The store's own request: postponed without counting an attempt.
  q.postpone("d", now, 20000);
  EXPECT(q.find("d")->attempts == 0 && q.find("d")->dueMs == now + 20000);

  // Due times survive the millis() wrap.
  Queue w;
  EXPECT(w.offer(task("w")) == Queue::Offer::Queued);
  now = 0xFFFFFFF0u;
  EXPECT(w.installEnded("w", Failure::Download, "", now) == Queue::Outcome::Retry);
  EXPECT(!w.next(now) && !w.next(now + 1000));
  EXPECT(w.next(now + retryDelayMs(1)) && w.next(now + retryDelayMs(1) + 5));
}

}  // namespace

int checkUpdate();
int checkNotice();

int main(int argc, char** argv) {
  const char* which = argc > 1 ? argv[1] : "all";
  const bool all = std::strcmp(which, "all") == 0;
  if (all || !std::strcmp(which, "parse")) parsing();
  if (all || !std::strcmp(which, "ids")) ids();
  if (all || !std::strcmp(which, "failures")) failureReasons();
  if (all || !std::strcmp(which, "results")) results();
  if (all || !std::strcmp(which, "queue")) queue();
  if ((all || !std::strcmp(which, "update")) && checkUpdate()) return 1;
  if ((all || !std::strcmp(which, "notice")) && checkNotice()) return 1;
  if (failures) {
    std::fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  return 0;
}

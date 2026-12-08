#include <I18n.h>

#include <cstdio>

#include "apps/OfficialMusic.h"
#include "audio/LocalDecoder.h"
#include "audio/LocalPlayback.h"
#include "fixture.h"
#include "media/CatalogCard.h"
#include "media/PodcastWorker.h"

namespace {
unsigned fetches = 0;
std::string ep(char c) { return "episode." + std::string(64, c); }
int fetch(std::string_view cursor, JsonDocument& d) {
  assert(inWorker && cursor.empty() && !fetches++);
  d["next"] = "00000000000000000000000000000000:11";
  d["more"] = false;
  auto changes = d["changes"].to<JsonArray>();
  auto put = [&](const std::string& id, const char* kind, const std::string& title) {
    auto c = changes.add<JsonObject>();
    c["id"] = id;
    c["op"] = "put";
    auto obj = c["value"].to<JsonObject>();
    obj["kind"] = kind;
    obj["title"] = title;
    if (strcmp(kind, "show")) {
      obj["codec"] = "mp3";
      obj["url"] = "https://media.example/audio.mp3";
    }
    return obj;
  };
  put("show.a", "show", "Show A");
  put("radio.hidden", "radio", "AAC radio")["codec"] = "aac";
  put("radio.b", "radio", "Radio B");
  auto aac = put(ep('e'), "episode", "AAC episode");
  aac["show"] = "show.a";
  aac["codec"] = "aac";
  for (unsigned i = 0; i < 7; ++i) put(ep('0' + i), "episode", "EP" + std::to_string(i))["show"] = "show.a";
  put(ep('f'), "episode", "not-my-episode")["show"] = "show.other";
  put("show.other", "show", "Other");
  return 200;
}
void window() {
  inWorker = true;
  media::catalog::refreshInWindow(fetch);
  inWorker = false;
}
}  // namespace
// No grant or decoder request is legal anywhere on the podcast route.
namespace bobo::audio::playback {
Result grantLocal(OwnerId, std::string_view, uint64_t, uint32_t, MediaRef&) { std::abort(); }
Result sleepPosition(OwnerId, MediaRef, uint32_t&) { std::abort(); }
Result play(OwnerId, const MediaRef*, size_t, PlaybackId&, size_t, uint32_t) { std::abort(); }
Result query(OwnerId, PlaybackId, Snapshot&) { std::abort(); }
Result control(OwnerId, PlaybackId, PlaybackCommand, size_t) { std::abort(); }
void ownerExited(OwnerId) { std::abort(); }
void revokeOwner(OwnerId) { std::abort(); }
Format formatOf(std::string_view) { std::abort(); }
}  // namespace bobo::audio::playback

int main() {
  using namespace media::podcast;
  GfxRenderer gfx;
  MappedInputManager input;
  auto picker = apps::officialmusic::makePicker(gfx, input);
  Activity* front = picker.get();
  auto paint = [&] { front->render(RenderLock{}); };
  auto settle = [&] {
    while (pendingFn) {
      runTask();
      front->loop();
    }
    paint();
  };
  auto tap = [&](const std::string& s) {
    assert(gfx.labels.count(s));
    input.tap = gfx.labels.at(s);
    front->loop();
    input.tap = -1;
  };
  auto choose = [&](const std::string& s) {
    tap(s);
    settle();
  };
  auto back = [&] {
    input.key = static_cast<int>(MappedInputManager::Button::Back);
    front->loop();
    input.key = -1;
    settle();
  };
  auto has = [&](const std::string& s) { return gfx.labels.count(s); };
  auto enter = [&] {
    front = picker.get();
    paint();
    tap("播客目录");
    assert(activityManager.next);
    front = activityManager.next.get();
    front->onEnter();
    paint();
  };
  auto leave = [&] {
    front->onExit();
    activityManager.next.reset();
    front = picker.get();
    paint();
  };
  window();
  assert(!fetches);
  picker->onEnter();
  enter();
  assert(!publicReads && has("正在读取本地目录…"));
  settle();
  assert(has("无可读目录，待后续签到后重试") && !fetches);
  window();
  assert(fetches == 1);
  choose("重读本地目录");
  I18N.setLanguage(Language::ZH_TW);
  paint();
  assert(gfx.selectedLabel == "節目 · Show A" && has("重讀本機目錄"));
  I18N.setLanguage(Language::EN);
  paint();
  choose("Show · Show A");
  choose("EP0");
  assert(has("Mark: 0 s · No download or playback") && has("Move mark −30 s"));
  back();
  back();
  I18N.setLanguage(Language::ZH_CN);
  paint();
  assert(publicReads && !has("电台 · AAC radio"));
  JsonDocument committed;
  inWorker = true;
  assert(media::catalog::loadLocal(committed));
  inWorker = false;
  Page detail;
  assert(committed["items"][ep('e')]["codec"] == "aac");  // the shared snapshot was not pruned
  assert(!list(committed, {}, ep('e'), 0, detail) && !list(committed, {}, "radio.hidden", 0, detail));
  committed["items"].remove("show.a");
  assert(!list(committed, {}, ep('0'), 0, detail));
  const auto loadedReads = publicReads;
  choose("节目 · Show A");
  assert(!has("not-my-episode") && !has("AAC episode") && !has("EP5") && has("EP4"));
  choose("订阅节目");
  assert(has("取消订阅"));
  choose("下一页");
  assert(has("EP5") && !has("EP0") && has("上一页"));
  choose("EP5");
  choose("手动标记 +30 秒");
  choose("手动标记 +30 秒");
  choose("手动标记 −30 秒");
  assert(has("标记 30 秒 · 下载/播放未支持"));
  back();
  assert(has("EP5 · 30 秒"));
  back();
  assert(has("已订阅 · Show A"));
  choose("电台 · Radio B");
  choose("收藏电台");
  back();
  assert(has("已收藏 · Radio B"));
  assert(publicReads == loadedReads && fetches == 1);  // navigating a snapshot never rereads the public card
  leave();
  enter();
  settle();
  assert(has("已订阅 · Show A") && has("已收藏 · Radio B"));
  choose("已订阅 · Show A");
  choose("下一页");
  choose("EP5 · 30 秒");
  tap("手动标记 +30 秒");  // login changes between input and worker dispatch
  bobocloud::key = "id:account-B";
  ++bobocloud::gen;
  settle();
  assert(has("标记 0 秒 · 下载/播放未支持"));
  back();
  back();
  assert(has("节目 · Show A") && has("电台 · Radio B"));
  bobocloud::key = "id:account-A";
  ++bobocloud::gen;
  paint();
  assert(!has("节目 · Show A"));
  front->loop();
  settle();
  choose("已订阅 · Show A");
  choose("下一页");
  choose("EP5 · 30 秒");
  failRename = true;
  choose("手动标记 −30 秒");
  assert(has("本地状态不可用，请检查 SD 卡"));
  failRename = false;
  choose("重读本地目录");
  assert(has("标记 30 秒 · 下载/播放未支持"));
  choose("手动标记 −30 秒");
  assert(has("标记 0 秒 · 下载/播放未支持"));
  back();
  back();
  choose("已订阅 · Show A");
  choose("取消订阅");
  back();
  choose("已收藏 · Radio B");
  choose("取消收藏");
  back();
  assert(has("电台 · Radio B"));
  // A corrupt file must NOT turn into an empty writable store.
  for (auto& entry : files)
    if (entry.first.back() == 'a') entry.second[0] ^= 1;
  choose("节目 · Show A");
  assert(!has("订阅节目") && has("本地状态不可用，请检查 SD 卡"));
  bobocloud::key.clear();
  ++bobocloud::gen;
  front->loop();
  settle();
  assert(!has("订阅节目") && has("EP0"));
  // Destroy the Activity before its scheduled worker runs; it must perform no new SD operation.
  back();
  tap("重读本地目录");
  assert(pendingFn);
  leave();
  const auto before = publicReads;
  runTask();
  assert(publicReads == before);
  failCreate = true;
  enter();
  assert(has("重读本地目录"));
  failCreate = false;
  choose("重读本地目录");
  leave();
  picker->onExit();
  JsonDocument d;
  auto marks = d.to<JsonObject>();
  for (unsigned i = 0; i < kMaxMarks; ++i) assert(setMark(marks, "show.a" + std::to_string(i), 1) == Change::Updated);
  assert(setMark(marks, "show.extra", 1) == Change::Full && setMark(marks, "../bad", 1) == Change::Invalid);
  assert(setMark(marks, "show.a1", 2) == Change::Invalid && setMark(marks, "show.a1", 0) == Change::Updated);
  assert(setMark(marks, ep('f'), UINT32_MAX) == Change::Updated && setMark(marks, ep('f'), 12) == Change::Updated);
  std::puts(
      "PASS picker->browser, worker-only catalog, paging, local SD marks, rewind/reopen, account switch, guest, failed "
      "publication, corrupt state, early exit, limits");
}

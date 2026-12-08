// Host regressions for CAPSULE-ASK, the firmware side of
// "the capsule agent asks, the user answers on the device or keeps talking":
//   - the capture-audio headers of a recording, built from its SD name alone (ai/CapsuleUpload.h):
//     X-Capture-Ref for an addition recorded on a capsule's page, X-Capture-Intent for 瞬间;
//   - the offline queue keeps that context: a recording written to the queue directory, "rebooted"
//     (the directory read again from scratch), goes up with the same headers and upload id;
//   - which rows wait for the user's answer (planner::awaitsAnswer, the 待你回答 mark) and when the
//     Today ask rows count them (planner::showsAskCount); BoBo's questions lead Today's time list.
// Compiled by run_tests.py with the real src/ai/CapsuleRecorder.h, src/ai/CapsuleUpload.h,
// src/planner/Agenda.cpp and Planner.h; only <bobo/mem.h> is a stand-in.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "ai/CapsuleUpload.h"
#include "planner/Agenda.h"

namespace fs = std::filesystem;
using voice::capsule::UploadHeader;

namespace {

int cases = 0;
const char* const kRef = "0f8e7d6c-5b4a-4321-8fed-cba987654321";

std::map<std::string, std::string> asMap(const std::vector<UploadHeader>& headers) {
  std::map<std::string, std::string> out;
  for (const auto& h : headers) {
    assert(!out.count(h.first));  // each header once
    out[h.first] = h.second;
  }
  return out;
}

// What CapsuleQueue::captureIdFor makes of a name (hardware id prefix left out).
std::string uploadBase(const char* name) { return std::string(name, voice::capsule::uploadBaseLen(name)); }

void headersPlain() {
  const auto h = asMap(voice::capsule::uploadHeaders("/.bobo/capsules/1700000000123-1000-c0ffee42.bcap", "hw-1700000000123-1000-c0ffee42",
                                                     1700000000123ULL, 1000));
  assert(h.size() == 3);
  assert(h.at("X-Capture-Id") == "hw-1700000000123-1000-c0ffee42");
  assert(h.at("X-Capture-Started-At") == "1700000000123");
  assert(h.at("X-Capture-Duration-Ms") == "1000");
  assert(!h.count("X-Capture-Ref") && !h.count("X-Capture-Intent"));
  ++cases;
}

void headersAppend() {
  // Recorded on a capsule's page (the thread page, 事项 page, 胶囊仓 preview): an addition.
  const std::string name = std::string("1700000000123-2500-c0ffee42@") + kRef + ".bcap";
  const auto h = asMap(voice::capsule::uploadHeaders(("/.bobo/capsules/" + name).c_str(), "id", 1700000000123ULL, 2500));
  assert(h.size() == 4);
  assert(h.at("X-Capture-Ref") == kRef);
  assert(h.at("X-Capture-Duration-Ms") == "2500");
  assert(!h.count("X-Capture-Intent"));
  // The upload id is that of the plain recording: the ref never enters it (and it stays <= 64).
  assert(uploadBase(name.c_str()) == "1700000000123-2500-c0ffee42");
  assert(uploadBase("1700000000123-2500-c0ffee42.bcap") == "1700000000123-2500-c0ffee42");
  ++cases;
}

void headersJournalAndOdd() {
  // 瞬间's narration: X-Capture-Intent: journal, never a ref (refs ride .bcap only).
  auto h = asMap(voice::capsule::uploadHeaders("1-2-a.jcap", "id", 1, 2));
  assert(h.at("X-Capture-Intent") == "journal" && !h.count("X-Capture-Ref"));
  h = asMap(voice::capsule::uploadHeaders((std::string("1-2-a@") + kRef + ".jcap").c_str(), "id", 1, 2));
  assert(h.at("X-Capture-Intent") == "journal" && !h.count("X-Capture-Ref"));
  // Anything after '@' that is not a UUID is no ref: a new capsule, as before.
  h = asMap(voice::capsule::uploadHeaders("1-2-a@not-a-capsule.bcap", "id", 1, 2));
  assert(!h.count("X-Capture-Ref"));
  h = asMap(voice::capsule::uploadHeaders("1-2-a@0f8e7d6c-5b4a-4321-8fed-cba98765432x.bcap", "id", 1, 2));
  assert(!h.count("X-Capture-Ref"));
  // No file, no id: still well-formed (the queue never sends that, the helper must not crash).
  h = asMap(voice::capsule::uploadHeaders(nullptr, nullptr, 0, 0));
  assert(h.at("X-Capture-Id").empty() && h.at("X-Capture-Started-At") == "0" && !h.count("X-Capture-Ref"));
  ++cases;
}

void offlineQueueKeepsRef() {
  // The queue is the directory: what was recorded while offline, after any number of reboots, is
  // read back from the names alone. Two recordings, one an addition, one a new capsule.
  const fs::path dir = fs::temp_directory_path() / "capsule-ask-queue";
  fs::remove_all(dir);
  fs::create_directories(dir);
  const std::string added = std::string("1700000000123-3000-0badc0de@") + kRef + ".bcap";
  const std::string fresh = "1700000000999-1200-feedf00d.bcap";
  for (const auto& n : {added, fresh}) std::ofstream(dir / n, std::ios::binary) << "BCP1";
  // Names fit the queue's buffers (CapsuleQueue kNameCap 80; Job::file 96 with the 15-byte directory).
  assert(added.size() < 80 && std::strlen("/.bobo/capsules/") + added.size() < 96);

  // "Reboot": nothing in memory, the directory read again.
  std::map<std::string, std::map<std::string, std::string>> sent;
  for (const auto& entry : fs::directory_iterator(dir)) {
    const std::string name = entry.path().filename().string();
    const std::string id = "hw-" + uploadBase(name.c_str());
    sent[name] = asMap(voice::capsule::uploadHeaders(entry.path().string().c_str(), id.c_str(), 0, 0));
  }
  assert(sent.size() == 2);
  assert(sent.at(added).at("X-Capture-Ref") == kRef);
  assert(sent.at(added).at("X-Capture-Id") == "hw-1700000000123-3000-0badc0de");
  assert(!sent.at(fresh).count("X-Capture-Ref"));
  assert(sent.at(fresh).at("X-Capture-Id") == "hw-1700000000999-1200-feedf00d");
  // A retry (same file again) is byte-for-byte the same request: the cloud's X-Capture-Id idempotency holds.
  assert(asMap(voice::capsule::uploadHeaders((dir / added).string().c_str(), "x", 0, 0)).at("X-Capture-Ref") == kRef);
  fs::remove_all(dir);
  ++cases;
}

planner::Row row(const char* id, const char* turn, const char* status = "todo") {
  planner::Row r;
  r.id = id;
  r.title = id;
  r.turn = turn;
  r.status = status;
  return r;
}

void awaitingRows() {
  assert(planner::awaitsAnswer(row("a", "me")));
  assert(!planner::awaitsAnswer(row("a", "ai")));      // BoBo 在办: nothing to answer
  assert(!planner::awaitsAnswer(row("a", "")));        // no conversation
  assert(!planner::awaitsAnswer(row("a", "me", "done")));
  assert(!planner::awaitsAnswer(row("", "me")));       // nothing to open
  planner::Row job = row("brief:2026-11-25:morning", "me");
  job.job = true;
  assert(!planner::awaitsAnswer(job));                 // BoBo's 早报 is no item
  ++cases;
}

planner::Ask ask(const char* id) {
  planner::Ask a;
  a.id = id;
  a.title = id;
  a.question = std::string("要") + id + "吗？";
  a.messageId = 7;
  return a;
}

void todayAsks() {
  planner::Today t;
  t.valid = true;
  t.eventRows.push_back(row("event-1", ""));
  t.eventRows.back().event = true;
  t.taskRows.push_back(row("coin", "me"));  // the item BoBo asks about
  t.taskRows.push_back(row("task-2", ""));
  t.asks.push_back(ask("coin"));
  t.askCount = 1;
  // The question leads the time list; the item asked about is not listed twice.
  auto rows = planner::todayAgenda(t, {}, 10);
  assert(!rows.empty() && rows[0].ask && rows[0].ask->id == "coin");
  for (size_t i = 1; i < rows.size(); ++i) assert(!rows[i].ask && (!rows[i].row || rows[i].row->id != "coin"));
  assert(rows.size() == 3);
  // One question: no count pill; two or more: the first ask row counts them (opens 待你回复).
  assert(!planner::showsAskCount(t));
  t.asks.push_back(ask("second"));
  t.askCount = 5;  // counts.asks may exceed the three listed
  assert(planner::showsAskCount(t));
  rows = planner::todayAgenda(t, {}, 3);
  assert(rows.size() == 3 && rows[0].ask && rows[1].ask && rows[0].ask->id == "coin");
  // A question keeps the day open.
  planner::Today quiet;
  quiet.valid = true;
  quiet.asks.push_back(ask("only"));
  quiet.askCount = 1;
  assert(planner::todayHasOpen(quiet));
  planner::Today old;  // an old cloud sends no asks
  old.valid = true;
  assert(!planner::showsAskCount(old) && planner::todayAgenda(old, {}, 3).empty());
  ++cases;
}

}  // namespace

int main() {
  headersPlain();
  headersAppend();
  headersJournalAndOdd();
  offlineQueueKeepsRef();
  awaitingRows();
  todayAsks();
  std::printf("capsule_ask: %d groups passed\n", cases);
  return 0;
}

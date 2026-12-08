#include <HalMemory.h>
#include <HalStorage.h>
#include <SdPaths.h>

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <set>
#include <string>
#include <type_traits>
#include <vector>

#include "network/BoBoCloud.h"
#include "network/PetCloud.h"
#include "pet/PetEvolution.h"
#include "pet/PetRules.h"
#include "pet/PetStore.h"
#include "reading/ReadingStats.h"

namespace {
using namespace pet;
using R = pet::Result;
static_assert(std::is_same_v<decltype(&pet::aiInteraction), R (*)(uint32_t, Snapshot&)>);  // no unfenced overload
namespace fs = std::filesystem;
constexpr char a[] = "11111111-1111-4111-8111-111111111111";
constexpr char b[] = "22222222-2222-4222-8222-222222222222";
constexpr char hw[] = "bobo-aabbccddee00";
const int32_t base = readingstats::daysFromCivil(2026, 11, 21);
int32_t day = base;
uint32_t gen = 0;
bobocloud::Status status;
std::mt19937 rng;
Snapshot s{999, 9};  // proves out is initialized, not accumulated

void login(const std::string& id) {
  status = {};
  status.bound = status.registered = true;
  status.ownerId = id;
  status.ownerUsername = "same-name";
  ++gen;
}
void logout() {
  status = {};
  ++gen;
}
// Existing synchronous scenarios complete within the current session. The
// fence scenarios below instead retain the generation from session start.
Result immediateAi(Snapshot& out) { return pet::aiInteraction(bobocloud::ownerEpoch(), out); }
unsigned scopeReads = 0;
std::vector<bobocloud::PetLevelUp> requests;  // What the next check-in window would send
void expect(Result (*call)(Snapshot&), Result result, uint32_t points) {
  assert(call(s) == result);
  // The local points give the eligible level; the shown level is the cloud's (Lv.0 here).
  assert(s.affection == points && s.eligibleLevel == rules::levelFor(points));
  assert(s.pendingLevelUp == (s.eligibleLevel > s.level));
}
fs::path file(const std::string& owner, const char* name = "state.bin") {
  return host::disk(sdpaths::kPetDir) / owner / name;
}
std::string bytes(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  assert(in);
  return {std::istreambuf_iterator<char>(in), {}};
}
void put(const fs::path& p, const std::string& body) {
  if (p.has_parent_path()) fs::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary);
  out.write(body.data(), body.size());
  out.close();
  assert(out);
}
std::string withCrc(std::string data) {
  const auto crc = readingstats::crc32(reinterpret_cast<const uint8_t*>(data.data()), data.size());
  for (int i = 0; i != 4; ++i) data.push_back(static_cast<char>((crc >> (8 * i)) & 0xff));
  return data;
}
// UI-facing stats port: loaded store identity deliberately independent of login.
readingstats::Store statistics;
bool statsBlocked = false;
void stats(const std::string& owner, uint32_t seconds) {
  statistics.reset(("id:" + owner).c_str(), hw);
  assert(statistics.addDay(day, 12, seconds, true));
}

void writePhase() {
  logout();
  day = readingstats::kNoDay;
  for (auto fn : {refresh, care, immediateAi}) expect(fn, R::ClockUnavailable, 0);
  assert(!fs::exists(host::disk(sdpaths::kPetDir)));
  day = base;
  expect(refresh, R::Ok, 0);
  expect(care, R::Ok, 2);
  expect(immediateAi, R::Ok, 4);
  expect(immediateAi, R::Already, 4);
  expect(care, R::Already, 4);
  assert(bytes(file("guest")) == withCrc("BPET1 guest\ncare.2026-11-21\nchat.2026-11-21\n"));
  login(a);
  stats(a, 599);
  expect(refresh, R::Ok, 0);
  assert(!fs::exists(file(a)));
  expect(care, R::Ok, 2);
  const auto first = bytes(file(a));
  stats(a, 600);
  expect(refresh, R::Ok, 5);
  expect(immediateAi, R::Ok, 7);
  const auto account = bytes(file(a));
  std::set<std::string> ids;
  for (auto key : {"care.2026-11-21", "chat.2026-11-21", "read.2026-11-21"}) {
    const auto pos = account.find(std::string(key) + " ");
    assert(pos != std::string::npos);
    const auto id = account.substr(pos + 16, 36);
    assert(rules::isUuid(id.data()) && id[14] == '4' && std::string("89ab").find(id[19]) != std::string::npos);
    assert(ids.insert(id).second);
    if (key == std::string("care.2026-11-21")) assert(first.find(id) != std::string::npos);
  }
  put("expected", account);
}

void restartPhase() {
  login(a);
  expect(refresh, R::Ok, 7);
  expect(care, R::Already, 7);
  expect(immediateAi, R::Already, 7);
  day = readingstats::kNoDay;
  for (auto fn : {refresh, care, immediateAi}) expect(fn, R::ClockUnavailable, 7);
  assert(host::writes == 0 && bytes(file(a)) == bytes("expected"));
  day = base + 1;
  expect(refresh, R::Ok, 7);  // yesterday's seconds are not today's
  expect(care, R::Ok, 9);
  day = base;
  expect(care, R::Already, 9);  // trusted date rollback is not a second day
  assert(s.eligibleLevel == 1 && s.level == 0 && s.pendingLevelUp);  // the cloud decides
  login(b);
  expect(refresh, R::Ok, 0);
  stats(a, 600);  // B is signed in, A's in-memory Store hasn't switched yet
  expect(refresh, R::Ok, 0);
  stats(b, 600);
  statsBlocked = true;
  expect(refresh, R::Ok, 0);
  assert(!fs::exists(file(b)));
  statsBlocked = false;  // available on a later refresh, no need to flush BRST

  expect(refresh, R::Ok, 3);
  expect(refresh, R::Ok, 3);
  login(a);
  expect(refresh, R::Ok, 9);
  logout();
  expect(refresh, R::Ok, 4);
  const auto writes = host::writes;
  for (auto bad :
       {"", "guest", "../A", "BBBBBBBB-BBBB-4BBB-8BBB-BBBBBBBBBBBB", "00000000-0000-0000-0000-000000000000"}) {
    login(bad);
    expect(care, R::StorageError, 0);
  }
  login(b);
  status.registered = false;
  expect(refresh, R::StorageError, 0);
  status.bound = false;  // unbound but stale owner fields are NOT guest
  expect(care, R::StorageError, 0);
  assert(host::writes == writes);
}

void faultPhase() {
  login(b);  // saved read member = 3
  const auto original = bytes(file(b));
  for (int part = 0; part < 3; ++part) {
    host::shortWrite = part;
    expect(care, R::StorageError, 3);
    assert(bytes(file(b)) == original);
  }
  host::shortWrite = -1;
  host::failClose = true;
  expect(care, R::StorageError, 3);
  host::failClose = false;
  host::failRotate = true;
  expect(care, R::StorageError, 3);
  host::failRotate = false;
  assert(bytes(file(b)) == original);
  host::failPublish = true;
  expect(care, R::StorageError, 3);
  assert(!fs::exists(file(b)) && bytes(file(b, "state.bak")) == original);
  expect(refresh, R::Ok, 3);  // .bak only + fully written but uncommitted .tmp
  host::failPublish = false;
  expect(care, R::Ok, 5);
  host::failRemove = true;
  expect(immediateAi, R::StorageError, 5);
  host::failRemove = false;
  const auto good = bytes(file(b));
  Storage.mounted = false;
  expect(immediateAi, R::StorageError, 0);
  Storage.mounted = true;
  Storage.usb = UsbDriveState::Connected;
  expect(refresh, R::StorageError, 0);
  Storage.usb = UsbDriveState::Unsupported;
  host::shortRead = true;
  expect(care, R::StorageError, 0);
  host::shortRead = false;
  HalMemory::oom = true;
  expect(immediateAi, R::StorageError, 0);
  HalMemory::oom = false;
  host::onStaged = [] { login(a); };
  expect(immediateAi, R::StorageError, 0);  // don't leak B's snapshot
  login(b);
  host::onStaged = [] { day = readingstats::kNoDay; };
  expect(immediateAi, R::ClockUnavailable, 5);
  day = base;
  assert(bytes(file(b)) == good);

  auto damaged = good;
  damaged.back() ^= 1;
  const auto writes = host::writes;
  for (const auto& invalid :
       {std::string(), damaged, good.substr(0, good.size() - 1), bytes(file(a)),
        withCrc(std::string("BPET1 ") + b + "\ncare.2026-02-31 " + a + "\n"),
        withCrc(std::string("BPET1 ") + b + "\nchat.2026-11-21 " + a + "\nchat.2026-11-21 " + a + "\n")}) {
    put(file(b), invalid);
    expect(immediateAi, R::StorageError, 0);  // never silently use older .bak
    assert(bytes(file(b)) == invalid && host::writes == writes);
  }
  put(file(b), good);
  expect(immediateAi, R::Ok, 7);
  expect(immediateAi, R::Already, 7);

  // Full ACCOUNT ledger, each operation still has its original pending id.
  std::string body = std::string("BPET1 ") + b + "\n";
  for (size_t i = 0; i < rules::kMaxEvents; ++i) {
    char key[rules::kKey + 1], id[37];
    assert(rules::makeKey(rules::Event::Care, base + i, key));
    std::snprintf(id, sizeof(id), "12345678-1234-4123-8123-%012x", static_cast<unsigned>(i));
    body += std::string(key) + " " + id + "\n";
  }
  const auto full = withCrc(body);
  put(file(b), full);
  expect(care, R::Already, rules::kMaxEvents * 2);
  // A full ledger (here a clock that ran 11 years ahead) compacts instead of failing for good.
  expect(immediateAi, R::Ok, rules::kMaxEvents * 2 + 2);
  assert(bytes(file(b)).compare(0, 6, "BPET2 ") == 0);
  expect(immediateAi, R::Already, rules::kMaxEvents * 2 + 2);
  put(file(b), withCrc(body + body.substr(body.size() - 53)));  // over the load limit
  expect(care, R::StorageError, 0);
  const unsigned thresholds[] = {8, 24, 60, 120, 240, 420};
  for (unsigned i = 0; i < 6; ++i) {
    assert(rules::levelFor(thresholds[i] - 1) == i);
    assert(rules::levelFor(thresholds[i]) == i + 1);
  }
  assert(rules::levelFor(UINT32_MAX) == 6);
}
void fencePhase() {
  // Both accounts already have visible nonzero snapshots; neither has the
  // chat member, so returning Already cannot mask a missing generation fence.
  fs::create_directory("fence-card");
  fs::current_path("fence-card");
  login(a);
  expect(care, R::Ok, 2);
  const auto sessionA = bobocloud::ownerEpoch();
  login(b);
  expect(care, R::Ok, 2);
  const auto savedA = bytes(file(a)), savedB = bytes(file(b));
  const auto unchanged = [&] {
    assert(bytes(file(a)) == savedA && bytes(file(b)) == savedB);
    for (auto owner : {a, b}) assert(!fs::exists(file(owner, "state.bak")));
  };
  const auto stale = [&] {
    s = {999, 9};
    const auto reads = scopeReads, writes = host::writes;
    assert(aiInteraction(sessionA, s) == R::StorageError);
    assert(s.affection == 0 && s.level == 0 && scopeReads == reads && host::writes == writes);
    unchanged();
    for (auto owner : {a, b}) assert(!fs::exists(file(owner, "state.tmp")));
  };
  stale();  // A -> B while completion is queued
  login(a);
  stale();  // A -> B -> A: same owner string, different session generation

  const auto duringStage = [&](void (*change)()) {
    const auto active = bobocloud::ownerEpoch();
    host::onStaged = change;  // fires on close of the fully written temp, before publish
    s = {999, 9};
    assert(aiInteraction(active, s) == R::StorageError);
    assert(!host::onStaged && s.affection == 0 && s.level == 0);
    assert(fs::exists(file(a, "state.tmp")) && !fs::exists(file(b, "state.tmp")));
    unchanged();
  };
  duringStage([] { login(b); });
  login(a);
  duringStage([] {
    login(b);
    login(a);
  });
  expect(refresh, R::Ok, 2);  // staged bytes are not a committed reward
  const auto fresh = bobocloud::ownerEpoch();
  assert(aiInteraction(fresh, s) == R::Ok && s.affection == 4);
  assert(aiInteraction(fresh, s) == R::Already && s.affection == 4);
  assert(bytes(file(b)) == savedB);
}

// Rolling compaction: years of daily rewards never reach a hard stop.
constexpr int kCompactDays = 1200;  // two rewards a day = 2400 members, past kCompactAt twice
void compactPhase() {
  fs::create_directory("compact-card");
  fs::current_path("compact-card");
  login(a);
  uint32_t points = 0;
  size_t largest = 0;
  for (int i = 0; i < kCompactDays; ++i) {
    day = base + i;
    points += 2;
    expect(care, R::Ok, points);
    points += 2;
    expect(immediateAi, R::Ok, points);
    expect(care, R::Already, points);
    largest = std::max<size_t>(largest, fs::file_size(file(a)));
  }
  // Bounded file: header + fold line + at most kCompactAt rows + CRC.
  assert(largest <= 43 + 24 + rules::kCompactAt * 53 + 4);  // BPET2 header, fold line, rows, CRC
  assert(bytes(file(a)).compare(0, 6, "BPET2 ") == 0);
  assert(s.eligibleLevel == 6 && s.level == 0 && s.pendingLevelUp);
}
void compactRestartPhase() {
  fs::current_path("compact-card");
  login(a);
  day = base + kCompactDays - 1;
  const uint32_t points = kCompactDays * 4;
  expect(refresh, R::Ok, points);  // the folded base survives a restart
  expect(care, R::Already, points);
  const auto saved = bytes(file(a));
  const auto writes = host::writes;
  day = base + 10;  // clock set back into folded history: no second reward, no failure
  expect(care, R::Already, points);
  expect(immediateAi, R::Already, points);
  expect(refresh, R::Ok, points);
  assert(bytes(file(a)) == saved && host::writes == writes);
  day = base + kCompactDays;
  expect(care, R::Ok, points + 2);
  auto broken = bytes(file(a));  // a damaged fold line is refused, never read as zero
  broken[broken.find("fold ") + 6] = 'x';
  put(file(a), broken);
  expect(refresh, R::StorageError, 0);
}

// Cloud-decided evolution: pending past a threshold, report contents, fenced and
// validated decisions, persistence, damaged record.
void evolvePhase() {
  fs::create_directory("evolve-card");
  fs::current_path("evolve-card");
  login(a);
  day = base;
  stats(a, 600);
  expect(refresh, R::Ok, 3);
  assert(s.level == 0 && !s.pendingLevelUp && s.form == 0);
  expect(care, R::Ok, 5);
  expect(immediateAi, R::Ok, 7);
  day = base + 1;
  assert(!requests.empty() && !requests.back().valid);  // not pending yet: nothing to ask for
  expect(care, R::Ok, 9);  // 9 points: eligible for Lv.1, still Lv.0 until the cloud says so
  assert(s.eligibleLevel == 1 && s.level == 0 && s.pendingLevelUp);
  const auto q = requests.back();
  assert(q.valid && q.ownerId == a && q.affection == 9 && q.level == 0 && q.currentFormId == "dango");
  assert(rules::isUuid(q.opId.data()) && q.opId.size() == rules::kUuid && q.opId[14] == '4');
  assert(std::string(q.asOfLocalDay) == "2026-11-22" && q.careDays == 2 && q.chatDays == 1 && q.aiChats == 1);
  assert(q.readingMinutes == 10 && q.readingDays == 1 && q.streakDays == 1 && q.nightPercent == 0);
  // The opId is persisted before it is ever sent, and reused on every retry/restart.
  assert(bytes(file(a, "form.bin")).find("op " + q.opId + "\n") != std::string::npos);
  expect(refresh, R::Ok, 9);
  assert(requests.back().valid && requests.back().opId == q.opId);
  const auto gen0 = bobocloud::ownerEpoch();
  const auto saved = bytes(file(a, "form.bin"));
  const auto writes = host::writes;
  struct Bad { uint8_t level; const char* form; };
  for (const Bad& bad : {Bad{2, "dango"}, Bad{1, "bookling"}, Bad{7, "dango"}, Bad{1, "unknown"}, Bad{5, "night"}})
    assert(pet::applyEvolution(gen0, a, bad.level, bad.form, s) == R::StorageError);
  assert(pet::applyEvolution(gen0, b, 1, "dango", s) == R::StorageError);      // another owner's decision
  assert(pet::applyEvolution(gen0 + 7, a, 1, "dango", s) == R::StorageError);  // another owner epoch
  assert(pet::settleLevelUp(gen0, b, q.opId.c_str()) == R::StorageError);
  assert(pet::settleLevelUp(gen0, a, "11111111-2222-4333-8444-555555555555") == R::Already);
  assert(host::writes == writes && bytes(file(a, "form.bin")) == saved);
  // A refusal (409/400) without a decision drops that opId; still pending -> a new one.
  assert(pet::settleLevelUp(gen0, a, q.opId.c_str()) == R::Ok);
  expect(refresh, R::Ok, 9);
  assert(requests.back().valid && requests.back().opId != q.opId);
  // The decision settles the request: Lv.1 confirmed, nothing pending, request withdrawn.
  assert(pet::applyEvolution(gen0, a, 1, "dango", s) == R::Ok && s.level == 1 && !s.pendingLevelUp);
  assert(!requests.back().valid && bytes(file(a, "form.bin")).find("op ") == std::string::npos);
  // The cloud is authoritative (it may know other devices' history): Lv.2 bookling is taken.
  assert(pet::applyEvolution(gen0, a, 2, "bookling", s) == R::Ok && s.level == 2 && s.affection == 9);
  assert(!std::strcmp(evolution::kForms[s.form].id, "bookling") && !s.pendingLevelUp);
  logout();  // a guest pet never asks and never takes a decision
  expect(care, R::Ok, 2);
  assert(!requests.back().valid);
  assert(pet::applyEvolution(bobocloud::ownerEpoch(), "guest", 1, "dango", s) == R::StorageError);
}
void evolveRestartPhase() {
  fs::current_path("evolve-card");
  login(a);
  day = base + 1;
  assert(pet::refresh(s) == R::Ok && s.level == 2 && !std::strcmp(evolution::kForms[s.form].id, "bookling"));
  auto record = bytes(file(a, "form.bin"));
  assert(record.compare(0, 6, "BPEV1 ") == 0);
  record[record.find("level ") + 6] ^= 1;  // damaged: reads as Lv.0 dango, pending again, never an error
  put(file(a, "form.bin"), record);
  assert(pet::refresh(s) == R::Ok && s.level == 0 && s.form == 0 && s.pendingLevelUp && s.affection == 9);
}
}  // namespace
namespace bobocloud {
void setPetLevelUp(const PetLevelUp& request) { requests.push_back(request); }
Status status() {
  ++scopeReads;
  return ::status;
}
uint32_t ownerEpoch() { return gen; }
const char* hardwareId() { return hw; }
}  // namespace bobocloud
namespace readingstats {
int32_t today() { return ::day; }
bool daySecondsForOwner(const std::string& owner, int32_t requestedDay, uint32_t& out) {
  // An unscoped daySeconds call would leak the previous account in restartPhase.
  out = 0;
  if (statsBlocked || statistics.account() != "id:" + owner) return false;
  out = statistics.daySeconds(requestedDay);
  return true;
}
bool dayProfileForOwner(const std::string& owner, int32_t requestedDay, uint32_t& seconds, uint32_t& night) {
  seconds = night = 0;
  if (statsBlocked || statistics.account() != "id:" + owner) return false;
  seconds = statistics.daySeconds(requestedDay);
  return true;
}
}  // namespace readingstats
void esp_fill_random(void* p, size_t n) {
  for (size_t i = 0; i < n; ++i) static_cast<uint8_t*>(p)[i] = static_cast<uint8_t>(rng());
}
int main(int argc, char** argv) {
  assert(argc == 2);
  const std::string phase = argv[1];
  if (phase == "write") {
    rng.seed(1);
    writePhase();
  } else if (phase == "restart") {
    rng.seed(2);
    restartPhase();
  } else if (phase == "faults") {
    rng.seed(3);
    faultPhase();
  } else if (phase == "compact") {
    rng.seed(5);
    compactPhase();
  } else if (phase == "compactrestart") {
    rng.seed(6);
    compactRestartPhase();
  } else if (phase == "evolve") {
    rng.seed(7);
    evolvePhase();
  } else if (phase == "evolverestart") {
    rng.seed(8);
    evolveRestartPhase();
  } else {
    assert(phase == "fence");
    rng.seed(4);
    fencePhase();
  }
  std::cout << "pet_store: " << phase << " PASS\n";
}

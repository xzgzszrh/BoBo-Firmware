// A2 glue with its state on the heap (3.97 static DRAM): the consent book
// (src/agent/AgentContext.cpp) and the secretary's state (src/agent/Secretary.cpp) exist
// only while a confirmed account is signed in (or a secretary answer is in flight), and
// behave as before across sign-out, sign-in and an account switch. The real sources are
// compiled unchanged with stand-ins for the SD card, the account, the clock and the
// planner worker (test/agent_glue/stubs); test/test_agent_core.py builds and runs it.
#include <ArduinoJson.h>
#include <HalStorage.h>

#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>
#include <vector>

#include "agent/AgentContext.h"
#include "agent/Secretary.h"
#include "planner/Planner.h"
#include "planner/PlannerTable.h"
#include "stubs.h"

// ---- live heap bytes (operator new/delete) ----------------------------------------
namespace {
size_t liveBytes = 0;
constexpr size_t kHeader = 16;
void* counted(const size_t n) {
  auto* raw = static_cast<char*>(std::malloc(n + kHeader));
  if (!raw) return nullptr;
  *reinterpret_cast<size_t*>(raw) = n;
  liveBytes += n;
  return raw + kHeader;
}
void release(void* p) {
  if (!p) return;
  char* raw = static_cast<char*>(p) - kHeader;
  liveBytes -= *reinterpret_cast<size_t*>(raw);
  std::free(raw);
}
}  // namespace
void* operator new(size_t n) {
  if (void* p = counted(n)) return p;
  throw std::bad_alloc();
}
void* operator new[](size_t n) { return operator new(n); }
void* operator new(size_t n, const std::nothrow_t&) noexcept { return counted(n); }
void* operator new[](size_t n, const std::nothrow_t&) noexcept { return counted(n); }
void operator delete(void* p) noexcept { release(p); }
void operator delete[](void* p) noexcept { release(p); }
void operator delete(void* p, size_t) noexcept { release(p); }
void operator delete[](void* p, size_t) noexcept { release(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { release(p); }

// ---- the planner worker and table ---------------------------------------------------
namespace planner {
JobPtr::JobPtr(const JobPtr& other) : job_(other.job_) {}
JobPtr::JobPtr(JobPtr&& other) noexcept : job_(other.job_) { other.job_ = nullptr; }
JobPtr& JobPtr::operator=(const JobPtr& other) {
  job_ = other.job_;
  return *this;
}
JobPtr& JobPtr::operator=(JobPtr&& other) noexcept {
  job_ = other.job_;
  other.job_ = nullptr;
  return *this;
}
JobPtr::~JobPtr() = default;
void JobPtr::reset() { job_ = nullptr; }

Job pool[4];
Job* lastJob = nullptr;
int starts = 0;
int syncRequests = 0;
std::vector<Item> table;

JobPtr start(const char* method, std::string path, std::string body, const char*) {
  Job* job = &pool[starts++ % 4];
  job->path = std::move(path);
  job->body = std::move(body);
  std::snprintf(job->method, sizeof(job->method), "%s", method);
  job->status = 0;
  job->done = false;
  job->doc.clear();
  lastJob = job;
  return JobPtr(job);
}
void forEachItem(const std::function<bool(const Item&)>& visit) {
  for (const auto& item : table)
    if (!visit(item)) return;
}
uint32_t tableSyncs() { return 1; }
void requestSync() { ++syncRequests; }
uint32_t clockNow() { return 1795000000u; }
}  // namespace planner

namespace {
int failures = 0;
#define CHECK(cond)                                                      \
  do {                                                                   \
    if (!(cond)) {                                                       \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
      ++failures;                                                        \
    }                                                                    \
  } while (0)

const std::string kA = "11111111-2222-4333-8444-555555555555";
const std::string kB = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";
const std::string kItem1 = "12345678-1234-4123-8123-123456789abc";
const std::string kItem2 = "87654321-4321-4321-8321-cba987654321";

void finish(planner::Job* job, const int status, const char* json) {
  deserializeJson(job->doc, json);
  job->status = status;
  job->done = true;
}

void consentOnDemand() {
  using agent::Purpose;
  // A guest: everything off and nothing kept on the heap.
  glue::signIn("");
  const size_t guest = liveBytes;
  CHECK(!agent::consent(Purpose::ReadingHabits).owner);
  CHECK(!agent::setConsent(Purpose::ReadingHabits, true));
  agent::SessionContext ctx;
  agent::sessionContext(ctx);
  CHECK(ctx.json.empty() && ctx.owner.empty());
  CHECK(liveBytes == guest);

  // A signs in: the switch works, is saved and rides the session context.
  glue::signIn(kA);
  CHECK(agent::setConsent(Purpose::ReadingHabits, true));
  agent::ConsentView v = agent::consent(Purpose::ReadingHabits);
  CHECK(v.owner && v.granted && v.pending);
  CHECK(Storage.exists(("/.bobo/agent/" + kA + ".txt").c_str()));
  agent::sessionContext(ctx);
  CHECK(ctx.owner == kA && ctx.json.find("reading_habits") != std::string::npos);

  // Sign out: the book goes and its memory comes back.
  glue::signIn("");
  size_t before = liveBytes;
  CHECK(!agent::consent(Purpose::ReadingHabits).owner);
  CHECK(before >= liveBytes + sizeof(agent::ConsentBook));

  // B has a book of its own; A's comes back from the card.
  glue::signIn(kB);
  v = agent::consent(Purpose::ReadingHabits);
  CHECK(v.owner && !v.granted && !v.pending);
  glue::signIn(kA);
  v = agent::consent(Purpose::ReadingHabits);
  CHECK(v.owner && v.granted && v.pending);
  CHECK(agent::shouldAskHabits() == false);  // allowed already

  // An ack for another account never touches A's book.
  agent::Ack ack;
  std::snprintf(ack.owner, sizeof(ack.owner), "%s", kB.c_str());
  ack.resultCount = 0;
  agent::applyAck(ack);
  CHECK(agent::consent(Purpose::ReadingHabits).pending);

  // (The fake card now holds files, so the heap is not back at guest.)
  glue::signIn("");
  agent::consent(Purpose::ReadingHabits);
}

void secretaryOnDemand() {
  namespace s = agent::secretary;
  using agent::secretary::Enqueue;
  glue::signIn("");
  glue::online = true;
  const size_t guest = liveBytes;
  CHECK(!s::hasOwner());
  s::loop();
  CHECK(s::reply(kItem1, 7, "", "hi") == Enqueue::NoOwner);
  CHECK(!s::refreshing(kItem1));
  CHECK(planner::starts == 0);
  CHECK(liveBytes == guest);

  // A: a reply is written locally, sent in a network window and settled by the answer.
  glue::signIn(kA);
  CHECK(s::hasOwner());
  const uint32_t rev = s::revision();
  CHECK(s::reply(kItem1, 7, "", "hello") == Enqueue::Ok);
  CHECK(s::revision() != rev);
  agent::secretary::Reply r;
  CHECK(s::localReply(kItem1, r) && r.state == agent::secretary::State::Pending);
  glue::nowMs += 1000;
  s::loop();
  CHECK(planner::starts == 1 && planner::lastJob->path == "items/" + kItem1 + "/thread");
  CHECK(std::string(planner::lastJob->method) == "POST");
  s::loop();  // still running: nothing else starts
  CHECK(planner::starts == 1);
  finish(planner::lastJob, 200, R"({"item":{"title":"T","turn":"ai"},"messages":[{"id":8,"role":"user","text":"hello"}]})");
  s::loop();
  CHECK(planner::syncRequests == 1);
  CHECK(Storage.exists(("/.bobo/agent/" + kA + "/" + kItem1 + ".json").c_str()));
  agent::secretary::Thread thread;
  CHECK(s::cachedThread(kItem1, thread) && thread.messages.size() == 1);

  // Sign out with nothing in flight: the state goes and its memory comes back.
  glue::signIn("");
  size_t before = liveBytes;
  CHECK(!s::hasOwner());
  CHECK(before >= liveBytes + sizeof(agent::secretary::ReplyBook));
  CHECK(!s::cachedThread(kItem1, thread));

  // A reply in flight outlives a sign-out until its answer, which is then dropped: the
  // reply stays pending in A's file and goes again with the same op id.
  glue::signIn(kA);
  CHECK(s::reply(kItem2, 9, "", "again") == Enqueue::Ok);
  CHECK(s::localReply(kItem2, r));
  const std::string opId = r.opId;
  s::loop();
  CHECK(planner::starts == 2);
  planner::Job* inFlight = planner::lastJob;
  glue::signIn("");
  CHECK(!s::hasOwner());
  s::loop();
  finish(inFlight, 200, R"({"messages":[]})");
  s::loop();  // the answer for A is dropped
  before = liveBytes;
  CHECK(!s::hasOwner());
  CHECK(before >= liveBytes + sizeof(agent::secretary::ReplyBook));
  CHECK(planner::syncRequests == 1);

  glue::signIn(kA);
  CHECK(s::localReply(kItem2, r) && r.state == agent::secretary::State::Pending && opId == r.opId);
  // Another account never sees A's replies.
  glue::signIn(kB);
  CHECK(!s::localReply(kItem2, r));
  CHECK(s::waiting().empty());

  glue::signIn("");
  s::hasOwner();
}
}  // namespace

int main() {
  consentOnDemand();
  secretaryOnDemand();
  if (failures) {
    std::fprintf(stderr, "agent_glue: %d check(s) failed\n", failures);
    return 1;
  }
  std::printf("agent_glue: PASS\n");
  return 0;
}

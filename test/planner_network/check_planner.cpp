#include <GfxRenderer.h>
#include <NetworkStartup.h>
#include <activities/planner/PlannerFeed.h>
#include <network/BoBoCloud.h>

#include <array>

struct Request {
  std::string method, path, body;
};
std::mutex requestsMutex;
std::vector<Request> requests;
std::atomic<bool> holdRequests{false};
std::atomic<int> responseStatus{200};
int bobocloud::plannerRequest(const char* method, const std::string& path, const std::string& body, JsonDocument& doc,
                              const std::atomic<bool>* cancelled) {
  {
    std::lock_guard<std::mutex> lock(requestsMutex);
    requests.push_back({method, path, body});
  }
  while (holdRequests && !cancelled->load()) vTaskDelay(20);
  if (cancelled->load()) return -1;
  doc["label"] = path;
  doc["message"] = "accepted";
  return responseStatus;
}
size_t calls() {
  std::lock_guard<std::mutex> lock(requestsMutex);
  return requests.size();
}
bool idle() {
  std::lock_guard<std::mutex> lock(taskMutex);
  return workerWaiting && !notifications;
}
void ready(PlannerFeed& feed) {
  waitFor([&] {
    feed.poll();
    return feed.state() == PlannerFeed::State::Ready;
  });
}
void finish(const planner::JobPtr& job) {
  waitFor([&] { return job->done.load(); });
}

int main(int argc, char** argv) {
  assert(argc == 2);
  const std::string test = argv[1];
  GfxRenderer renderer;
  WiFi.autoConnect = true;
  if (test == "admission") {
    std::array<planner::JobPtr, planner::kJobCapacity> jobs;
    for (size_t i = 0; i < jobs.size(); ++i) {
      jobs[i] = planner::start("GET", "items/" + std::to_string(i));
      assert(jobs[i]);
    }
    assert(!planner::start("GET", "overflow"));
    assert(!planner::start("POST", "overflow", "side-effect"));
    assert(creations == 1 && creationAttempts == 1 && WiFi.begins == 0);
    auto copy = jobs[0];
    jobs[0].reset();
    assert(!planner::start("GET", "still-full"));
    copy.reset();
    jobs[0] = planner::start("GET", "recovered");
    assert(jobs[0]);
    for (auto& job : jobs) job.reset();
    allowWorker(true);
    waitFor(idle);
    assert(calls() == 0 && logged("internal8=110000 largest=90000 min=2640"));
  } else if (test == "feeds") {
    PlannerFeed list, today;
    list.load("items?view=today", "items-today");
    today.load("today", planner::kTodayCache);
    assert(list.state() == PlannerFeed::State::Loading && today.state() == PlannerFeed::State::Loading);
    allowWorker(true);
    ready(list);
    ready(today);
    assert(list.data()["label"] == "items?view=today" && today.data()["label"] == "today");
    waitFor(idle);
    assert(calls() == 2 && creations == 1 && WiFi.begins == 1);
    assert(WiFi.getMode() == WIFI_OFF);
    list.release(renderer);
    today.release(renderer);
  } else if (test == "dedup") {
    PlannerFeed a, b;
    a.load("today", "today");
    b.load("today", "today");
    auto post1 = planner::start("POST", "items/1/done", "{}");
    auto post2 = planner::start("POST", "items/1/done", "{}");
    auto after = planner::start("GET", "today", {}, "today");
    assert(post1 && post2 && after && post1.operator->() != post2.operator->());
    allowWorker(true);
    ready(a);
    ready(b);
    finish(post1);
    finish(post2);
    finish(after);
    waitFor(idle);
    assert(calls() == 4 && creations == 1);
    // Neither consumer stole the coalesced document; mutations are FIFO barriers.
    assert(a.data()["label"] == "today" && b.data()["label"] == "today");
    std::lock_guard<std::mutex> lock(requestsMutex);
    assert(requests[0].method == "GET" && requests[1].method == "POST" && requests[2].method == "POST" &&
           requests[3].method == "GET");
  } else if (test == "release") {
    PlannerFeed oldList, oldToday, current;
    oldList.load("obsolete-list");
    oldToday.load("obsolete-today");
    oldList.release(renderer);
    oldToday.release(renderer);
    current.load("old-tab");
    current.load("current-tab");
    auto action = planner::start("POST", "accepted-action", "effect");
    action.reset();  // accepted POST outlives its page, unlike stale GETs
    allowWorker(true);
    ready(current);
    waitFor(idle);
    assert(calls() == 2 && creations == 1);
    std::lock_guard<std::mutex> lock(requestsMutex);
    assert(requests[0].path == "current-tab" && requests[1].path == "accepted-action");
  } else if (test == "cancel") {
    WiFi.autoConnect = false;
    auto old = planner::start("GET", "waiting-wifi");
    allowWorker(true);
    waitFor([] { return WiFi.begins == 1; });
    old.reset();
    waitFor(idle);
    assert(calls() == 0 && WiFi.getMode() == WIFI_OFF && ticks < 15000);
    WiFi.autoConnect = true;
    holdRequests = true;
    auto active = planner::start("GET", "waiting-cloud-lock");
    waitFor([] { return calls() == 1; });
    active.reset();
    waitFor(idle);
    holdRequests = false;
    auto next = planner::start("POST", "next");
    finish(next);
    assert(next->ok() && creations == 1);
  } else if (test == "busy") {
    std::array<planner::JobPtr, planner::kJobCapacity> jobs;
    for (size_t i = 0; i < jobs.size(); ++i) jobs[i] = planner::start("GET", std::to_string(i));
    allowWorker(true);
    for (auto& job : jobs) finish(job);
    waitFor(idle);
    PlannerFeed feed;
    feed.load("pending");
    assert(feed.busy() && feed.state() == PlannerFeed::State::Loading);
    assert(!feed.post("not-admitted", "no-effect"));
    jobs[0].reset();
    ticks += 1000;
    ready(feed);
    assert(calls() == planner::kJobCapacity + 1 && creations == 1);
    assert(feed.post("now-admitted", "one-effect"));
    waitFor([&] {
      bool ok = false;
      std::string message;
      return feed.pollAction(ok, message) && ok;
    });
    feed.release(renderer);
    jobs[0] = planner::start("GET", "hold-result");
    finish(jobs[0]);
    feed.load("released-pending");
    feed.release(renderer);
    ticks += 1000;
    assert(!feed.poll() && !feed.busy());
    waitFor(idle);
    assert(calls() == planner::kJobCapacity + 3);
  } else if (test == "rollback") {
    failCreation = true;
    PlannerFeed first, second;
    first.load("items");
    second.load("today");
    assert(creations == 0 && creationAttempts == 2 && WiFi.begins == 0);
    assert(first.state() == PlannerFeed::State::Loading && second.state() == PlannerFeed::State::Loading);
    assert(logged("worker allocation failed (stack/TCB)") && logged("internal8="));
    failCreation = false;
    ticks += 1000;
    allowWorker(true);
    ready(first);
    ready(second);
    assert(creations == 1 && calls() == 2);
    responseStatus = 500;
    auto failure = planner::start("POST", "http-failure");
    finish(failure);
    assert(!failure->ok() && failure->status == 500);
    failure.reset();
    responseStatus = 200;
    auto success = planner::start("GET", "after-failure");
    finish(success);
    assert(success->ok() && calls() == 4);
  } else if (test == "stress") {
    for (int i = 0; i < 500; ++i) {
      PlannerFeed list, today;
      list.load("items?view=today", "items-today");
      today.load("today", "today");
      list.release(renderer);
      today.release(renderer);
    }
    assert(creations == 1 && calls() == 0 && WiFi.begins == 0);
    PlannerFeed list, today;
    list.load("items?view=today", "items-today");
    today.load("today", "today");
    allowWorker(true);
    ready(list);
    ready(today);
    assert(calls() == 2 && creations == 1);
  } else {
    assert(false);
  }
  // The production worker intentionally persists. Avoid destroying test globals
  // while that detached RTOS stand-in is waiting on its notification forever.
  std::fflush(nullptr);
  std::_Exit(0);
}

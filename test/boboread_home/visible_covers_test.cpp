// Host-only: exercise the activity adapter, not the decoder or SD driver.
#include "activities/boboread/VisibleBookCovers.h"

#include <cassert>
#include <cstdio>
#include <map>
#include <vector>

namespace {
std::map<std::string, std::string> cache;
std::vector<covers::Request> batch;
unsigned starts, lookups, cancellations;
uint32_t serial;
bool busy, ended;
}

namespace covers::CoverJobs {
std::string pathFor(const Request& r) {
  return r.bookPath + "/" + std::to_string(r.width) + "x" + std::to_string(r.height);
}
std::string cachedPath(const Request& r) { ++lookups; return cache[pathFor(r)]; }
uint32_t start(const Request* r, size_t count) {
  ++starts;
  if (busy) return 0;
  assert(count && count <= kMaxRequests);
  batch.assign(r, r + count);
  ended = false;
  return ++serial;
}
bool poll(uint32_t& token) {
  if (!token || !ended) return false;
  assert(token == serial);
  token = 0;
  return true;
}
void cancel(uint32_t token) { assert(token && token == serial); ++cancellations; }
}  // namespace covers::CoverJobs

int main() {
  boboread::VisibleBookCovers covers;
  covers.beginFrame();
  cache["/A/100x150"] = "old.bmp";
  assert(covers.resolve(0, "/A", 100, 150) == "old.bmp");
  assert(covers.resolve(1, "/B", 50, 75).empty());
  assert(covers.resolve(covers::CoverJobs::kMaxRequests, "/X", 50, 75).empty());
  assert(!starts && lookups == 2);
  busy = true;
  assert(!covers.poll(0) && starts == 1);
  covers.beginFrame();
  assert(covers.resolve(0, "/A", 100, 150) == "old.bmp");
  assert(lookups == 2);
  busy = false;
  assert(!covers.poll(1499) && starts == 1);
  assert(!covers.poll(1500) && starts == 2);
  assert(batch.size() == 1 && batch[0].bookPath == "/A");
  // Change page while A is in flight. Its completion must not mark B done.
  covers.beginFrame();
  assert(covers.resolve(0, "/B", 70, 105).empty());
  ended = true;
  assert(!covers.poll(1510) && starts == 3);
  assert(batch[0].bookPath == "/B" && batch[0].height == 105);
  cache["/B/70x105"] = "/B/70x105";
  ended = true;
  assert(covers.poll(1520));
  covers.beginFrame();
  assert(covers.resolve(0, "/B", 70, 105) == "/B/70x105");
  assert(!covers.poll(5000) && starts == 3);
  // Missing artwork terminates without repeatedly submitting or redrawing.
  assert(covers.resolve(1, "/C", 70, 105).empty());
  assert(!covers.poll(5010) && starts == 4);
  ended = true;
  assert(!covers.poll(5020));
  covers.beginFrame();
  covers.resolve(1, "/C", 70, 105);
  assert(!covers.poll(7000) && starts == 4);
  covers.clear();
  assert(!cancellations);
  covers.beginFrame();
  covers.resolve(0, "/D", 50, 75);
  assert(!covers.poll(8000) && starts == 5);
  covers.clear();
  covers.clear();
  assert(cancellations == 1);
  std::puts("visible covers: OK");
}

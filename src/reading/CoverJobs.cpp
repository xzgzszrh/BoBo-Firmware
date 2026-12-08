#include "CoverJobs.h"
#include "reading/WeReadBookPath.h"

#include "LocalCoverProducer.h"
#include "activities/weread/WeReadBackground.h"

namespace covers::CoverJobs {
uint32_t start(const Request* requests, size_t count) {
  if (!requests || !count || count > kMaxRequests) return 0;
  for (size_t i = 0; i < count; ++i)
    if (!validRequest(requests[i]) || !reading::bookPathAvailable(requests[i].bookPath)) return 0;
  uint32_t token = 0;
  WeReadBackground::instance().start(WeReadBackground::Job::LocalCovers, {}, 0, nullptr, false, nullptr,
                                     requests, count, &token);
  return token;
}

bool poll(uint32_t& token) {
  auto& worker = WeReadBackground::instance();
  if (!token || (worker.generation() == token && worker.busy())) return false;
  token = 0;
  return true;
}

void cancel(uint32_t token) {
  if (token) WeReadBackground::instance().cancel(token);
}
}  // namespace covers::CoverJobs

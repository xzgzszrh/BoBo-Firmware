#include "PodcastWorker.h"

#include <bobo/os.h>

#include <atomic>
#include <mutex>
#include <new>
#include <utility>

#include "CatalogCard.h"
#include "PodcastCard.h"
#include "network/BoBoCloud.h"

namespace media::podcast {
class Session {
 public:
  std::atomic<unsigned> refs{1};
  std::atomic<bool> closed{false}, done{false};
  bool pending = false;  // UI owner only
  Request req;
  Reply reply;
  JsonDocument catalog{externalJson()};
  std::string lastScope, lastId;
  uint32_t lastGeneration = 0;
  void release() {
    if (refs.fetch_sub(1) == 1) delete this;
  }
};
namespace {
std::mutex loading, privateCard;
void run(Session& s) {
  const auto& q = s.req;
  auto& r = s.reply;
  r = {};
  r.generation = q.generation;
  if (s.closed.load()) return;
  if (s.catalog.isNull() || q.refresh) {
    // Do not queue old Activity incarnations behind a large SD read.
    std::unique_lock<std::mutex> guard(loading, std::try_to_lock);
    if (!guard.owns_lock()) return;
    if (!catalog::loadLocal(s.catalog)) {
      r.status = Status::NoCatalog;
      return;
    }
  }
  if (s.closed.load()) return;
  const auto scope = currentScope();
  LocalState state(externalJson());
  JsonObjectConst marks;
  r.status = Status::Guest;
  if (!scope.empty()) {
    std::lock_guard<std::mutex> guard(privateCard);
    if (s.closed.load()) return;
    CardSlots slots(scope);
    if (q.generation != bobocloud::accountGeneration()) {
      r.status = Status::Changed;
      return;
    }
    if (!state.load(slots, scope))
      r.status = Status::StateError;
    else {
      r.status = Status::Ok;
      if (q.edit) {
        // Mutations can only target the exact account and detail previously presented, not a new login.
        if (scope != s.lastScope || q.id != s.lastId || q.generation != s.lastGeneration ||
            !s.catalog["items"][q.id].is<JsonObjectConst>() || s.closed.load() || currentScope() != scope ||
            bobocloud::accountGeneration() != q.generation) {
          r.status = Status::Changed;
          return;
        }
        const Change result = state.save(slots, q.id, q.absolute);
        if (result == Change::Invalid) r.status = Status::StateError;
        if (result == Change::Full) r.status = Status::Full;
      }
      if (r.status != Status::StateError) marks = state.marks();
    }
  }
  if (s.closed.load()) return;
  if (!list(s.catalog, marks, q.id, q.offset, r.page)) r.status = Status::NotFound;
  if (q.generation != bobocloud::accountGeneration() || currentScope() != scope) {
    r.page = {};
    r.status = Status::Changed;
  }
  s.lastScope = scope;
  s.lastId = q.id;
  s.lastGeneration = q.generation;
}
void worker(void* p) {
  auto* s = static_cast<Session*>(p);
  run(*s);
  s->done.store(true);
  s->release();
  bobo::os::task_exit();
}
}  // namespace
Session* openSession() { return new (std::nothrow) Session; }
bool submit(Session& s, Request q) {
  if (s.pending || s.closed.load()) return false;
  s.req = std::move(q);
  s.pending = true;
  s.done.store(false);
  s.refs.fetch_add(1);
  if (bobo::os::spawn({"PodcastSD", 8192, 1, bobo::os::Core::Any}, worker, &s)) return true;
  s.pending = false;
  s.release();
  return false;
}
bool poll(Session& s, Reply& out) {
  if (!s.pending || !s.done.load()) return false;
  out = std::move(s.reply);
  s.pending = false;
  return true;
}
void closeSession(Session* s) {
  if (!s) return;
  s->closed.store(true);
  {
    std::lock_guard<std::mutex> drain(privateCard);
  }
  s->release();
}
}  // namespace media::podcast

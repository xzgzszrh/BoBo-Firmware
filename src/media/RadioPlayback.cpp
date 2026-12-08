#include "RadioPlayback.h"

#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>

#include <cstring>
#include <memory>
#include <new>
#include <utility>

#include <bobo/net_wifi.h>
#include "RadioPcmPipe.h"
#include "RadioWire.h"
#include "audio/StationInput.h"
#include "media/PodcastCard.h"
#include "media/ResolvedSource.h"
#include "network/BoBoCloud.h"
#include <bobo/os.h>

namespace media::radio {
namespace {
namespace engine = bobo::audio::playback;
using bobo::svc::MediaKind;

bool current(const std::string& scope, uint32_t generation) {
  if (scope.empty() || !generation || generation != bobocloud::accountGeneration()) return false;
  const auto status = bobocloud::status();
  return status.lastCheckinOk && status.registered && status.bound && !status.ownerId.empty() &&
         podcast::currentScope() == scope && generation == bobocloud::accountGeneration();
}

// The caller, worker reaper and acquired output each own a reference. Closing a run silences
// its pipe immediately; even a late DNS completion can only touch this ref-counted, revoked feed.
class Feed final : public engine::StationInput, public SystemOutput {
 public:
  Feed(const std::string& id, std::string scope, uint32_t generation)
      : scope_(std::move(scope)), generation_(generation) {
    memcpy(title_, id.c_str(), id.size() + 1);
  }
  Result resolve(const std::string& id) { return sources::resolve(id, generation_, source_); }
  void retain() override { ++refs_; }
  void drop() override {
    if (--refs_ == 0) delete this;
  }
  const char* title() const override { return title_; }
  PlaybackMedia media() const override { return {MediaKind::Https, source_.url, source_.host, engine::stationRef}; }
  bool sameAccount() const override { return current(scope_, generation_); }
  Result startWorker(uint32_t ticket) override {
    ticket_ = ticket;
    networkEpoch_ = bobo::net::radioGeneration();
    auto rc = pipe_.bind(ticket_, engine::stationRef);
    if (rc == Result::Ok) {
      if (xTaskCreateWithCaps(worker, "station_mp3", 40 * 1024, this, 3, &task_, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) ==
          pdPASS)
        return Result::Ok;
      pipe_.unbind(ticket_);
      rc = Result::NoSpace;
    }
    return rc;
  }
  bool reapWorker() override {
    // IDF self-deletion with caps needs a new cleanup task and can abort on allocation failure.
    // Instead the existing system executor reaps only after this stack is observably parked.
    if (!done_ || eTaskGetState(task_) != eSuspended) return false;
    vTaskDeleteWithCaps(task_);
    task_ = nullptr;
    return true;
  }
  bool ready() const { return ready_.load(); }
  Result health() const override {
    if (closed_ || generation_ != bobocloud::accountGeneration()) return Result::Denied;
    return ticket_ && networkEpoch_ != bobo::net::radioGeneration() ? Result::Io : terminal_.load();
  }
  Result permit(uint32_t run, MediaRef ref) override {
    const auto rc = health();
    return rc == Result::Ok ? pipe_.permit(run, ref) : rc;
  }
  Result permitRequest(uint32_t run, MediaRef ref) override {
    return sameAccount() ? permit(run, ref) : Result::Denied;
  }
  bool allowReconnect() const override { return false; }
  Result pcm(uint32_t run, unsigned hz, const int16_t* src, size_t n, size_t& accepted) override {
    accepted = 0;
    const auto rc = health();
    if (rc != Result::Ok) return rc;
    const auto result = pipe_.pcm(run, hz, src, n, accepted);
    if (accepted && !ready_.load()) ready_ = true;
    return result;
  }
  Result pull(int16_t* dst, size_t cap, size_t& n, unsigned& hz) override {
    return pipe_.pull(ticket_, dst, cap, n, hz);
  }
  void silence() override {
    closed_ = true;
    pipe_.unbind(ticket_);
  }

 private:
  static void worker(void* p) {
    auto* self = static_cast<Feed*>(p);
    {
      bobo::net::Lease wifi(true, true);  // the resolver's lease ended on the other task
      bobo::net::Transfer transfer;
      Stream stream;
      auto rc = stream.start(self->ticket_, self->media(), Codec::Mp3, *self);
      auto checked = detail::clockMs();
      while (rc == Result::Ok) {
        const auto now = detail::clockMs();
        if (!bobo::net::wifi::connected())
          rc = Result::Io;
        else if (now - checked >= 250 && !self->sameAccount())
          rc = Result::Denied;
        else
          rc = stream.pump(self->ticket_);
        if (now - checked >= 250) checked = now;
        if (rc == Result::Ok) bobo::os::sleep_ms(4);
      }
      self->terminal_ = rc;
    }  // stream + socket torn down on this stack (never on the system output executor)
    self->done_ = true;
    for (;;) vTaskSuspend(nullptr);
  }
  const std::string scope_;
  sources::FixedResolved source_;  // written once by resolver, immutable after publication
  const uint32_t generation_;
  char title_[55];  // validated radio. + up to 48 identifier bytes
  uint32_t ticket_ = 0, networkEpoch_ = 0;
  bobo::os::TaskHandle task_ = nullptr;  // executor only
  PcmPipe pipe_;
  std::atomic<unsigned> refs_{1};
  std::atomic<bool> closed_{false}, ready_{false}, done_{false};
  std::atomic<Result> terminal_{Result::Ok};
};
struct Reservation {
  uint32_t ticket = 0;
  ~Reservation() {
    if (ticket) engine::abandonStation(ticket);
  }
};
}  // namespace

Result playStation(const std::string& id, uint32_t generation, const std::atomic<bool>& cancelled) {
  if (id.size() > 54 || podcast::kindOf(id) != podcast::Kind::Radio) return Result::Invalid;
  if (cancelled || generation != bobocloud::accountGeneration()) return Result::Denied;
  // Destroy the reservation BEFORE the input: the executor may still borrow it for pre-roll.
  auto release = [](Feed* p) { p->drop(); };
  std::unique_ptr<Feed, decltype(release)> feed(nullptr, release);
  Reservation request;  // before even the potentially blocking account snapshot
  auto rc = engine::reserveStation(request.ticket, cancelled);
  if (rc != Result::Ok) return rc;
  auto scope = podcast::currentScope();
  if (!current(scope, generation)) return Result::Denied;
  feed.reset(new (std::nothrow) Feed(id, std::move(scope), generation));
  if (!feed) return Result::NoSpace;
  if (cancelled || !feed->sameAccount()) return Result::Denied;
  rc = feed->resolve(id);
  if (cancelled || !feed->sameAccount()) return Result::Denied;
  if (rc != Result::Ok) return rc;
  // While buffering, there is no audible session. Release the executor between checks: focus,
  // sleep and replacement never wait on a handshake or read. A revoked ticket cannot activate.
  const auto since = detail::clockMs();
  bool started = false;
  for (;;) {
    rc = cancelled ? Result::Denied : feed->health();
    if (rc != Result::Ok) break;
    if (detail::clockMs() - since >= 15000) {
      rc = Result::NotReady;
      break;
    }
    if (!started) {
      rc = engine::bufferStation(request.ticket, *feed, cancelled);
      if (rc != Result::Ok && rc != Result::NotReady) break;
      started = rc == Result::Ok;
    }
    if (started && feed->ready()) {
      rc = engine::activateStation(request.ticket, *feed, cancelled);
      break;
    }
    bobo::os::sleep_ms(8);
  }
  if (rc == Result::Ok) request.ticket = 0;  // activate consumed the reservation
  return rc;
}
}  // namespace media::radio

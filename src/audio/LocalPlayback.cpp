#include <bobo/storage.h>
#include <SdPaths.h>
#include <esp_heap_caps.h>  // heap_caps_free, handed to PlaybackService as its free function

#include <algorithm>
#include <cstring>
#include <new>

#include "BluetoothAudio.h"
#include "LocalPlaybackOutput.h"
#include "ai/VoiceAudio.h"
#include <bobo/os.h>
#include <bobo/mem.h>

namespace bobo::audio::playback {
void publish(Snapshot& storage, const Snapshot& value, bool detached);
namespace {
LocalMediaCatalog catalog;
LocalPlaybackOutput output(catalog);
bool voiceBusy = false;  // Aggregate level survives pre-play focus calls.
OwnerId detachedOwner = 0;
uint32_t stationSerial = 0, reserved = 0;
StationInput* buffering = nullptr;  // borrowed until the synchronous request is abandoned/committed
StationInput* networkTask = nullptr;  // retained until the independent worker is safely reaped
void cancelReservation() {
  reserved = 0;
  if (buffering) buffering->silence();
  buffering = nullptr;
}
bool onStation(const PlaybackService& s) { return s.currentRef() == stationRef; }
Result systemCommand(PlaybackService& s, PlaybackId id, PlaybackCommand cmd, size_t index = 0) {
  // Live radio has no seekable bookmark. Pausing it ends the grant: a new click must resolve again.
  if (onStation(s) && id == s.nowPlaying().session && (cmd == PlaybackCommand::Pause || cmd == PlaybackCommand::Stop)) {
    cancelReservation();  // a stop while a replacement is resolving also cancels that replacement
    cmd = PlaybackCommand::Stop;
  }
  return s.systemControl(id, cmd, index);
}

Snapshot current(PlaybackService& service) {
  Snapshot s;
  s.state = service.nowPlaying();
  if (const char* title = output.stationTitle()) {
    // A station identifier, never a URL, bearer or private account scope.
    strncpy(s.title, title, sizeof(s.title) - 1);
    s.positionMs = output.positionMs();
  } else if (auto* g = catalog.find(service.currentRef())) {
    const char* name = strrchr(g->path(), '/') + 1;
    memcpy(s.title, name, strlen(name) + 1);
    s.durationMs = g->duration;
    s.positionMs = output.ticket() ? output.positionMs() : service.parkedPositionMs();
  }
  return s;
}
void update(PlaybackService& service, Snapshot& view) {
  if (detachedOwner && service.owner() != detachedOwner) {
    catalog.invalidate(detachedOwner);
    catalog.collect();
    detachedOwner = 0;
  }
  publish(view, current(service), service.detached());
}

// One executor; no decoder on a caller's (possibly ELF) stack. Calls are synchronous, so the
// one message slot never outlives its caller, and the worker retains no app memory or events.
// Before first play there is no worker: grant/focus operations serialize on the same gate.
bobo::os::StaticMutex gateStorage;
bobo::os::MutexHandle gate = bobo::os::mutex_create_static(&gateStorage);
struct Call {
  Result (*invoke)(void*, PlaybackService&);
  void* data;
  Result result;
};
struct Lane {
  bobo::os::StaticSemaphore ackStorage;
  bobo::os::StaticQueue queueStorage;
  uint8_t slot[sizeof(Call*)];
  bobo::os::SemaphoreHandle ack = bobo::os::sem_create_binary_static(&ackStorage);
  bobo::os::QueueHandle inbox = bobo::os::queue_create_static(1, sizeof(Call*), slot, &queueStorage);
  Snapshot view;  // Backing for lock-only readers; never a pointer into a caller's frame.
};
Lane* lane = nullptr;  // Under gate. Once started, the executor lives until reboot.

void worker(void* arg) {
  auto& l = *static_cast<Lane*>(arg);  // May already be running before startLane returns.
  PlaybackService service(catalog, &output, psram, heap_caps_free);
  service.setVoiceUse(voiceBusy, false);
  for (;;) {
    Call* c = nullptr;
    if (bobo::os::queue_recv(l.inbox, &c, (output.ticket() || networkTask) ? std::max<bobo::os::Ticks>(1, bobo::os::ms(5)) : bobo::os::kForever)) {
      c->result = c->invoke(c->data, service);
      update(service, l.view);
      bobo::os::sem_give(l.ack);  // never touch c again
    }
    if (networkTask && networkTask->reapWorker()) {
      networkTask->drop();
      networkTask = nullptr;
    }
    if (const auto run = output.ticket()) {
      bool ended = false;
      const auto result = output.pump(ended);
      if (ended || result != Result::Ok) {
        if (onStation(service)) service.systemControl(service.nowPlaying().session, PlaybackCommand::Stop);
        else service.outputEnded(run, result);
      }
      update(service, l.view);
    }
  }
}
Lane* startLane() {
  void* mem = bobo::mem::alloc(sizeof(Lane), bobo::mem::Internal | bobo::mem::Byte);
  if (!mem) return nullptr;
  auto* l = new (mem) Lane{};
  bobo::os::TaskHandle task;
  // The system allocates the TCB internally and the minimp3 stack in PSRAM, unwinding both on failure.
  if (l->ack && l->inbox && bobo::os::spawn_caps({"local_media", 40 * 1024, bobo::os::kPriorityAudioFeed, bobo::os::Core::App},
                                                 worker, l, &task, bobo::mem::Psram | bobo::mem::Byte))
    return l;
  if (l->inbox) bobo::os::queue_destroy(l->inbox);
  if (l->ack) bobo::os::sem_destroy(l->ack);
  l->~Lane();
  bobo::mem::free(l);
  return nullptr;
}
template <class F>
Result dispatch(F fn, bool needWorker = false) {
  bobo::os::mutex_lock(gate);
  Result result = Result::NoSpace;
  if (!lane && needWorker) lane = startLane();
  if (lane) {
    Call call{[](void* p, PlaybackService& s) { return (*static_cast<F*>(p))(s); }, &fn, Result::NotReady};
    Call* ptr = &call;
    bobo::os::queue_send(lane->inbox, &ptr, bobo::os::kForever);
    bobo::os::sem_take(lane->ack, bobo::os::kForever);
    result = call.result;
  } else if (!needWorker) {
    // No play can run here. Use the real idle service's authorization/results, without
    // allocating or publishing a snapshot. Grants and the aggregate focus level persist.
    PlaybackService idle(catalog);
    result = fn(idle);
  }
  bobo::os::mutex_unlock(gate);
  return result;
}

// Private SD checkpoint, never an authority to open a file. Never save refs, a URL or an ELF
// owner ID as a durable capability. Resume lookup requires an independently authorized file.
constexpr char bookmark[] = BOBO_SD_DATA_DIR "/media-position.v1";
constexpr char scratch[] = BOBO_SD_DATA_DIR "/media-position.tmp";
struct Saved {
  uint32_t magic, ms;
  FileStamp stamp;
  Anchor anchor;
  char path[256];
};
constexpr uint32_t magic = 0x31504c42;
bool load(Saved& s) {
  auto f = bobo::storage::open(bookmark, O_RDONLY);
  return f && !f.isDirectory() && f.fileSize64() == sizeof(s) && f.read(&s, sizeof(s)) == int(sizeof(s)) &&
         s.magic == magic && s.path[255] == '\0';
}
OwnerId savedBy = 0;  // RAM-only incarnation, never reconstructed from a persisted ticket
}  // namespace

Result reserveStation(uint32_t& ticket, const std::atomic<bool>& cancelled) {
  ticket = 0;
  return dispatch([&](PlaybackService& service) {
    if (cancelled) return Result::Denied;
    if (!voice::VoiceAudio::hasSpeaker()) return Result::Unsupported;
    if (voiceBusy || voice::voiceAudio().legacyReserved() || bt::mode() == bt::Mode::Speaker ||
        (service.nowPlaying().session && !onStation(service))) return Result::Busy;
    if (stationSerial == UINT32_MAX) return Result::NoSpace;
    cancelReservation();
    ticket = reserved = ++stationSerial;
    return Result::Ok;
  });
}
Result bufferStation(uint32_t ticket, StationInput& input, const std::atomic<bool>& cancelled) {
  return dispatch([&](PlaybackService& service) {
    if (!ticket || reserved != ticket || cancelled || !input.sameAccount()) return Result::Denied;
    if (buffering || voiceBusy || (service.nowPlaying().session && !onStation(service)) || voice::voiceAudio().legacyReserved() ||
        bt::mode() == bt::Mode::Speaker) return Result::Busy;
    const auto rc = validatePlaybackMedia(input.media());
    if (rc != Result::Ok) return rc;
    if (cancelled) return Result::Denied;
    // Only a validated replacement grant may displace the audible station. A failed resolve
    // or guest request does not turn off someone else's working output.
    if (onStation(service)) service.systemControl(service.nowPlaying().session, PlaybackCommand::Stop);
    if (networkTask) return Result::NotReady;  // old DNS/read is still unwinding; no second stack/socket
    const auto start = input.startWorker(ticket);
    if (start == Result::Ok) {
      input.retain();
      networkTask = buffering = &input;
    }
    return start;
  }, true);
}
Result activateStation(uint32_t ticket, StationInput& input, const std::atomic<bool>& cancelled) {
  return dispatch([&](PlaybackService& service) {
    if (!ticket || reserved != ticket || buffering != &input || cancelled || !input.sameAccount()) return Result::Denied;
    if (voiceBusy || service.nowPlaying().session) return Result::Busy;
    const PlaybackMedia media = input.media();
    catalog.openingStation = &media;
    output.openingStation = &input;
    output.openingCancelled = &cancelled;
    PlaybackId session = 0;
    auto rc = service.play(stationOwner, &stationRef, 1, session);
    output.openingCancelled = nullptr;
    output.openingStation = nullptr;
    catalog.openingStation = nullptr;
    if (rc == Result::Ok) {
      if (cancelled || !input.sameAccount() || input.health() != Result::Ok) {
        service.systemControl(session, PlaybackCommand::Stop);
        rc = Result::Denied;
      } else {
        service.ownerExited(stationOwner);  // only trusted system controls; not a local app grant
      }
    }
    buffering = nullptr;
    reserved = 0;
    if (rc != Result::Ok) input.silence();
    return rc;
  });
}
void abandonStation(uint32_t ticket) {
  dispatch([&](PlaybackService&) {
    if (ticket && ticket == reserved) cancelReservation();
    return Result::Ok;
  });
}

Result grantLocal(OwnerId owner, std::string_view path, MediaRef& ref) {
  ref = 0;
  return dispatch([&](PlaybackService&) { return catalog.add(owner, path, ref); });
}
Result grantLocal(OwnerId owner, std::string_view path, uint64_t expectedSize, uint32_t expectedMtime, MediaRef& ref) {
  ref = 0;
  const LocalMediaCatalog::Presented expected{expectedSize, expectedMtime};
  return dispatch([&](PlaybackService&) { return catalog.add(owner, path, ref, &expected); });
}
Result play(OwnerId owner, const MediaRef* refs, size_t count, PlaybackId& id, size_t first, uint32_t ms) {
  id = 0;
  return dispatch([&](PlaybackService& service) {
    return reserved ? Result::Busy : service.play(owner, refs, count, id, first, ms);
  }, true);
}
Result query(OwnerId owner, PlaybackId id, Snapshot& out) {
  out = {};
  return dispatch([&](PlaybackService& service) {
    PlaybackSnapshot checked;
    const auto r = service.query(owner, id, checked);
    if (r == Result::Ok) out = current(service);
    return r;
  });
}
Result control(OwnerId owner, PlaybackId id, PlaybackCommand cmd, size_t index) {
  return dispatch([&](PlaybackService& service) { return service.control(owner, id, cmd, index); });
}
Result systemControl(PlaybackId id, PlaybackCommand cmd, size_t index) {
  return dispatch([&](PlaybackService& service) { return systemCommand(service, id, cmd, index); });
}
Result systemControl(const PlaybackSnapshot& expected, PlaybackCommand cmd, size_t index) {
  return dispatch([=](PlaybackService& service) {
    const auto s = service.nowPlaying();
    if (!expected.session || expected.session != s.session || expected.index != s.index || expected.phase != s.phase)
      return Result::NotFound;
    return systemCommand(service, s.session, cmd, index);
  });
}
Result setVoiceUse(bool assistant, bool capsule) {
  return dispatch([&](PlaybackService& service) {
    voiceBusy = assistant || capsule;
    if (voiceBusy) {
      cancelReservation();
      if (onStation(service)) service.systemControl(service.nowPlaying().session, PlaybackCommand::Stop);
    }
    return service.setVoiceUse(assistant, capsule);
  });
}
void ownerExited(OwnerId owner) {
  if (!owner) return;
  dispatch([&](PlaybackService& service) {
    if (owner == service.owner() && !onStation(service)) {
      service.ownerExited(owner);
      detachedOwner = owner;
    } else {
      catalog.invalidate(owner);
      catalog.collect();
    }
    return Result::Ok;
  });
}
void revokeOwner(OwnerId owner) {
  if (!owner) return;
  dispatch([&](PlaybackService& service) {
    catalog.invalidate(owner);  // fail closed first; records live until release has closed the decoder
    if (!onStation(service)) service.revoke(owner, service.nowPlaying().session);
    catalog.collect();
    if (owner == savedBy) {
      bobo::storage::remove(bookmark);
      savedBy = 0;
    }
    return Result::Ok;
  });
}
Result revokeLocal(OwnerId owner, MediaRef ref) {
  return dispatch([&](PlaybackService& service) {
    auto* g = catalog.find(ref);
    if (!owner || !ref) return Result::Invalid;
    if (!g) return Result::NotFound;
    if (g->owner != owner) return Result::Denied;
    g->owner = 0;
    if (service.owner() == owner && service.queued(ref)) service.revoke(owner, service.nowPlaying().session);
    catalog.collect();
    if (owner == savedBy) {
      bobo::storage::remove(bookmark);
      savedBy = 0;
    }
    return Result::Ok;
  });
}
bool backgroundVolumeKey(int deltaPercent) { return backgroundVolumeKey(backgroundSession(), deltaPercent); }
bool backgroundVolumeKey(PlaybackId expected, int deltaPercent) {
  if (!expected || !deltaPercent) return false;
  return dispatch([&](PlaybackService& service) {
           const auto now = service.nowPlaying();
           if (now.session != expected || !service.detached() || now.phase != PlaybackPhase::Playing)
             return Result::NotReady;
           voice::setSpeakerVolume(int(voice::outputVolume()) + std::clamp(deltaPercent, -100, 100));
           return Result::Ok;
         }) == Result::Ok;
}
Result saveForSleep() {
  return dispatch([](PlaybackService& service) {
    cancelReservation();  // also fences a blocked resolver or TLS worker; no durable live URL
    if (onStation(service)) return service.systemControl(service.nowPlaying().session, PlaybackCommand::Stop);
    auto* g = catalog.find(service.currentRef());
    if (!g) return Result::Ok;
    const auto r = service.systemControl(service.nowPlaying().session, PlaybackCommand::Pause);
    if (r != Result::Ok) return r;
    Saved s{magic, service.parkedPositionMs(), g->stamp, g->anchor, {}};
    memcpy(s.path, g->path(), strlen(g->path()) + 1);
    if (!bobo::storage::ensureDirectoryExists(sdpaths::kDataDir)) return Result::Io;
    auto f = bobo::storage::open(scratch, O_WRONLY | O_CREAT | O_TRUNC);
    if (!f || f.write(&s, sizeof(s)) != sizeof(s) || !f.close() || !bobo::storage::replaceFile(scratch, bookmark))
      return Result::Io;
    savedBy = g->owner;
    return Result::Ok;
  });
}
Result sleepPosition(OwnerId owner, MediaRef ref, uint32_t& ms) {
  ms = 0;
  return dispatch([&](PlaybackService&) {
    auto* g = catalog.find(ref);
    if (!g || !owner || g->owner != owner) return Result::Denied;
    Saved s{};
    if (!load(s) || !(s.stamp == g->stamp) || strcmp(s.path, g->path())) return Result::NotFound;
    bobo::storage::File f;
    const auto r = catalog.openChecked(*g, f);
    if (r != Result::Ok) return r;
    g->anchor = s.anchor;
    ms = s.ms;
    savedBy = owner;
    return Result::Ok;
  });
}
}  // namespace bobo::audio::playback

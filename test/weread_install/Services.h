#pragma once
#include <ArduinoJson.h>
#include <PersistableStore.h>
#include <SdPaths.h>
#include <atomic>

// No network or tasks. The lifecycle sees a worker still unwinding until the test releases it.
namespace fake { inline bool busy = false; inline bool streamer = false, scanning = false, localCovers = false;
inline unsigned active = 0, queued = 0, reserved = 0, pending = 0, cancelled = 0, stops = 0, downloads = 0; }
namespace WeReadDownloads { inline void cancelAll() { ++fake::downloads; } }
namespace WeReadStreamer { inline void stop(bool force) { if (force) ++fake::stops; } inline bool workerRunning() { return fake::streamer; } }
struct WeReadBackground {
  enum class Job { LocalCovers, ReadingSync };
  static WeReadBackground& instance() { static WeReadBackground w; return w; }
  bool busy() const { return fake::busy; }
  Job activeJob() const { return fake::localCovers ? Job::LocalCovers : Job::ReadingSync; }
  void cancelNetwork() { ++fake::cancelled; }
};
struct WeReadJobRunner {
  struct Jobs { unsigned active = 0, queued = 0, reserved = 0; };
  static Jobs diagnostics() { return {fake::active, fake::queued, fake::reserved}; }
};
namespace WeReadReadingSync { inline bool discardForUninstall() { if (fake::scanning) return false; fake::pending = 0; return true; } }
class CrossPointSettings : public PersistableStore<CrossPointSettings> {
 public:
  enum { WEREAD_NETWORK_ONLINE = 1, WEREAD_SYNC_SCOPE_ALL = 1 };
  char wereadLegacyKey[64]{};
  int wereadKeyMove = 0, wereadKeyRetryAt = 0, wereadAutoSync = 1, wereadNetworkMode = 1, wereadSyncScope = 1;
  std::atomic<bool> wereadReadingTimeSync{false};
  static const char* getFilePath() { return sdpaths::kSettingsFile; }
};
#define SETTINGS CrossPointSettings::getInstance()

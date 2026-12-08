#include "KOReaderSync.h"
#include "apps/WeReadInstall.h"
#include "reading/WeReadBookPath.h"

#include <Epub.h>
#include <FsHelpers.h>
#include <HalMemory.h>
#include <bobo/storage.h>
#include <KOReaderCredentialStore.h>
#include <KOReaderDocumentId.h>
#include <Logging.h>
#include <Memory.h>
#include <ProgressMapper.h>
#include <SdPaths.h>
#include <TrustedTime.h>
#include <WeReadStore.h>
#include <bobo/net_wifi.h>
#include <bobo/os.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <utility>
#include <vector>

#include "KOReaderSyncRules.h"
#include <bobo/net.h>
#include "activities/reader/EpubReaderUtils.h"
#include "activities/reader/WeReadStreamer.h"
#include "ai/PsramTask.h"
#include <bobo/time.h>
namespace kosync {
namespace {

constexpr uint32_t kWorkerStack = 16 * 1024;    // PSRAM, allocated once
constexpr uint32_t kInternalStack = 12 * 1024;  // fallback without PSRAM
// Free internal RAM a request needs (Wi-Fi buffers and lwIP stay internal;
// TLS moves to PSRAM when it runs short, see network/TlsMemory). Automatic
// syncs leave the reader a wider margin.
constexpr size_t kAutoMinFree = 64 * 1024;
constexpr size_t kManualMinFree = 40 * 1024;
constexpr size_t kMinBlock = 16 * 1024;
constexpr uint32_t kFlushMs = 30000;
constexpr uint32_t kPullRetryMs = 60000;
constexpr uint8_t kPullTries = 3;
constexpr uint32_t kPushSpacingMs = 30000;
constexpr uint32_t kPushRetryMs = 120000;
constexpr uint32_t kPushChapterMs = 60000;
constexpr uint32_t kPushIntervalMs = 5 * 60000;
constexpr int kPushPages = 20;
constexpr uint32_t kStreamerWaitMs = 10000;
constexpr uint32_t kWifiWaitMs = 15000;
constexpr size_t kMaxQueue = 6;
constexpr const char* kCacheRoot = sdpaths::kDataDir;
constexpr const char* kLastPath = sdpaths::kKosyncLastFile;
constexpr uint32_t kRecordMagic = 0x314B534Bu;
constexpr uint32_t kLastMagic = 0x314C534Bu;

// --- Per-book record: <cache>/kosync.bin -------------------------------------
struct Record {
  uint32_t magic = kRecordMagic;
  uint32_t seq = 0;  // local moves ever made
  int32_t spine = -1;
  uint32_t offset = 0;
  float chapterFraction = 0.0f;
  float percent = 0.0f;
  uint32_t localChangedAt = 0;  // trusted epoch of the newest unsent move; 0 unknown
  uint32_t seenTimestamp = 0;   // the cloud record as last reconciled here
  uint32_t seenHash = 0;
  uint32_t pushedAt = 0;
  uint8_t hasOffset = 0;
  uint8_t localPending = 0;  // a move the cloud has not got
  uint8_t method = 0;        // DocumentMatchMethod the seen state belongs to
  uint8_t reserved = 0;
  uint32_t check = 0;
};

struct LastFile {
  uint32_t magic = kLastMagic;
  LastSync last;
  uint32_t check = 0;
};

template <typename T>
uint32_t checksum(const T& value) {
  const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < offsetof(T, check); ++i) h = (h ^ bytes[i]) * 16777619u;
  return h;
}

std::mutex fileMutex;  // record and status files (worker and main task)

std::string recordPath(const std::string& cachePath) { return cachePath + "/kosync.bin"; }

bool readRecord(const std::string& cachePath, Record& out) {
  const std::string path = recordPath(cachePath);
  std::lock_guard<std::mutex> lock(fileMutex);
  if (!bobo::storage::exists(path.c_str())) return false;
  bobo::storage::File f;
  if (!bobo::storage::openFileForRead("KOS", path, f)) return false;
  Record r;
  if (f.read(&r, sizeof(r)) != static_cast<int>(sizeof(r)) || r.magic != kRecordMagic || r.check != checksum(r)) {
    LOG_ERR("KOS", "Ignoring a damaged sync record: %s", path.c_str());
    return false;
  }
  out = r;
  return true;
}

bool writeRecord(const std::string& cachePath, Record r) {
  r.magic = kRecordMagic;
  r.check = checksum(r);
  const std::string path = recordPath(cachePath);
  const std::string tmp = path + ".tmp";
  std::lock_guard<std::mutex> lock(fileMutex);
  {
    bobo::storage::File f;
    if (!bobo::storage::openFileForWrite("KOS", tmp, f) || f.write(&r, sizeof(r)) != sizeof(r)) {
      LOG_ERR("KOS", "Cannot write %s", tmp.c_str());
      return false;
    }
    f.flush();
  }
  return bobo::storage::replaceFile(tmp.c_str(), path.c_str());
}

// --- State shared by the main task, the render task and the worker ----------
std::mutex mtx;

struct Fetched {
  bool ready = false;
  Result result = Result::Ok;
  KOReaderProgress remote;
  bool mapped = false;
  Position at;
  int chapter = 0;
};

struct OpenBook {
  bool open = false;
  uint32_t gen = 0;
  std::string path;
  std::string cachePath;
  Record record;
  bool hasLocalProgress = false;
  bool fresh = false;  // never reconciled with the cloud
  bool ready = false;  // the baseline page is in
  bool rebaseline = false;
  bool moved = false;  // a page turned since the book opened
  Position current;
  bool dirty = false;
  bool flushSoon = false;
  uint32_t lastFlushMs = 0;
  bool pullDone = false;
  bool pullQueued = false;
  uint8_t pullTries = 0;
  uint32_t pullAt = 0;
  Fetched fetched;
  bool pushQueued = false;
  bool pushFailed = false;
  bool urgent = false;
  bool chapterChanged = false;
  int pagesSincePush = 0;
  uint32_t firstUnsentMs = 0;
  uint32_t lastPushMs = 0;
  bool offerOut = false;
  uint32_t offeredTimestamp = 0;
  uint32_t offeredHash = 0;
};
OpenBook book;
uint32_t generation = 0;
bool authBlocked = false;  // automatic syncs stop after a rejected login
LastSync last;
bool lastLoaded = false;

enum class JobType : uint8_t { Pull, Push, Compare, ManualPush, Auth, Register };

struct Job {
  JobType type = JobType::Pull;
  uint32_t id = 0;  // open-book generation, or manual request id
  std::string path;
  std::string cachePath;
  bool hasLocal = false;
  Position local;
  uint32_t seq = 0;
  uint32_t seenTimestamp = 0;
  uint32_t seenHash = 0;
  KOReaderAccount account;
  DocumentMatchMethod method = DocumentMatchMethod::FILENAME;
  bool manual = false;  // a screen waits for the report
  bool serial = false;  // print the outcome on the console
};

struct Outcome {
  Result result = Result::Ok;
  int http = 0;
  std::string document;
  bool hasLocal = false;
  Position local;
  int localChapter = 0;
  bool hasRemote = false;
  KOReaderProgress remote;
  bool mapped = false;
  Position remoteAt;
  int remoteChapter = 0;
  std::string xpath;
  bool reconciled = false;  // the cloud now holds this device's position
  uint32_t seenTimestamp = 0;
  uint32_t seenHash = 0;
};

std::vector<Job> queue;
bool running = false;
voice::PsramTask psramStack{kWorkerStack};
uint32_t nextRequestId = 1;
uint32_t manualId = 0;
Report manualReport;

Result fromClient(const KOReaderSyncClient::Error e) {
  switch (e) {
    case KOReaderSyncClient::OK:
      return Result::Ok;
    case KOReaderSyncClient::NOT_FOUND:
      return Result::NotFound;
    case KOReaderSyncClient::NO_CREDENTIALS:
      return Result::NoCredentials;
    case KOReaderSyncClient::NETWORK_ERROR:
      return Result::Network;
    case KOReaderSyncClient::AUTH_FAILED:
      return Result::AuthFailed;
    case KOReaderSyncClient::LOW_MEMORY:
      return Result::LowMemory;
    case KOReaderSyncClient::USER_EXISTS:
      return Result::UserExists;
    case KOReaderSyncClient::SERVER_ERROR:
    case KOReaderSyncClient::JSON_ERROR:
      break;
  }
  return Result::Server;
}

Kind kindOf(const JobType t) {
  switch (t) {
    case JobType::Pull:
      return Kind::Pull;
    case JobType::Push:
    case JobType::ManualPush:
      return Kind::Push;
    case JobType::Compare:
      return Kind::Compare;
    case JobType::Auth:
      return Kind::Auth;
    case JobType::Register:
      return Kind::Register;
  }
  return Kind::None;
}

uint32_t epochNow() { return static_cast<uint32_t>(trustedtime::trustedNow()); }

std::string cachePathFor(const std::string& path) {
  auto epub = makeUniqueNoThrow<Epub>(path, kCacheRoot);
  return epub ? epub->getCachePath() : std::string();
}

std::string documentId(const Job& job) {
  return job.method == DocumentMatchMethod::BINARY ? KOReaderDocumentId::calculate(job.path)
                                                   : KOReaderDocumentId::calculateFromFilename(job.path);
}

// The book's spine and contents from its cache, without building anything.
std::unique_ptr<Epub> loadEpub(const std::string& path) {
  auto epub = makeUniqueNoThrow<Epub>(path, kCacheRoot);
  if (!epub) {
    LOG_ERR("KOS", "OOM: Epub");
    return nullptr;
  }
  if (!epub->load(false, true)) {
    LOG_INF("KOS", "No book cache for %s (open it once)", path.c_str());
    return nullptr;
  }
  return epub;
}

int chapterOf(const Epub& epub, const int spine) {
  const int toc = epub.getTocIndexForSpineIndex(spine);
  return toc >= 0 ? toc + 1 : spine + 1;
}

// The position progress.bin holds (as the reader saves it).
bool localFromProgressFile(const std::string& cachePath, const Epub& epub, Position& out) {
  bobo::storage::File f;
  const std::string path = cachePath + "/progress.bin";
  ProgressFile::recover(cachePath);
  if (!bobo::storage::exists(path.c_str()) || !bobo::storage::openFileForRead("KOS", path, f)) return false;
  uint8_t data[10];
  const int n = f.read(data, sizeof(data));
  if (n != 4 && n != 6 && n != 10) return false;
  out = Position{};
  out.spine = std::clamp(data[0] | (data[1] << 8), 0, std::max(0, epub.getSpineItemsCount() - 1));
  const int page = data[2] | (data[3] << 8);
  const int count = n >= 6 ? (data[4] | (data[5] << 8)) : 0;
  if (n == 10) {
    out.offset = static_cast<uint32_t>(data[6]) | (static_cast<uint32_t>(data[7]) << 8) |
                 (static_cast<uint32_t>(data[8]) << 16) | (static_cast<uint32_t>(data[9]) << 24);
  }
  out.chapterFraction = count > 0 && page != 0xFFFF ? std::clamp(static_cast<float>(page) / count, 0.0f, 1.0f) : 0.0f;
  out.percent = std::clamp(epub.calculateProgress(out.spine, out.chapterFraction), 0.0f, 1.0f);
  return true;
}

// Places the fetched record in the book (after the TLS session is closed).
void mapRemote(const std::string& path, Outcome& out) {
  auto epub = loadEpub(path);
  if (!epub) return;
  MappedPosition m;
  if (!ProgressMapper::fromXPath(*epub, out.remote.progress, out.remote.percentage, m)) return;
  out.mapped = true;
  out.remoteAt.spine = m.spine;
  out.remoteAt.offset = m.visibleOffset;
  out.remoteAt.chapterFraction = m.chapterFraction;
  out.remoteAt.percent = out.remote.percentage;
  // Only the percentage placed it: the same share of the item's text, so a
  // closed book's progress.bin can hold it too.
  if (!m.visibleOffset && m.chapterFraction > 0.0f) {
    const size_t chars = ProgressMapper::visibleChars(*epub, m.spine);
    if (chars > 0) out.remoteAt.offset = static_cast<uint32_t>(static_cast<float>(chars) * m.chapterFraction);
  }
  out.remoteChapter = chapterOf(*epub, m.spine);
}

// The XPointer for `local`; the item start when the book cache is missing.
std::string xpathFor(const std::string& path, const Position& local, Outcome& out) {
  auto epub = loadEpub(path);
  if (epub) out.localChapter = chapterOf(*epub, local.spine);
  std::string xpath = epub ? ProgressMapper::toXPath(*epub, local.spine, local.offset, local.chapterFraction) : "";
  if (xpath.empty()) xpath = "/body/DocFragment[" + std::to_string(std::max(0, local.spine) + 1) + "]/body";
  return xpath;
}

void runPull(const Job& job, Outcome& out) {
  {
    KOReaderSyncClient client(job.account);
    out.result = fromClient(client.getProgress(out.document, out.remote));
    out.http = client.lastHttpCode();
  }
  out.hasRemote = out.result == Result::Ok;
  if (out.hasRemote) mapRemote(job.path, out);
}

// Automatic upload: GET first, PUT only when the cloud has not moved since it
// was reconciled here (both on one connection).
void runPush(const Job& job, Outcome& out) {
  out.hasLocal = true;
  out.local = job.local;
  out.xpath = xpathFor(job.path, job.local, out);
  const float pct = uploadPercentage(job.local.percent);
  const uint32_t ours = recordHash(out.xpath, pct);
  {
    KOReaderSyncClient client(job.account);
    KOReaderProgress remote;
    const auto got = client.getProgress(out.document, remote);
    out.http = client.lastHttpCode();
    if (got == KOReaderSyncClient::OK) {
      const uint32_t theirs = recordHash(remote.progress, remote.percentage);
      const bool same = theirs == ours || std::fabs(remote.percentage - pct) <= 0.002f;
      const bool moved = cloudMoved(job.seenTimestamp, job.seenHash, remote.timestamp, theirs);
      if (same) {
        out.reconciled = true;
        out.seenTimestamp = remote.timestamp;
        out.seenHash = theirs;
        out.result = Result::Ok;
        return;
      }
      if (!uploadSafe(true, moved, same)) {
        out.result = Result::CloudChanged;
        out.hasRemote = true;
        out.remote = std::move(remote);
      }
    } else if (got != KOReaderSyncClient::NOT_FOUND) {
      out.result = fromClient(got);
      return;
    }
    if (out.result == Result::Ok) {
      KOReaderProgress mine;
      mine.document = out.document;
      mine.progress = out.xpath;
      mine.percentage = pct;
      uint32_t timestamp = 0;
      out.result = fromClient(client.updateProgress(mine, &timestamp));
      out.http = client.lastHttpCode();
      if (out.result == Result::Ok) {
        out.reconciled = true;
        out.seenTimestamp = timestamp;
        out.seenHash = ours;
      }
    }
  }
  if (out.result == Result::CloudChanged) mapRemote(job.path, out);
}

void runCompare(const Job& job, Outcome& out) {
  {
    auto epub = loadEpub(job.path);
    if (job.hasLocal) {
      out.hasLocal = true;
      out.local = job.local;
    } else if (epub) {
      out.hasLocal = localFromProgressFile(job.cachePath, *epub, out.local);
    }
    if (epub && out.hasLocal) out.localChapter = chapterOf(*epub, out.local.spine);
  }
  runPull(job, out);
}

// 上传本机进度: what this device has, whatever the cloud holds.
void runManualPush(const Job& job, Outcome& out) {
  {
    auto epub = loadEpub(job.path);
    if (job.hasLocal) {
      out.hasLocal = true;
      out.local = job.local;
    } else if (epub) {
      out.hasLocal = localFromProgressFile(job.cachePath, *epub, out.local);
    }
  }
  if (!out.hasLocal) {
    out.result = Result::NoDocument;
    return;
  }
  out.xpath = xpathFor(job.path, out.local, out);
  KOReaderProgress mine;
  mine.document = out.document;
  mine.progress = out.xpath;
  mine.percentage = uploadPercentage(out.local.percent);
  KOReaderSyncClient client(job.account);
  uint32_t timestamp = 0;
  out.result = fromClient(client.updateProgress(mine, &timestamp));
  out.http = client.lastHttpCode();
  if (out.result == Result::Ok) {
    out.reconciled = true;
    out.seenTimestamp = timestamp;
    out.seenHash = recordHash(mine.progress, mine.percentage);
  }
}

// The cloud now holds what this device uploaded (or the same place).
void noteReconciled(const Job& job, const Outcome& out) {
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (book.open && book.path == job.path) {
      Record& r = book.record;
      r.seenTimestamp = out.seenTimestamp;
      r.seenHash = out.seenHash;
      r.pushedAt = epochNow();
      r.method = static_cast<uint8_t>(job.method);
      // Pages turned while it was in flight stay unsent.
      if (r.seq == job.seq) {
        r.localPending = 0;
        book.firstUnsentMs = 0;
      }
      // A record fetched before this upload is stale now.
      if (job.manual) {
        book.fetched = Fetched{};
        book.pullDone = true;
      }
      book.fresh = false;
      book.dirty = true;
      return;
    }
  }
  Record r;
  if (!readRecord(job.cachePath, r)) {
    r = Record{};
    r.spine = out.local.spine;
    r.hasOffset = out.local.offset.has_value();
    r.offset = out.local.offset.value_or(0);
    r.chapterFraction = out.local.chapterFraction;
    r.percent = out.local.percent;
  }
  r.seenTimestamp = out.seenTimestamp;
  r.seenHash = out.seenHash;
  r.pushedAt = epochNow();
  r.method = static_cast<uint8_t>(job.method);
  if (job.type == JobType::ManualPush || r.seq == job.seq) r.localPending = 0;
  writeRecord(job.cachePath, r);
}

void saveLast(const Job& job, const Outcome& out) {
  LastFile file;
  file.last.kind = kindOf(job.type);
  file.last.result = out.result;
  file.last.http = static_cast<int16_t>(std::clamp(out.http, -1, 999));
  file.last.at = epochNow();
  const size_t slash = job.path.rfind('/');
  const std::string name = slash == std::string::npos ? job.path : job.path.substr(slash + 1);
  size_t n = std::min(name.size(), sizeof(file.last.book) - 1);
  while (n > 0 && n < name.size() && (static_cast<uint8_t>(name[n]) & 0xC0) == 0x80) --n;  // whole UTF-8 characters
  memcpy(file.last.book, name.data(), n);
  {
    std::lock_guard<std::mutex> lock(mtx);
    last = file.last;
    lastLoaded = true;
  }
  file.check = checksum(file);
  std::lock_guard<std::mutex> lock(fileMutex);
  bobo::storage::File f;
  if (bobo::storage::openFileForWrite("KOS", kLastPath, f)) f.write(&file, sizeof(file));
}

void printOutcome(const Job& job, const Outcome& out) {
  logSerial.printf("KOSYNC_DOC:%s method=%s path=%s\n", out.document.c_str(),
                   job.method == DocumentMatchMethod::BINARY ? "binary" : "filename", job.path.c_str());
  if (out.hasLocal)
    logSerial.printf("KOSYNC_LOCAL:spine=%d offset=%ld chapter=%d fraction=%.3f pct=%.4f\n", out.local.spine,
                     out.local.offset ? static_cast<long>(*out.local.offset) : -1L, out.localChapter,
                     static_cast<double>(out.local.chapterFraction), static_cast<double>(out.local.percent));
  if (!out.xpath.empty()) logSerial.printf("KOSYNC_XPATH:%s\n", out.xpath.c_str());
  if (out.hasRemote)
    logSerial.printf("KOSYNC_REMOTE:pct=%.4f ts=%u device=%s id=%s xpath=%s\n",
                     static_cast<double>(out.remote.percentage), static_cast<unsigned>(out.remote.timestamp),
                     out.remote.device.c_str(), out.remote.deviceId.c_str(), out.remote.progress.c_str());
  if (out.mapped)
    logSerial.printf("KOSYNC_MAPPED:spine=%d offset=%ld chapter=%d fraction=%.3f\n", out.remoteAt.spine,
                     out.remoteAt.offset ? static_cast<long>(*out.remoteAt.offset) : -1L, out.remoteChapter,
                     static_cast<double>(out.remoteAt.chapterFraction));
  logSerial.printf("KOSYNC_RESULT:%s http=%d\n", resultName(out.result), out.http);
}

void deliver(const Job& job, Outcome& out) {
  if (out.reconciled) noteReconciled(job, out);
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (out.result == Result::AuthFailed) authBlocked = true;
    const bool forOpen = book.open && book.path == job.path && job.id == book.gen;
    if (forOpen && job.type == JobType::Pull) {
      book.pullQueued = false;
      book.fetched = {true, out.result, out.remote, out.mapped, out.remoteAt, out.remoteChapter};
    } else if (forOpen && job.type == JobType::Push) {
      book.pushQueued = false;
      // Held back over a newer cloud position is not a failure to back off from.
      book.pushFailed = out.result != Result::Ok && out.result != Result::CloudChanged;
      // Held back over a newer cloud position: decided like the open check.
      if (out.result == Result::CloudChanged)
        book.fetched = {true, Result::Ok, out.remote, out.mapped, out.remoteAt, out.remoteChapter};
    }
    if (job.manual && job.id == manualId) {
      Report& r = manualReport;
      r.result = out.result;
      r.http = out.http;
      r.document = out.document;
      r.hasLocal = out.hasLocal;
      r.local = out.local;
      r.localChapter = out.localChapter;
      r.hasRemote = out.hasRemote;
      r.remote = out.remote;
      r.remoteMapped = out.mapped;
      r.remoteAt = out.remoteAt;
      r.remoteChapter = out.remoteChapter;
      r.done = true;
    }
  }
  // 上次同步 is about books, not account checks.
  if (job.type != JobType::Auth && job.type != JobType::Register) saveLast(job, out);
  if (job.serial) printOutcome(job, out);
  LOG_INF("KOS", "%s %s: %s (http %d)", job.type == JobType::Pull ? "pull" : "sync", out.document.c_str(),
          resultName(out.result), out.http);
}

void runJob(const Job& job) {
  Outcome out;
  const bool automatic = job.type == JobType::Pull || job.type == JobType::Push;
  // The radio for this sync: brought up when it is down, let go after it.
  bobo::net::Lease wifi;
  if (!wifi.wait(kWifiWaitMs)) {
    out.result = Result::NoWifi;
  } else {
    bobo::net::Transfer transfer;
    for (const uint32_t began = bobo::time::millis(); WeReadStreamer::networkBusy() && bobo::time::millis() - began < kStreamerWaitMs;)
      bobo::os::sleep_ms(100);
    const auto heap = HalMemory::getInternalHeap();
    if (heap.freeBytes < (automatic ? kAutoMinFree : kManualMinFree) || heap.largestBlockBytes < kMinBlock) {
      LOG_INF("KOS", "Deferred: %u free, %u block", static_cast<unsigned>(heap.freeBytes),
              static_cast<unsigned>(heap.largestBlockBytes));
      out.result = Result::LowMemory;
    } else if (job.type == JobType::Auth || job.type == JobType::Register) {
      KOReaderSyncClient client(job.account);
      out.result =
          fromClient(job.type == JobType::Auth ? client.authenticate() : client.createUser());
      out.http = client.lastHttpCode();
    } else {
      out.document = documentId(job);
      if (out.document.empty()) {
        out.result = Result::NoDocument;
      } else if (job.type == JobType::Pull) {
        runPull(job, out);
      } else if (job.type == JobType::Push) {
        runPush(job, out);
      } else if (job.type == JobType::Compare) {
        runCompare(job, out);
      } else {
        runManualPush(job, out);
      }
    }
  }
  deliver(job, out);
}

void workerLoop() {
  for (;;) {
    Job job;
    {
      std::lock_guard<std::mutex> lock(mtx);
      if (queue.empty()) {
        running = false;
        return;
      }
      job = std::move(queue.front());
      queue.erase(queue.begin());
    }
    runJob(job);
  }
}

void psramWorker(void*) {
  workerLoop();
  voice::PsramTask::finish();
}

void internalWorker(void*) {
  workerLoop();
  bobo::os::task_exit();
}

void enqueue(Job&& job) {
  std::lock_guard<std::mutex> lock(mtx);
  // A newer request of the same kind replaces one still waiting.
  queue.erase(std::remove_if(queue.begin(), queue.end(),
                             [&job](const Job& q) {
                               if (job.manual) return q.manual;
                               return !q.manual && !q.serial && q.type == job.type && q.path == job.path;
                             }),
              queue.end());
  if (queue.size() >= kMaxQueue) queue.erase(queue.begin());
  if (queue.capacity() < kMaxQueue) queue.reserve(kMaxQueue);
  queue.push_back(std::move(job));
}

bool kick() {
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (running) return true;
    if (queue.empty()) return false;
    running = true;
  }
  if (psramStack.start(psramWorker, "KOSync", nullptr, 1, bobo::os::Core::Background)) return true;
  // No PSRAM for the stack (or the last run still parking): one internal run.
  if (bobo::os::spawn({"KOSync", kInternalStack, 1, bobo::os::Core::Background}, internalWorker, nullptr)) return true;
  LOG_ERR("KOS", "Cannot start the sync worker");
  std::lock_guard<std::mutex> lock(mtx);
  running = false;
  return false;
}

// --- Open book (mtx held) -----------------------------------------------------
Job jobForOpenBook(const JobType type) {
  Job j;
  j.type = type;
  j.id = book.gen;
  j.path = book.path;
  j.cachePath = book.cachePath;
  j.hasLocal = book.current.spine >= 0;
  j.local = book.current;
  j.seq = book.record.seq;
  j.seenTimestamp = book.record.seenTimestamp;
  j.seenHash = book.record.seenHash;
  j.account = KOREADER_STORE.account();
  j.method = KOREADER_STORE.getMatchMethod();
  return j;
}

bool pushDue(const uint32_t now, const bool radioUp) {
  if (book.lastPushMs && now - book.lastPushMs < (book.pushFailed ? kPushRetryMs : kPushSpacingMs)) return false;
  if (book.urgent) return true;
  if (book.chapterChanged && (!book.lastPushMs || now - book.lastPushMs >= kPushChapterMs)) return true;
  // Page and time based pushes ride a radio that is up anyway; they never bring it up.
  return radioUp && (book.pagesSincePush >= kPushPages ||
                     (book.firstUnsentMs && now - book.firstUnsentMs >= kPushIntervalMs));
}

void markSeen(const uint32_t timestamp, const uint32_t hash) {
  book.record.seenTimestamp = timestamp;
  book.record.seenHash = hash;
  book.record.method = static_cast<uint8_t>(KOREADER_STORE.getMatchMethod());
  book.fresh = false;
  book.dirty = true;
}

// The fetched record against the open book.
reading::ProgressOffer decideFetched() {
  const Fetched f = std::move(book.fetched);
  book.fetched = Fetched{};
  switch (f.result) {
    case Result::Ok:
      break;
    case Result::NotFound:
      book.pullDone = true;
      // Nothing in the cloud yet: this device's position goes up.
      if (book.record.localPending || (book.fresh && book.hasLocalProgress)) {
        book.record.localPending = 1;
        book.urgent = true;
        book.dirty = true;
      }
      return {};
    case Result::AuthFailed:
    case Result::NoDocument:
    case Result::NoCredentials:
      book.pullDone = true;
      return {};
    default:
      return {};  // transient: the open check runs again
  }
  book.pullDone = true;
  const uint32_t hash = recordHash(f.remote.progress, f.remote.percentage);
  reading::SyncFacts facts;
  facts.cloudMoved = offerable(f.remote.percentage, !f.remote.progress.empty()) &&
                     (cloudMoved(book.record.seenTimestamp, book.record.seenHash, f.remote.timestamp, hash) ||
                      !book.hasLocalProgress);
  // A book read here before it ever synced moved too, at an unknown time.
  facts.localMoved = book.record.localPending || (book.fresh && book.hasLocalProgress);
  facts.localMovedAt = book.record.localPending ? book.record.localChangedAt : 0;
  facts.cloudUpdatedAt = f.remote.timestamp;
  const Place here{book.current.spine, book.current.offset.has_value(), book.current.offset.value_or(0),
                   book.current.percent};
  const Place there{f.at.spine, f.at.offset.has_value(), f.at.offset.value_or(0), f.remote.percentage};
  facts.samePosition = f.mapped && samePlace(here, there);
  const bool further = f.remote.percentage > book.current.percent + 0.0005f;
  const auto policy = static_cast<Conflict>(KOREADER_STORE.getConflictPolicy());
  const auto action = decideOpen(facts, book.moved, further, policy);
  LOG_INF("KOS", "Open check %s: cloud %.1f%% local %.1f%% moved=%d/%d same=%d action=%u", book.path.c_str(),
          static_cast<double>(f.remote.percentage * 100), static_cast<double>(book.current.percent * 100),
          facts.localMoved, facts.cloudMoved, facts.samePosition, static_cast<unsigned>(action));
  switch (action) {
    case reading::SyncAction::Upload:
      // Decided over this cloud record: the upload's own check must let it pass.
      markSeen(f.remote.timestamp, hash);
      book.record.localPending = 1;
      book.urgent = true;
      return {};
    case reading::SyncAction::Jump:
    case reading::SyncAction::Ask: {
      if (!f.mapped) {
        LOG_INF("KOS", "Cloud position cannot be placed in this book");
        markSeen(f.remote.timestamp, hash);
        return {};
      }
      book.offerOut = true;
      book.offeredTimestamp = f.remote.timestamp;
      book.offeredHash = hash;
      reading::ProgressOffer offer;
      offer.kind = action == reading::SyncAction::Jump ? reading::OfferKind::Jump : reading::OfferKind::Ask;
      offer.target.spine = f.at.spine;
      offer.target.visibleOffset = f.at.offset;
      offer.target.chapterFraction = f.at.chapterFraction;
      offer.chapterNumber = f.chapter;
      offer.percent = static_cast<int>(f.remote.percentage * 100.0f + 0.5f);
      return offer;
    }
    default:
      if (facts.samePosition) book.record.localPending = 0;
      markSeen(f.remote.timestamp, hash);
      return {};
  }
}

bool samePage(const Position& a, const Record& r) {
  if (a.spine != r.spine) return false;
  const uint32_t offset = a.offset.value_or(0);
  if (offset != (r.hasOffset ? r.offset : 0)) return false;
  return offset != 0 || std::fabs(a.chapterFraction - r.chapterFraction) < 0.01f;
}

void storePosition(Record& r, const Position& at) {
  r.spine = at.spine;
  r.hasOffset = at.offset.has_value();
  r.offset = at.offset.value_or(0);
  r.chapterFraction = at.chapterFraction;
  r.percent = at.percent;
}

}  // namespace

const char* resultName(const Result result) {
  switch (result) {
    case Result::Ok:
      return "ok";
    case Result::NotFound:
      return "not-found";
    case Result::NoCredentials:
      return "no-credentials";
    case Result::NoWifi:
      return "no-wifi";
    case Result::Network:
      return "network";
    case Result::AuthFailed:
      return "auth-failed";
    case Result::Server:
      return "server";
    case Result::LowMemory:
      return "low-memory";
    case Result::UserExists:
      return "user-exists";
    case Result::NoDocument:
      return "no-document";
    case Result::CloudChanged:
      return "cloud-changed";
  }
  return "unknown";
}

bool hasCredentials() {
  KOREADER_STORE.ensureLoaded();
  return KOREADER_STORE.hasCredentials();
}

bool autoSyncEnabled() { return hasCredentials() && KOREADER_STORE.getAutoSync(); }

bool localBook(const std::string& path) {
  if (path.empty() || path.rfind(BOBO_SD_DATA_DIR "/", 0) == 0) return false;
  if (!FsHelpers::hasEpubExtension(path) && !FsHelpers::hasPlainTextBookExtension(path)) return false;
  return !reading::isWeReadBookPath(path);
}

void settingsChanged() {
  std::lock_guard<std::mutex> lock(mtx);
  authBlocked = false;
}

LastSync lastSync() {
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (lastLoaded) return last;
  }
  LastFile file;
  bool ok = false;
  {
    std::lock_guard<std::mutex> lock(fileMutex);
    bobo::storage::File f;
    if (bobo::storage::exists(kLastPath) && bobo::storage::openFileForRead("KOS", kLastPath, f))
      ok = f.read(&file, sizeof(file)) == static_cast<int>(sizeof(file)) && file.magic == kLastMagic &&
           file.check == checksum(file);
  }
  std::lock_guard<std::mutex> lock(mtx);
  if (!lastLoaded) {
    last = ok ? file.last : LastSync{};
    last.book[sizeof(last.book) - 1] = 0;
    lastLoaded = true;
  }
  return last;
}

void bookOpened(const std::string& path, const std::string& cachePath, const Position& at,
                const bool hasLocalProgress) {
  Record r;
  const bool had = readRecord(cachePath, r);
  const auto method = static_cast<uint8_t>(KOREADER_STORE.getMatchMethod());
  std::lock_guard<std::mutex> lock(mtx);
  book = OpenBook{};
  book.open = true;
  book.gen = ++generation;
  book.path = path;
  book.cachePath = cachePath;
  book.record = had ? r : Record{};
  // Another document id: what was seen belongs to another server record.
  if (book.record.method != method) {
    book.record.seenTimestamp = 0;
    book.record.seenHash = 0;
    book.record.method = method;
  }
  book.fresh = book.record.seenTimestamp == 0 && book.record.seenHash == 0;
  book.hasLocalProgress = hasLocalProgress;
  book.current = at;
  book.lastFlushMs = bobo::time::millis();
  LOG_INF("KOS", "Open %s pending=%u seq=%u fresh=%d", path.c_str(), book.record.localPending,
          static_cast<unsigned>(book.record.seq), book.fresh);
}

void notePosition(const Position& at) {
  std::lock_guard<std::mutex> lock(mtx);
  if (!book.open) return;
  book.current = at;
  if (!book.ready || book.rebaseline) {
    book.ready = true;
    book.rebaseline = false;
    if (!samePage(at, book.record)) {
      storePosition(book.record, at);
      book.dirty = true;
    }
    return;
  }
  if (samePage(at, book.record)) return;
  if (at.spine != book.record.spine) book.chapterChanged = true;
  storePosition(book.record, at);
  ++book.record.seq;
  book.record.localPending = 1;
  book.record.localChangedAt = epochNow();
  book.moved = true;
  ++book.pagesSincePush;
  if (!book.firstUnsentMs) book.firstUnsentMs = bobo::time::millis();
  book.dirty = true;
}

reading::ProgressOffer poll() {
  // 自动同步 switched off (or the account removed) while the book is open.
  // The pull at open and the pushes at a chapter change may bring the radio up (online mode).
  const bool radioUp = bobo::net::online();
  const bool canSync = (radioUp || bobo::net::backgroundAllowed()) && KOREADER_STORE.getAutoSync() &&
                       KOREADER_STORE.hasCredentials();
  reading::ProgressOffer offer;
  std::vector<Job> jobs;  // empty on almost every pass: no allocation then
  bool flush = false;
  Record flushRecord;
  std::string flushPath;
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (!book.open) return {};
    const uint32_t now = bobo::time::millis();
    if (book.fetched.ready) offer = decideFetched();
    if (!book.pullDone && !book.pullQueued && canSync && !authBlocked && book.pullTries < kPullTries &&
        (book.pullTries == 0 || now - book.pullAt >= kPullRetryMs)) {
      jobs.push_back(jobForOpenBook(JobType::Pull));
      book.pullQueued = true;
      ++book.pullTries;
      book.pullAt = now;
    }
    if (book.record.localPending && !book.pushQueued && !book.pullQueued && !book.offerOut && canSync && !authBlocked &&
        (book.pullDone || book.pullTries >= kPullTries) && pushDue(now, radioUp)) {
      jobs.push_back(jobForOpenBook(JobType::Push));
      book.pushQueued = true;
      book.lastPushMs = now;
      book.urgent = false;
      book.chapterChanged = false;
      book.pagesSincePush = 0;
    }
    if (book.dirty && (book.flushSoon || now - book.lastFlushMs >= kFlushMs)) {
      flush = true;
      flushRecord = book.record;
      flushPath = book.cachePath;
      book.dirty = false;
      book.flushSoon = false;
      book.lastFlushMs = now;
    }
  }
  if (flush) writeRecord(flushPath, flushRecord);
  for (auto& job : jobs) enqueue(std::move(job));
  if (!jobs.empty()) kick();
  return offer;
}

void resolveOffer(const bool jumped) {
  std::lock_guard<std::mutex> lock(mtx);
  if (!book.open || !book.offerOut) return;
  book.offerOut = false;
  markSeen(book.offeredTimestamp, book.offeredHash);
  if (jumped) {
    // The page the jump lands on is the new baseline, not a move.
    book.record.localPending = 0;
    book.rebaseline = true;
    book.firstUnsentMs = 0;
    book.pagesSincePush = 0;
  } else {
    // Staying is a local move: the next upload wins.
    ++book.record.seq;
    book.record.localPending = 1;
    book.record.localChangedAt = epochNow();
    book.moved = true;
    book.urgent = true;
    if (!book.firstUnsentMs) book.firstUnsentMs = bobo::time::millis();
  }
  book.flushSoon = true;
}

void bookClosed() {
  Record flushRecord;
  std::string flushPath;
  std::vector<Job> closing;
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (!book.open) return;
    flushRecord = book.record;
    flushPath = book.cachePath;
    if (book.record.localPending && !authBlocked &&
        (bobo::net::online() || bobo::net::backgroundAllowed()) && KOREADER_STORE.getAutoSync() &&
        KOREADER_STORE.hasCredentials())
      closing.push_back(jobForOpenBook(JobType::Push));
    book.open = false;
    book.fetched = Fetched{};
  }
  writeRecord(flushPath, flushRecord);
  if (!closing.empty()) {
    enqueue(std::move(closing.front()));
    kick();
  }
}

bool bookOpen(const std::string& path) {
  std::lock_guard<std::mutex> lock(mtx);
  return book.open && book.path == path;
}

uint32_t start(const Request request, const std::string& path) {
  if (!hasCredentials()) return 0;
  const bool needsBook = request == Request::Compare || request == Request::Push;
  if (needsBook && path.empty()) return 0;
  Job job;
  job.type = request == Request::Compare ? JobType::Compare
             : request == Request::Push  ? JobType::ManualPush
             : request == Request::Auth  ? JobType::Auth
                                         : JobType::Register;
  job.manual = true;
  job.path = path;
  job.account = KOREADER_STORE.account();
  job.method = KOREADER_STORE.getMatchMethod();
  if (needsBook) job.cachePath = cachePathFor(path);
  {
    std::lock_guard<std::mutex> lock(mtx);
    job.id = nextRequestId++;
    if (needsBook && book.open && book.path == path) {
      job.hasLocal = book.current.spine >= 0;
      job.local = book.current;
      job.seq = book.record.seq;
    }
    manualId = job.id;
    manualReport = Report{};
    manualReport.request = request;
  }
  const uint32_t id = job.id;
  enqueue(std::move(job));
  if (!kick()) {
    std::lock_guard<std::mutex> lock(mtx);
    manualReport.result = Result::LowMemory;
    manualReport.done = true;
  }
  return id;
}

bool report(const uint32_t id, Report& out) {
  std::lock_guard<std::mutex> lock(mtx);
  if (id == 0 || id != manualId || !manualReport.done) return false;
  out = manualReport;
  return true;
}

bool busy() {
  std::lock_guard<std::mutex> lock(mtx);
  return running || !queue.empty();
}

bool useRemote(const std::string& path, const Report& r) {
  if (!r.hasRemote || !r.remoteMapped || r.remoteAt.spine < 0) return false;
  const uint32_t hash = recordHash(r.remote.progress, r.remote.percentage);
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (book.open && book.path == path) {
      markSeen(r.remote.timestamp, hash);
      book.record.localPending = 0;
      book.rebaseline = true;
      book.offerOut = false;
      book.fetched = Fetched{};
      book.pullDone = true;
      book.flushSoon = true;
      return true;
    }
  }
  auto epub = makeUniqueNoThrow<Epub>(path, kCacheRoot);
  if (!epub) return false;
  if (!EpubReaderUtils::saveProgress(*epub, r.remoteAt.spine, 0, 0, r.remoteAt.offset.value_or(0))) return false;
  Record rec;
  if (!readRecord(epub->getCachePath(), rec)) rec = Record{};
  storePosition(rec, r.remoteAt);
  rec.seenTimestamp = r.remote.timestamp;
  rec.seenHash = hash;
  rec.localPending = 0;
  rec.method = static_cast<uint8_t>(KOREADER_STORE.getMatchMethod());
  return writeRecord(epub->getCachePath(), rec);
}

void serialCommand(const char* arg) {
  KOREADER_STORE.ensureLoaded();
  if (strcmp(arg, "STATUS") == 0) {
    const auto& s = KOREADER_STORE;
    static constexpr const char* kPolicy[] = {"ask", "cloud", "local"};
    logSerial.printf("KOSYNC_STATUS:creds=%d auto=%d server=%s user=%s method=%s conflict=%s device=%s id=%s\n",
                     s.hasCredentials(), s.getAutoSync(), s.getBaseUrl().c_str(), s.getUsername().c_str(),
                     s.getMatchMethod() == DocumentMatchMethod::BINARY ? "binary" : "filename",
                     kPolicy[static_cast<uint8_t>(s.getConflictPolicy()) % 3], s.getDeviceName().c_str(),
                     KOReaderCredentialStore::getDeviceId().c_str());
    const LastSync l = lastSync();
    logSerial.printf("KOSYNC_LAST:kind=%u result=%s http=%d at=%u book=%s\n", static_cast<unsigned>(l.kind),
                     resultName(l.result), l.http, static_cast<unsigned>(l.at), l.book);
    std::lock_guard<std::mutex> lock(mtx);
    logSerial.printf("KOSYNC_OPEN:open=%d path=%s pending=%u seq=%u seen=%u/%08x checked=%d moved=%d blocked=%d busy=%d\n",
                     book.open, book.open ? book.path.c_str() : "-", book.record.localPending,
                     static_cast<unsigned>(book.record.seq), static_cast<unsigned>(book.record.seenTimestamp),
                     static_cast<unsigned>(book.record.seenHash), book.pullDone, book.moved, authBlocked,
                     running || !queue.empty());
    return;
  }
  const bool pull = strncmp(arg, "PULL:", 5) == 0;
  const bool push = strncmp(arg, "PUSH:", 5) == 0;
  if (!pull && !push) {
    logSerial.println("ERR:KOSYNC_USAGE STATUS|PULL:<path>|PUSH:<path>");
    return;
  }
  const std::string path = arg + 5;
  if (!KOREADER_STORE.hasCredentials()) {
    logSerial.println("ERR:KOSYNC_NO_CREDENTIALS");
    return;
  }
  if (path.empty() || !bobo::storage::exists(path.c_str())) {
    logSerial.println("ERR:KOSYNC_NO_FILE");
    return;
  }
  bobo::net::noteUserRequest();  // the worker brings the radio up
  Job job;
  job.type = pull ? JobType::Compare : JobType::ManualPush;
  job.serial = true;
  job.path = path;
  job.cachePath = cachePathFor(path);
  job.account = KOREADER_STORE.account();
  job.method = KOREADER_STORE.getMatchMethod();
  {
    std::lock_guard<std::mutex> lock(mtx);
    job.id = nextRequestId++;
    if (book.open && book.path == path) {
      job.hasLocal = book.current.spine >= 0;
      job.local = book.current;
      job.seq = book.record.seq;
    }
  }
  enqueue(std::move(job));
  logSerial.println(kick() ? "OK:KOSYNC_QUEUED" : "ERR:KOSYNC_WORKER");
}

}  // namespace kosync

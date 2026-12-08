// 闪念胶囊 uploads end to end on the host: voice::capsule decides, the planner
// worker runs the job, bobocloud::plannerUpload (extracted verbatim) streams
// the in-memory SD file into a scripted mcp::httpStreamBody.
#include <HalMemory.h>
#include <HalStorage.h>
#include <Logging.h>
#include <NetworkStartup.h>
#include <activities/reader/WeReadStreamer.h>
#include <ai/CapsuleQueue.h>
#include <ai/CapsuleRecorder.h>
#include <ai/VoiceAssistant.h>
#include <mcp/McpHttp.h>
#include <network/BoBoCloud.h>
#include <planner/Planner.h>

#include <algorithm>
#include <cstring>
#include <deque>
#include <new>

// ---- Heap use per thread, counted only inside allocationsIn() windows.
thread_local bool countingAllocations = false;
thread_local unsigned threadAllocations = 0;
void* operator new(size_t size) {
  if (countingAllocations) ++threadAllocations;
  if (void* p = std::malloc(size ? size : 1)) return p;
  std::abort();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
template <typename F>
unsigned allocationsIn(F&& f) {
  const unsigned before = threadAllocations;
  countingAllocations = true;
  f();
  countingAllocations = false;
  return threadAllocations - before;
}

// ---- Device stand-ins.
std::atomic<bool> recording{false}, assistantRunning{false}, streamerBusy{false}, bound{true};
std::atomic<size_t> internalFree{110000}, internalBlock{90000};
HalMemory::HeapStats HalMemory::getInternalHeap() {
  HeapStats stats{};
  stats.freeBytes = internalFree;
  stats.totalBytes = 300000;
  stats.largestBlockBytes = internalBlock;
  return stats;
}
void HalMemory::PsramDeleter::operator()(uint8_t* buffer) const { std::free(buffer); }
HalMemory::PsramBuffer HalMemory::allocatePsram(size_t bytes) {
  return PsramBuffer(static_cast<uint8_t*>(std::malloc(bytes)));
}
bool WeReadStreamer::networkBusy() { return streamerBusy; }
bool voice::VoiceAssistant::running() const { return assistantRunning; }
voice::VoiceAssistant& voice::assistant() {
  static VoiceAssistant instance;
  return instance;
}
bool voice::capsule::busy() { return recording; }  // overrides CapsuleQueue's weak default
bobocloud::Status bobocloud::status() {
  Status status;
  status.bound = bound;
  return status;
}
const char* bobocloud::hardwareId() { return "bobo-0123456789ab"; }

std::atomic<bool> holdRequests{false};
std::atomic<int> requests{0};
int bobocloud::plannerRequest(const char*, const std::string&, const std::string&, JsonDocument&,
                              const std::atomic<bool>* cancelled) {
  ++requests;
  while (holdRequests && !cancelled->load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  return 200;
}

// ---- BoBoCloud internals around the extracted upload functions.
namespace bobocloud {
std::mutex netMutex;
bool bootReported = true;
std::atomic<int> checkins{0};
std::atomic<bool> refreshSucceeds{true};
std::mutex tokenMutex;
std::string token = "synthetic-token";
std::string loadToken() {
  std::lock_guard<std::mutex> lock(tokenMutex);
  return token;
}
bool checkinLocked(const char*) {
  ++checkins;
  if (!refreshSucceeds) return false;
  std::lock_guard<std::mutex> lock(tokenMutex);
  token = "refreshed-token";
  return true;
}
std::string url(const char* path) { return std::string("https://cloud.invalid") + path; }
namespace origin { constexpr bool configured = true; }  // This fixture uploads to its in-memory transport.
#include <UploadFunctions.inc>
}  // namespace bobocloud

// ---- Scripted HTTPS: records every request body exactly as streamed.
struct Attempt {
  std::string url, body;
  std::vector<mcp::HttpHeader> headers;
  size_t contentLength = 0, chunks = 0, largestChunk = 0;
  int timeoutMs = 0;
  bool complete = false;
  std::string header(const char* name) const {
    for (const auto& h : headers)
      if (h.name == name) return h.value;
    return "<missing>";
  }
};
std::mutex serverMutex;
std::vector<Attempt> attempts;
std::deque<int> script;  // replies to complete bodies, in order; -1 drops the connection
std::atomic<int> fallback{200};
std::atomic<int> inFlight{0}, peakInFlight{0};
std::atomic<bool> holdBody{false}, bodyStalled{false};
std::atomic<unsigned> bodyAllocations{0};

bool mcp::httpStreamBody(const char* method, const std::string& url, const std::vector<HttpHeader>& headers,
                         const size_t contentLength, const BodyFn& body, const int timeoutMs, const DataFn& onData,
                         const HeaderFn&, int& status) {
  status = 0;
  assert(!std::strcmp(method, "POST"));
  const int running = ++inFlight;
  int peak = peakInFlight.load();
  while (running > peak && !peakInFlight.compare_exchange_weak(peak, running)) {
  }
  Attempt attempt;
  attempt.url = url;
  attempt.headers = headers;
  attempt.contentLength = contentLength;
  attempt.timeoutMs = timeoutMs;
  attempt.body.reserve(contentLength);
  static thread_local uint8_t buffer[2048];
  size_t sent = 0;
  while (sent < contentLength) {
    const size_t want = std::min(sizeof(buffer), contentLength - sent);
    int n = 0;
    bodyAllocations += allocationsIn([&] { n = body(buffer, want); });
    if (n <= 0 || static_cast<size_t>(n) > want) break;
    attempt.body.append(reinterpret_cast<const char*>(buffer), static_cast<size_t>(n));
    sent += static_cast<size_t>(n);
    attempt.largestChunk = std::max(attempt.largestChunk, static_cast<size_t>(n));
    if (++attempt.chunks == 1 && holdBody) {
      bodyStalled = true;
      while (holdBody) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  attempt.complete = sent == contentLength;
  int reply = -1;
  {
    std::lock_guard<std::mutex> lock(serverMutex);
    if (attempt.complete) {
      reply = fallback;
      if (!script.empty()) {
        reply = script.front();
        script.pop_front();
      }
    }
    attempts.push_back(std::move(attempt));
  }
  --inFlight;
  if (reply < 0) return false;
  status = reply;
  const std::string json =
      reply == 200 ? R"({"id":"cap_1","status":"transcribed","text":"hi"})" : R"({"error":"x","message":"no"})";
  return onData(reinterpret_cast<const uint8_t*>(json.data()), json.size());
}

// ---- Helpers.
using voice::capsule::kDir;
const std::string failedDir = std::string(kDir) + "/failed";

std::string capture(const size_t size) {
  std::string data("BCP1\x80\x3e\x00\x00\x01\x00\x14\x00", 12);
  for (size_t i = data.size(); i < size; ++i) data.push_back(static_cast<char>((i * 31 + 7) & 0xff));
  data.resize(size);
  return data;
}
std::string pathOf(const std::string& name) { return std::string(kDir) + "/" + name; }
void addCapture(const std::string& name, const size_t size = 3000) {
  Storage.ensureDirectoryExists(kDir);
  sd::put(pathOf(name), capture(size));
}
bool onCard(const std::string& path) { return Storage.exists(path.c_str()); }
size_t attemptCount() {
  std::lock_guard<std::mutex> lock(serverMutex);
  return attempts.size();
}
Attempt attemptAt(const size_t i) {
  std::lock_guard<std::mutex> lock(serverMutex);
  return attempts.at(i);
}
size_t logCount(const char* part) {
  std::lock_guard<std::mutex> lock(logMutex);
  return std::count_if(logs.begin(), logs.end(), [part](const auto& line) { return line.find(part) != line.npos; });
}
size_t starts() { return logCount("uploading a capture"); }
void step(const uint32_t ms = 1000) {
  ticks += ms;
  voice::capsule::tick();
}
// Real-time wait for the admitted upload to be handled; simulated time stands still.
void settleUpload() {
  waitFor([] {
    voice::capsule::tick();
    return !voice::capsule::uploading();
  });
}
// Simulated ms until the next upload is admitted (1 s steps).
uint32_t untilStart(const uint32_t limitMs) {
  const uint32_t began = millis();
  while (!voice::capsule::uploading()) {
    assert(millis() - began <= limitMs);
    step();
  }
  return millis() - began;
}
void upload(const uint32_t limitMs = 2000) {
  untilStart(limitMs);
  settleUpload();
}
void noStartFor(const uint32_t ms) {
  const size_t before = starts();
  const uint32_t end = millis() + ms;
  while (static_cast<int32_t>(millis() - end) < 0) step();
  assert(starts() == before && !voice::capsule::uploading());
}
void online() {
  WiFi.autoConnect = true;
  WiFi.currentMode = WIFI_STA;
  WiFi.currentStatus = WL_CONNECTED;
}
void boot() {
  online();
  allowWorker(true);
  ticks = 20000;
  voice::capsule::tick();
}
void finish(const planner::JobPtr& job) {
  waitFor([&] { return job->done.load(); });
}

int main(int argc, char** argv) {
  assert(argc == 2);
  const std::string test = argv[1];

  if (test == "stream") {
    addCapture("1793025000000-4200-0a1b2c3d.bcap", 5000);
    addCapture("8-1-tiny.bcap", 5);
    addCapture("9-1-big.bcap", 600 * 1024);
    addCapture("weird name.bcap", 100);
    boot();
    upload();
    assert(attemptCount() == 1 && !onCard(pathOf("1793025000000-4200-0a1b2c3d.bcap")));
    const Attempt first = attemptAt(0);
    assert(first.complete && first.contentLength == 5000 && first.body == capture(5000));
    assert(first.chunks == 3 && first.largestChunk == 2048 && first.timeoutMs == 45000);
    assert(first.url == "https://cloud.invalid/api/device/v1/planner/capture-audio");
    assert(first.header("Content-Type") == "application/octet-stream");
    assert(first.header("Accept") == "application/json");
    assert(first.header("X-Capture-Id") == "bobo-0123456789ab-1793025000000-4200-0a1b2c3d");
    assert(first.header("X-Capture-Started-At") == "1793025000000");
    assert(first.header("X-Capture-Duration-Ms") == "4200");
    assert(first.header("Authorization") == "Bearer synthetic-token");
    assert(first.header("X-Capture-Ref") == "<missing>" && first.header("X-Capture-Intent") == "<missing>");
    // Out-of-range files are refused before any network; both go to failed/.
    upload();
    upload();
    assert(attemptCount() == 1);
    assert(onCard(failedDir + "/8-1-tiny.bcap") && onCard(failedDir + "/9-1-big.bcap"));
    upload();
    const Attempt odd = attemptAt(1);
    assert(odd.header("X-Capture-Id") == "bobo-0123456789ab-weird_name");
    assert(odd.header("X-Capture-Started-At") == "0" && odd.header("X-Capture-Duration-Ms") == "0");
    assert(voice::capsule::pendingCount() == 0 && bodyAllocations == 0);
    assert(!logged("synthetic-token") && !logged("0a1b2c3d") && !logged("https://") && !logged("0123456789ab"));
  } else if (test == "ref") {
    // Recorded on a capsule's page: the name carries the capsule (CapsuleRecorder.h), sent as X-Capture-Ref
    // on every attempt; the upload id is the plain recording's. A mark without a UUID is just a name.
    const std::string ref = "0f8e7d6c-5b4a-4321-8fed-cba987654321";
    static_assert(voice::capsule::kRefMark == '@' && voice::capsule::kRefLen == 36);
    const std::string name = "1793025000000-4200-0a1b2c3d@" + ref + ".bcap";
    assert(name.size() == 70 && pathOf(name).size() < sizeof(planner::Job::file));
    char parsed[voice::capsule::kRefLen + 1];
    assert(voice::capsule::refOfName(name.c_str(), parsed) && parsed == ref);
    assert(voice::capsule::refOfName(pathOf(name).c_str(), parsed) && parsed == ref);
    assert(!voice::capsule::refOfName("1-1-a.bcap", parsed) && !parsed[0]);
    assert(!voice::capsule::refOfName(("1-1-a@" + ref + ".jpg").c_str(), parsed) && !parsed[0]);
    assert(!voice::capsule::refOfName("1-1-a@0f8e7d6c-5b4a-4321-8fed-cba98765432x.bcap", parsed));
    assert(voice::capsule::isCapsuleRef(ref.c_str()) && !voice::capsule::isCapsuleRef(nullptr));
    assert(!voice::capsule::isCapsuleRef("0f8e7d6c5b4a-4321-8fed-cba987654321-"));
    script = {401, 200};
    addCapture(name, 5000);
    addCapture("2-1-b@not-a-capsule.bcap", 3000);
    boot();
    upload();
    assert(attemptCount() == 2 && !onCard(pathOf(name)));
    for (const size_t i : {0u, 1u}) {
      const Attempt sent = attemptAt(i);
      assert(sent.complete && sent.body == capture(5000));
      assert(sent.header("X-Capture-Ref") == ref);
      assert(sent.header("X-Capture-Id") == "bobo-0123456789ab-1793025000000-4200-0a1b2c3d");
      assert(sent.header("X-Capture-Started-At") == "1793025000000" && sent.header("X-Capture-Duration-Ms") == "4200");
    }
    upload();
    const Attempt plain = attemptAt(2);
    assert(plain.header("X-Capture-Ref") == "<missing>");
    assert(plain.header("X-Capture-Id") == "bobo-0123456789ab-2-1-b_not-a-capsule");
    assert(voice::capsule::pendingCount() == 0 && !logged(ref.c_str()));
  } else if (test == "replay-401") {
    // A refused token is refreshed and the same capture sent again, once.
    script = {401, 200};
    addCapture("1-1-a.bcap", 4500);
    boot();
    upload();
    assert(attemptCount() == 2 && bobocloud::checkins == 1 && !onCard(pathOf("1-1-a.bcap")));
    const Attempt refused = attemptAt(0), replayed = attemptAt(1);
    assert(refused.complete && replayed.complete && replayed.body == capture(4500) && refused.body == replayed.body);
    assert(refused.header("Authorization") == "Bearer synthetic-token");
    assert(replayed.header("Authorization") == "Bearer refreshed-token");
    assert(refused.header("X-Capture-Id") == replayed.header("X-Capture-Id"));

    // A second 401 is final: no third request, uploads pause until a kick.
    script = {401, 401};
    addCapture("2-1-b.bcap");
    voice::capsule::kick();
    upload();
    assert(attemptCount() == 4 && bobocloud::checkins == 2 && onCard(pathOf("2-1-b.bcap")));
    noStartFor(10 * 60 * 1000);
    voice::capsule::kick();
    upload();
    assert(attemptCount() == 5 && !onCard(pathOf("2-1-b.bcap")));

    // Without a fresh token nothing is replayed.
    bobocloud::refreshSucceeds = false;
    script = {401};
    addCapture("3-1-c.bcap");
    voice::capsule::kick();
    upload();
    assert(attemptCount() == 6 && bobocloud::checkins == 3 && onCard(pathOf("3-1-c.bcap")));
    noStartFor(60 * 1000);
  } else if (test == "cancel") {
    addCapture("1-1-a.bcap", 6000);
    holdBody = true;
    boot();
    untilStart(1000);
    waitFor([] { return bodyStalled.load(); });
    voice::capsule::cancelUpload();
    voice::capsule::cancelUpload();  // idempotent
    holdBody = false;
    settleUpload();
    const Attempt stopped = attemptAt(0);
    assert(!stopped.complete && stopped.chunks == 1 && stopped.body.size() == 2048);
    assert(onCard(pathOf("1-1-a.bcap")) && voice::capsule::pendingCount() == 1);
    assert(!logged("uploads paused") && !logged("upload retry"));
    // The recording that cancelled it gets a head start, then the file goes out whole.
    const uint32_t wait = untilStart(10000);
    assert(wait >= 4000 && wait <= 6000);
    settleUpload();
    assert(attemptCount() == 2 && attemptAt(1).complete && !onCard(pathOf("1-1-a.bcap")));
    // Cancelling with nothing running is harmless.
    voice::capsule::cancelUpload();
    step();
    assert(!voice::capsule::uploading());
  } else if (test == "statuses") {
    addCapture("0-1-ok.bcap");
    boot();
    upload();
    assert(!onCard(pathOf("0-1-ok.bcap")));
    // Rejected for good: out of the queue, kept in failed/.
    for (const int status : {400, 413, 415}) {
      const std::string name = std::to_string(status) + "-1-x.bcap";
      script = {status};
      addCapture(name);
      voice::capsule::kick();
      upload(5000);
      assert(!onCard(pathOf(name)) && onCard(failedDir + "/" + name));
    }
    sd::failOpenRead = true;
    addCapture("7-1-unreadable.bcap");
    voice::capsule::kick();
    upload(5000);
    sd::failOpenRead = false;
    assert(onCard(failedDir + "/7-1-unreadable.bcap"));
    // Account problems pause until the next kick.
    for (const int status : {401, 403}) {
      bobocloud::refreshSucceeds = false;
      const std::string name = std::to_string(status) + "-1-auth.bcap";
      script = {status};
      addCapture(name);
      voice::capsule::kick();
      upload(5000);
      assert(onCard(pathOf(name)));
      noStartFor(5 * 60 * 1000);
      voice::capsule::kick();
      upload();
      assert(!onCard(pathOf(name)));
    }
    // Transient failures back off 30 s; the next success resets the backoff.
    for (const int status : {429, 500, 503, 404, -1}) {
      const std::string name = std::to_string(status + 1000) + "-1-retry.bcap";
      script = {status, 200};
      addCapture(name);
      voice::capsule::kick();
      upload(5000);
      assert(onCard(pathOf(name)));
      const uint32_t wait = untilStart(40000);
      assert(wait >= 30000 && wait <= 31000);
      settleUpload();
      assert(!onCard(pathOf(name)));
    }
    // Offline (no network within the worker's 15 s): kept, retried only when a
    // kick or a connection allows Wi-Fi again.
    NetworkStartup::shutdown();
    WiFi.autoConnect = false;
    addCapture("9-1-offline.bcap");
    const size_t before = attemptCount();
    voice::capsule::kick();
    upload(5000);
    assert(attemptCount() == before && onCard(pathOf("9-1-offline.bcap")) && logged("offline=1"));
    noStartFor(60 * 1000);
    WiFi.autoConnect = true;
    voice::capsule::kick();
    upload();
    assert(attemptCount() == before + 1 && !onCard(pathOf("9-1-offline.bcap")));
    assert(voice::capsule::pendingCount() == 0);
  } else if (test == "backoff") {
    fallback = 500;
    addCapture("1-1-a.bcap");
    boot();
    upload();
    for (const uint32_t seconds : {30u, 60u, 120u, 240u, 480u, 960u, 1800u, 1800u}) {
      const uint32_t wait = untilStart(seconds * 1000 + 2000);
      assert(wait >= seconds * 1000 && wait <= seconds * 1000 + 1000);
      settleUpload();
    }
    // Losing Wi-Fi stops attempts, even past the backoff; a new connection retries at once.
    WiFi.currentStatus = WL_DISCONNECTED;
    noStartFor(31 * 60 * 1000);
    WiFi.currentStatus = WL_CONNECTED;
    assert(untilStart(2000) <= 2000);
    settleUpload();
    const uint32_t wait = untilStart(40000);
    assert(wait >= 30000 && wait <= 31000);
    settleUpload();
    assert(attemptCount() == 11 && onCard(pathOf("1-1-a.bcap")) && bobocloud::checkins == 0);
  } else if (test == "single") {
    for (const char* name : {"1-1-a.bcap", "2-1-b.bcap", "3-1-c.bcap"}) addCapture(name);
    holdBody = true;
    boot();
    untilStart(1000);
    waitFor([] { return bodyStalled.load(); });
    for (int i = 0; i < 30; ++i) step();
    assert(inFlight == 1 && voice::capsule::uploading() && starts() == 1);
    // Other planner work queues behind the upload; uploads wait for it in turn.
    holdRequests = true;
    auto page = planner::start("GET", "inbox", {}, "inbox");
    assert(page && !planner::idle());
    holdBody = false;
    settleUpload();
    waitFor([] { return requests == 1; });
    noStartFor(10 * 1000);
    holdRequests = false;
    finish(page);
    upload();
    upload();
    assert(peakInFlight == 1 && attemptCount() == 3 && voice::capsule::pendingCount() == 0);
  } else if (test == "parts") {
    Storage.ensureDirectoryExists(kDir);
    sd::put(pathOf("100-1-old.bcap.part"), "partial");
    sd::put(pathOf("200-1-grow.bcap.part"), "partial");
    addCapture("1-1-a.bcap");
    online();
    allowWorker(true);
    ticks = 5000;
    voice::capsule::tick();
    assert(voice::capsule::pendingCount() == 0 && !voice::capsule::uploading());  // nothing before boot settles
    ticks = 20000;
    voice::capsule::tick();
    assert(voice::capsule::pendingCount() == 1);
    settleUpload();
    assert(attemptCount() == 1 && attemptAt(0).header("X-Capture-Id").find("part") == std::string::npos);
    // A recording still growing, or one that began after boot, is never touched.
    sd::append(pathOf("200-1-grow.bcap.part"), "more");
    sd::put(pathOf("300-1-new.bcap.part"), "x");
    voice::capsule::kick();
    recording = true;
    while (millis() < 20000 + 125000) step();
    assert(onCard(pathOf("100-1-old.bcap.part")));
    recording = false;
    step();
    step();
    assert(!onCard(pathOf("100-1-old.bcap.part")) && logged("removed a stale partial capture"));
    assert(onCard(pathOf("200-1-grow.bcap.part")) && onCard(pathOf("300-1-new.bcap.part")));
    for (int i = 0; i < 400; ++i) step();
    assert(onCard(pathOf("300-1-new.bcap.part")) && attemptCount() == 1 && voice::capsule::pendingCount() == 0);
  } else if (test == "pending") {
    static_assert(voice::capsule::kMaxPending == 50);
    for (const char* name : {"1-1-a.bcap", "2-1-b.bcap", "3-1-c.bcap"}) addCapture(name);
    Storage.ensureDirectoryExists(failedDir.c_str());
    sd::put(failedDir + "/0-1-old.bcap", capture(100));
    bound = false;
    online();
    allowWorker(true);
    ticks = 1000;
    voice::capsule::tick();
    assert(voice::capsule::pendingCount() == 0);
    ticks = 20000;
    voice::capsule::tick();
    assert(voice::capsule::pendingCount() == 3);
    addCapture("4-1-d.bcap");
    voice::capsule::tick();
    assert(voice::capsule::pendingCount() == 3);  // cached until the next kick
    voice::capsule::kick();
    voice::capsule::tick();
    assert(voice::capsule::pendingCount() == 4);
    bound = true;
    for (int left = 3; left >= 0; --left) {
      upload();
      assert(voice::capsule::pendingCount() == left);
    }
    assert(onCard(failedDir + "/0-1-old.bcap") && attemptCount() == 4);
  } else if (test == "gates") {
    addCapture("1-1-a.bcap");
    addCapture("2-1-b.bcap");
    const auto blocked = [](std::atomic<bool>& gate) {
      gate = !gate;
      noStartFor(5000);
      gate = !gate;
    };
    bound = false;
    boot();
    noStartFor(5000);
    bound = true;
    blocked(recording);
    blocked(assistantRunning);
    blocked(streamerBusy);
    internalFree = 40 * 1024;
    noStartFor(5000);
    internalFree = 110000;
    internalBlock = 8 * 1024;
    noStartFor(5000);
    internalBlock = 90000;
    holdRequests = true;
    auto page = planner::start("GET", "today");
    waitFor([] { return requests == 1; });
    noStartFor(5000);
    holdRequests = false;
    finish(page);
    upload();
    assert(attemptCount() == 1);
    // Wi-Fi off: no attempt until a kick, which brings Wi-Fi up for it and back down.
    NetworkStartup::shutdown();
    assert(WiFi.getMode() == WIFI_OFF);
    noStartFor(60 * 1000);
    const int begins = WiFi.begins;
    voice::capsule::kick();
    upload();
    assert(attemptCount() == 2 && WiFi.begins == begins + 1 && WiFi.getMode() == WIFI_OFF);
    assert(voice::capsule::pendingCount() == 0);
  } else if (test == "planner") {
    addCapture("1-1-a.bcap");
    const std::string path = pathOf("1-1-a.bcap");
    online();
    // Strings that do not fit are refused before taking a slot.
    assert(!planner::startUpload(std::string(sizeof(planner::Job::file), 'x').c_str(), "id", 0, 0));
    assert(!planner::startUpload(path.c_str(), std::string(65, 'i').c_str(), 0, 0));
    assert(planner::idle() && logged("invalid upload metadata"));
    // A queued upload cancels at once and never reaches the cloud.
    auto queued = planner::startUpload(path.c_str(), "id-0", 1, 1);
    assert(queued && !planner::idle());
    planner::cancelUpload(queued);
    assert(queued->done && queued->cancelled && queued->status == -1 && planner::idle());
    // An upload is a mutation barrier: GETs on either side are not shared.
    auto before = planner::start("GET", "inbox", {}, "inbox");
    auto job = planner::startUpload(path.c_str(), "id-2", 5, 6);
    auto after = planner::start("GET", "inbox", {}, "inbox");
    assert(before && job && after && before.operator->() != after.operator->());
    auto extra = planner::startUpload("/missing.bcap", "id-3", 0, 0);
    auto extra2 = planner::startUpload("/missing.bcap", "id-4", 0, 0);
    assert(extra && extra2 && !planner::startUpload(path.c_str(), "id-5", 0, 0) && logged("admission busy"));
    allowWorker(true);
    finish(job);
    finish(extra2);
    assert(job->status == 200 && extra->status == bobocloud::kUploadUnreadable && after->done);
    const Attempt sent = attemptAt(0);
    assert(attemptCount() == 1 && sent.header("X-Capture-Id") == "id-2");
    assert(sent.header("X-Capture-Started-At") == "5" && sent.header("X-Capture-Duration-Ms") == "6");
    for (auto* held : {&queued, &before, &job, &after, &extra, &extra2}) held->reset();
    // Cancelling applies to uploads only: accepted actions still finish.
    auto action = planner::start("POST", "items/1", "{}");
    planner::cancelUpload(action);
    finish(action);
    assert(action->ok() && !action->cancelled);
    std::printf("sizeof(planner::Job)=%zu\n", sizeof(planner::Job));
  } else if (test == "noalloc") {
    sd::put("/direct.bcap", capture(5000));  // outside the queue directory
    const std::string path = "/direct.bcap";
    online();
    allowWorker(true);
    auto warm = planner::start("GET", "warm");  // creates the worker
    finish(warm);
    warm.reset();
    planner::JobPtr job;
    assert(allocationsIn([&] { job = planner::startUpload(path.c_str(), "bobo-x-1", 1, 2); }) == 0);
    finish(job);
    assert(job->ok());
    assert(allocationsIn([&] {
             job.reset();
             planner::cancelUpload(job);
             (void)planner::idle();
             (void)voice::capsule::pendingCount();
             (void)voice::capsule::uploading();
           }) == 0);
    // The main-loop path, once the directory is scanned, allocates nothing...
    addCapture("2-1-b.bcap", 5000);
    bound = false;
    ticks = 20000;
    voice::capsule::tick();
    assert(voice::capsule::pendingCount() == 1);
    assert(allocationsIn([] {
             for (int i = 0; i < 500; ++i) step(10);
           }) == 0);
    // ...nor while an upload is in flight; neither do the streamed body chunks.
    holdBody = true;
    bound = true;
    untilStart(2000);
    waitFor([] { return bodyStalled.load(); });
    assert(allocationsIn([] {
             for (int i = 0; i < 500; ++i) step(10);
           }) == 0);
    holdBody = false;
    settleUpload();
    assert(bodyAllocations == 0 && attemptCount() == 2 && voice::capsule::pendingCount() == 0);
  } else {
    assert(false);
  }
  std::fflush(nullptr);
  std::_Exit(0);  // the planner worker intentionally persists
}

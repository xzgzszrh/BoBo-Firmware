// Offline Linux test: only HalStorage is replaced. No network or physical SD device.
#include <HalStorage.h>
#include <SdPaths.h>
#include <SyncJournal.h>
#include "network/ProtectedPaths.h"
#include "sync/SyncSdStore.h"

#include <array>
#include <cassert>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <vector>

#ifdef NDEBUG
#error The host checks require assertions
#endif
namespace {
namespace fs = std::filesystem;
using namespace bobosync;
using Fault = sdhost::Op;
using Bytes = std::vector<uint8_t>;
using Meta = std::array<uint8_t, JournalMetaBytes>;
constexpr char A[] = "12345678-1234-4abc-8def-000000000001";
constexpr char B[] = "12345678-1234-4abc-8def-000000000002";
constexpr size_t Payload = 4 + 8, SlotBytes = Payload + JournalMetaBytes + 4;
static_assert(JournalMetaBytes == 118);
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::string(__func__) + ":" + \
    std::to_string(__LINE__) + ": " #expr); } while (false)

struct Card {
  Card() {
    auto pattern = (fs::temp_directory_path() / "sync-sd-card.XXXXXX").string();
    CHECK(::mkdtemp(pattern.data()));
    sdhost::root = pattern;
    sdhost::mounted = true;
    sdhost::fault = {};
  }
  ~Card() {
    sdhost::mounted = false;
    sdhost::fault = {};
    std::error_code ec;
    fs::remove_all(sdhost::root, ec);
    sdhost::root.clear();
  }
};
fs::path space(const char* owner = A) { return sdhost::local(sdpaths::kSyncDir) / "v1" / owner; }
fs::path slot(int i) { return space() / (i ? "meta1.bin" : "meta0.bin"); }
fs::path queue() { return space() / "queue.bin"; }
Bytes bytes(const fs::path& p) {
  const auto n = fs::file_size(p);
  CHECK(n <= QueueLimit);  // never allocate the oversized sparse-file test case
  Bytes b(n);
  std::ifstream in(p, std::ios::binary);
  CHECK(in && (!n || in.read(reinterpret_cast<char*>(b.data()), b.size())));
  return b;
}
void putBytes(const fs::path& p, const Bytes& b) {
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char*>(b.data()), b.size());
  out.close();
  CHECK(out);
}
Meta pattern(unsigned seed) {
  Meta m;
  for (size_t i = 0; i < m.size(); ++i) m[i] = static_cast<uint8_t>(seed + 13 * i);
  return m;
}
Result open(SdStore& s, Meta& m, const char* owner = A) { return s.open(owner, m.data(), m.size()); }
void commit(SdStore& s, const Meta& m) { CHECK(s.replaceMeta(m.data(), m.size())); }
bool rejected(Result r) { return r != Result::Ok && r != Result::Empty; }
Meta reboot(const char* owner = A) {
  SdStore s;
  Meta m{};
  CHECK(open(s, m, owner) == Result::Ok);
  return m;
}
uint64_t generation(const Bytes& b) {
  CHECK(b.size() == SlotBytes);
  uint64_t g = 0;
  for (int i = 7; i >= 0; --i) g = (g << 8) | b[4 + i];
  return g;
}
void mirrored(const Meta& m, uint64_t gen) {
  const auto a = bytes(slot(0));
  CHECK(a == bytes(slot(1)) && a.size() == SlotBytes);
  CHECK(std::equal(a.begin(), a.begin() + 4, "BSM2"));
  CHECK(generation(a) == gen && std::equal(m.begin(), m.end(), a.begin() + Payload));
}
// Seed a confirmed mirror and ring bytes to detect silent rollback or reset.
void seed() {
  SdStore s;
  Meta m{};
  CHECK(open(s, m) == Result::Empty);
  CHECK(s.writeAt(0, "journal", 7) && s.flush());
  commit(s, pattern(1));
  commit(s, pattern(2));
  mirrored(pattern(2), 2);
}

void protectedPaths() {
  using protectedpaths::isSensitivePath;
  const std::string root = sdpaths::kSyncDir;
  assert(isSensitivePath(root.c_str()));
  assert(isSensitivePath((root + "/").c_str()));
  for (auto file : {"queue.bin", "meta0.bin", "meta1.bin"})
    assert(isSensitivePath((root + "/v1/" + A + "/" + file).c_str()));
  assert(!isSensitivePath((root + "-public/v1/queue.bin").c_str()));
  assert(!isSensitivePath("/sync/v1/queue.bin"));
  assert(!isSensitivePath("/books/sync/meta0.bin"));
}
void accountsAndLayout() {
  Card card;
  SdStore s;
  Meta m{};
  sdhost::mounted = false;
  CHECK(rejected(open(s, m)));
  sdhost::mounted = true;
  for (auto owner : {A, B}) {
    CHECK(open(s, m, owner) == Result::Empty);
    CHECK(fs::file_size(space(owner) / "queue.bin") == 0);
    for (auto f : {"meta0.bin", "meta1.bin"}) CHECK(bytes(space(owner) / f) == Bytes(SlotBytes, 0));
    CHECK(s.writeAt(0, owner + 35, 1) && s.flush());
    commit(s, pattern(owner[35]));
  }
  for (auto owner : {A, B, A, B}) {
    CHECK(open(s, m, owner) == Result::Ok && m == pattern(owner[35]));
    char value = 0;
    CHECK(s.readAt(0, &value, 1) && value == owner[35]);
  }
  CHECK(reboot(A) == pattern(A[35]) && reboot(B) == pattern(B[35]));
}
void exclusiveCreation() {
  {
    Card card;
    fs::create_directories(space());
    Meta m{};
    SdStore s;
    CHECK(rejected(open(s, m)) && fs::is_empty(space()));
    // Simulate the directory appearing after the existence probe; exclusive mkdir must fail.
    sdhost::fault = {Fault::ExistsMiss, space()};
    CHECK(rejected(open(s, m)) && fs::is_empty(space()));
  }
  for (auto name : {"queue.bin", "meta0.bin", "meta1.bin"}) {
    Card card;
    const auto p = space() / name;
    sdhost::fault = {Fault::CreateCollision, p};
    SdStore s;
    Meta m{};
    CHECK(rejected(open(s, m)) && sdhost::fault.hits);
    CHECK(bytes(p) == Bytes({'w','i','n','n','e','r'}));
  }
}
void missingFiles() {
  const std::array<const char*, 3> names{"queue.bin", "meta0.bin", "meta1.bin"};
  for (size_t gone = 0; gone < names.size(); ++gone) {
    Card card;
    seed();
    std::array<Bytes, 3> before{};
    for (size_t i = 0; i < names.size(); ++i) before[i] = bytes(space() / names[i]);
    CHECK(fs::remove(space() / names[gone]));
    for (int boot = 0; boot < 2; ++boot) {
      Meta m{};
      SdStore s;
      CHECK(rejected(open(s, m)) && !fs::exists(space() / names[gone]));
      for (size_t i = 0; i < names.size(); ++i) if (i != gone) CHECK(bytes(space() / names[i]) == before[i]);
    }
  }
}
void corruptMetadata() {
  Card card;
  seed();
  const auto ring = bytes(queue());
  auto damage = [&](int i) {
    auto b = bytes(slot(i));
    b[Payload + 31] ^= 0x10;  // magic, size, generation intact; only payload vs CRC disagrees
    putBytes(slot(i), b);
  };
  for (int i : {0, 1}) {
    damage(i);
    sdhost::fault = {Fault::WriteLimit, slot(i), Payload};
    SdStore s;
    Meta m{};
    CHECK(rejected(open(s, m)) && sdhost::fault.hits);  // failed repair must not authorize a handoff
    sdhost::fault = {};
    CHECK(reboot() == pattern(2));  // not the previous, already superseded commit
    mirrored(pattern(2), 2);
  }
  damage(0);
  damage(1);
  const auto b0 = bytes(slot(0)), b1 = bytes(slot(1));
  for (int boot = 0; boot < 3; ++boot) {
    SdStore s;
    Meta m{};
    CHECK(rejected(open(s, m)));
    CHECK(bytes(slot(0)) == b0 && bytes(slot(1)) == b1 && bytes(queue()) == ring);
  }
}
void ambiguousMirrors() {
  Card card;
  seed();
  const auto good = bytes(slot(0));
  SdStore b;
  Meta m{};
  CHECK(open(b, m, B) == Result::Empty);
  commit(b, pattern(80));
  commit(b, pattern(81));
  const auto different = bytes(space(B) / "meta0.bin");
  putBytes(slot(1), different);  // same generation, different contents, BOTH CRCs valid
  SdStore a;
  CHECK(open(a, m) == Result::Corrupt);
  CHECK(bytes(slot(0)) == good && bytes(slot(1)) == different);
  commit(b, pattern(82));
  commit(b, pattern(83));
  putBytes(slot(1), bytes(space(B) / "meta0.bin"));  // a gap > 1 cannot result from one interrupted publication
  CHECK(open(a, m) == Result::Corrupt && bytes(slot(0)) == good);
}
void readErrors() {
  Card card;
  seed();
  const auto b0 = bytes(slot(0)), b1 = bytes(slot(1)), ring = bytes(queue());
  for (int i : {0, 1}) for (auto fault : {Fault::ReadError, Fault::ShortRead, Fault::ReadClose}) {
    sdhost::fault = {fault, slot(i)};
    SdStore s;
    Meta m{};
    CHECK(rejected(open(s, m)) && sdhost::fault.hits);  // never hide a read failure with another slot
    CHECK(bytes(slot(0)) == b0 && bytes(slot(1)) == b1 && bytes(queue()) == ring);
    sdhost::fault = {};
    CHECK(reboot() == pattern(2));
  }
}
void rotatingSlots() {
  Card card;
  seed();
  for (unsigned seq = 3; seq <= 34; ++seq) {
    {
      SdStore s;
      Meta m{};
      CHECK(open(s, m) == Result::Ok && m == pattern(seq - 1));
      commit(s, pattern(seq));
    }
    mirrored(pattern(seq), seq);
    CHECK(reboot() == pattern(seq));
  }
}
void tornSlot() {
  // A write budget persists across calls: retrying cannot undo the cut. Last case writes everything
  // but close reports failure: the caller doesn't know whether publication reached the medium.
  for (int target : {0, 1}) {
    for (size_t cut : {size_t(0), size_t(1), SlotBytes / 2, SlotBytes - 1, SlotBytes}) {
      Card card;
      seed();  // generation 3 writes slot 0 then 1
      const auto old = bytes(slot(0));
      {
        SdStore s;
        Meta m{};
        CHECK(open(s, m) == Result::Ok && m == pattern(2));
        sdhost::fault = {cut == SlotBytes ? Fault::WriteClose : Fault::WriteLimit, slot(target), cut};
        const Meta next = pattern(3);
        CHECK(!s.replaceMeta(next.data(), next.size()) && sdhost::fault.hits);
        if (cut < SlotBytes) CHECK(sdhost::fault.left == 0);
      }
      sdhost::fault = {};
      if (target == 0) CHECK(bytes(slot(1)) == old);
      if (cut == SlotBytes / 2) CHECK(bytes(slot(target)) != old);
      const auto recovered = reboot();
      CHECK(recovered == pattern(2) || recovered == pattern(3));
      if (target == 1 || cut == SlotBytes) CHECK(recovered == pattern(3));
      mirrored(recovered, recovered == pattern(3) ? 3 : 2);
      CHECK(reboot() == recovered);
      SdStore s;
      Meta m{};
      CHECK(open(s, m) == Result::Ok && m == recovered);
      commit(s, pattern(4));
      CHECK(reboot() == pattern(4));
    }
  }
}
void ringBounds() {
  Card card;
  SdStore s;
  Meta m{};
  CHECK(open(s, m) == Result::Empty);
  commit(s, pattern(1));
  Bytes expected(QueueLimit, 0x35);
  CHECK(s.writeAt(0, expected.data(), expected.size()));
  expected.back() = 0xae;
  CHECK(s.writeAt(QueueLimit - 1, &expected.back(), 1) && s.flush());
  CHECK(bytes(queue()) == expected);
  uint8_t marker[2] = {0xaa, 0xbb};
  for (uint32_t off : {QueueLimit - 1, QueueLimit, UINT32_MAX}) {
    CHECK(!s.writeAt(off, marker, sizeof(marker)));
    CHECK(!s.readAt(off, marker, sizeof(marker)));
    CHECK(bytes(queue()) == expected);
  }
  CHECK(!s.writeAt(1, marker, SIZE_MAX));
  CHECK(bytes(queue()) == expected && reboot() == pattern(1));
}
void oversizedQueue() {
  Card card;
  seed();
  const auto b0 = bytes(slot(0)), b1 = bytes(slot(1));
  for (auto size : {uint64_t(QueueLimit) + 1, (uint64_t(1) << 32) + 7}) {
    fs::resize_file(queue(), size);  // sparse; second has a plausible low word on 32-bit targets
    SdStore s;
    Meta m{};
    CHECK(rejected(open(s, m)));
    CHECK(fs::file_size(queue()) == size && bytes(slot(0)) == b0 && bytes(slot(1)) == b1);
  }
}
void ringIo() {
  Card card;
  seed();
  for (auto fault : {Fault::ShortRead, Fault::ReadError, Fault::ReadClose, Fault::WriteClose}) {
    SdStore s;
    Meta m{};
    CHECK(open(s, m) == Result::Ok);
    sdhost::fault = {fault, queue()};
    char out[7]{};
    CHECK(fault == Fault::WriteClose ? !s.writeAt(0, "journal", 7) : !s.readAt(0, out, sizeof(out)));
    CHECK(sdhost::fault.hits);
    sdhost::fault = {};
  }
}

struct TestPolicy : Policy {
  bool allow(const char*, const char*, const char*, const char*, const char*, bool) override { return true; }
};
struct Buffer : Sink {
  std::string bytes;
  bool append(const char* p, size_t n) override { bytes.append(p, n); return true; }
};
void journalRoundTrip() {
  Card card;
  TestPolicy policy;
  const Op first{"abcdef01-1234-4321-8abc-abcdef000001", "pet.count", "ai.interactions", "inc", "1"};
  const Op torn{"abcdef01-1234-4321-8abc-abcdef000002", "pet.count", "ai.interactions", "inc", "1"};
  {
    SdStore s;
    Journal j(s, policy);
    CHECK(j.bind(A) == Result::Ok && !j.hasPending());
    CHECK(j.enqueue(j.session(), first) == Result::Ok);
    sdhost::fault = {Fault::WriteLimit, queue(), 11};
    CHECK(j.enqueue(j.session(), torn) == Result::Io && !j.session());
    CHECK(sdhost::fault.hits && !sdhost::fault.left);
  }
  sdhost::fault = {};
  for (int i : {0, 1}) {
    auto b = bytes(slot(i));
    b[Payload] ^= 1;  // a single-slot fault after the business has discarded its original pending op
    putBytes(slot(i), b);
    SdStore s;
    Journal j(s, policy);
    CHECK(j.bind(A) == Result::Ok && j.hasPending());
    Buffer body;
    uint64_t ticket = 0;
    CHECK(j.preparePush(j.session(), body, ticket) == Result::Ok);
    CHECK(body.bytes.find(first.id) != std::string::npos && body.bytes.find(torn.id) == std::string::npos);
  }
  {
    SdStore s;
    Journal j(s, policy);
    CHECK(j.bind(B) == Result::Ok && !j.hasPending());
    CHECK(j.bind(A) == Result::Ok && j.hasPending());
    Buffer body;
    uint64_t ticket = 0;
    CHECK(j.preparePush(j.session(), body, ticket) == Result::Ok && ticket);
    CHECK(body.bytes.find(A) != std::string::npos && body.bytes.find(first.id) != std::string::npos);
    CHECK(body.bytes.find(torn.id) == std::string::npos);
    const char* ack[]{first.id};
    CHECK(j.acceptAck(ticket, ack, 1) == Result::Ok);
  }
  SdStore s;
  Journal j(s, policy);
  CHECK(j.bind(A) == Result::Ok && !j.hasPending());
  uint64_t ticket = 0;
  Buffer body;
  CHECK(j.preparePush(j.session(), body, ticket) == Result::Empty && body.bytes.empty());
}
}  // namespace

int main() {
  struct Case { const char* name; void (*run)(); };
  const Case cases[] = {{"real protected paths", protectedPaths}, {"account isolation and initial layout", accountsAndLayout},
    {"exclusive creation", exclusiveCreation}, {"missing files", missingFiles}, {"metadata CRC", corruptMetadata},
    {"ambiguous mirrors", ambiguousMirrors}, {"metadata I/O errors", readErrors}, {"mirror across restarts", rotatingSlots},
    {"torn first or second mirror", tornSlot},
    {"ring bounds", ringBounds}, {"oversized queue", oversizedQueue}, {"ring I/O errors", ringIo},
    {"real Journal / short append / reopen / ack", journalRoundTrip}};
  unsigned failures = 0;
  for (const auto& c : cases) {
    try { c.run(); std::cout << "PASS " << c.name << '\n'; }
    catch (const std::exception& e) { ++failures; std::cerr << "FAIL " << c.name << ": " << e.what() << '\n'; }
  }
  return failures != 0;
}

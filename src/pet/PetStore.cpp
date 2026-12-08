#include "PetStore.h"

#include "PetHome.h"
// The ledger (affection, care and AI-chat rewards), the cloud-confirmed level/form and the
// level-up request: kept for the 团子 app, not built while BOBO_PET_HOME is 0 (2.6), so
// nothing reads or writes the pet files on the card.
#if BOBO_PET_HOME

#include <HalMemory.h>
#include <bobo/storage.h>
#include <bobo/usb.h>
#include <SdPaths.h>
#include <esp_random.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "PetEvolution.h"
#include "PetRules.h"
#include "network/BoBoCloud.h"
#include "network/PetCloud.h"
#include "reading/ReadingStats.h"

namespace pet {
namespace {
using namespace rules;
constexpr char kGuest[] = "guest";

// Bookkeeping (no I/O): pages re-read only after a committed change, and the
// chat sheet shows the last verified level without opening the card.
std::atomic<uint32_t> revision{0};
std::atomic<uint32_t> loads{0};
// Main task only (refresh/care/aiInteraction/applyEvolution and their readers).
uint32_t lastEpoch = 0;
Snapshot lastSnap;

std::string currentScope() {
  const auto s = bobocloud::status();  // local, including the cached offline binding
  if (!s.bound) {
    if (s.ownerId.empty() && s.ownerUsername.empty() && s.ownerName.empty() && s.ownerAvatarUrl.empty()) return kGuest;
    return {};  // contradictory binding; not a guest save
  }
  if (!s.registered || s.ownerId.size() != kUuid || !isUuid(s.ownerId.data()) ||
      s.ownerId == "00000000-0000-0000-0000-000000000000")
    return {};
  return s.ownerId;
}

bool cardAvailable() { return bobo::storage::ready() && bobo::usb::driveState() == bobo::usb::DriveState::Unsupported; }

void makeId(char* out) {  // exactly 36 bytes, no terminator
  uint8_t bytes[16];
  esp_fill_random(bytes, sizeof(bytes));
  bytes[6] = (bytes[6] & 0x0f) | 0x40;
  bytes[8] = (bytes[8] & 0x3f) | 0x80;
  constexpr char hex[] = "0123456789abcdef";
  for (size_t i = 0; i < sizeof(bytes); ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) *out++ = '-';
    *out++ = hex[bytes[i] >> 4];
    *out++ = hex[bytes[i] & 15];
  }
}

// The local day number of a member key ("care.2026-11-21"), validated by memberPoints().
int32_t memberDay(const char* key) {
  return readingstats::daysFromCivil(decimal(key + 5, 4), decimal(key + 10, 2), decimal(key + 13, 2));
}

// BPET1 is a sorted set, not a counter plus a separate dirty bit. Wire mapping
// of EACH account row: {id: <uuid-v4>, ns: "pet.event", key: <key>, kind: "put",
// value: true}. All such rows remain pending in v1. Guest rows have no id and
// no wire mapping. No S2 queue/transfer or permission to upload is implied.
// Bytes: "BPET1 <scope>\n", rows "<key> <id>\n" (guest: "<key>\n"), then
// little-endian CRC32 of all preceding bytes. No native structs on card.
//
// Rolling compaction (BPET2): the ledger never hard-fails. Once it holds
// kCompactAt members, the members of the oldest dates fold into one base value
// until kCompactTarget remain (dates before today first; future-dated members
// left by a wrong clock only when there is otherwise no room). The file then
// reads "BPET2 <scope>\n" + "fold <points %010> <horizon %07>\n" + rows + CRC,
// where horizon = 1 + the newest folded day (0 = nothing folded). A reward for a
// day at or before the horizon counts as already claimed (only a clock set back
// can ask for one). Unfolded files stay byte-identical BPET1.
class Ledger {
 public:
  explicit Ledger(const std::string& scope)
      : guest(scope == kGuest),
        stride(guest ? kKey + 1 : kKey + 1 + kUuid + 1),
        scopeLine(" " + scope + "\n"),
        dir(std::string(sdpaths::kPetDir) + "/" + scope),
        main(dir + "/state.bin"),
        bak(dir + "/state.bak"),
        tmp(dir + "/state.tmp") {}

  bool load() {
    fromMain = bobo::storage::exists(main.c_str());
    if (!fromMain && !bobo::storage::exists(bak.c_str())) return true;  // .tmp alone was never committed
    bobo::storage::File f;
    if (!bobo::storage::openFileForRead("PET", fromMain ? main : bak, f) || f.isDirectory()) return false;
    const uint64_t size = f.fileSize64();
    const size_t headerSize = 5 + scopeLine.size();
    char h[5 + 1 + kUuid + 1];
    if (size <= headerSize + 4 || f.read(h, headerSize) != static_cast<int>(headerSize) ||
        std::memcmp(h, "BPET", 4) || (h[4] != '1' && h[4] != '2') ||
        std::memcmp(h + 5, scopeLine.data(), scopeLine.size()))
      return false;
    const bool folded = h[4] == '2';
    char fold[kFoldLine];
    if (folded && (f.read(fold, kFoldLine) != static_cast<int>(kFoldLine) || !parseFold(fold))) return false;
    const uint64_t overhead = headerSize + (folded ? kFoldLine : 0) + 4;
    if (size <= overhead || size > overhead + stride * kMaxEvents || (size - overhead) % stride) return false;
    const size_t payload = static_cast<size_t>(size - overhead);
    count = payload / stride;
    capacity = count < kMaxEvents ? count + 1 : count;
    rows = HalMemory::allocatePsram(capacity * stride);
    uint8_t crc[4];
    if (!rows || f.read(rows.get(), payload) != static_cast<int>(payload) || f.read(crc, sizeof(crc)) != 4 || !f.close())
      return false;
    uint8_t expected[4];
    checksum(expected);
    if (std::memcmp(crc, expected, 4)) return false;
    total = foldPoints;
    for (size_t i = 0; i < count; ++i) {
      const char* r = row(i);
      const unsigned points = memberPoints(r);
      if (!points || r[stride - 1] != '\n' || (i && std::memcmp(row(i - 1), r, kKey) >= 0)) return false;
      if (!guest) {
        const char* id = r + kKey + 1;
        if (r[kKey] != ' ' || !isUuid(id) || id[14] != '4' || !std::memchr("89ab", id[19], 4)) return false;
      }
      total += points;
    }
    ++loads;
    return true;
  }

  // Affection and the eligible level; the confirmed level/form are added by run().
  Snapshot snapshot() const {
    Snapshot s;
    s.affection = total;
    s.eligibleLevel = levelFor(total);
    return s;
  }
  // Members per kind with a day in [from, to] (the evolution summary's window).
  void window(int32_t from, int32_t to, uint16_t& care, uint16_t& read, uint16_t& chat) const {
    care = read = chat = 0;
    for (size_t i = 0; i < count; ++i) {
      const char* r = row(i);
      const int32_t d = memberDay(r);
      if (d < from || d > to) continue;
      if (!std::memcmp(r, "care.", 5)) ++care;
      if (!std::memcmp(r, "read.", 5)) ++read;
      if (!std::memcmp(r, "chat.", 5)) ++chat;
    }
  }
  // A day already folded into the base value: its rewards were claimed (or are gone with it).
  bool folded(int32_t day) const { return foldHorizon && day < static_cast<int32_t>(foldHorizon); }
  size_t lowerBound(const char* key) const {
    size_t lo = 0, hi = count;
    while (lo < hi) {
      size_t mid = lo + (hi - lo) / 2;
      if (std::memcmp(row(mid), key, kKey) < 0)
        lo = mid + 1;
      else
        hi = mid;
    }
    return lo;
  }
  bool contains(size_t pos, const char* key) const { return pos < count && !std::memcmp(row(pos), key, kKey); }

  bool stage(const char* key, int32_t today) {
    compact(today);
    if (count >= kMaxEvents) return false;  // only when compaction could not run (never by design)
    if (count == capacity) {
      auto grown = HalMemory::allocatePsram((count + 1) * stride);
      if (!grown) return false;
      if (count) std::memcpy(grown.get(), rows.get(), count * stride);
      rows = std::move(grown);
      capacity = count + 1;
    }
    char entry[kKey + 1 + kUuid + 1];
    std::memcpy(entry, key, kKey);
    if (!guest) {
      entry[kKey] = ' ';
      makeId(entry + kKey + 1);
      for (size_t i = 0; i < count; ++i) {
        if (!std::memcmp(row(i) + kKey + 1, entry + kKey + 1, kUuid)) return false;
      }
    }
    entry[stride - 1] = '\n';
    const size_t pos = lowerBound(key);
    char* at = row(pos);
    std::memmove(at + stride, at, (count - pos) * stride);
    std::memcpy(at, entry, stride);
    ++count;
    total += memberPoints(key);

    bobo::storage::File f;
    if (!cardAvailable() || !bobo::storage::ensureDirectoryExists(dir.c_str()) || !bobo::storage::openFileForWrite("PET", tmp, f))
      return false;
    uint8_t crc[4];
    checksum(crc);
    char h[5 + 1 + kUuid + 1];
    const size_t headerSize = header(h);
    char fold[kFoldLine + 1];
    const bool v2 = foldLine(fold);
    const bool written = f.write(h, headerSize) == headerSize && (!v2 || f.write(fold, kFoldLine) == kFoldLine) &&
                         f.write(rows.get(), count * stride) == count * stride && f.write(crc, sizeof(crc)) == 4;
    return f.close() && written;
  }

  bool publish() const {
    // Never delete the only committed copy. On reset in the gap between
    // renames, .bak is the authority. A corrupt .bin is an error, not
    // permission to roll back to yesterday's .bak or start at zero.
    if (!cardAvailable()) return false;
    if (fromMain) {
      if (bobo::storage::exists(bak.c_str()) && !bobo::storage::remove(bak.c_str())) return false;
      if (!bobo::storage::rename(main.c_str(), bak.c_str())) return false;
    }
    return bobo::storage::rename(tmp.c_str(), main.c_str());
  }

 private:
  static constexpr size_t kFoldLine = 24;  // "fold %010lu %07lu\n"

  char* row(size_t i) const { return reinterpret_cast<char*>(rows.get() + i * stride); }

  size_t header(char* out) const {
    std::memcpy(out, foldHorizon ? "BPET2" : "BPET1", 5);
    std::memcpy(out + 5, scopeLine.data(), scopeLine.size());
    return 5 + scopeLine.size();
  }
  bool foldLine(char (&out)[kFoldLine + 1]) const {
    if (!foldHorizon) return false;
    return std::snprintf(out, sizeof(out), "fold %010lu %07lu\n", static_cast<unsigned long>(foldPoints),
                         static_cast<unsigned long>(foldHorizon)) == static_cast<int>(kFoldLine);
  }
  bool parseFold(const char* p) {
    if (std::memcmp(p, "fold ", 5) || p[15] != ' ' || p[23] != '\n') return false;
    unsigned long points = 0, horizon = 0;
    for (int i = 5; i < 15; ++i) {
      if (p[i] < '0' || p[i] > '9') return false;
      points = points * 10 + static_cast<unsigned long>(p[i] - '0');
    }
    for (int i = 16; i < 23; ++i) {
      if (p[i] < '0' || p[i] > '9') return false;
      horizon = horizon * 10 + static_cast<unsigned long>(p[i] - '0');
    }
    if (!horizon || points > 0xffffffffUL) return false;  // BPET2 always folded something
    foldPoints = static_cast<uint32_t>(points);
    foldHorizon = static_cast<uint32_t>(horizon);
    return true;
  }

  // Fold every member of the oldest date into the base value (one date per call).
  bool foldOldest(int32_t before) {
    int32_t oldest = INT32_MAX;
    for (size_t i = 0; i < count; ++i) oldest = std::min(oldest, memberDay(row(i)));
    if (oldest >= before) return false;
    size_t kept = 0;
    for (size_t i = 0; i < count; ++i) {
      if (memberDay(row(i)) == oldest) {
        foldPoints += memberPoints(row(i));
        continue;
      }
      if (kept != i) std::memmove(row(kept), row(i), stride);
      ++kept;
    }
    count = kept;
    if (static_cast<uint32_t>(oldest) + 1 > foldHorizon) foldHorizon = static_cast<uint32_t>(oldest) + 1;
    return true;
  }

  void compact(int32_t today) {
    if (count < kCompactAt) return;
    while (count > kCompactTarget && foldOldest(today)) {
    }
    // A clock that ran ahead left only today's or future members: still make room.
    while (count >= kMaxEvents && foldOldest(INT32_MAX)) {
    }
  }

  void checksum(uint8_t (&out)[4]) const {
    char h[5 + 1 + kUuid + 1];
    const size_t headerSize = header(h);
    uint32_t crc = readingstats::crc32(reinterpret_cast<const uint8_t*>(h), headerSize);
    char fold[kFoldLine + 1];
    if (foldLine(fold)) crc = readingstats::crc32(reinterpret_cast<const uint8_t*>(fold), kFoldLine, crc);
    crc = readingstats::crc32(rows.get(), count * stride, crc);
    for (int i = 0; i < 4; ++i) out[i] = static_cast<uint8_t>(crc >> (8 * i));
  }
  const bool guest;
  const size_t stride;
  const std::string scopeLine, dir, main, bak, tmp;
  HalMemory::PsramBuffer rows;
  size_t count = 0;
  size_t capacity = 0;
  uint32_t total = 0;
  uint32_t foldPoints = 0;
  uint32_t foldHorizon = 0;  // 1 + newest folded day; 0 = none
  bool fromMain = false;
};

// Cloud-confirmed evolution, next to the ledger: form.bin =
// "BPEV1 <scope>\nlevel <0-6>\nform <id>\n[op <uuid>\n]" + little-endian CRC32 of those
// bytes. `op` is the opId of the level-up request in flight (one per pending level-up,
// the same on every retry, cleared once the server settled it). Missing = Lv.0 dango
// (nothing decided yet). A damaged file also reads as that: the pet waits again and
// the server's answer to the next request rewrites it.
struct Confirmed {
  uint8_t level = 0;
  uint8_t form = 0;  // evolution::kForms index
  std::string op;    // pending level-up opId ("" = none)
};
std::string confirmedText(const std::string& scope, const Confirmed& c) {
  return "BPEV1 " + scope + "\nlevel " + std::to_string(c.level) + "\nform " + evolution::kForms[c.form].id + "\n" +
         (c.op.empty() ? std::string() : "op " + c.op + "\n");
}
bool parseConfirmed(const std::string& text, const std::string& scope, Confirmed& out) {
  const std::string head = "BPEV1 " + scope + "\nlevel ";
  if (text.compare(0, head.size(), head)) return false;
  size_t at = head.size();
  if (at >= text.size() || text[at] < '0' || text[at] > '6' || text.compare(at + 1, 6, "\nform ")) return false;
  out.level = static_cast<uint8_t>(text[at] - '0');
  at += 7;
  const size_t end = text.find('\n', at);
  if (end == std::string::npos || end - at >= evolution::kFormMax) return false;
  const std::string form = text.substr(at, end - at);
  if (!evolution::validDecision(out.level, form.c_str())) return false;
  out.form = static_cast<uint8_t>(evolution::indexOf(form.c_str()));
  at = end + 1;
  if (at == text.size()) return true;
  if (text.size() != at + 3 + kUuid + 1 || text.compare(at, 3, "op ") || text.back() != '\n' ||
      !isUuid(text.data() + at + 3))
    return false;
  out.op = text.substr(at + 3, kUuid);
  return true;
}
Confirmed loadConfirmed(const std::string& dir, const std::string& scope) {
  Confirmed none;
  for (const char* name : {"/form.bin", "/form.bak"}) {
    const std::string path = dir + name;
    if (!bobo::storage::exists(path.c_str())) continue;
    bobo::storage::File f;
    char buf[160];
    if (!bobo::storage::openFileForRead("PET", path, f)) return none;
    const int n = f.read(buf, sizeof(buf));
    f.close();
    if (n <= 4 || n >= static_cast<int>(sizeof(buf))) return none;
    const uint32_t crc = readingstats::crc32(reinterpret_cast<const uint8_t*>(buf), n - 4);
    for (int i = 0; i < 4; ++i)
      if (static_cast<uint8_t>(buf[n - 4 + i]) != static_cast<uint8_t>(crc >> (8 * i))) return none;
    Confirmed c;
    return parseConfirmed(std::string(buf, n - 4), scope, c) ? c : none;
  }
  return none;
}
bool saveConfirmed(const std::string& dir, const std::string& scope, const Confirmed& c) {
  const std::string text = confirmedText(scope, c), tmp = dir + "/form.tmp", main = dir + "/form.bin",
                    bak = dir + "/form.bak";
  const uint32_t crc = readingstats::crc32(reinterpret_cast<const uint8_t*>(text.data()), text.size());
  uint8_t tail[4];
  for (int i = 0; i < 4; ++i) tail[i] = static_cast<uint8_t>(crc >> (8 * i));
  bobo::storage::File f;
  if (!cardAvailable() || !bobo::storage::ensureDirectoryExists(dir.c_str()) || !bobo::storage::openFileForWrite("PET", tmp, f))
    return false;
  const bool written = f.write(text.data(), text.size()) == text.size() && f.write(tail, 4) == 4;
  if (!f.close() || !written) return false;
  if (bobo::storage::exists(main.c_str())) {
    if (bobo::storage::exists(bak.c_str()) && !bobo::storage::remove(bak.c_str())) return false;
    if (!bobo::storage::rename(main.c_str(), bak.c_str())) return false;
  }
  return bobo::storage::rename(tmp.c_str(), main.c_str());
}

void dayString(int32_t day, char (&out)[11]) {
  int y, m, d;
  readingstats::civilFromDays(day, y, m, d);
  std::snprintf(out, sizeof(out), "%04d-%02d-%02d", y, m, d);
}

// The level-up request the next background window sends (network/PetCloud.h, A2's
// POST /api/device/v1/pet/level-up). Accounts only, only while pending, only with a
// trusted local day; otherwise the request is withdrawn. habits schema 1 = counts over
// the 14 local days up to today. Device-side definitions (see PET-EVOLUTION.md):
// readingDays = days with >= 1 minute read, streakDays = consecutive such days ending
// today or yesterday (<= readingDays), careDays/chatDays = days with that reward,
// aiChats = chatDays (a lower bound), untracked counters 0.
void publishLevelUp(const std::string& scope, const Ledger& ledger, const Snapshot& s, Confirmed& confirmed,
                    const std::string& dir) {
  bobocloud::PetLevelUp q;
  const int32_t day = readingstats::today();
  if (scope == kGuest || !s.pendingLevelUp || day == readingstats::kNoDay || day < 13) {
    bobocloud::setPetLevelUp(q);  // nothing to ask for
    return;
  }
  if (confirmed.op.empty()) {  // one opId per pending level-up, persisted before it is ever sent
    char id[kUuid];
    makeId(id);
    Confirmed next = confirmed;
    next.op.assign(id, kUuid);
    if (!saveConfirmed(dir, scope, next)) return;
    confirmed = next;
  }
  q.valid = true;
  q.opId = confirmed.op;
  q.ownerId = scope;
  q.currentFormId = evolution::kForms[s.form].id;
  q.level = s.level;
  q.affection = s.affection;
  dayString(day, q.asOfLocalDay);
  uint16_t care = 0, read = 0, chat = 0;
  ledger.window(day - 13, day, care, read, chat);
  q.careDays = static_cast<uint8_t>(care);
  q.chatDays = static_cast<uint8_t>(chat);
  q.aiChats = chat;
  uint32_t seconds = 0, night = 0;
  uint8_t streak = 0;
  bool inStreak = true;
  for (int32_t d = day; d > day - 14; --d) {
    uint32_t sec = 0, nsec = 0;
    if (!readingstats::dayProfileForOwner(scope, d, sec, nsec)) {
      seconds = night = 0;  // reading of this owner not loaded: report none rather than guess
      q.readingDays = 0;
      streak = 0;
      break;
    }
    seconds += sec;
    night += nsec;
    if (sec >= 60) ++q.readingDays;
    if (sec >= 60 && inStreak) ++streak;
    else if (d != day) inStreak = false;  // today may still be unread: the streak can end yesterday
  }
  q.readingMinutes = seconds / 60;
  q.nightPercent = q.readingMinutes ? static_cast<uint8_t>((night / 60 * 100 + q.readingMinutes / 2) / q.readingMinutes) : 0;
  if (q.nightPercent > 100) q.nightPercent = 100;
  q.streakDays = std::min(streak, q.readingDays);
  bobocloud::setPetLevelUp(q);
}

Result run(Event event, uint32_t generation, Snapshot& out) {
  out = {};
  // Fence before resolving an owner or touching the card, not just in S7's
  // caller. A delayed completion can arrive after a round trip A -> B -> A.
  if (generation != bobocloud::ownerEpoch()) return Result::StorageError;
  const std::string scope = currentScope();
  if (generation != bobocloud::ownerEpoch() || scope.empty() || !cardAvailable()) return Result::StorageError;
  const auto sameOwner = [&] { return currentScope() == scope && generation == bobocloud::ownerEpoch(); };
  Ledger ledger(scope);
  if (!ledger.load() || !sameOwner()) return Result::StorageError;
  const std::string dir = std::string(sdpaths::kPetDir) + "/" + scope;
  Confirmed confirmed = loadConfirmed(dir, scope);
  const auto withConfirmed = [&](Snapshot s) {
    s.level = confirmed.level;
    s.form = confirmed.form;
    s.pendingLevelUp = s.eligibleLevel > s.level;
    return s;
  };
  const Snapshot before = withConfirmed(ledger.snapshot());
  const auto finish = [&](Result result, Snapshot verified) {
    if (!sameOwner()) return Result::StorageError;  // out is still {}, never show another owner's value
    out = verified;
    lastSnap = verified;
    lastEpoch = generation;
    publishLevelUp(scope, ledger, verified, confirmed, dir);
    return result;
  };
  const int32_t day = readingstats::today();
  char key[kKey + 1];
  if (!makeKey(event, day, key)) return finish(Result::ClockUnavailable, before);
  const size_t pos = ledger.lowerBound(key);
  if (ledger.contains(pos, key) || ledger.folded(day))
    return finish(event == Event::Read ? Result::Ok : Result::Already, before);
  if (event == Event::Read) {
    uint32_t seconds = 0;
    // Never interpret a previous account's still-loaded stats as this owner's.
    // A not-yet-ready store is ordinary: refresh can retry later today.
    if (scope == kGuest || !readingstats::daySecondsForOwner(scope, day, seconds) || seconds < 600)
      return finish(Result::Ok, before);
  }
  if (!sameOwner()) return Result::StorageError;
  if (readingstats::today() != day) return finish(Result::ClockUnavailable, before);
  if (!ledger.stage(key, day)) return finish(Result::StorageError, before);
  if (!sameOwner()) return Result::StorageError;
  if (readingstats::today() != day) return finish(Result::ClockUnavailable, before);
  if (!ledger.publish()) return finish(Result::StorageError, before);
  ++revision;
  return finish(Result::Ok, withConfirmed(ledger.snapshot()));
}
}  // namespace

Result applyEvolution(uint32_t ownerEpoch, const char* owner, uint8_t level, const char* form, Snapshot& out) {
  out = {};
  // Same fences as a reward: the decision belongs to this owner and this owner epoch.
  if (ownerEpoch != bobocloud::ownerEpoch() || !owner) return Result::StorageError;
  const std::string scope = currentScope();
  if (scope.empty() || scope == kGuest || scope != owner || !evolution::validDecision(level, form))
    return Result::StorageError;
  Confirmed c;  // a decision settles the request in flight: its opId goes with it
  c.level = level;
  c.form = static_cast<uint8_t>(evolution::indexOf(form));
  if (!saveConfirmed(std::string(sdpaths::kPetDir) + "/" + scope, scope, c)) return Result::StorageError;
  ++revision;
  return refresh(out);  // still eligible for more: a new pending level-up with a new opId
}

Result settleLevelUp(uint32_t ownerEpoch, const char* owner, const char* opId) {
  if (ownerEpoch != bobocloud::ownerEpoch() || !owner || !opId) return Result::StorageError;
  const std::string scope = currentScope();
  if (scope.empty() || scope == kGuest || scope != owner) return Result::StorageError;
  const std::string dir = std::string(sdpaths::kPetDir) + "/" + scope;
  Confirmed c = loadConfirmed(dir, scope);
  if (c.op != opId) return Result::Already;  // another request by now
  c.op.clear();
  return saveConfirmed(dir, scope, c) ? Result::Ok : Result::StorageError;
}

Result refresh(Snapshot& out) { return run(Event::Read, bobocloud::ownerEpoch(), out); }
Result care(Snapshot& out) { return run(Event::Care, bobocloud::ownerEpoch(), out); }
Result aiInteraction(uint32_t expectedAccountGeneration, Snapshot& out) {
  return run(Event::Chat, expectedAccountGeneration, out);
}

uint32_t ledgerRevision() { return revision.load(); }
uint32_t ledgerLoads() { return loads.load(); }
bool lastSnapshot(uint32_t ownerEpoch, Snapshot& out) {
  if (lastEpoch != ownerEpoch || !ownerEpoch) return false;
  out = lastSnap;
  return true;
}
}  // namespace pet

#endif  // BOBO_PET_HOME

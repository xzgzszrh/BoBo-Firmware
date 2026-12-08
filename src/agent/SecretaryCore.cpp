#include "SecretaryCore.h"

#include <cstdio>
#include <cstring>

#include "reading/ReadingStatsCore.h"

namespace agent::secretary {
namespace {

constexpr const char* kMagic = "BAGR 1";

bool validChoice(std::string_view c) {
  if (c.size() > kMaxChoice) return false;
  for (const char ch : c)
    if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z'))) return false;
  return true;
}

int hexValue(const char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

void appendHex(std::string& out, std::string_view bytes) {
  static const char kHex[] = "0123456789abcdef";
  for (const char ch : bytes) {
    const auto b = static_cast<uint8_t>(ch);
    out += kHex[b >> 4];
    out += kHex[b & 0x0F];
  }
}

bool fromHex(std::string_view hex, std::string& out) {
  if (hex.size() % 2) return false;
  out.clear();
  out.reserve(hex.size() / 2);
  for (size_t i = 0; i < hex.size(); i += 2) {
    const int hi = hexValue(hex[i]), lo = hexValue(hex[i + 1]);
    if (hi < 0 || lo < 0) return false;
    out += static_cast<char>((hi << 4) | lo);
  }
  return true;
}

bool parseU64(std::string_view s, uint64_t& out) {
  if (s.empty() || s.size() > 19) return false;
  uint64_t v = 0;
  for (const char c : s) {
    if (c < '0' || c > '9') return false;
    v = v * 10 + static_cast<uint64_t>(c - '0');
  }
  out = v;
  return true;
}

// Splits on single spaces (no empty fields).
std::vector<std::string_view> split(std::string_view line) {
  std::vector<std::string_view> out;
  size_t start = 0;
  while (start <= line.size()) {
    const size_t end = line.find(' ', start);
    const std::string_view f = line.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
    if (f.empty()) return {};
    out.push_back(f);
    if (end == std::string_view::npos) break;
    start = end + 1;
  }
  return out;
}

void copyId(char* dst, std::string_view src) {
  memcpy(dst, src.data(), src.size());
  dst[src.size()] = 0;
}

}  // namespace

Sent classify(const int httpStatus) {
  if (httpStatus >= 200 && httpStatus < 300) return Sent::Done;
  if (httpStatus == 409) return Sent::Conflict;
  if (httpStatus == 400 || httpStatus == 401 || httpStatus == 403 || httpStatus == 404 || httpStatus == 410 ||
      httpStatus == 413 || httpStatus == 422)
    return Sent::Refused;
  return Sent::Retry;  // no answer, 408, 429, 5xx: the same op id goes again in a later window
}

void ReplyBook::reset(const char* owner) {
  owner_[0] = 0;
  replies_.clear();
  if (owner && isUuid(owner)) copyId(owner_, owner);
}

Enqueue ReplyBook::add(const std::string_view itemId, const uint64_t expected, const std::string_view choice,
                       const std::string_view text, const uint32_t now, const RandomFn random, Reply* out) {
  if (!owner_[0] || !random) return Enqueue::NoOwner;
  if (!isUuid(itemId) || expected == 0) return Enqueue::BadItem;
  if (!validChoice(choice)) return Enqueue::BadItem;
  const size_t start = text.find_first_not_of(" \t\r\n");
  if (choice.empty() && start == std::string_view::npos) return Enqueue::Empty;
  if (text.size() > kMaxText || text.find('\0') != std::string_view::npos) return Enqueue::TooLong;
  for (const Reply& r : replies_)
    if (r.state == State::Pending && itemId == r.itemId) return Enqueue::AlreadyPending;
  if (replies_.size() >= kMaxReplies) return Enqueue::Full;
  Reply r;
  uint8_t bytes[16];
  random(bytes, sizeof(bytes));
  uuidV4(bytes, r.opId);
  copyId(r.itemId, itemId);
  r.expected = expected;
  copyId(r.choice, choice);
  r.text.assign(text.data(), text.size());
  r.createdAt = now;
  // A new answer for the item replaces its old, untaken draft.
  for (size_t i = 0; i < replies_.size();) {
    if (itemId == replies_[i].itemId && replies_[i].state != State::Pending)
      replies_.erase(replies_.begin() + static_cast<std::ptrdiff_t>(i));
    else
      ++i;
  }
  replies_.push_back(r);
  if (out) *out = r;
  return Enqueue::Ok;
}

const Reply* ReplyBook::nextPending() const {
  for (const Reply& r : replies_)
    if (r.state == State::Pending) return &r;
  return nullptr;
}

const Reply* ReplyBook::forItem(const std::string_view itemId) const {
  for (auto it = replies_.rbegin(); it != replies_.rend(); ++it)
    if (itemId == it->itemId) return &*it;
  return nullptr;
}

bool ReplyBook::settle(const std::string_view opId, const Sent result) {
  for (size_t i = 0; i < replies_.size(); ++i) {
    Reply& r = replies_[i];
    if (opId != r.opId || r.state != State::Pending) continue;
    switch (result) {
      case Sent::Done:
        replies_.erase(replies_.begin() + static_cast<std::ptrdiff_t>(i));
        return true;
      case Sent::Conflict:
        r.state = State::Conflict;
        return true;
      case Sent::Refused:
        r.state = State::Refused;
        return true;
      case Sent::Retry:
        return false;
    }
  }
  return false;
}

bool ReplyBook::dismiss(const std::string_view opId) {
  for (size_t i = 0; i < replies_.size(); ++i) {
    if (opId != replies_[i].opId || replies_[i].state == State::Pending) continue;
    replies_.erase(replies_.begin() + static_cast<std::ptrdiff_t>(i));
    return true;
  }
  return false;
}

size_t ReplyBook::encode(std::string& out) const {
  out = kMagic;
  out += "\nowner ";
  out += owner_[0] ? owner_ : "-";
  out += '\n';
  for (const Reply& r : replies_) {
    char head[160];
    snprintf(head, sizeof(head), "r %s %s %llu %d %lu %s ", r.opId, r.itemId, static_cast<unsigned long long>(r.expected),
             static_cast<int>(r.state), static_cast<unsigned long>(r.createdAt), r.choice[0] ? r.choice : "-");
    out += head;
    if (r.text.empty())
      out += '-';
    else
      appendHex(out, r.text);
    out += '\n';
  }
  char crc[24];
  snprintf(crc, sizeof(crc), "crc %08lx\n",
           static_cast<unsigned long>(readingstats::crc32(reinterpret_cast<const uint8_t*>(out.data()), out.size())));
  out += crc;
  if (out.size() > kMaxFileBytes) {
    out.clear();
    return 0;
  }
  return out.size();
}

bool ReplyBook::decode(const std::string_view text) {
  reset("");
  if (text.empty() || text.size() > kMaxFileBytes || text.back() != '\n') return false;
  const size_t crcAt = text.rfind("\ncrc ");
  if (crcAt == std::string_view::npos) return false;
  const std::string_view crcLine = text.substr(crcAt + 1);
  if (crcLine.size() != 13) return false;  // "crc " + 8 hex + "\n"
  uint32_t want = 0;
  for (size_t i = 4; i < 12; ++i) {
    const int v = hexValue(crcLine[i]);
    if (v < 0) return false;
    want = (want << 4) | static_cast<uint32_t>(v);
  }
  const std::string_view body = text.substr(0, crcAt + 1);
  if (readingstats::crc32(reinterpret_cast<const uint8_t*>(body.data()), body.size()) != want) return false;

  ReplyBook book;
  size_t pos = 0;
  int line = 0;
  while (pos < body.size()) {
    const size_t end = body.find('\n', pos);
    const std::string_view l = body.substr(pos, end - pos);
    pos = end + 1;
    const auto f = split(l);
    if (line == 0) {
      if (l != kMagic) return false;
    } else if (line == 1) {
      if (f.size() != 2 || f[0] != "owner") return false;
      if (f[1] != "-") {
        if (!isUuid(f[1])) return false;
        copyId(book.owner_, f[1]);
      }
    } else {
      if (f.size() != 8 || f[0] != "r" || !isUuid(f[1]) || !isUuid(f[2]) || book.replies_.size() >= kMaxReplies)
        return false;
      Reply r;
      copyId(r.opId, f[1]);
      copyId(r.itemId, f[2]);
      uint64_t created = 0;
      if (!parseU64(f[3], r.expected) || r.expected == 0 || f[4].size() != 1 || f[4][0] < '0' || f[4][0] > '2' ||
          !parseU64(f[5], created) || created > UINT32_MAX)
        return false;
      r.state = static_cast<State>(f[4][0] - '0');
      r.createdAt = static_cast<uint32_t>(created);
      if (f[6] != "-") {
        if (!validChoice(f[6])) return false;
        copyId(r.choice, f[6]);
      }
      if (f[7] != "-" && (!fromHex(f[7], r.text) || r.text.size() > kMaxText)) return false;
      book.replies_.push_back(std::move(r));
    }
    ++line;
  }
  if (line < 2) return false;
  *this = std::move(book);
  return true;
}

std::vector<Waiting> waitingForMe(const std::vector<TableRow>& table, const ReplyBook& book) {
  std::vector<Waiting> out;
  for (const TableRow& row : table) {
    if (row.turn != "me") continue;
    out.push_back({row, book.forItem(row.id)});
  }
  return out;
}

uint64_t openQuestion(const std::vector<Message>& thread, const std::string_view turn) {
  if (turn != "me" || thread.empty() || !thread.back().fromBoBo) return 0;
  return thread.back().id;
}

}  // namespace agent::secretary

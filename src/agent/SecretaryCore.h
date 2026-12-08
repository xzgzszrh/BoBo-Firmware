#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "AgentCore.h"

// The device side of "BoBo asks, you answer" (the
// 事项与便笺 flow), without Arduino, ESP-IDF or the SD card; src/agent/Secretary.cpp is
// the glue, test/secretary_core_test.cpp compiles this file as it is.
//
// - 我的任务 and 待你回复 read the one local planner table (turn = me rows); nothing here
//   asks the network to draw a list.
// - A reply is written locally first: ownerId + itemId + expectedMessageId (the BoBo
//   question it answers) + a fresh opId, the text and the choice, in one atomic file per
//   owner, and shows as 待发送. A network window sends it with the same opId; the cloud
//   writes one message per opId. 409 (the question moved on) keeps the draft and never
//   re-targets it to the next question; 400/401/403/404 never replay; other failures
//   retry with the same opId. Another account never sees or sends this book.
namespace agent::secretary {

inline constexpr size_t kMaxReplies = 16;
inline constexpr size_t kMaxText = 1000;  // UTF-8 bytes
inline constexpr size_t kMaxChoice = 8;

enum class State : uint8_t { Pending = 0, Conflict = 1, Refused = 2 };

struct Reply {
  char opId[kUuidLen + 1] = {};
  char itemId[kUuidLen + 1] = {};
  uint64_t expected = 0;  // the BoBo message id it answers
  char choice[kMaxChoice + 1] = {};
  std::string text;
  uint32_t createdAt = 0;  // epoch seconds, 0 = unknown
  State state = State::Pending;
};

enum class Enqueue : uint8_t { Ok, NoOwner, BadItem, Empty, TooLong, AlreadyPending, Full };
// What an HTTP answer to a send means for the reply.
enum class Sent : uint8_t { Done, Conflict, Refused, Retry };
Sent classify(int httpStatus);

// Owner-scoped book of local replies, oldest first.
class ReplyBook {
 public:
  static constexpr size_t kMaxFileBytes = 40 * 1024;

  void reset(const char* owner);
  const char* owner() const { return owner_; }
  const std::vector<Reply>& replies() const { return replies_; }

  // A new reply (a choice, text, or both). `out` gets the stored copy.
  Enqueue add(std::string_view itemId, uint64_t expected, std::string_view choice, std::string_view text, uint32_t now,
              RandomFn random, Reply* out = nullptr);
  // The oldest pending reply, or null.
  const Reply* nextPending() const;
  // The latest local reply of an item (any state), or null.
  const Reply* forItem(std::string_view itemId) const;
  // The cloud's answer to sending `opId`. True when the book changed.
  bool settle(std::string_view opId, Sent result);
  // The user drops a draft the cloud did not take (Conflict / Refused). Pending ones
  // may already be on their way and stay until the cloud answers.
  bool dismiss(std::string_view opId);

  // The file: text lines (texts hex-encoded) and a CRC-32. encode() returns the
  // length (0: does not fit); decode() leaves the book reset (and false) on any error.
  size_t encode(std::string& out) const;
  bool decode(std::string_view text);

 private:
  char owner_[kUuidLen + 1] = {};
  std::vector<Reply> replies_;
};

// One row of the local table as far as these lists need it.
struct TableRow {
  std::string id, title, summary, turn;  // turn: "" | "ai" | "me"
};
// 待你回复: the table's turn = me rows, each with the local reply that answers it
// (Pending shows 待发送; a Conflict or Refused draft keeps the row waiting).
struct Waiting {
  TableRow row;
  const Reply* local = nullptr;
};
std::vector<Waiting> waitingForMe(const std::vector<TableRow>& table, const ReplyBook& book);

// The question a reply would answer: the thread's latest message when it is BoBo's
// and the item is waiting for the user, else 0 (nothing to answer).
struct Message {
  uint64_t id = 0;
  bool fromBoBo = false;
};
uint64_t openQuestion(const std::vector<Message>& thread, std::string_view turn);

}  // namespace agent::secretary

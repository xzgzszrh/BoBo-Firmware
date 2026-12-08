// Host test of src/agent/SecretaryCore.cpp (A2-2): local replies with op ids, the
// cloud's answers, the file, 待你回复 from the local table. Run: python3 test/test_agent_core.py
#include <cstdio>
#include <cstring>
#include <string>

#include "agent/SecretaryCore.h"

using namespace agent;
using namespace agent::secretary;

namespace {
int failures = 0;
#define CHECK(cond)                                                          \
  do {                                                                       \
    if (!(cond)) {                                                           \
      std::fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #cond); \
      ++failures;                                                            \
    }                                                                        \
  } while (0)

const char* kOwner = "11111111-1111-4111-8111-111111111111";
const char* kItem = "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
const char* kItem2 = "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
uint8_t counter = 0;
void fakeRandom(uint8_t* out, size_t n) {
  for (size_t i = 0; i < n; ++i) out[i] = static_cast<uint8_t>(++counter * 13 + i);
}
}  // namespace

int main() {
  ReplyBook book;
  CHECK(book.add(kItem, 7, "1", "", 0, fakeRandom) == Enqueue::NoOwner);  // no account: nothing local either
  book.reset(kOwner);
  CHECK(book.add("not-an-id", 7, "1", "", 0, fakeRandom) == Enqueue::BadItem);
  CHECK(book.add(kItem, 0, "1", "", 0, fakeRandom) == Enqueue::BadItem);  // no question to answer
  CHECK(book.add(kItem, 7, "1 or 2", "", 0, fakeRandom) == Enqueue::BadItem);
  CHECK(book.add(kItem, 7, "", " \n ", 0, fakeRandom) == Enqueue::Empty);
  CHECK(book.add(kItem, 7, "", std::string(kMaxText + 1, 'x'), 0, fakeRandom) == Enqueue::TooLong);

  Reply first;
  CHECK(book.add(kItem, 7, "1", "上午出发\n带伞", 1795240000, fakeRandom, &first) == Enqueue::Ok);
  CHECK(isUuid(first.opId) && first.state == State::Pending && first.expected == 7);
  // One pending answer per item: a second tap does not make a second message.
  CHECK(book.add(kItem, 7, "2", "", 0, fakeRandom) == Enqueue::AlreadyPending);
  CHECK(book.nextPending() && strcmp(book.nextPending()->opId, first.opId) == 0);

  // Retry keeps the same op id; the cloud's 200 removes it.
  CHECK(classify(-1) == Sent::Retry && classify(503) == Sent::Retry && classify(429) == Sent::Retry);
  CHECK(!book.settle(first.opId, Sent::Retry));
  CHECK(book.nextPending() && strcmp(book.nextPending()->opId, first.opId) == 0);
  CHECK(classify(200) == Sent::Done);
  CHECK(book.settle(first.opId, Sent::Done));
  CHECK(!book.nextPending() && !book.forItem(kItem));

  // 409: the question moved on. The draft stays, is never sent again, and is not
  // re-targeted; the user may answer the new question (a new op) which replaces it.
  Reply second;
  CHECK(book.add(kItem, 9, "", "周日吧", 0, fakeRandom, &second) == Enqueue::Ok);
  CHECK(classify(409) == Sent::Conflict);
  CHECK(book.settle(second.opId, Sent::Conflict));
  CHECK(!book.nextPending());
  CHECK(book.forItem(kItem)->state == State::Conflict && book.forItem(kItem)->text == "周日吧");
  CHECK(!book.settle(second.opId, Sent::Done));  // a late answer for a settled op changes nothing
  Reply third;
  CHECK(book.add(kItem, 11, "1", "", 0, fakeRandom, &third) == Enqueue::Ok);
  CHECK(book.replies().size() == 1 && strcmp(book.forItem(kItem)->opId, third.opId) == 0);

  // 403 / 404 / 401 (another account, signed out): never replayed, kept until dismissed.
  CHECK(classify(403) == Sent::Refused && classify(404) == Sent::Refused && classify(401) == Sent::Refused &&
        classify(400) == Sent::Refused);
  CHECK(book.settle(third.opId, Sent::Refused));
  CHECK(!book.nextPending());
  CHECK(!book.dismiss("00000000-0000-4000-8000-000000000000"));
  Reply fourth;
  CHECK(book.add(kItem2, 3, "", "好的", 0, fakeRandom, &fourth) == Enqueue::Ok);
  CHECK(!book.dismiss(fourth.opId));  // pending: may be on its way
  CHECK(book.dismiss(third.opId));
  CHECK(book.replies().size() == 1);

  // 待你回复 = the local table's turn = me rows, with their local answer.
  std::vector<TableRow> table = {{kItem, "周末去哪", "等你回复", "me"}, {kItem2, "买菜", "", "me"},
                                 {"cccccccc-cccc-4ccc-8ccc-cccccccccccc", "报销", "", "ai"},
                                 {"dddddddd-dddd-4ddd-8ddd-dddddddddddd", "跑步", "", ""}};
  const auto waiting = waitingForMe(table, book);
  CHECK(waiting.size() == 2 && waiting[0].row.title == "周末去哪" && !waiting[0].local);
  CHECK(waiting[1].local && waiting[1].local->state == State::Pending);

  // The question a reply answers.
  CHECK(openQuestion({{5, false}, {7, true}}, "me") == 7);
  CHECK(openQuestion({{5, true}, {7, false}}, "me") == 0);
  CHECK(openQuestion({{7, true}}, "ai") == 0);
  CHECK(openQuestion({}, "me") == 0);

  // The file round-trips (texts with newlines, spaces and CJK); damage is rejected.
  CHECK(book.settle(fourth.opId, Sent::Conflict));
  Reply fifth;
  CHECK(book.add(kItem, 12, "", "第一行\n 第二行 ", 1795240001, fakeRandom, &fifth) == Enqueue::Ok);
  std::string file;
  CHECK(book.encode(file) > 0);
  ReplyBook back;
  CHECK(back.decode(file));
  CHECK(std::string(back.owner()) == kOwner && back.replies().size() == book.replies().size());
  for (size_t i = 0; i < back.replies().size(); ++i) {
    const Reply& a = book.replies()[i];
    const Reply& b = back.replies()[i];
    CHECK(strcmp(a.opId, b.opId) == 0 && strcmp(a.itemId, b.itemId) == 0 && a.expected == b.expected &&
          a.state == b.state && a.text == b.text && strcmp(a.choice, b.choice) == 0 && a.createdAt == b.createdAt);
  }
  std::string bad = file;
  bad[bad.find("r ") + 3] ^= 1;
  CHECK(!back.decode(bad) && back.replies().empty() && back.owner()[0] == 0);
  CHECK(!back.decode(file.substr(0, file.size() - 1)));
  CHECK(!back.decode(""));

  // Full.
  ReplyBook full;
  full.reset(kOwner);
  char id[kUuidLen + 1];
  for (size_t i = 0; i < kMaxReplies; ++i) {
    std::snprintf(id, sizeof(id), "%08x-aaaa-4aaa-8aaa-aaaaaaaaaaaa", static_cast<unsigned>(i));
    CHECK(full.add(id, 1, "1", "", 0, fakeRandom) == Enqueue::Ok);
  }
  CHECK(full.add(kItem2, 1, "1", "", 0, fakeRandom) == Enqueue::Full);

  if (failures) {
    std::fprintf(stderr, "%d failure(s)\n", failures);
    return 1;
  }
  std::puts("secretary core: OK");
  return 0;
}

// Host: c++ -std=c++17 -Isrc test/assistant_events_test.cpp src/ai/AssistantEvents.cpp
#include "ai/AssistantEvents.h"

#include <cassert>
#include <cstring>

#if defined(S7_TEST_PET)
#include "pet/PetFace.h"
#include "pet/PetStore.h"
#include <type_traits>
static_assert(std::is_same_v<decltype(&pet::aiInteraction), pet::Result (*)(uint32_t, pet::Snapshot&)>);
#endif

using namespace voice::events;
int main() {
  for (unsigned i = 0; i < static_cast<unsigned>(Emotion::None); ++i) {
    const auto e = static_cast<Emotion>(i);
    assert(fromToken(token(e)) == e);
#if defined(S7_TEST_PET)
    using F = pet::Face;
    constexpr F expected[] = {F::Neutral, F::Happy, F::Happy, F::Happy, F::Sad, F::Angry, F::Sad,
                              F::Love, F::Sad, F::Surprised, F::Surprised, F::Thinking, F::Happy, F::Happy,
                              F::Sleepy, F::Happy, F::Love, F::Happy, F::Sleepy, F::Happy, F::Thinking};
    static_assert(sizeof(expected) / sizeof(expected[0]) == static_cast<unsigned>(Emotion::None));
    pet::showEmotion(token(e));
    assert(pet::currentFace() == expected[i]);
#endif
  }
  assert(fromToken("new-vendor-token") == Emotion::Neutral);
  assert(fromToken("") == Emotion::Neutral);
  assert(replyHint(" \t哈哈！") == Emotion::Laughing);
  assert(replyHint("Good night!") == Emotion::Sleepy);
  assert(replyHint("Good nightmare") == Emotion::None);
  assert(replyHint("书中写道：哈哈") == Emotion::None);
  assert(replyHint(" ") == Emotion::None);
  ReplyFence r;
  assert(r.open("r1") && !r.open("r1") && !r.allows("old"));
  r.newInput(); assert(!r.finish("r1", "completed"));  // previous reply completed after the next STT
  assert(r.open("r2") && !r.finish("r1", "completed") && r.finish("r2", "completed"));
  assert(!r.finish("r2", "completed"));
  for (auto status : {"failed", "cancelled", "", "in_progress"}) {
    ReplyFence failed; assert(failed.open("r") && !failed.finish("r", status));
  }
  assert(r.open("") && !r.finish("", "completed"));
  char longId[128]; std::memset(longId, 'x', sizeof(longId));
  assert(r.open({longId, sizeof(longId)}) && !r.current());
  TurnEvents t;
  assert(t.take().face == Emotion::None);
  t.face(Emotion::Happy, false);
  t.face(Emotion::Thinking, true);
  t.face(Emotion::Sleepy, false);
  assert(t.take().face == Emotion::Thinking);
  t.face(Emotion::Thinking, true);
  assert(t.take().face == Emotion::None);
  t.completed(true);  // greeting
  assert(!t.take().interaction);
  t.nextTurn(); t.noteInput(true); t.completed(false);  // empty answer
  t.noteInput(true); t.completed(true);  // stale retransmission
  assert(!t.take().interaction);
  t.nextTurn(); t.noteInput(true); t.face(Emotion::Sad, true); t.cancel();
  t.completed(true); t.face(Emotion::Angry, true);
  auto aborted = t.take(); assert(!aborted.interaction && aborted.face == Emotion::None);
  t.nextTurn(); t.noteInput(true); t.completed(true); t.nextTurn();
  auto delivered = t.take(); assert(delivered.interaction && delivered.face == Emotion::None);
  assert(!t.take().interaction);
  t.noteInput(true); t.completed(true); t = {};  // stop/restart drops the old mailbox
  assert(!t.take().interaction);
}

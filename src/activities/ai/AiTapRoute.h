#pragma once

#include <cstdint>

// What a tap does on the AI chat card (AiAssistantActivity::loop). A tap anywhere
// cuts off a reply being thought or spoken, like the AI key: the only way on
// boards without one (the SiFli gyd7n6), the quicker one on the others. 撤销
// keeps its pill. A tap meant for a reply that ended meanwhile (the frame on
// screen still showed it) neither closes the chat nor presses what replaced it.
// Otherwise: outside the card closes it, then the card's pills.
namespace aitap {

enum class Action : uint8_t { None, Interrupt, Swallow, Close, Undo, Primary };

struct Tap {
  bool replyLive = false;  // the assistant runs and thinks or speaks now
  bool liveShown = false;  // the frame on screen showed a reply in progress
  bool inCard = false;
  bool onUndo = false;
  bool onPrimary = false;
  bool onDismiss = false;
};

constexpr Action route(const Tap& t) {
  if (!t.onUndo) {
    if (t.replyLive) return Action::Interrupt;
    if (t.liveShown) return Action::Swallow;
  }
  if (!t.inCard) return Action::Close;
  if (t.onUndo) return Action::Undo;
  if (t.onPrimary) return Action::Primary;
  if (t.onDismiss) return Action::Close;
  return Action::None;
}

}  // namespace aitap

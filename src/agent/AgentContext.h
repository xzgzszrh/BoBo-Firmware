#pragma once

#include <cstddef>
#include <string>

#include "AgentCore.h"

// A2 (S7 Agent) firmware glue: the signed-in account's consent book on the SD
// card, the reading-habit projection from readingstats, and what rides the
// BoBo realtime session start. Main task only (SD, readingstats), except
// where noted. Nothing here opens the network: the consent changes and the
// projection travel inside the session.update the BoBo conversation sends
// anyway (gateway feature "context.v1"); the gateway answers with bobo.context.
//
// The book lives at <data dir>/agent/<owner uuid>.txt, one per confirmed
// account: guests and accounts not yet confirmed have none (everything off).
namespace agent {

struct ConsentView {
  bool owner = false;    // a confirmed account: the switches can be used
  bool granted = false;  // what the device acts on (a pending change included)
  bool pending = false;  // a change the account has not acknowledged yet
  bool asked = false;    // the one-time question was answered on this device
};
ConsentView consent(Purpose purpose);
// A change by the user. False without a confirmed account or when it could
// not be saved (then nothing changed).
bool setConsent(Purpose purpose, bool granted);
// Every purpose off and the one-time answers forgotten (see ConsentBook::clear).
bool clearConsent();

// The one-time question when a BoBo conversation is opened by the AI key (2.6;
// with BOBO_PET_HOME: from the pet page):
// the BoBo route, a confirmed account, never answered and not allowed yet.
bool shouldAskHabits();
void answerHabits(bool allow);

// The projection as it would be sent right now (the settings preview).
Omit previewHabit(Habit& out);

// Session start (VoiceAssistant::start): the bobo_context object for the
// gateway as JSON ("" when there is nothing to send), and the owner it is for.
struct SessionContext {
  std::string owner;
  std::string json;
  bool reading = false;  // it carries the projection
};
void sessionContext(SessionContext& out);

// The gateway's bobo.context, parsed on the voice task (any task may fill one).
struct Ack {
  char owner[kUuidLen + 1] = {};
  ServerState states[kPurposes];
  size_t stateCount = 0;
  OpResult results[kPurposes];
  size_t resultCount = 0;
  bool usedReading = false;
  bool usedMemory = false;
};
// Folds an ack into the book of `ack.owner` while that account is still the
// signed-in one; anything else is dropped (A->B never writes into B's book).
void applyAck(const Ack& ack);

}  // namespace agent

#pragma once

#include <cstdint>
#include <string>

// The pet's cloud-decided level-up and form, as seen by the network layer.
// Defined (BoBoCloud.cpp) only with BOBO_PET_HOME (pet/PetHome.h); 2.6 sends nothing.
// Cloud contract:
// POST /api/device/v1/pet/level-up with the device token, only while a level-up is
// pending, only inside the background check-in window that runs anyway (no new
// polling, nothing per click); one opId per pending level-up, the same opId on retry.
//
// Main task -> worker: the pet module publishes the pending request (setPetLevelUp;
// valid=false withdraws it). Worker -> main task: the outcome (offerPetOutcome), taken
// by the main-loop pet pump (takePetOutcome) and applied with pet::applyEvolution /
// pet::settleLevelUp. Plain types only.
namespace bobocloud {

struct PetLevelUp {
  bool valid = false;
  std::string opId;           // UUIDv4, persisted by the pet module until settled
  std::string ownerId;        // the confirmed account UUID (never guest)
  std::string currentFormId;  // the form the cloud last assigned
  uint8_t level = 0;          // the level the cloud last confirmed (a hint; the server decides)
  uint32_t affection = 0;     // all local points
  // habits, schema 1: the 14 local days up to asOfLocalDay (counts only, no titles or text)
  char asOfLocalDay[11] = {};
  uint32_t readingMinutes = 0;
  uint8_t nightPercent = 0;   // 22:00-05:00 share of readingMinutes, 0..100
  uint8_t readingDays = 0, streakDays = 0, careDays = 0, chatDays = 0;
  uint16_t aiChats = 0;       // lower bound: days with a completed AI turn
};

struct PetOutcome {
  std::string ownerId, opId;
  bool decided = false;  // 200 or 422: level/form are the server's current state
  uint8_t level = 0;
  std::string form;
  bool settled = false;  // the opId is done (decided, refused or conflicting): never resend it
  int status = 0;        // HTTP status, for the log
};

void setPetLevelUp(const PetLevelUp& request);
void offerPetOutcome(const PetOutcome& outcome);  // also serial PET:EVOLVE in dev builds
bool takePetOutcome(PetOutcome& out);

}  // namespace bobocloud

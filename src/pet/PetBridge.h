#pragma once

// The system-level path from the voice assistant to the pet.
//
// S7 first drained the assistant's event mailbox in the voice sheet's loop, so
// emotions and the day's AI-chat reward only reached the pet while that sheet
// was in front; closing it cleared the mailbox. main.cpp now calls
// pumpAssistantSignals() once per main-loop pass whatever page is in front:
//  - an emotion of the current owner's session updates pet::currentFace(), which
//    the pet page and the sheet's small Dango both draw;
//  - a completed turn goes to pet::aiInteraction() with the owner epoch of the
//    session that produced it (fenced there; at most one reward a local day).
//  - the outcome of a pet level-up request sent in the last check-in window
//    (network/PetCloud.h) goes to pet::applyEvolution() / settleLevelUp() (owner and
//    owner-epoch fenced).
// 2.6 (BOBO_PET_HOME 0, PetHome.h): only the emotion reaches the pet (the overlay's
// floating 团子); a completed turn is logged and dropped, no outcome is ever offered.
// Main task only. No network, no rendering; card I/O only for a completed turn
// or a decision.
namespace pet {
void pumpAssistantSignals();
}  // namespace pet

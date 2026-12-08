#pragma once

// 2.6: the AI key is only
// for talking. The pet's home (团子的家, PetActivity) and the pet's attributes -
// affection, care and AI-chat rewards, level and form, the cloud level-up request
// and its outcome - wait for the 团子 app that comes after the SiFli port.
//
// BOBO_PET_HOME 0 (2.6): no pet page anywhere, no ledger reads or writes (the
// users' existing pet files on the card are left untouched), no pet network
// traffic. The conversation overlay keeps the floating 团子 sprites and the
// reply's emotion faces (PetArt, PetFace, PetBridge's emotion path).
// BOBO_PET_HOME 1: the earlier pet flow (AI key tap -> pet page,
// its 对话 -> the conversation). The code stays; only the switch changes.
#ifndef BOBO_PET_HOME
#define BOBO_PET_HOME 0
#endif

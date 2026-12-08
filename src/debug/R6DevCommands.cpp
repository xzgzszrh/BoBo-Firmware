// 2.6 development-only serial commands, behind BOBO_DEV_TOOLS
// like the rest of debug/SerialCommands.cpp (absent from *-gh_release builds).
//
//   CMD:AIKEY:TAP            physical AI key: close the raw contact for 80 ms
//   CMD:AIKEY:HOLD:<ms>      ... for <ms> (>= 500 opens the capsule recorder)
//                            Enters below the button mapping (HalGPIO::devPress),
//                            so remap, AI-key router and pages see a real press.
//   CMD:PET:EMOTION:<name>   one assistant reply emotion (Xiaozhi llm.emotion name)
//   CMD:PET:TURN[:<name>]    one completed voice turn (optionally with an emotion)
//   CMD:PET:TURN:BEGIN / PET:TURN:END   the same turn in two halves (owner epoch captured
//                            at BEGIN, as at a session start), e.g. a check-in in between
//                            Both go through the voice assistant's event mailbox and
//                            the system pump, as a backend would report them.
//   CMD:PET:EVOLVE:<level>:<form>  a server level-up answer (200) for the signed-in owner,
//                            offered exactly where the window's request puts it (PetCloud.h)
//   CMD:PET:STATE            counters only, no card I/O
//   CMD:PET:READ             pet::refresh() (reads the ledger) and prints it
//                            (EVOLVE/READ need BOBO_PET_HOME; 2.6: STATE prints the face only)
//   CMD:CHECKIN_TOUCH        a successful check-in that re-sends the same owner
//   CMD:TIME_SEED:<epoch>    trustedtime::seed() as a battery-backed RTC would (only
//                            forward, only plausible values) for a board without Wi-Fi
//   CMD:GO_AI:ROOT|XIAOZHI|BOBO  push the AI settings page (root / per-provider)
//   CMD:GO_VCOM              push 黑色深度 (4.7 only)
#ifndef BOBO_DEV_TOOLS
#define BOBO_DEV_TOOLS 1
#endif
#if BOBO_DEV_TOOLS

#include "R6DevCommands.h"

#include <bobo/input.h>
#include <Logging.h>
#include <TrustedTime.h>

#include <cstdlib>
#include <cstring>
#include <string>

#include <BoardConfig.h>
#include <Memory.h>

#include "MappedInputManager.h"
#include "activities/ActivityManager.h"
#include "activities/ai/AiSettingsActivity.h"
#include "activities/settings/PanelVcomActivity.h"
#include "ai/AssistantEvents.h"
#include "ai/VoiceAssistant.h"
#include "network/BoBoCloud.h"
#include "pet/PetFace.h"
#include "pet/PetHome.h"
#if BOBO_PET_HOME
#include "network/PetCloud.h"
#include "pet/PetEvolution.h"
#include "pet/PetStore.h"
#endif

namespace r6dev {
namespace {
std::string topName() {
  const auto names = activityManager.stackNames();
  return names.empty() ? std::string() : names.back();
}
}  // namespace

void aiKey(const char* arg) {
  const int key = MappedInputManager::reservedAiKey();
  if (key < 0) {
    logSerial.println("ERR:AIKEY no dedicated AI key on this board");
    return;
  }
  uint32_t ms = 80;
  if (!strcmp(arg, "TAP")) {
    ms = 80;
  } else if (!strncmp(arg, "HOLD:", 5)) {
    ms = static_cast<uint32_t>(strtoul(arg + 5, nullptr, 10));
    if (ms < 20 || ms > 10000) {
      logSerial.println("ERR:AIKEY hold 20..10000 ms");
      return;
    }
  } else {
    logSerial.println("ERR:AIKEY TAP | HOLD:<ms>");
    return;
  }
  bobo::input::devPress(static_cast<uint8_t>(key), ms);
  logSerial.printf("OK:AIKEY raw=%d ms=%lu top=%s\n", key, static_cast<unsigned long>(ms), topName().c_str());
}

void pet(const char* arg) {
  using voice::events::Emotion;
  if (!strcmp(arg, "TURN:BEGIN") || !strcmp(arg, "TURN:END")) {
    const bool begin = arg[5] == 'B';
    const bool ok = begin ? voice::assistant().devInjectTurn(Emotion::None, false) : voice::assistant().devCompleteTurn();
    logSerial.printf("%s:PET %s epoch=%lu accountGen=%lu\n", ok ? "OK" : "ERR", arg,
                     static_cast<unsigned long>(bobocloud::ownerEpoch()),
                     static_cast<unsigned long>(bobocloud::accountGeneration()));
    return;
  }
  if (!strncmp(arg, "EMOTION:", 8) || !strncmp(arg, "TURN", 4)) {
    const bool turn = arg[0] == 'T';
    const char* name = turn ? (arg[4] == ':' ? arg + 5 : "") : arg + 8;
    const Emotion face = name[0] ? voice::events::fromToken(name) : Emotion::None;
    const bool ok = voice::assistant().devInjectTurn(face, turn);
    logSerial.printf("%s:PET %s face=%s epoch=%lu\n", ok ? "OK" : "ERR", turn ? "TURN" : "EMOTION",
                     face == Emotion::None ? "-" : voice::events::token(face),
                     static_cast<unsigned long>(bobocloud::ownerEpoch()));
    return;
  }
#if BOBO_PET_HOME
  if (!strncmp(arg, "EVOLVE:", 7)) {
    char* end = nullptr;
    const long level = strtol(arg + 7, &end, 10);
    bobocloud::PetOutcome o;
    o.ownerId = bobocloud::status().ownerId;
    o.decided = level >= 0 && level <= 6;
    o.level = static_cast<uint8_t>(o.decided ? level : 0);
    o.form = end && *end == ':' ? end + 1 : "";
    o.settled = true;
    o.status = 200;
    bobocloud::offerPetOutcome(o);
    logSerial.printf("OK:PET EVOLVE offered level=%ld form=%s\n", level, o.form.c_str());
    return;
  }
  if (!strcmp(arg, "STATE")) {
    ::pet::Snapshot known{};
    const bool has = ::pet::lastSnapshot(bobocloud::ownerEpoch(), known);
    logSerial.printf(
        "OK:PET STATE face=%u affection=%ld level=%d eligible=%d pending=%d form=%s revision=%lu loads=%lu epoch=%lu "
        "accountGen=%lu top=%s\n",
        static_cast<unsigned>(::pet::currentFace()), has ? static_cast<long>(known.affection) : -1L,
        has ? static_cast<int>(known.level) : -1, has ? static_cast<int>(known.eligibleLevel) : -1,
        has && known.pendingLevelUp ? 1 : 0, has ? ::pet::evolution::kForms[known.form].id : "-",
        static_cast<unsigned long>(::pet::ledgerRevision()), static_cast<unsigned long>(::pet::ledgerLoads()),
        static_cast<unsigned long>(bobocloud::ownerEpoch()), static_cast<unsigned long>(bobocloud::accountGeneration()),
        topName().c_str());
    return;
  }
  if (!strcmp(arg, "READ")) {
    ::pet::Snapshot out{};
    const auto result = ::pet::refresh(out);
    logSerial.printf("OK:PET READ result=%d affection=%lu level=%u eligible=%u pending=%d form=%s loads=%lu\n",
                     static_cast<int>(result), static_cast<unsigned long>(out.affection),
                     static_cast<unsigned>(out.level), static_cast<unsigned>(out.eligibleLevel),
                     out.pendingLevelUp ? 1 : 0, ::pet::evolution::kForms[out.form].id,
                     static_cast<unsigned long>(::pet::ledgerLoads()));
    return;
  }
#else
  // 2.6 (pet/PetHome.h): no ledger, level or cloud outcome in this build; the face only.
  if (!strcmp(arg, "STATE")) {
    logSerial.printf("OK:PET STATE face=%u home=0 epoch=%lu accountGen=%lu top=%s\n",
                     static_cast<unsigned>(::pet::currentFace()), static_cast<unsigned long>(bobocloud::ownerEpoch()),
                     static_cast<unsigned long>(bobocloud::accountGeneration()), topName().c_str());
    return;
  }
  if (!strncmp(arg, "EVOLVE:", 7) || !strcmp(arg, "READ")) {
    logSerial.println("ERR:PET pet home is off in this build (BOBO_PET_HOME=0)");
    return;
  }
#endif
  logSerial.println("ERR:PET EMOTION:<name> | TURN[:<name>] | TURN:BEGIN | TURN:END | EVOLVE:<l>:<form> | STATE | READ");
}

void checkinTouch() {
  const uint32_t n = bobocloud::devTouchAccountFields();
  logSerial.printf("OK:CHECKIN_TOUCH n=%lu accountGen=%lu epoch=%lu\n", static_cast<unsigned long>(n),
                   static_cast<unsigned long>(bobocloud::accountGeneration()),
                   static_cast<unsigned long>(bobocloud::ownerEpoch()));
}

void goAi(const char* arg, GfxRenderer& renderer, MappedInputManager& input) {
  using Page = AiSettingsActivity::Page;
  const Page page = !strcmp(arg, "XIAOZHI") ? Page::Xiaozhi : !strcmp(arg, "BOBO") ? Page::BoBo : Page::Providers;
  auto activity = makeUniqueNoThrow<AiSettingsActivity>(renderer, input, page);
  if (!activity) {
    logSerial.println("ERR:GO_AI oom");
    return;
  }
  activityManager.pushActivity(std::move(activity));
  logSerial.printf("OK:GO_AI %s\n", arg[0] ? arg : "ROOT");
}

void goVcom(GfxRenderer& renderer, MappedInputManager& input) {
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  auto activity = makeUniqueNoThrow<PanelVcomActivity>(renderer, input);
  if (activity) {
    activityManager.pushActivity(std::move(activity));
    logSerial.println("OK:GO_VCOM");
    return;
  }
#else
  (void)renderer;
  (void)input;
#endif
  logSerial.println("ERR:GO_VCOM");
}

void timeSeed(const char* arg) {
  const long long epoch = strtoll(arg, nullptr, 10);
  const bool applied = epoch > 0 && trustedtime::seed(static_cast<int64_t>(epoch));
  if (applied) trustedtime::note();
  logSerial.printf("%s:TIME_SEED applied=%d trustedNow=%lld\n", applied ? "OK" : "ERR", applied ? 1 : 0,
                   static_cast<long long>(trustedtime::trustedNow()));
}

}  // namespace r6dev

#endif  // BOBO_DEV_TOOLS

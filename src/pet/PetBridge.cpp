#include "PetBridge.h"

#include <bobo/log.h>
#include <cstdint>

#include "PetFace.h"
#include "PetHome.h"
#include "ai/AssistantEvents.h"
#include "ai/VoiceAssistant.h"
#include "network/BoBoCloud.h"
#if BOBO_PET_HOME
#include "PetStore.h"
#include "network/PetCloud.h"
#endif

namespace pet {

void pumpAssistantSignals() {
#if BOBO_PET_HOME
  // The outcome of a level-up request sent in the last check-in window (network/PetCloud.h).
  bobocloud::PetOutcome outcome;
  if (bobocloud::takePetOutcome(outcome)) {
    const uint32_t epoch = bobocloud::ownerEpoch();
    if (outcome.decided) {
      Snapshot out{};
      const Result result =
          applyEvolution(epoch, outcome.ownerId.c_str(), outcome.level, outcome.form.c_str(), out);
      LOG_INF("PET", "cloud level-up (http %d) level=%u form=%s: result=%d level=%u eligible=%u pending=%d",
              outcome.status, static_cast<unsigned>(outcome.level), outcome.form.c_str(), static_cast<int>(result),
              static_cast<unsigned>(out.level), static_cast<unsigned>(out.eligibleLevel), out.pendingLevelUp ? 1 : 0);
    } else if (outcome.settled) {
      const Result result = settleLevelUp(epoch, outcome.ownerId.c_str(), outcome.opId.c_str());
      LOG_INF("PET", "cloud level-up refused (http %d): opId dropped, result=%d", outcome.status,
              static_cast<int>(result));
    }
  }
#endif
  uint32_t epoch = 0;
  const auto signals = voice::assistant().takePetSignals(epoch);
  if (signals.face == voice::events::Emotion::None && !signals.interaction) return;
  const bool current = epoch == bobocloud::ownerEpoch();
  if (signals.face != voice::events::Emotion::None && current) {
    showEmotion(voice::events::token(signals.face));
    LOG_INF("PET", "emotion %s -> face %u", voice::events::token(signals.face), static_cast<unsigned>(currentFace()));
  }
  if (signals.interaction) {
#if BOBO_PET_HOME
    Snapshot out{};
    const Result result = aiInteraction(epoch, out);  // fenced by the session's owner epoch
    LOG_INF("PET", "AI turn: result=%d affection=%lu level=%u (epoch %lu%s)", static_cast<int>(result),
            static_cast<unsigned long>(out.affection), static_cast<unsigned>(out.level),
            static_cast<unsigned long>(epoch), current ? "" : ", stale");
#else
    // 2.6 (PetHome.h): no pet attributes - a turn earns nothing and touches no file.
    LOG_INF("PET", "AI turn (epoch %lu%s): no pet rewards in this build", static_cast<unsigned long>(epoch),
            current ? "" : ", stale");
#endif
  }
}

}  // namespace pet

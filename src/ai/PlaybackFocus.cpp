#include "PlaybackFocus.h"

#include "CapsuleRecorder.h"
#include "VoiceAssistant.h"
#include "VoiceAudio.h"
#include "audio/LocalPlayback.h"

namespace voice::playbackFocus {
namespace {
bool held = false;
}

bool acquire() {
  if (!held) held = bobo::audio::playback::setVoiceUse(true, false) == bobo::svc::Result::Ok;
  return held;
}

void tick() {
  // A tap may hand a prewarmed module directly to a chat; stop() is not
  // proof a worker has released I2S. Resume only from this common boundary.
  // A legacy PCM client can own the port between worker teardown and this
  // tick. Releasing focus would consume the one resume attempt on Busy.
  if (!held || assistant().running() || capsule::holdsAudio() || voiceAudio().legacyReserved()) return;
  held = false;
  bobo::audio::playback::setVoiceUse(false, false);
}
}  // namespace voice::playbackFocus

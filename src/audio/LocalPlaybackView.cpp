#include <freertos/FreeRTOS.h>

#include "LocalPlayback.h"

namespace bobo::audio::playback {
namespace {
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
const Snapshot* latest = nullptr;
bool background = false;
}  // namespace

// The sole publisher supplies firmware-lifetime storage. Install and copy under the same
// lock as readers, who only ever receive values. Before first play nullptr is the idle view.
void publish(Snapshot& storage, const Snapshot& value, bool detached) {
  portENTER_CRITICAL(&mux);
  storage = value;
  latest = &storage;
  background = detached && value.state.phase == PlaybackPhase::Playing;
  portEXIT_CRITICAL(&mux);
}
Snapshot snapshot() {
  portENTER_CRITICAL(&mux);
  const Snapshot value = latest ? *latest : Snapshot{};
  portEXIT_CRITICAL(&mux);
  return value;
}
PlaybackSnapshot state() {
  portENTER_CRITICAL(&mux);
  const PlaybackSnapshot value = latest ? latest->state : PlaybackSnapshot{};
  portEXIT_CRITICAL(&mux);
  return value;
}
PlaybackId backgroundSession() {
  portENTER_CRITICAL(&mux);
  const PlaybackId id = background ? latest->state.session : 0;
  portEXIT_CRITICAL(&mux);
  return id;
}
bool backgroundPlaying() {
  portENTER_CRITICAL(&mux);
  const bool value = background;
  portEXIT_CRITICAL(&mux);
  return value;
}
}  // namespace bobo::audio::playback

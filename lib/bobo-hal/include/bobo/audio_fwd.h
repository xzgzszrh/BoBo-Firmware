// bobo-hal: the handle types of <bobo/audio.h> - In, Out (the link's two directions) and Pipe (a PCM queue) - for
// headers that only hold them (src/ai/VoiceAudio.h), without the backend's driver headers. Each is small and
// copyable, and value-initialised it is "closed" / null.
#pragma once

#include <bobo_backend/audio_fwd.h>

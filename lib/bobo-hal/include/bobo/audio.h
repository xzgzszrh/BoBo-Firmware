// bobo-hal: the board's audio path - speaker / headset output and microphone input as PCM.
// The SiFli backend implements the same contract.
//
// The one user is voice::VoiceAudio (src/ai/VoiceAudio.cpp), BoBo's audio service: voice chat, the capsule recorder,
// AI apps (ElfHostAudio) and local music / podcasts (LocalPlaybackOutput) all play and record through it. It owns a
// session, runs one capture task and one playback task, keeps the PCM queues (mic, speaker, echo reference), applies
// the volume and the optional echo canceller. Everything those tasks need from the board is below.
//
// ---- the link: one duplex PCM connection to the codec / audio module, opened per session ----------------------
//   In, Out                 handles of its two directions (<bobo/audio_fwd.h>; small, copyable, null when closed)
//   open(in, out, rate, route, direction)
//                                opens the link at `rate` Hz (the session's PCM rate) for `route` and `direction`
//                                (Play, Record or Both; VoiceAudio asks Play for system playback - music
//                                never powers the microphone - and Both otherwise). A backend may open a requested
//                                direction lazily, on its first write() / read() (SiFli: the speaker path on the first
//                                write, so a recording session that plays nothing never runs the amplifier). On a
//                                direction not requested, read() waits up to timeoutMs and returns true with *got = 0.
//                                ESP32 opens both directions every time (the Bluetooth module clocks one duplex I2S
//                                bus), as before.
//                                False when it could not; the backend has logged which step failed (under the "VOICE"
//                                tag, as
//                                before) and left whatever it opened in in/out, so the caller's close() releases it.
//                                ESP32 takes `const uint32_t& rate` (read when the link is configured, as before);
//                                another backend may take it by value - the call site passes an lvalue.
//   close(in, out)               stops and releases them; safe on a half-open or closed link; leaves both null
//   read(in, dst, bytes, &got, timeoutMs)       capture: waits up to timeoutMs for link frames; false on error
//                                                (got is what arrived, possibly 0 on a timeout)
//   write(out, src, bytes, &written, timeoutMs) playback: hands link frames to the output, waiting up to timeoutMs
//                                                for room; false on error (written is what was taken)
//
// Link frames are the backend's own format, so neither side copies: VoiceAudio converts per sample with
//   Slot                         one sample slot on the link
//   kSlotsPerFrame               slots per frame (all channels of one sample instant)
//   micSample(slot, extraShift)  link slot -> 16-bit mic PCM, shifted extraShift bits further down (the echo
//                                canceller's headroom; 0 normally)
//   speakerSample(pcm, volume)   16-bit PCM at volume 0..100 -> link slot. The volume is applied here, in
//                                software, with the output's curve: a backend with a hardware volume keeps that at
//                                full scale and still applies the curve here, so the settings mean the same.
//   playedSample(slot)           a link slot as played -> 16-bit PCM (the echo canceller's reference)
//   setFrame(frame, slot)        writes one slot to every channel of a frame
//
// Volume (setVolume): VoiceAudio::setVolume(0..100) is the service's volume; it reaches the board only
// through speakerSample(pcm, volume), which the playback task calls for every sample with the current value, so a
// change is heard within one 20 ms frame on every backend. There is no second, board-level volume call to keep in
// step; a backend with a hardware or codec volume leaves it at full scale.
//
// Route    Speaker (device speaker + mic), Headset (wired headset), Bluetooth (a Bluetooth headset; its mic too when
//          the session records). Which route a session gets is decided by the Bluetooth service (bt::startSession,
//          src/audio/BluetoothAudio.h); open() then sets the link up for it.
// Format   the PCM a session works in: mono 16-bit at the link rate (kPcm). Fixed: VoiceAudio, Opus and the
//          resampler all work in it.
//
// ---- rates and timing -------------------------------------------------------------------------------------------
//   kMediaRate          0: a play-only session (VoiceAudio's SystemPlayback: music, podcasts) runs at the link rate
//                       like every other session (ESP32: the Bluetooth module's 16 kHz in the local route). Else the
//                       rate such a session runs at (e.g. 48000 where the codec plays it natively); <= 48000.
//   outputDelayFrames(rate)  link frames between write() returning and the sound leaving the speaker, at `rate` - the
//                       audible-position model of local playback (LocalPlaybackOutput) holds the position back by
//                       this much. ESP32: 4 DMA descriptors x 240 frames + ~100 ms of module transit.
//
// ---- the board -------------------------------------------------------------------------------------------------
//   kHasSpeaker         the board has speaker / audio output this interface drives
//   kHasMic             the board has a microphone input this interface drives
//   kSupported          the board has both a speaker and a microphone (kHasSpeaker && kHasMic)
//   amplifier(on)       powers the speaker amplifier; false when it could not be switched
//   kWordClockPin, kBitClockPin, countEdges(pin, windowMs)
//                       diagnostics of a module-clocked link (CMD:VOICE / BT_RATE): edges counted on a pin over
//                       windowMs, blocking that long. -1 / 0 where there is no such pin.
//
// ---- PCM queues between the audio tasks and their users (one producer, one consumer; bytes) ---------------------
//   Pipe, PipeControl   the queue handle (<bobo/audio_fwd.h>) and its control block (static creation: the caller
//                       allocates both buffers, e.g. in PSRAM)
//   pipe_create_static(capacity, trigger, storage, control)  `capacity` bytes of storage hold capacity - 1 bytes;
//                       receivers wake once `trigger` bytes are queued. Null on failure.
//   pipe_static_buffers(pipe, &storage, &control)   the buffers given at creation (to free them after pipe_delete)
//   pipe_delete(pipe)   the pipe only; its buffers stay the caller's
//   pipe_send(pipe, src, bytes, wait) / pipe_receive(pipe, dst, bytes, wait)   bytes moved (wait: bobo::os::Ticks)
//   pipe_empty(pipe)
//
// ESP32 (Metalio 3.97" S3 / 4.7" S31): the link is one I2S controller in slave mode - the Bluetooth audio module
// clocks it in every route (it switches between its local codec and the headset itself), so open() ignores `route`;
// Slot = int32_t, 2 slots (stereo), the vendor's scaling (mic: >> 12; speaker: squared gain into the 32-bit slot).
// Pipes are FreeRTOS static stream buffers. Every function is the ESP-IDF call VoiceAudio made before, inlined.
#pragma once

#include <bobo/hal.h>
#include <bobo/os.h>

#include <cstddef>
#include <cstdint>

#include <bobo/audio_fwd.h>

namespace bobo::audio {

enum class Route : uint8_t { Speaker, Headset, Bluetooth };
enum class Direction : uint8_t { Play = 1, Record = 2, Both = 3 };

struct Format {
  uint32_t rate;
  uint8_t channels;
  uint8_t bits;
};
// The PCM of every session (at the session's rate).
inline constexpr uint8_t kPcmChannels = 1;
inline constexpr uint8_t kPcmBits = 16;
inline constexpr Format kPcm(uint32_t rate) { return Format{rate, kPcmChannels, kPcmBits}; }

}  // namespace bobo::audio

#include <bobo_backend/audio.h>

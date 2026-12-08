#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "EchoCanceller.h"
#include "PsramTask.h"

#include <bobo/audio_fwd.h>
// Task handles: bobo::os::TaskHandle (<bobo/os.h>, through PsramTask.h).

namespace voice {

// Full-duplex mono PCM through the board's Bluetooth audio module. On the
// Metalio boards the module clocks I2S and the ESP32 is the slave, so both
// directions run at the module's rate: 16 kHz in its local mode (device
// speaker and mic), the headset link's rate when a Bluetooth headset is
// connected (audio/BluetoothAudio.h picks the route per session). Capture and
// playback each have one PSRAM queue; one producer and one consumer per
// direction may run on different tasks. begin()/end() belong to a single
// control task.
class VoiceAudio {
 public:
  // The local mode's rate, which voice chat runs at.
  static constexpr uint32_t kSampleRate = 16000;
  // PCM rate of the I2S bus: this session's while one runs, else the rate a
  // playback session would get now (a connected headset's, or kSampleRate).
  // Callers that play their own audio resample to this after begin().
  uint32_t sampleRate() const;

  // What a session is for. Playback (the default) goes to a connected
  // headset; Chat records the mic too, so with a headset it needs the
  // headset's mic (Settings › 声音与蓝牙) or falls back to the device.
  enum class Purpose : uint8_t { Playback, Chat, SystemPlayback };

  VoiceAudio();

  // Board audio capabilities: speaker output, microphone input, or both together.
  static bool hasSpeaker();
  static bool hasMic();
  static bool supported();

  // Wakes the audio module (it needs ~0.7 s before it takes the I2S mode).
  // Call it first thing when a chat opens so that wait overlaps the network
  // handshake; begin() then only waits for what is left of it.
  bool prepare(Purpose purpose = Purpose::Playback);
  bool begin(Purpose purpose = Purpose::Playback);
  // SystemPlayback is an exclusive lease. Legacy teardown cannot close its device.
  void end(Purpose purpose = Purpose::Playback);
  // Actual media samples accepted by I2S (excludes synthetic silence), modulo 2^32.
  uint32_t deliveredSamples() const { return delivered_.load(); }
  bool legacyReserved() const { return lease_.load() == 1; }
  bool txHealthy() const { return txHealthy_.load(); }
  bool active() const { return active_; }
  // This session plays to a Bluetooth headset (not the device speaker).
  bool headsetRoute() const { return active_ && route_ != 0; }

  // Mic samples are queued only while capture is on (dropped otherwise).
  void setCapture(bool on);
  size_t readMic(int16_t* dst, size_t maxSamples, uint32_t timeoutMs);
  // Drops queued mic audio (e.g. the speaker's own echo after playback).
  void flushMic();

  // Queues audio for playback; blocks up to timeoutMs while the queue is full.
  size_t writeSpeaker(const int16_t* src, size_t samples, uint32_t timeoutMs, Purpose purpose = Purpose::Playback);
  // Drops queued playback (barge-in / cancel).
  void flushSpeaker();
  // True once everything queued has been handed to the I2S DMA.
  bool speakerIdle() const;

  // The mic is echo-cancelled against the speaker this session: what it
  // hears while a reply plays is (mostly) the user, not the reply.
  bool echoCancelling() const { return aec_.active(); }
  // Debug: echo cancellation in sessions started after this call (esp-sr
  // aec_mode_t, or -1 for off) and the reference delay.
  void setEchoCancel(int mode, int delayMs) {
    aecMode_ = mode;
    aecDelayMs_ = delayMs;
  }

  void setVolume(uint8_t percent) { volume_ = percent > 100 ? 100 : percent; }
  uint8_t volume() const { return volume_; }
  // Peak |sample| of the most recent 20 ms mic frame (0..32767).
  uint16_t micPeak() const { return micPeak_; }
  // Mean |sample| (after volume) of the frame playing now; 0 when silent.
  // Barge-in detection compares the mic against it to tell echo from speech.
  uint16_t speakerLevel() const { return speakerLevel_; }

  // The speaker amplifier (TCA9555 P0.4; P0.1 routes it to the module).
  static bool setAmplifier(bool on);
  // Frames per second on the I2S word clock the module drives right now,
  // counted over windowMs; 0 without a clock or while a session holds the
  // bus. measureBitClock(): the bit clock in Hz (10 ms window).
  static uint32_t measureFrameRate(uint32_t windowMs);
  static uint32_t measureBitClock();

 private:
  static void rxTask(void* self);
  static void txTask(void* self);
  void rxLoop();
  void txLoop();

  bobo::audio::In rx_;
  bobo::audio::Out tx_;
  bobo::audio::Pipe mic_ = nullptr;
  bobo::audio::Pipe speaker_ = nullptr;
  // What the speaker played, sample by sample, for the echo canceller.
  bobo::audio::Pipe ref_ = nullptr;
  EchoCanceller aec_;
  int aecMode_;
  int aecDelayMs_;
  bobo::os::TaskHandle rxHandle_ = nullptr;
  bobo::os::TaskHandle txHandle_ = nullptr;
  std::atomic<uint32_t> lease_{0};  // idle, legacy PCM/voice, system decoder
  std::atomic<uint32_t> delivered_{0};
  std::atomic<bool> txHealthy_{false};
  std::atomic<bool> active_{false};
  bool prepared_ = false;
  // bt::Route of this session (0 the device speaker) and its bus rate.
  uint8_t route_ = 0;
  uint32_t rate_ = kSampleRate;
  // Audio task stacks in PSRAM, allocated once (see PsramTask). BoBoLite (no
  // PSRAM, no speaker): no echo canceller runs, so the capture task gets 4 KB of
  // internal RAM, freed again when the session ends.
#if defined(BOBO_LITE) && BOBO_LITE
  PsramTask rxStack_{4096};
#else
  PsramTask rxStack_{8192};  // runs the echo canceller
#endif
  PsramTask txStack_{4096};
  std::atomic<bool> running_{false};
  std::atomic<bool> capture_{false};
  std::atomic<bool> playing_{false};
  std::atomic<bool> flushSpeaker_{false};
  std::atomic<uint8_t> volume_{70};
  std::atomic<uint16_t> micPeak_{0};
  std::atomic<uint16_t> speakerLevel_{0};
  std::atomic<uint8_t> tasksRunning_{0};
};

VoiceAudio& voiceAudio();

// The volume (0..100) of the output in use: a connected Bluetooth headset
// (SETTINGS.headsetVolume) or the device speaker (SETTINGS.speakerVolume).
// While a session runs, its route decides.
uint8_t outputVolume();
// Sets that output's volume: live, and in its setting. Callers save the
// settings once the user is done.
void setSpeakerVolume(int percent);

}  // namespace voice

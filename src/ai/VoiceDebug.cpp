#include "VoiceDebug.h"

#include <Arduino.h>
#include <Logging.h>
#include <Memory.h>
#include <bobo/mem.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "AiProviderSettings.h"
#include "CrossPointSettings.h"
#include "VoiceAssistant.h"
#include "VoiceAudio.h"
#include <bobo/time.h>
namespace voice {
namespace {

constexpr uint32_t kRate = VoiceAudio::kSampleRate;

int argSeconds(const char* arg, int fallback) {
  const char* colon = strchr(arg, ':');
  const int v = colon ? atoi(colon + 1) : 0;
  return v > 0 && v <= 30 ? v : fallback;
}

// TONE plays only; the rest records (a headset session needs its mic).
bool ensureAudio(const VoiceAudio::Purpose purpose = VoiceAudio::Purpose::Chat) {
  if (voiceAudio().begin(purpose)) return true;
  logSerial.println("VOICE_ERR:begin");
  return false;
}

void waitSpeakerIdle(uint32_t timeoutMs) {
  const uint32_t start = bobo::time::millis();
  while (!voiceAudio().speakerIdle() && bobo::time::millis() - start < timeoutMs) bobo::time::delay(20);
}

// Records `seconds` into a PSRAM buffer; caller frees with heap_caps_free.
int16_t* record(int seconds, size_t& samples) {
  samples = kRate * seconds;
  auto* pcm = static_cast<int16_t*>(bobo::mem::alloc(samples * sizeof(int16_t), bobo::mem::Psram));
  if (!pcm) return nullptr;
  auto& a = voiceAudio();
  a.flushMic();
  a.setCapture(true);
  size_t got = 0;
  const uint32_t deadline = bobo::time::millis() + seconds * 1000 + 2000;
  while (got < samples && bobo::time::millis() < deadline) got += a.readMic(pcm + got, samples - got, 100);
  a.setCapture(false);
  samples = got;
  return pcm;
}

void tone(const char* arg) {
  const char* colon = strchr(arg, ':');
  const int hz = colon ? std::max(100, atoi(colon + 1)) : 440;
  if (!ensureAudio(VoiceAudio::Purpose::Playback)) return;
  // At the bus rate: a headset link need not run at 16 kHz.
  const uint32_t rate = voiceAudio().sampleRate();
  logSerial.printf("VOICE_TONE_RATE:%u headset=%d\n", unsigned(rate), voiceAudio().headsetRoute() ? 1 : 0);
  int16_t frame[320];
  const size_t total = rate * 3 / 2;
  for (size_t i = 0; i < total; i += 320) {
    for (size_t k = 0; k < 320; ++k) {
      frame[k] = static_cast<int16_t>(9000 * sinf(2.0f * float(M_PI) * hz * float(i + k) / rate));
    }
    voiceAudio().writeSpeaker(frame, 320, 500);
  }
  waitSpeakerIdle(4000);
  logSerial.printf("VOICE_TONE_DONE:%d\n", hz);
}

void level(const char* arg) {
  const int seconds = argSeconds(arg, 5);
  if (!ensureAudio()) return;
  constexpr size_t kWindow = kRate / 4;  // 250 ms
  auto* buf = static_cast<int16_t*>(bobo::mem::alloc(kWindow * sizeof(int16_t), bobo::mem::Psram));
  if (!buf) {
    logSerial.println("VOICE_ERR:oom");
    return;
  }
  auto& a = voiceAudio();
  a.flushMic();
  a.setCapture(true);
  for (int i = 0; i < seconds * 4; ++i) {
    size_t got = 0;
    const uint32_t deadline = bobo::time::millis() + 1000;
    while (got < kWindow && bobo::time::millis() < deadline) got += a.readMic(buf + got, kWindow - got, 100);
    double sum = 0;
    int peak = 0;
    for (size_t k = 0; k < got; ++k) {
      sum += double(buf[k]) * buf[k];
      peak = std::max(peak, std::abs(int(buf[k])));
    }
    logSerial.printf("VOICE_LEVEL t=%d samples=%u rms=%d peak=%d\n", i * 250, unsigned(got),
                     got ? int(std::sqrt(sum / got)) : 0, peak);
  }
  a.setCapture(false);
  bobo::mem::free(buf);
}

// Plays speech-like noise bursts and reports the mic level meanwhile; with
// echo cancellation on, the canceller logs the echo it removed and its lag.
void echoTest(const char* arg) {
  const int seconds = argSeconds(arg, 4);
  if (!ensureAudio()) return;
  const size_t total = kRate * seconds;
  auto* pcm = static_cast<int16_t*>(bobo::mem::alloc(total * sizeof(int16_t), bobo::mem::Psram));
  if (!pcm) {
    logSerial.println("VOICE_ERR:oom");
    return;
  }
  uint32_t seed = 12345;
  for (size_t i = 0; i < total; ++i) {
    seed = seed * 1664525 + 1013904223;
    const bool on = (i % (kRate / 4)) < kRate * 3 / 20;  // 150 ms on, 100 ms off
    pcm[i] = on ? static_cast<int16_t>(static_cast<int32_t>(seed >> 16) % 8000 - 4000) : 0;
  }
  logSerial.printf("VOICE_AECTEST aec=%d\n", voiceAudio().echoCancelling());
  for (size_t off = 0; off < total;) off += voiceAudio().writeSpeaker(pcm + off, total - off, 1000);
  char levelArg[16];
  snprintf(levelArg, sizeof(levelArg), "LEVEL:%d", seconds + 1);
  level(levelArg);
  waitSpeakerIdle(3000);
  bobo::mem::free(pcm);
  logSerial.println("VOICE_AECTEST_DONE");
}

void dump(const char* arg) {
  const int seconds = argSeconds(arg, 3);
  if (!ensureAudio()) return;
  logSerial.printf("VOICE_RECORDING:%d\n", seconds);
  size_t samples = 0;
  int16_t* pcm = record(seconds, samples);
  if (!pcm) {
    logSerial.println("VOICE_ERR:oom");
    return;
  }
  logSerial.printf("VOICE_DUMP_START:%u\n", unsigned(samples * sizeof(int16_t)));
  logSerial.write(reinterpret_cast<const uint8_t*>(pcm), samples * sizeof(int16_t));
  logSerial.println("VOICE_DUMP_END");
  bobo::mem::free(pcm);
}

void echo(const char* arg) {
  const int seconds = argSeconds(arg, 3);
  if (!ensureAudio()) return;
  logSerial.printf("VOICE_RECORDING:%d\n", seconds);
  size_t samples = 0;
  int16_t* pcm = record(seconds, samples);
  if (!pcm) {
    logSerial.println("VOICE_ERR:oom");
    return;
  }
  logSerial.printf("VOICE_PLAYING:%u\n", unsigned(samples));
  for (size_t off = 0; off < samples;) off += voiceAudio().writeSpeaker(pcm + off, samples - off, 1000);
  waitSpeakerIdle(seconds * 1000 + 3000);
  bobo::mem::free(pcm);
  logSerial.println("VOICE_ECHO_DONE");
}

}  // namespace

void debugCommand(const char* arg) {
  if (!VoiceAudio::hasMic() && !VoiceAudio::hasSpeaker()) {
    logSerial.println("VOICE_ERR:unsupported");
  } else if (!strncmp(arg, "TONE", 4)) {
    if (!VoiceAudio::hasSpeaker()) {
      logSerial.println("VOICE_ERR:unsupported");
      return;
    }
    tone(arg);
  } else if (!strncmp(arg, "LEVEL", 5)) {
    if (!VoiceAudio::hasMic()) {
      logSerial.println("VOICE_ERR:unsupported");
      return;
    }
    level(arg);
  } else if (!strncmp(arg, "AECTEST", 7)) {
    if (!VoiceAudio::supported()) {
      logSerial.println("VOICE_ERR:unsupported");
      return;
    }
    echoTest(arg);
  } else if (!strncmp(arg, "AEC:", 4)) {
    // AEC:<mode, -1 off>:<reference delay ms>; applies when the audio next
    // starts (VOICE:END first).
    const char* delay = strchr(arg + 4, ':');
    const int mode = atoi(arg + 4);
    const int delayMs = delay ? std::clamp(atoi(delay + 1), 0, 400) : 96;
    voiceAudio().setEchoCancel(mode, delayMs);
    logSerial.printf("VOICE_AEC:%d:%d\n", mode, delayMs);
  } else if (!strncmp(arg, "DUMP", 4)) {
    if (!VoiceAudio::hasMic()) {
      logSerial.println("VOICE_ERR:unsupported");
      return;
    }
    dump(arg);
  } else if (!strncmp(arg, "ECHO", 4)) {
    if (!VoiceAudio::supported()) {
      logSerial.println("VOICE_ERR:unsupported");
      return;
    }
    echo(arg);
  } else if (!strncmp(arg, "VOL:", 4)) {
    if (!VoiceAudio::hasSpeaker()) {
      logSerial.println("VOICE_ERR:unsupported");
      return;
    }
    voiceAudio().setVolume(static_cast<uint8_t>(atoi(arg + 4)));
    logSerial.printf("VOICE_VOL:%u\n", voiceAudio().volume());
  } else if (!strncmp(arg, "ROUTE:", 6)) {
    const int choice = settings::parseProvider(arg + 6);
    if (choice < 0) {
      logSerial.println("VOICE_ERR:route");
      return;
    }
    if (settings::chooseProvider(SETTINGS.aiVoiceRoute, choice)) SETTINGS.saveToFile();
    logSerial.printf("VOICE_ROUTE:%u\n", SETTINGS.aiVoiceRoute);
  } else if (!strcmp(arg, "START")) {
    if (!VoiceAudio::hasMic()) {
      logSerial.println("VOICE_ERR:unsupported");
      return;
    }
    const bool ok = assistant().start(static_cast<Route>(SETTINGS.aiVoiceRoute));
    logSerial.printf("VOICE_START:%d\n", ok);
  } else if (!strncmp(arg, "SAY:", 4)) {
    assistant().say(arg + 4);
    logSerial.println("VOICE_SAY");
  } else if (!strcmp(arg, "INTERRUPT")) {
    assistant().interrupt();
    logSerial.println("VOICE_INTERRUPT");
  } else if (!strncmp(arg, "BARGE:", 6)) {
    SETTINGS.aiBargeIn = static_cast<uint8_t>(std::clamp(atoi(arg + 6), 0, 1));
    SETTINGS.saveToFile();
    logSerial.printf("VOICE_BARGE:%u\n", SETTINGS.aiBargeIn);
  } else if (!strncmp(arg, "WEBSEARCH:", 10)) {
    SETTINGS.aiWebSearch = atoi(arg + 10) ? 1 : 0;
    SETTINGS.saveToFile();
    logSerial.printf("VOICE_WEBSEARCH:%u\n", SETTINGS.aiWebSearch);
  } else if (!strcmp(arg, "STOP")) {
    assistant().stop();
    logSerial.println("VOICE_STOP");
  } else if (!strcmp(arg, "STATUS")) {
    Snapshot s;
    assistant().snapshot(s);
    logSerial.printf("VOICE_STATUS route=%u vol=%u phase=%s rev=%u mic=%u hasInput=%u hasReply=%u\n",
                     SETTINGS.aiVoiceRoute, unsigned(voiceAudio().volume()), phaseLabel(s.phase), unsigned(s.revision),
                     unsigned(s.micPeak), unsigned(s.user[0] != 0), unsigned(s.reply[0] != 0));
  } else if (!strcmp(arg, "END")) {
    voiceAudio().end();
    logSerial.println("VOICE_END");
  } else {
    logSerial.println("VOICE_ERR:unknown");
  }
}

}  // namespace voice

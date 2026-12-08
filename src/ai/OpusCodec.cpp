#include "OpusCodec.h"

#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <bobo/mem.h>
#include <opus.h>

#include <cstring>

#if defined(BOBO_LITE) && BOBO_LITE
// libopus' pseudo-stack (lib/opus is built with NONTHREADSAFE_PSEUDOSTACK, celt/stack_alloc.h).
extern "C" {
extern char* global_stack;
extern char* scratch_ptr;
}
#endif

namespace voice {
namespace {

#if defined(BOBO_LITE) && BOBO_LITE
// BoBoLite (no PSRAM). The codec's first encode or decode mallocs its pseudo-stack, GLOBAL_STACK_SIZE = 120000
// bytes, and keeps it for good; PSRAM boards place that in PSRAM. Here 120 KB of internal RAM is never free, and
// after a failed malloc the codec would carry on from a null base. So it gets a scratch of ours before its first
// call, sized for what this firmware runs, and freed when the last codec ends. By its ALLOC sites the SILK-only
// encoder (16 kHz, complexity 3, 20 ms) peaks at about 13.4 KB (opus_encode_native, silk_Encode,
// silk_encode_frame_FIX and the pitch analysis under it), the SILK/CELT decoder under 10 KB: 20 KB leaves a
// margin. The scratch is filled with kFill when taken; a call that wrote into its last kGuardBytes fails (better a
// failed recording than a heap overrun), and the deepest use is logged when it is freed - for tuning on hardware.
constexpr size_t kScratchBytes = 20 * 1024;
constexpr size_t kGuardBytes = 2 * 1024;
constexpr uint8_t kFill = 0xA5;
char* scratch = nullptr;
int scratchUsers = 0;  // one task runs Opus at a time (OpusCodec.h)

bool takeScratch() {
  if (scratchUsers > 0) {
    ++scratchUsers;
    return true;
  }
  scratch = static_cast<char*>(bobo::mem::alloc(kScratchBytes, bobo::mem::Psram));  // internal RAM here
  if (!scratch) {
    LOG_ERR("VOICE", "opus: no memory for its %u B scratch", unsigned(kScratchBytes));
    return false;
  }
  memset(scratch, kFill, kScratchBytes);
  global_stack = scratch_ptr = scratch;
  scratchUsers = 1;
  return true;
}

void dropScratch() {
  if (scratchUsers == 0 || --scratchUsers > 0) return;
  size_t used = kScratchBytes;
  while (used > 0 && static_cast<uint8_t>(scratch[used - 1]) == kFill) --used;
  LOG_INF("VOICE", "opus scratch: %u of %u bytes used", unsigned(used), unsigned(kScratchBytes));
  global_stack = scratch_ptr = nullptr;
  bobo::mem::free(scratch);
  scratch = nullptr;
}

// After every call: the codec unwound its pseudo-stack and stayed out of the guard.
bool scratchIntact() {
  if (global_stack != scratch) return false;
  for (size_t i = kScratchBytes - kGuardBytes; i < kScratchBytes; ++i) {
    if (static_cast<uint8_t>(scratch[i]) != kFill) {
      LOG_ERR("VOICE", "opus: scratch guard hit (more than %u B used)", unsigned(kScratchBytes - kGuardBytes));
      return false;
    }
  }
  return true;
}
#else
// PSRAM boards: the codec mallocs its pseudo-stack itself (in PSRAM), as before.
bool takeScratch() { return true; }
void dropScratch() {}
bool scratchIntact() { return true; }
#endif

}  // namespace

bool OpusEnc::begin(uint32_t sampleRate) {
  end();
  if (!takeScratch()) return false;
  scratch_ = true;
  st_ = static_cast<OpusEncoder*>(bobo::mem::alloc(opus_encoder_get_size(1), bobo::mem::Psram));
  if (!st_) {
    end();
    return false;
  }
  const int err = opus_encoder_init(st_, static_cast<opus_int32>(sampleRate), 1, OPUS_APPLICATION_VOIP);
  if (err != OPUS_OK) {
    LOG_ERR("VOICE", "opus_encoder_init: %d", err);
    end();
    return false;
  }
  // Same trade-off as the xiaozhi firmware: speech-grade quality at low CPU.
  opus_encoder_ctl(st_, OPUS_SET_COMPLEXITY(3));
  // lib/opus ships without the CELT encoder (celt_encoder_silk_only.c), so the
  // encoder must never leave SILK, which is what it picks for 16 kHz speech
  // anyway. OPUS_SET_FORCE_MODE(MODE_SILK_ONLY) from opus_private.h.
  constexpr int kSetForceModeRequest = 11002;
  constexpr int kModeSilkOnly = 1000;
  if (opus_encoder_ctl(st_, kSetForceModeRequest, kModeSilkOnly) != OPUS_OK) {
    LOG_ERR("VOICE", "opus: SILK-only mode refused");
    end();
    return false;
  }
  return true;
}

void OpusEnc::end() {
  bobo::mem::free(st_);
  st_ = nullptr;
  if (scratch_) dropScratch();
  scratch_ = false;
}

int OpusEnc::encode(const int16_t* pcm, size_t samples, uint8_t* out, size_t cap) {
  if (!st_) return -1;
  const int bytes = opus_encode(st_, pcm, static_cast<int>(samples), out, static_cast<opus_int32>(cap));
  return scratchIntact() ? bytes : OPUS_INTERNAL_ERROR;
}

bool OpusEnc::setBitrate(const int bitsPerSecond) {
  return st_ && opus_encoder_ctl(st_, OPUS_SET_BITRATE(bitsPerSecond)) == OPUS_OK;
}

bool OpusDec::begin(uint32_t sampleRate) {
  end();
  if (!takeScratch()) return false;
  scratch_ = true;
  st_ = static_cast<OpusDecoder*>(bobo::mem::alloc(opus_decoder_get_size(1), bobo::mem::Psram));
  if (!st_) {
    end();
    return false;
  }
  const int err = opus_decoder_init(st_, static_cast<opus_int32>(sampleRate), 1);
  if (err != OPUS_OK) {
    LOG_ERR("VOICE", "opus_decoder_init: %d", err);
    end();
    return false;
  }
  return true;
}

void OpusDec::end() {
  bobo::mem::free(st_);
  st_ = nullptr;
  if (scratch_) dropScratch();
  scratch_ = false;
}

int OpusDec::decode(const uint8_t* packet, size_t len, int16_t* out, size_t maxSamples) {
  if (!st_) return -1;
  const int samples = opus_decode(st_, packet, static_cast<opus_int32>(len), out, static_cast<int>(maxSamples), 0);
  return scratchIntact() ? samples : OPUS_INTERNAL_ERROR;
}

}  // namespace voice

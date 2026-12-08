#include "EchoCanceller.h"

#include <Logging.h>
#include <bobo/mem.h>

// esp-sr ships with the prebuilt S3 Arduino core only; the ESP32-S31 build
// (IDF 6.1 + Arduino as a component) has no AEC and gets the stub below.
#if __has_include(<esp_aec.h>)
#include <esp_aec.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace voice {
namespace {

// Filter length in AEC chunks; esp-sr recommends 4 (~64 ms of echo tail).
constexpr int kFilterLength = 4;
constexpr size_t kEnvBlock = 64;                // samples per envelope block (4 ms)
constexpr uint32_t kLoudRef = 300;              // mean |ref| above this counts as playback
constexpr uint32_t kReportSamples = 16000 * 3;  // log after ~3 s of playback
constexpr int kMinLag = -10;                    // envelope lags searched, in blocks
constexpr int kMaxLag = 40;

int16_t* allocSamples(size_t n) {
  return static_cast<int16_t*>(bobo::mem::alloc_aligned(16, n * sizeof(int16_t), bobo::mem::Psram));
}

uint32_t meanAbs(const int16_t* pcm, size_t n) {
  uint64_t sum = 0;
  for (size_t i = 0; i < n; ++i) sum += static_cast<uint32_t>(std::abs(static_cast<int>(pcm[i])));
  return n ? static_cast<uint32_t>(sum / n) : 0;
}

}  // namespace

bool EchoCanceller::begin(const uint32_t sampleRate, const int mode) {
  if (handle_) return true;
  aec_config_t cfg = {};
  cfg.mic_num = 1;
  cfg.ref_num = 1;
  cfg.out_num = 1;
  cfg.filter_length = kFilterLength;
  cfg.sample_rate = static_cast<int>(sampleRate);
  cfg.caps = MALLOC_CAP_SPIRAM;
  cfg.mode = static_cast<aec_mode_t>(mode);
  cfg.nlp_level = AEC_NLP_LEVEL_AGGR;
  aec_handle_t* aec = aec_create_from_config(&cfg);
  if (!aec) {
    LOG_ERR("VOICE", "AEC create failed");
    return false;
  }
  handle_ = aec;
  chunk_ = static_cast<size_t>(aec_get_chunksize(aec));
  mic_ = allocSamples(chunk_);
  ref_ = allocSamples(chunk_);
  out_ = allocSamples(chunk_);
  micEnv_ = static_cast<uint16_t*>(bobo::mem::calloc(kEnvBlocks, sizeof(uint16_t), bobo::mem::Psram));
  refEnv_ = static_cast<uint16_t*>(bobo::mem::calloc(kEnvBlocks, sizeof(uint16_t), bobo::mem::Psram));
  if (!mic_ || !ref_ || !out_ || !micEnv_ || !refEnv_) {
    LOG_ERR("VOICE", "AEC: out of memory");
    end();
    return false;
  }
  fill_ = envPos_ = 0;
  inSum_ = outSum_ = refSum_ = 0;
  loudSamples_ = 0;
  LOG_INF("VOICE", "AEC on (mode %d, chunk %u)", mode, unsigned(chunk_));
  return true;
}

void EchoCanceller::end() {
  if (handle_) aec_destroy(static_cast<aec_handle_t*>(handle_));
  handle_ = nullptr;
  bobo::mem::free(mic_);
  bobo::mem::free(ref_);
  bobo::mem::free(out_);
  bobo::mem::free(micEnv_);
  bobo::mem::free(refEnv_);
  mic_ = ref_ = out_ = nullptr;
  micEnv_ = refEnv_ = nullptr;
}

size_t EchoCanceller::process(const int16_t* mic, const int16_t* ref, size_t n, int16_t* out) {
  if (!handle_) return 0;
  size_t produced = 0;
  while (n) {
    const size_t take = std::min(n, chunk_ - fill_);
    memcpy(mic_ + fill_, mic, take * sizeof(int16_t));
    memcpy(ref_ + fill_, ref, take * sizeof(int16_t));
    fill_ += take;
    mic += take;
    ref += take;
    n -= take;
    if (fill_ < chunk_) break;
    fill_ = 0;
    aec_process(static_cast<aec_handle_t*>(handle_), mic_, ref_, out_);
    measure(mic_, ref_, out_);
    memcpy(out + produced, out_, chunk_ * sizeof(int16_t));
    produced += chunk_;
  }
  return produced;
}

void EchoCanceller::measure(const int16_t* mic, const int16_t* ref, const int16_t* out) {
  for (size_t off = 0; off + kEnvBlock <= chunk_; off += kEnvBlock) {
    micEnv_[envPos_] = static_cast<uint16_t>(meanAbs(mic + off, kEnvBlock));
    refEnv_[envPos_] = static_cast<uint16_t>(meanAbs(ref + off, kEnvBlock));
    envPos_ = (envPos_ + 1) % kEnvBlocks;
  }
  const uint32_t refLevel = meanAbs(ref, chunk_);
  if (refLevel < kLoudRef) return;
  inSum_ += meanAbs(mic, chunk_);
  outSum_ += meanAbs(out, chunk_);
  refSum_ += refLevel;
  loudSamples_ += chunk_;
  if (loudSamples_ < kReportSamples) return;

  // Pearson correlation of the envelopes over the last second, per lag.
  int bestLag = 0;
  float best = -2;
  for (int lag = kMinLag; lag <= kMaxLag; ++lag) {
    float sm = 0, sr = 0, smm = 0, srr = 0, smr = 0;
    int count = 0;
    for (int t = std::max(0, lag); t < static_cast<int>(kEnvBlocks) + std::min(0, lag); ++t) {
      const float m = micEnv_[(envPos_ + t) % kEnvBlocks];
      const float r = refEnv_[(envPos_ + t - lag + kEnvBlocks) % kEnvBlocks];
      sm += m;
      sr += r;
      smm += m * m;
      srr += r * r;
      smr += m * r;
      ++count;
    }
    const float cov = smr - sm * sr / count;
    const float var = (smm - sm * sm / count) * (srr - sr * sr / count);
    const float corr = var > 0 ? cov / std::sqrt(var) : 0;
    if (corr > best) {
      best = corr;
      bestLag = lag;
    }
  }
  const uint32_t chunks = loudSamples_ / chunk_;
  const uint32_t in = static_cast<uint32_t>(inSum_ / chunks);
  const uint32_t outLevel = static_cast<uint32_t>(outSum_ / chunks);
  const float erle = outLevel ? 20 * std::log10(float(std::max<uint32_t>(in, 1)) / float(outLevel)) : 99;
  LOG_INF("VOICE", "AEC echo %u -> %u (%.1f dB), ref %u, lag %d ms (r=%.2f)", unsigned(in), unsigned(outLevel), erle,
          unsigned(refSum_ / chunks), bestLag * int(kEnvBlock * 1000 / 16000), best);
  inSum_ = outSum_ = refSum_ = 0;
  loudSamples_ = 0;
}

}  // namespace voice

#else

namespace voice {

bool EchoCanceller::begin(uint32_t, int) {
  LOG_ERR("VOICE", "AEC: esp-sr is not available on this target");
  return false;
}

void EchoCanceller::end() {}

size_t EchoCanceller::process(const int16_t*, const int16_t*, size_t, int16_t*) { return 0; }

void EchoCanceller::measure(const int16_t*, const int16_t*, const int16_t*) {}

}  // namespace voice

#endif

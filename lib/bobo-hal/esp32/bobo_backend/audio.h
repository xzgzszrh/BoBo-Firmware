// bobo-hal ESP32 backend for <bobo/audio.h>: the Metalio boards' audio path. Both boards (3.97" S3, 4.7" S31) play
// and record through their Bluetooth audio module: a separate chip that clocks one I2S bus with the ESP32 as slave,
// in its local mode (device speaker + mic) and with a headset alike (src/audio/BluetoothAudio.h switches the module;
// the bus only changes rate). So the link is one I2S controller, `route` is not needed to open it, and the slots are
// the module's: 32-bit stereo, mic in the left slot. Every function is, token for token, the code src/ai/VoiceAudio.cpp
// ran before bobo::audio (pins and amplifier from its BusPins table, the I2S setup from begin(), the teardown from
// end(), the read/write calls of its rx/tx loops, the pulse counter from countEdges(), the stream buffer calls of
// its queues), always inlined there. Included at the end of <bobo/audio.h>.
//
// Every other board (the button boards, JianShu Y1 first) has no output at all and, where its BoardConfig profile
// names one (MicInput::Pdm), a PDM microphone: the link is then record-only - I2S0 as PDM RX master, the hardware
// PDM-to-PCM filter giving 16-bit mono PCM at the session's rate (16 kHz), one slot per frame - opened, clocked and
// powered only while a session records (VoiceAudio::begin() .. end()). kHasSpeaker is false there, kHasMic follows
// the profile, and kSupported (speaker AND mic) stays false. The setup follows the SDK's Microphone library
// (freeink-sdk/libs/hardware/Microphone), which the app does not link. Where the profile's microphone is analog on
// ADC1 instead (MicInput::Adc, BOBO_AUDIO_ADC_MIC: the E39P1), the record-only link is ADC1 in continuous (DMA)
// mode, sharing the unit with the key ladder - see "the link: record only, an analog microphone" below.
//
// The board headers are included through macro names on purpose: PlatformIO's library finder (LDF, chain mode)
// reads #include lines as text, and a plain #include <MetalioEInk4Board.h> here would make the board library a
// dependency of bobo-hal and move it in the link (the library finder's link-order trap). The project keeps finding the board
// libraries where it did before - through the anchor #include lines left in src/ai/VoiceAudio.cpp (inside #if 0).
// <BoardConfig.h> is a bobo-hal dependency already (bobo_backend/input.h).
#pragma once

#include <bobo/log.h>
#include <driver/i2s_std.h>
#include <driver/pulse_cnt.h>
#include <freertos/FreeRTOS.h>
#include <freertos/stream_buffer.h>

#include <cstdint>

#if FREEINK_DEVICE_METALIO_EINK4
#define BOBO_AUDIO_BOARD_H <MetalioEInk4Board.h>
#include BOBO_AUDIO_BOARD_H
#elif FREEINK_DEVICE_METALIO_EINK4PLUS
#define BOBO_AUDIO_BOARD_H <MetalioPlusBoard.h>
#include BOBO_AUDIO_BOARD_H
#else
// No audio module: a record-only microphone where the profile has one - PDM, or analog on ADC1 where
// BOBO_AUDIO_ADC_MIC (<bobo_backend/audio_fwd.h>). BOBO_AUDIO_PDM_MIC marks this record-only branch.
#define BOBO_AUDIO_PDM_MIC 1
#include <BoardConfig.h>
#include <driver/gpio.h>
#include <driver/i2s_pdm.h>
#include <bobo/audio_fwd.h>
#if BOBO_AUDIO_ADC_MIC
#include <esp_adc/adc_continuous.h>
#include <esp_heap_caps.h>
#include <soc/soc_caps.h>

#include <atomic>
// The SDK's key reader lends ADC1 to the recording (InputManager::setAdcShareHook). Through a macro name like the
// board headers above: InputManager is in the build already (lib/hal's HalGPIO.h), and bobo-hal adds no LDF edge.
#define BOBO_AUDIO_INPUT_H <InputManager.h>
#include BOBO_AUDIO_INPUT_H
#endif
#endif
#ifndef BOBO_AUDIO_PDM_MIC
#define BOBO_AUDIO_PDM_MIC 0
#endif

extern "C" void delay(uint32_t);  // Arduino core (countEdges waits with it, as before)

namespace bobo::audio {

// ---- the board --------------------------------------------------------------------------------------------------
namespace detail {
struct BusPins {
  int bclk, ws, dout, din;
};
}  // namespace detail

// Vendor board configs (reference/Metalio-E-INK4*/main/boards/*/config.h).
#if FREEINK_DEVICE_METALIO_EINK4
inline constexpr bool kHasSpeaker = true;
inline constexpr bool kHasMic = true;
inline constexpr detail::BusPins kBusPins{6, 43, 7, 17};
// P0.1 low routes the speaker to the ESP32, P0.4 enables the amplifier.
BOBO_INLINE bool amplifier(bool on) { return freeink::metalio::setAmplifier(on); }
#elif FREEINK_DEVICE_METALIO_EINK4PLUS
inline constexpr bool kHasSpeaker = true;
inline constexpr bool kHasMic = true;
inline constexpr detail::BusPins kBusPins{MPLUS_I2S_BCLK_GPIO, MPLUS_I2S_WS_GPIO, MPLUS_I2S_DOUT_GPIO,
                                          MPLUS_I2S_DIN_GPIO};
BOBO_INLINE bool amplifier(bool on) {
  mplus_set_amplifier(on);
  return true;
}
#else
// No speaker. The microphone is the compile-time profile's: a PDM mic (JianShu Y1: CLK GPIO45, DATA GPIO46) or,
// with BOBO_AUDIO_ADC_MIC, an analog one on ADC1 (E39P1: GPIO1 = ADC1_CH0) - the same test the SDK's
// FREEINK_CAP_MIC makes; open() takes the pins from BoardConfig::ACTIVE.mic.
inline constexpr bool kHasSpeaker = false;
inline constexpr bool kHasMic =
    FREEINK_CAP_MIC && ::BoardConfig::DEFAULT_DEVICE.mic.input ==
                           (BOBO_AUDIO_ADC_MIC ? ::BoardConfig::MicInput::Adc : ::BoardConfig::MicInput::Pdm);
inline constexpr detail::BusPins kBusPins{-1, -1, -1, -1};
BOBO_INLINE bool amplifier(bool) { return false; }
#endif
// Speaker and microphone together (voice::VoiceAudio::supported()).
inline constexpr bool kSupported = kHasSpeaker && kHasMic;

// Play-only sessions run at the link rate, as every session.
inline constexpr uint32_t kMediaRate = 0;
// 4 DMA descriptors x 240 frames, plus ~100 ms the module takes to play them out.
BOBO_INLINE uint32_t outputDelayFrames(uint32_t rate) { return 960 + rate / 10; }

inline constexpr int kWordClockPin = kBusPins.ws;
inline constexpr int kBitClockPin = kBusPins.bclk;

// Edges on `pin` over windowMs (the pulse counter accumulates past its 16-bit range). The pin is only read; I2S
// claims it again in open().
BOBO_INLINE uint32_t countEdges(const int pin, const uint32_t windowMs) {
  if (pin < 0) return 0;
  pcnt_unit_config_t unitCfg = {};
  unitCfg.low_limit = -1;
  unitCfg.high_limit = 30000;
  unitCfg.flags.accum_count = 1;
  pcnt_unit_handle_t unit = nullptr;
  if (pcnt_new_unit(&unitCfg, &unit) != ESP_OK) return 0;
  pcnt_chan_config_t chanCfg = {};
  chanCfg.edge_gpio_num = pin;
  chanCfg.level_gpio_num = -1;
  pcnt_channel_handle_t chan = nullptr;
  int count = 0;
  if (pcnt_new_channel(unit, &chanCfg, &chan) == ESP_OK &&
      pcnt_channel_set_edge_action(chan, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_HOLD) == ESP_OK &&
      pcnt_unit_add_watch_point(unit, unitCfg.high_limit) == ESP_OK && pcnt_unit_enable(unit) == ESP_OK) {
    pcnt_unit_clear_count(unit);
    pcnt_unit_start(unit);
    delay(windowMs);
    pcnt_unit_get_count(unit, &count);
    pcnt_unit_stop(unit);
    pcnt_unit_disable(unit);
  }
  if (chan) pcnt_del_channel(chan);
  pcnt_del_unit(unit);
  return count > 0 ? static_cast<uint32_t>(count) : 0;
}

#if BOBO_AUDIO_PDM_MIC
// ---- link frames: the PDM microphone ----------------------------------------------------------------------------
// The PDM-to-PCM filter delivers 16-bit mono PCM: one slot per frame, already the session's format.
using Slot = int16_t;
inline constexpr size_t kSlotsPerFrame = 1;

namespace detail {
BOBO_INLINE int16_t saturate(int32_t v) {
  return v > INT16_MAX ? INT16_MAX : v < INT16_MIN ? INT16_MIN : static_cast<int16_t>(v);
}

// The filter's PCM sits low and carries a DC offset: read() takes the offset out (a one-pole tracker, ~10 ms
// to settle, primed with the first sample of a session) and applies this gain, saturated. Not yet measured on a
// Y1 (CMD:VOICE:LEVEL shows the levels): 8 = +18 dB puts speech at arm's length around -30 dBFS for a typical
// -26 dBFS-sensitivity PDM mic.
inline constexpr int32_t kPdmGain = 8;
inline int32_t pdmDcQ8 = 0;  // capture task only
inline bool pdmPrimed = false;

BOBO_INLINE void conditionMic(int16_t* pcm, size_t n) {
  int32_t dc = pdmDcQ8;
  if (n && !pdmPrimed) {
    dc = static_cast<int32_t>(pcm[0]) * 256;
    pdmPrimed = true;
  }
  for (size_t i = 0; i < n; ++i) {
    const int32_t x = static_cast<int32_t>(pcm[i]) * 256;
    dc += (x - dc) / 1024;
    pcm[i] = saturate((x - dc) / 256 * kPdmGain);
  }
  pdmDcQ8 = dc;
}

// The profile's mic power-enable pin, if it has one (the Y1's mic has none: the PDM clock wakes it).
BOBO_INLINE void micPower(const ::BoardConfig::MicConfig& mic, bool on) {
  if (mic.enable < 0) return;
  const auto pin = static_cast<gpio_num_t>(mic.enable);
  gpio_set_direction(pin, GPIO_MODE_OUTPUT);
  gpio_set_level(pin, on == mic.enableActiveHigh ? 1 : 0);
}
}  // namespace detail

BOBO_INLINE int16_t micSample(Slot slot, int extraShift = 0) { return static_cast<int16_t>(slot >> extraShift); }

// No output; kept so the playback task compiles (VoiceAudio never runs it without a speaker).
BOBO_INLINE Slot speakerSample(int16_t s, uint8_t volume) {
  return static_cast<Slot>(static_cast<int32_t>(s) * volume * volume / 10000);
}

BOBO_INLINE int16_t playedSample(Slot slot) { return slot; }

BOBO_INLINE void setFrame(Slot* frame, Slot slot) { frame[0] = slot; }

#if BOBO_AUDIO_ADC_MIC
// ---- the link: record only, an analog microphone on ADC1 (E39P1) -----------------------------------------------
// The E39P1's microphone is analog on GPIO1 (ADC1_CH0). Its six keys are a resistor ladder on GPIO9 (ADC1_CH8) that
// the SDK's InputManager reads with analogRead() (ESP-IDF oneshot), and the battery is on GPIO10 (ADC1_CH9).
// Why continuous (DMA) mode with the ladder in its pattern:
//   - 16 kHz needs a conversion every 62.5 us. The vendor firmware (ai-reader-main VoiceRecorderActivity /
//     MicTestActivity, MIT, CrossPoint lineage) spins analogRead() on its UI task in 100 ms batches and polls the
//     keys between batches: audio is lost in every gap and the UI stalls while it records. A timer-driven oneshot
//     read costs a critical section of tens of us per sample and collides with InputManager's own oneshot reads
//     (adc_oneshot_read only try-locks ADC1; the loser returns 0, which the ladder reads as its lowest key).
//   - Continuous mode times the conversions in hardware and DMAs them out 4 ms at a time: exact spacing, almost no
//     CPU. While it runs ADC1 is locked against oneshot reads, so the ladder's analogRead() would fail. The pattern
//     therefore alternates the microphone and the ladder ([mic, ladder] at twice the session rate: each at 16 kHz,
//     the microphone's samples evenly spaced); read() keeps the ladder's latest reading and InputManager takes it
//     through InputManager::setAdcShareHook (installed before ADC1 is taken, removed after it is given back), so
//     every key - 确认 / 返回 included, which stop or cancel a recording - keeps working while a session records.
//     The battery (CH9) is not sampled then: the key reader keeps its last VBAT, the battery poll its last level.
//   - The ADC runs only while a session records (open() .. close()); outside that, every read is oneshot as before.
// PCM: 12-bit raw at 12 dB, the DC taken out by a one-pole tracker (~64 ms, primed with the first sample, as on the
// PDM path) and x8, the vendor's (raw - 2048) << 3 (the 12-bit full scale lands at -6 dBFS): 16-bit mono at the
// session's rate, one slot per frame, the format VoiceAudio's rx loop expects. Not yet measured on an E39P1
// (CMD:VOICE:LEVEL shows the levels).
// Rate: the S3's ADC clock is APB / 16 = 5 MHz, divided by an integer: 2 x 16 kHz asks for 156.25 and gets 156,
// so a session runs ~0.16 % fast (16026 Hz). APB follows the CPU below 80 MHz; the recording pages keep the CPU at
// full speed (preventAutoSleep), and open() runs at full speed, when the divider is set.
// Internal RAM per session: DMA 5 x 512 B, the driver's ring 3 KB, read()'s scratch 512 B and ~0.5 KB of driver
// state - about 6.6 KB.
namespace detail {
inline constexpr uint32_t kAdcResultBytes = SOC_ADC_DIGI_RESULT_BYTES;  // one conversion result (TYPE2)
inline constexpr uint32_t kAdcFrameBytes = 128 * kAdcResultBytes;       // one DMA frame: 4 ms of [mic, ladder]
inline constexpr uint32_t kAdcStoreBytes = 6 * kAdcFrameBytes;          // the driver's ring: 24 ms
inline constexpr int32_t kAdcGain = 8;
// Written by open() before the capture task starts, then read by it.
inline int adcMicChannel = -1;
inline int adcKeyChannel = -1;  // the ladder's channel in the pattern, -1 none
inline int adcKeyPin = -1;
inline uint8_t* adcScratch = nullptr;
inline bool adcHooked = false;
inline bool adcStarted = false;
// The ladder's latest reading: capture task -> InputManager's task.
inline std::atomic<int> adcKeyRaw{-1};
// The DC tracker, Q8 (capture task only).
inline int32_t adcDcQ8 = 0;
inline bool adcPrimed = false;

// InputManager::AdcShareHook while the link holds ADC1.
inline int adcShare(const int pin) {
  const int raw = pin == adcKeyPin ? adcKeyRaw.load(std::memory_order_relaxed) : -1;
  return raw >= 0 ? raw : ::InputManager::kAdcNoValue;
}

// Conversion results -> the microphone's PCM (at most `room` samples) and the ladder's latest reading. Results of
// another unit or channel (the S3 flags an invalid one with a channel outside the pattern) are skipped.
BOBO_INLINE size_t takeAdc(const uint8_t* raw, const uint32_t bytes, int16_t* pcm, const size_t room) {
  const auto* results = reinterpret_cast<const adc_digi_output_data_t*>(raw);
  size_t n = 0;
  int key = -1;
  int32_t dc = adcDcQ8;
  for (uint32_t i = 0; i < bytes / kAdcResultBytes; ++i) {
    const adc_digi_output_data_t& r = results[i];
    if (r.type2.unit != 0) continue;
    const int channel = static_cast<int>(r.type2.channel);
    if (channel == adcMicChannel) {
      const int32_t x = static_cast<int32_t>(r.type2.data) * 256;
      if (!adcPrimed) {
        dc = x;
        adcPrimed = true;
      }
      dc += (x - dc) / 1024;
      if (n < room) pcm[n++] = saturate((x - dc) * kAdcGain / 256);
    } else if (channel == adcKeyChannel) {
      key = static_cast<int>(r.type2.data);
    }
  }
  adcDcQ8 = dc;
  if (key >= 0) adcKeyRaw.store(key, std::memory_order_relaxed);
  return n;
}
}  // namespace detail

// There is nothing to play to, so a Play-only session cannot open and `out` stays null.
BOBO_INLINE bool open(In& in, Out& out, const uint32_t& rate, Route, Direction direction) {
  out.handle = nullptr;
  in.handle = nullptr;
  const ::BoardConfig::MicConfig& mic = ::BoardConfig::ACTIVE.mic;
  adc_unit_t unit = ADC_UNIT_2;
  adc_channel_t micChannel = ADC_CHANNEL_0;
  if (!kHasMic || !(static_cast<uint8_t>(direction) & static_cast<uint8_t>(Direction::Record)) ||
      mic.input != ::BoardConfig::MicInput::Adc || mic.data < 0 ||
      adc_continuous_io_to_channel(mic.data, &unit, &micChannel) != ESP_OK || unit != ADC_UNIT_1) {
    LOG_ERR("VOICE", "no microphone link on this board");
    return false;
  }
  // The key ladder joins the pattern when it is on ADC1 too (see above).
  const int keyPin = ::BoardConfig::ACTIVE.inputStyle == ::BoardConfig::InputStyle::E39P1AdcLadder
                         ? ::BoardConfig::ACTIVE.input.adcLadderPin
                         : -1;
  adc_channel_t keyChannel = ADC_CHANNEL_0;
  unit = ADC_UNIT_2;
  const bool keys = keyPin >= 0 && adc_continuous_io_to_channel(keyPin, &unit, &keyChannel) == ESP_OK &&
                    unit == ADC_UNIT_1 && keyChannel != micChannel;
  detail::adcScratch =
      static_cast<uint8_t*>(heap_caps_malloc(detail::kAdcFrameBytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  adc_continuous_handle_cfg_t handleCfg = {};
  handleCfg.max_store_buf_size = detail::kAdcStoreBytes;
  handleCfg.conv_frame_size = detail::kAdcFrameBytes;
  adc_continuous_handle_t adc = nullptr;
  if (!detail::adcScratch || adc_continuous_new_handle(&handleCfg, &adc) != ESP_OK) {
    LOG_ERR("VOICE", "ADC driver: out of memory");
    return false;  // the caller's close() frees what was taken
  }
  in.adc = adc;
  adc_digi_pattern_config_t pattern[2] = {};
  pattern[0].atten = ADC_ATTEN_DB_12;
  pattern[0].channel = static_cast<uint8_t>(micChannel);
  pattern[0].unit = ADC_UNIT_1;
  pattern[0].bit_width = SOC_ADC_DIGI_MAX_BITWIDTH;
  pattern[1] = pattern[0];
  pattern[1].channel = static_cast<uint8_t>(keyChannel);
  adc_continuous_config_t cfg = {};
  cfg.pattern_num = keys ? 2 : 1;
  cfg.adc_pattern = pattern;
  cfg.sample_freq_hz = rate * cfg.pattern_num;
  cfg.conv_mode = ADC_CONV_SINGLE_UNIT_1;
  cfg.format = ADC_DIGI_OUTPUT_FORMAT_TYPE2;
  if (adc_continuous_config(adc, &cfg) != ESP_OK) {
    LOG_ERR("VOICE", "ADC continuous config failed");
    return false;
  }
  detail::adcMicChannel = static_cast<int>(micChannel);
  detail::adcKeyChannel = keys ? static_cast<int>(keyChannel) : -1;
  detail::adcKeyPin = keys ? keyPin : -1;
  detail::adcKeyRaw.store(-1, std::memory_order_relaxed);
  detail::adcDcQ8 = 0;
  detail::adcPrimed = false;
  detail::micPower(mic, true);
  if (mic.enable >= 0) delay(10);  // the rail settles before the first conversion
  // The keys first: from here on InputManager takes the ladder from the capture, never from analogRead().
  ::InputManager::setAdcShareHook(&detail::adcShare);
  detail::adcHooked = true;
  if (adc_continuous_start(adc) != ESP_OK) {
    LOG_ERR("VOICE", "ADC continuous start failed");
    return false;
  }
  detail::adcStarted = true;
  return true;
}

BOBO_INLINE void close(In& in, Out& out) {
  if (auto adc = in.adc) {
    if (detail::adcStarted) adc_continuous_stop(adc);  // ADC1 goes back to oneshot reads
    adc_continuous_deinit(adc);
  }
  detail::adcStarted = false;
  if (detail::adcHooked) {
    ::InputManager::setAdcShareHook(nullptr);  // after the stop: analogRead() works again
    detail::micPower(::BoardConfig::ACTIVE.mic, false);
    detail::adcHooked = false;
  }
  heap_caps_free(detail::adcScratch);
  detail::adcScratch = nullptr;
  in.adc = nullptr;
  out.handle = in.handle = nullptr;
}

// Waits up to timeoutMs for each piece; a timeout is not an error (got says what arrived).
BOBO_INLINE bool read(In in, void* dst, size_t bytes, size_t* got, uint32_t timeoutMs) {
  *got = 0;
  if (!in.adc || !detail::adcScratch) return false;
  auto* pcm = static_cast<int16_t*>(dst);
  const size_t want = bytes / sizeof(int16_t);
  const uint32_t perSample = detail::adcKeyChannel >= 0 ? 2 : 1;
  constexpr uint32_t kMaxResults = detail::kAdcFrameBytes / detail::kAdcResultBytes;
  size_t n = 0;
  bool ok = true;
  while (n < want) {
    // A run of k results holds at most ceil(k / perSample) microphone samples: never ask for more than fit.
    uint32_t results = static_cast<uint32_t>(want - n - 1) * perSample + 1;
    if (results > kMaxResults) results = kMaxResults;
    uint32_t len = 0;
    const esp_err_t err =
        adc_continuous_read(in.adc, detail::adcScratch, results * detail::kAdcResultBytes, &len, timeoutMs);
    if (err != ESP_OK) {
      ok = err == ESP_ERR_TIMEOUT;
      if (!ok) delay(10);  // a driver that fails at once must not spin the capture loop
      break;
    }
    n += detail::takeAdc(detail::adcScratch, len, pcm + n, want - n);
  }
  *got = n * sizeof(int16_t);
  return ok;
}

#else  // BOBO_AUDIO_ADC_MIC
// ---- the link: record only ---------------------------------------------------------------------------------------
// There is nothing to play to, so a Play-only session cannot open (VoiceAudio never asks for one: kHasSpeaker is
// false) and `out` stays null. The PDM clock - and with it the microphone - runs only while the link is open.
BOBO_INLINE bool open(In& in, Out& out, const uint32_t& rate, Route, Direction direction) {
  out.handle = nullptr;
  const ::BoardConfig::MicConfig& mic = ::BoardConfig::ACTIVE.mic;
  if (!kHasMic || !(static_cast<uint8_t>(direction) & static_cast<uint8_t>(Direction::Record)) ||
      mic.input != ::BoardConfig::MicInput::Pdm || mic.clk < 0 || mic.data < 0) {
    LOG_ERR("VOICE", "no microphone link on this board");
    return false;
  }
  detail::micPower(mic, true);
  if (mic.enable >= 0) delay(10);  // the rail settles before the clock runs (SDK Microphone)
  // PDM RX exists on I2S0 only (ESP32-S3). 60 ms of DMA, as the Metalio link.
  i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  chan.dma_desc_num = 4;
  chan.dma_frame_num = 240;
  i2s_chan_handle_t rx = nullptr;
  if (i2s_new_channel(&chan, nullptr, &rx) != ESP_OK) {
    LOG_ERR("VOICE", "i2s_new_channel (PDM) failed");
    detail::micPower(mic, false);
    return false;
  }
  in.handle = rx;
  i2s_pdm_rx_config_t cfg = {};
  cfg.clk_cfg = I2S_PDM_RX_CLK_DEFAULT_CONFIG(rate);
  cfg.slot_cfg = I2S_PDM_RX_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
  cfg.gpio_cfg.clk = static_cast<gpio_num_t>(mic.clk);
  cfg.gpio_cfg.din = static_cast<gpio_num_t>(mic.data);
  cfg.gpio_cfg.invert_flags.clk_inv = 0;
  if (i2s_channel_init_pdm_rx_mode(rx, &cfg) != ESP_OK || i2s_channel_enable(rx) != ESP_OK) {
    LOG_ERR("VOICE", "i2s PDM init failed");
    return false;  // the caller's close() releases the channel and the rail
  }
  detail::pdmPrimed = false;
  return true;
}

BOBO_INLINE void close(In& in, Out& out) {
  if (auto rx = in.handle) {
    i2s_channel_disable(rx);
    i2s_del_channel(rx);
    detail::micPower(::BoardConfig::ACTIVE.mic, false);
  }
  out.handle = in.handle = nullptr;
}

// ESP-IDF takes milliseconds here. A timeout is not an error (got says what arrived).
BOBO_INLINE bool read(In in, void* dst, size_t bytes, size_t* got, uint32_t timeoutMs) {
  *got = 0;
  if (!in.handle) return false;
  const esp_err_t err = i2s_channel_read(in.handle, dst, bytes, got, timeoutMs);
  detail::conditionMic(static_cast<int16_t*>(dst), *got / sizeof(int16_t));
  return err == ESP_OK || err == ESP_ERR_TIMEOUT;
}
#endif  // BOBO_AUDIO_ADC_MIC

// No output: what is written is taken and dropped.
BOBO_INLINE bool write(Out, const void*, size_t bytes, size_t* written, uint32_t) {
  *written = bytes;
  return true;
}

#else  // BOBO_AUDIO_PDM_MIC
// ---- link frames ------------------------------------------------------------------------------------------------
using Slot = int32_t;
inline constexpr size_t kSlotsPerFrame = 2;

namespace detail {
BOBO_INLINE int16_t saturate(int32_t v) {
  return v > INT16_MAX ? INT16_MAX : v < INT16_MIN ? INT16_MIN : static_cast<int16_t>(v);
}
}  // namespace detail

// Vendor bt_audio_codec: left slot >> 12, saturated.
BOBO_INLINE int16_t micSample(Slot slot, int extraShift = 0) { return detail::saturate(slot >> (12 + extraShift)); }

BOBO_INLINE Slot speakerSample(int16_t s, uint8_t volume) {
  // Vendor squared software gain into the 32-bit slot.
  const int32_t gain = static_cast<int32_t>(volume) * volume * 65536 / 10000;
  return static_cast<int32_t>(static_cast<int64_t>(s) * gain);
}

BOBO_INLINE int16_t playedSample(Slot slot) { return detail::saturate(slot >> 16); }

BOBO_INLINE void setFrame(Slot* frame, Slot slot) { frame[0] = frame[1] = slot; }

// ---- the link ---------------------------------------------------------------------------------------------------
// Both directions whatever was asked: the module clocks one duplex bus (bobo::audio Direction).
BOBO_INLINE bool open(In& in, Out& out, const uint32_t& rate, Route, Direction) {
  i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_SLAVE);
  // 60 ms of DMA per direction (7.5 KB of internal RAM each): the TLS session
  // and Wi-Fi buffers share the same scarce internal heap during a chat.
  chan.dma_desc_num = 4;
  chan.dma_frame_num = 240;
  chan.auto_clear = true;  // underruns play silence
  i2s_chan_handle_t tx = nullptr;
  i2s_chan_handle_t rx = nullptr;
  if (i2s_new_channel(&chan, &tx, &rx) != ESP_OK) {
    LOG_ERR("VOICE", "i2s_new_channel failed");
    return false;
  }
  out.handle = tx;
  in.handle = rx;
  i2s_std_config_t cfg = {};
  cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(rate);
  cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO);
  cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
  cfg.gpio_cfg.bclk = static_cast<gpio_num_t>(kBusPins.bclk);
  cfg.gpio_cfg.ws = static_cast<gpio_num_t>(kBusPins.ws);
  cfg.gpio_cfg.dout = static_cast<gpio_num_t>(kBusPins.dout);
  cfg.gpio_cfg.din = static_cast<gpio_num_t>(kBusPins.din);
  if (i2s_channel_init_std_mode(tx, &cfg) != ESP_OK || i2s_channel_init_std_mode(rx, &cfg) != ESP_OK ||
      i2s_channel_enable(tx) != ESP_OK || i2s_channel_enable(rx) != ESP_OK) {
    LOG_ERR("VOICE", "i2s init failed");
    return false;
  }
  return true;
}

BOBO_INLINE void close(In& in, Out& out) {
  auto tx = out.handle;
  auto rx = in.handle;
  if (tx) {
    i2s_channel_disable(tx);
    i2s_del_channel(tx);
  }
  if (rx) {
    i2s_channel_disable(rx);
    i2s_del_channel(rx);
  }
  out.handle = in.handle = nullptr;
}

// ESP-IDF takes milliseconds here; a missing module clock times out.
BOBO_INLINE bool read(In in, void* dst, size_t bytes, size_t* got, uint32_t timeoutMs) {
  return i2s_channel_read(in.handle, dst, bytes, got, timeoutMs) == ESP_OK;
}

BOBO_INLINE bool write(Out out, const void* src, size_t bytes, size_t* written, uint32_t timeoutMs) {
  return i2s_channel_write(out.handle, src, bytes, written, timeoutMs) == ESP_OK;
}
#endif  // BOBO_AUDIO_PDM_MIC

// ---- PCM queues -------------------------------------------------------------------------------------------------
using PipeControl = StaticStreamBuffer_t;

BOBO_INLINE Pipe pipe_create_static(size_t capacity, size_t trigger, uint8_t* storage, PipeControl* control) {
  return xStreamBufferCreateStatic(capacity, trigger, storage, control);
}
BOBO_INLINE void pipe_static_buffers(Pipe pipe, uint8_t** storage, PipeControl** control) {
  xStreamBufferGetStaticBuffers(pipe, storage, control);
}
BOBO_INLINE void pipe_delete(Pipe pipe) { vStreamBufferDelete(pipe); }
BOBO_INLINE size_t pipe_send(Pipe pipe, const void* src, size_t bytes, os::Ticks wait) {
  return xStreamBufferSend(pipe, src, bytes, wait);
}
BOBO_INLINE size_t pipe_receive(Pipe pipe, void* dst, size_t bytes, os::Ticks wait) {
  return xStreamBufferReceive(pipe, dst, bytes, wait);
}
BOBO_INLINE bool pipe_empty(Pipe pipe) { return xStreamBufferIsEmpty(pipe) == pdTRUE; }

}  // namespace bobo::audio

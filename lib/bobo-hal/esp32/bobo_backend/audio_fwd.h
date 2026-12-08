// bobo-hal ESP32 backend: the handles of <bobo/audio.h> are the ESP-IDF ones - In / Out hold an I2S channel handle
// (i2s_chan_handle_t = struct i2s_channel_obj_t *), Pipe is a FreeRTOS stream buffer handle (StreamBufferHandle_t =
// struct StreamBufferDef_t *). Forward declarations only, so VoiceAudio.h stays free of driver headers.
// A board whose microphone is analog on ADC1 (BOBO_AUDIO_ADC_MIC: the E39P1's on GPIO1) records through the ADC's
// continuous (DMA) driver instead of I2S; its In holds that driver's handle too (adc_continuous_handle_t =
// struct adc_continuous_ctx_t *).
#pragma once

#ifndef BOBO_AUDIO_ADC_MIC
#if (defined(FREEINK_DEVICE_E39P1) && FREEINK_DEVICE_E39P1) || (defined(FREEINK_DEVICE_E39P1_42) && FREEINK_DEVICE_E39P1_42)
#define BOBO_AUDIO_ADC_MIC 1
#else
#define BOBO_AUDIO_ADC_MIC 0
#endif
#endif

struct i2s_channel_obj_t;
struct StreamBufferDef_t;
#if BOBO_AUDIO_ADC_MIC
struct adc_continuous_ctx_t;
#endif

namespace bobo::audio {

struct In {
  i2s_channel_obj_t* handle = nullptr;
#if BOBO_AUDIO_ADC_MIC
  adc_continuous_ctx_t* adc = nullptr;
#endif
};
struct Out {
  i2s_channel_obj_t* handle = nullptr;
};
using Pipe = StreamBufferDef_t*;

}  // namespace bobo::audio

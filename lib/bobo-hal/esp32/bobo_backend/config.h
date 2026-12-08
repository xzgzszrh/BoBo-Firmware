// bobo-hal ESP32 backend (ESP32-S3 / ESP32-S31): build-wide settings.
#pragma once

#define BOBO_HAL_BACKEND_ESP32 1

#if !defined(BOBO_EVENT_LOOP) && (FREEINK_DEVICE_METALIO_EINK4 || FREEINK_DEVICE_METALIO_EINK4PLUS)
#define BOBO_EVENT_LOOP 1
#endif

// Board capabilities (include/bobo/hal.h). No modem sleep on the 4.7" (ESP32-S31): with it the AP dropped the
// station for missing ACKs (802.11 reason 34; upstream crosspoint feat-metalio-eink4plus #4279).
#if FREEINK_DEVICE_METALIO_EINK4PLUS
#define BOBO_NET_NO_MODEM_SLEEP 1
#else
#define BOBO_NET_NO_MODEM_SLEEP 0
#endif

// Every ESP32 wrapper is a one-line forwarder; always_inline makes "same instructions as the direct call"
// a guarantee instead of an optimizer decision (see include/bobo/hal.h).
#define BOBO_INLINE inline __attribute__((always_inline))

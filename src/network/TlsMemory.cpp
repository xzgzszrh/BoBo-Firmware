#include "TlsMemory.h"

#include <esp_heap_caps.h>
#include <sdkconfig.h>
#if CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC
#include <mbedtls/platform.h>
#endif
#if defined(FREEINK_NET_WOLFSSL) && !defined(FREEINK_NET_MBEDTLS)
#include <wolfssl/ssl.h>
#if !defined(WOLFSSL_STATIC_MEMORY) && !defined(WOLFSSL_DEBUG_MEMORY) && !defined(NO_WOLFSSL_MEMORY)
#define BOBO_WOLFSSL_ALLOCATORS 1
#endif
#endif

#include <cstdlib>
#include <bobo/mem.h>

namespace {
// Below this much free internal RAM, TLS allocations go to PSRAM first:
// during a voice session a second handshake (an app tool call) otherwise
// starves the Wi-Fi driver, which aborts when it cannot allocate.
constexpr size_t kInternalReserve = 48 * 1024;

bool internalShort() { return bobo::mem::free_size(bobo::mem::Internal) < kInternalReserve; }

#if CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC
// A TLS session (two 16 KB records plus the handshake) does not fit in the
// S3's internal RAM beside the display and audio buffers. Small objects stay
// internal, where bignum math is faster, unless internal RAM is short.
void* tlsCalloc(size_t n, size_t size) {
  const bool large = n * size >= 1024 || internalShort();
  const uint32_t first = large ? bobo::mem::Psram : bobo::mem::Internal;
  const uint32_t second = large ? bobo::mem::Internal : bobo::mem::Psram;
  if (void* p = bobo::mem::calloc(n, size, first | bobo::mem::Byte)) return p;
  return bobo::mem::calloc(n, size, second | bobo::mem::Byte);
}
#endif

#ifdef BOBO_WOLFSSL_ALLOCATORS
// wolfSSL (the S3's https) takes its fast-math temporaries from the heap
// (WOLFSSL_SMALL_STACK: 2 KB apiece, dozens at once while it checks a
// certificate). Up to 4 KB they are taken from internal RAM (malloc() alone
// would put those over 256 bytes in PSRAM, main.cpp) while it is
// plentiful (bignum math is faster there); when it runs short they go to
// PSRAM first, so a handshake neither fails with MP_MEM nor takes the last
// internal RAM the Wi-Fi driver and the audio DMA need.
void* wolfMalloc(size_t size) {
  if (internalShort()) {
    if (void* p = bobo::mem::alloc(size, bobo::mem::Psram | bobo::mem::Byte)) return p;
  } else if (size <= 4096) {
    if (void* p = bobo::mem::alloc(size, bobo::mem::Internal | bobo::mem::Byte)) return p;
  }
  return malloc(size);
}

void wolfFree(void* p) { free(p); }  // frees blocks of either heap

void* wolfRealloc(void* p, size_t size) {
  if (internalShort() && size > 0) {
    if (void* q = bobo::mem::realloc(p, size, bobo::mem::Psram | bobo::mem::Byte)) return q;
  }
  return realloc(p, size);
}
#endif
}  // namespace

void useExternalTlsMemory() {
  static bool installed = false;
  if (installed) return;
  // heap_caps_free / free release blocks from either allocator, so objects
  // created before the switch are still freed correctly.
#if CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC
  mbedtls_platform_set_calloc_free(tlsCalloc, heap_caps_free);
#endif
#ifdef BOBO_WOLFSSL_ALLOCATORS
  wolfSSL_SetAllocators(wolfMalloc, wolfFree, wolfRealloc);
#endif
  installed = true;
}

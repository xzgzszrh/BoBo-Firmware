#pragma once

#include "RadioStream.h"

// Private platform seam: the host fixture exercises this adapter with offline ESP/lwIP doubles.
namespace media::radio::detail {
void* allocate(size_t bytes);  // firmware: SPIRAM | 8BIT, no fallback
void deallocate(void* p);
uint32_t clockMs();
bool publicV4(uint32_t hostOrder);

struct Wire {
  // Fresh anonymous socket. Resolve once per attempt, pin a checked public IPv4, use the original
  // DNS name for SNI and certificate verification. Busy = poll handshake again. send() checks the
  // authenticated socket peer and chain dates immediately before the only HTTP write.
  Result open(const char* host);
  Result send(const char* request, size_t bytes, SystemOutput& auth, uint32_t run, MediaRef ref);
  // Ok + 0 = EOF; Busy = WANT_READ/WRITE. Never more than capacity bytes.
  Result read(uint8_t* dst, size_t capacity, size_t& bytes);
  void close();
  void* tls = nullptr;
  uint32_t started = 0;
  uint32_t peer = 0;  // network byte order
};
}  // namespace media::radio::detail

#pragma once

#include <atomic>

#include "SupportPolicy.h"

namespace support {
struct Capabilities {
  bool available = false;
  bool credentials = false;
  size_t maxRequestBytes = 0;
};
enum class Outcome : uint8_t {
  Failed,
  Ok,
  LoginRequired,
  CredentialsUnavailable,
  CredentialMissing,
  Cancelled,
  NoMemory
};
// Owned by the activity until the worker has finished and its task is deleted.
// Fixed fields keep worker/render communication allocation-free.
struct Work {
  bool upload = false;
  Consent consent;
  uint8_t category = 0;
  char description[MAX_DESCRIPTION + 1] = {};
  char requestId[37] = {};
  char ticketId[81] = {};
  Capabilities capabilities;
  Outcome outcome = Outcome::Failed;
  std::atomic<bool> cancel{false};
  std::atomic<bool> done{false};
  ~Work() {
    wipe(description, sizeof(description));
    consent.reset();
  }
};
void run(Work& work);
void makeRequestId(char (&out)[37]);
}  // namespace support
